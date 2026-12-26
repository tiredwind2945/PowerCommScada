#include "powercommscada/app/CalculatedAlarmPipeline.h"
#include "powercommscada/alarm/CalculatedAlarmEvidence.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/rules/Calculation.h"
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPromise>
#include <QMutexLocker>
#include <QSet>
namespace powercommscada::app {
namespace {
using namespace persistence;
Q_LOGGING_CATEGORY(calculatedAlarmTiming, "powercommscada.alarm.pipelineTiming", QtWarningMsg)
template<class Call>
auto timedRepository(qint64 *nanos, Call call)
{
    if (!nanos) return call();
    QElapsedTimer timer;
    timer.start();
    auto result=call();
    *nanos+=timer.nsecsElapsed();
    return result;
}
// Rule and runtime connections can expire independently while the directory
// is cached. Qt may surface a lost session as a statement/transaction error.
// Retry only the failed read or a rejected BEGIN, never a whole observation,
// an in-transaction failure or a COMMIT whose outcome is unknown.
template<class Guard, class Call>
auto retryBeforeWrite(std::unique_ptr<ICalculatedAlarmBackend> &backend,
                      const CalculatedAlarmPipeline::BackendFactory &factory,
                      const Guard &guard, QStringView safeFailure, qint64 *nanos, Call call)
{
    auto result=timedRepository(nanos,call);
    if (result || result.error().diagnosticCode!=safeFailure
        || (result.error().code!=DbErrorCode::Unavailable && result.error().code!=DbErrorCode::Internal)
        || !factory || !guard()) return result;
    backend.reset();
    auto connected=factory();
    if (!connected) return decltype(result)::failure(connected.error());
    backend=connected.takeValue();
    if (!backend || !guard()) return result;
    return timedRepository(nanos,call);
}
QString key(QStringView project,QStringView point){return project.toString()+QChar(31)+point.toString();}
DbError error(QString code,DbErrorCode kind=DbErrorCode::Unavailable){return {kind,QStringLiteral("中心计算告警未完成，请重新同步并查证"),std::move(code),false};}
class Backend final:public ICalculatedAlarmBackend {
public:
    std::unique_ptr<mysql::MySqlAlarmRuleRepository> ruleRepository;
    std::unique_ptr<mysql::MySqlAlarmRuntimeRepository> runtimeRepository;
    DbResult<QVector<alarm::AlarmRule>> rules(QStringView project,QStringView revision)override{
        auto stored=ruleRepository->list(project,revision);if(!stored)return DbResult<QVector<alarm::AlarmRule>>::failure(stored.error());QVector<alarm::AlarmRule> result;
        for(const auto &record:stored.value())if(record.enabled&&record.rule.calculation)result.append(record.rule);return DbResult<QVector<alarm::AlarmRule>>::success(result);
    }
    alarm::IAlarmRuntimeRepository &runtime()override{return *runtimeRepository;}
};
CalculatedAlarmPipeline::BackendFactory factory(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets){return [settings=std::move(settings),secrets=std::move(secrets)]{
    using R=DbResult<std::unique_ptr<ICalculatedAlarmBackend>>;if(!settings.enabled||!secrets)return R::failure(error("CALCULATED_ALARM_BACKEND_DISABLED"));
    QString password;struct Wipe{QString &value;~Wipe(){value.fill(QChar{});}}wipe{password};
    if(!settings.mysql.allowEmptyPassword){auto secret=secrets->resolve(settings.mysql.passwordSecretRef);if(!secret.succeeded())return R::failure(error("CALCULATED_ALARM_SECRET_UNAVAILABLE"));password=QString::fromUtf8(secret.value->bytes());}
    mysql::MySqlProbeConfig config;config.host=settings.mysql.host;config.port=settings.mysql.port;config.databaseName=settings.mysql.databaseName;config.username=settings.mysql.username;config.connectOptions=settings.mysql.connectOptions;
    auto rules=mysql::MySqlAlarmRuleRepository::connect(config,password);if(!rules)return R::failure(rules.error());auto runtime=mysql::MySqlAlarmRuntimeRepository::connect(config,password);if(!runtime)return R::failure(runtime.error());
    auto backend=std::make_unique<Backend>();backend->ruleRepository=rules.takeValue();backend->runtimeRepository=runtime.takeValue();return R::success(std::move(backend));};}
}
CalculatedAlarmPipeline::CalculatedAlarmPipeline(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets,FailureHandler failure,QObject *parent)
    :CalculatedAlarmPipeline(factory(std::move(settings),std::move(secrets)),std::move(failure),parent){}
CalculatedAlarmPipeline::CalculatedAlarmPipeline(BackendFactory backend,FailureHandler failure,QObject *parent):QObject(parent),m_backend(std::move(backend)),m_failure(std::move(failure)){m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);}
CalculatedAlarmPipeline::~CalculatedAlarmPipeline(){stop();}
bool CalculatedAlarmPipeline::running()const{QMutexLocker lock(&m_mutex);return !m_stopping&&!m_overflow;}
bool CalculatedAlarmPipeline::submit(Work work)
{
    {
        QMutexLocker lock(&m_mutex);
        if (!m_stopping && !m_overflow && m_pending.size()<size_t(MaximumPendingJobs)
            && work.bytes<=MaximumPendingBytes-m_bytes) {
            const auto source=key(work.project,work.point);
            m_noRules.remove(source);
            m_bytes+=work.bytes;
            ++m_sourcePending[source];
            work.queued=std::chrono::steady_clock::now();
            m_pending.push_back(std::move(work));
            m_peakJobs=qMax(m_peakJobs,qsizetype(m_pending.size()));
            m_peakBytes=qMax(m_peakBytes,m_bytes);
            if (!m_draining) { m_draining=true; m_pool.start([this]{drain();}); }
            m_workAvailable.wakeOne();
            return true;
        }
        ++m_rejected;
        if (!m_stopping && !m_overflow) {
            m_overflow=true;
            ++m_failures;
            m_current.clear();
            m_executionProofs.clear();
            m_noRules.clear();
            m_workAvailable.wakeOne();
        }
    }
    if (work.cancel) work.cancel();
    return false;
}
bool CalculatedAlarmPipeline::observe(QJsonObject evidence,std::function<bool()> current,bool boundary){
    history::HistorySample sample;if(!current||!history::HistorySampleCodec::fromCalculated(evidence,&sample)){QMutexLocker lock(&m_mutex);++m_rejected;return false;}
    // An immutable publication with no matching rules needs no SQL job.
    // Always validate input and the live execution proof. No boundary,
    // acknowledgement or pending source can be overtaken by this shortcut.
    const auto source=key(sample.identity.projectId,sample.point.pointId);
    if (!boundary) {
        const auto hit=[&] {
            QMutexLocker lock(&m_mutex);
            const auto it=m_noRules.constFind(source);
            return !m_stopping && !m_overflow && !m_sourcePending.contains(source)
                && it!=m_noRules.cend() && it->revision==sample.identity.configRevision
                && it->execution==evidence.value("executionId").toString();
        };
        // A caller-supplied guard must run outside the pipeline mutex.
        if (hit()) {
            try { if (current() && hit()) return true; }
            catch (...) { /* FIFO handles invalid proofs and closes current. */ }
        }
    }
    Work work;work.project=sample.identity.projectId;work.point=sample.point.pointId;work.revision=sample.identity.configRevision;work.bytes=QJsonDocument(evidence).toJson(QJsonDocument::Compact).size();work.evidence=std::move(evidence);work.guard=std::move(current);work.boundary=boundary;return submit(std::move(work));
}
void CalculatedAlarmPipeline::failSource(QStringView project,QStringView point){
    const auto source=key(project,point);{QMutexLocker lock(&m_mutex);++m_failures;for(auto it=m_current.begin();it!=m_current.end();)if(it.value()==source){m_executionProofs.remove(it.key());it=m_current.erase(it);}else ++it;}
    for(auto it=m_machines.begin();it!=m_machines.end();)if(key(it->second->rule().projectId,it->second->rule().pointId)==source)it=m_machines.erase(it);else ++it;
    if(m_failure){const auto p=project.toString(),id=point.toString();QMetaObject::invokeMethod(this,[this,p,id]{if(m_failure)m_failure(p,id);},Qt::QueuedConnection);}
}
void CalculatedAlarmPipeline::drain()
{
    // Both repositories, including their destruction, belong to this worker.
    // An empty directory is a valid cache hit, never a substitute for a failed read.
    std::unique_ptr<ICalculatedAlarmBackend> backend;
    struct Directory {
        QString project, revision;
        QHash<QString, QVector<alarm::AlarmRule>> byPoint;
        QHash<QString, QString> executions;
    };
    std::optional<Directory> directory;
    qint64 maxWaitUs = 0;
    while (true) {
        Work work;
        qsizetype jobs, peakJobs, peakBytes;
        {
            QMutexLocker lock(&m_mutex);
            while (m_pending.empty() && !m_stopping && !m_overflow) m_workAvailable.wait(&m_mutex);
            if (m_stopping || m_pending.empty()) { m_draining=false; return; }
            jobs=qsizetype(m_pending.size());
            peakJobs=m_peakJobs;
            peakBytes=m_peakBytes;
            work=std::move(m_pending.front());
            m_pending.pop_front();
        }
        const bool timing=calculatedAlarmTiming().isDebugEnabled();
        const auto started=std::chrono::steady_clock::now();
        const auto waitUs=std::chrono::duration_cast<std::chrono::microseconds>(started-work.queued).count();
        maxWaitUs=qMax<qint64>(maxWaitUs,waitUs);
        qint64 lookupUs=0, processUs=0, sqlNanos=0;
        bool success=false, cacheHit=false, noMatch=false;
        const auto source=key(work.project,work.point);
        const auto execution=work.evidence.value("executionId").toString();
        const auto guard=[this,&work] { return running() && work.guard && work.guard(); };
        const auto evaluate=[&]() -> bool {
            const auto found=directory->byPoint.constFind(work.point);
            noMatch=found==directory->byPoint.cend();
            QSet<QString> active;
            if (!noMatch) for (const auto &rule:*found)
                active.insert(QString::fromLatin1(alarm::alarmRuleFingerprint(rule)));
            // Retire previous revisions without invalidating healthy peers when
            // just one output acquired a new execution identity.
            for (auto it=m_machines.begin();it!=m_machines.end();) {
                const auto &rule=it->second->rule();
                if (rule.projectId!=work.project || (rule.configRevision==work.revision
                    && (rule.pointId!=work.point || active.contains(it->first)))) { ++it; continue; }
                {
                    QMutexLocker lock(&m_mutex);
                    m_current.remove(it->first);
                    m_executionProofs.remove(it->first);
                }
                it=m_machines.erase(it);
            }
            if (noMatch) return guard();
            for (const auto &rule:*found) {
                if (!guard() || !alarm::calculatedAlarmEvidence(rule,work.evidence)) return false;
                const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));
                if (!m_machines.count(fingerprint) && m_machines.size()>=size_t(MaximumRuntimeRules)) return false;
                auto &machine=m_machines[fingerprint];
                if (!machine) {
                    machine=std::make_unique<alarm::AlarmStateMachine>(rule);
                    auto stored=retryBeforeWrite(backend,m_backend,guard,u"MYSQL_ALARM_STATE_READ_FAILED",
                        timing ? &sqlNanos : nullptr,[&] { return backend->runtime().findState(rule); });
                    if (!stored || (stored.value() && !machine->restoreStale(stored.value()->checkpointBytes))) return false;
                }
                const bool boundary=work.boundary || !machine->state().synchronized || !machine->state().calculationEvidence
                    || (*machine->state().calculationEvidence)["executionId"]!=work.evidence["executionId"];
                const auto now=QDateTime::currentDateTimeUtc();
                auto prepared=machine->prepareCalculated(work.evidence,
                    {now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U},boundary);
                if (prepared.decision!=alarm::AlarmDecision::DuplicateOrOld) {
                    if (prepared.decision!=alarm::AlarmDecision::Prepared
                        && prepared.decision!=alarm::AlarmDecision::ResyncRequired) return false;
                    alarm::AlarmRuntimeRecord record{rule,prepared.state,machine->checkpoint(prepared)};
                    auto saved=retryBeforeWrite(backend,m_backend,guard,u"MYSQL_ALARM_BEGIN_FAILED",
                        timing ? &sqlNanos : nullptr,[&] {
                        return backend->runtime().replaceStateGuarded(record,prepared.expectedRowVersion,prepared.transition,guard);
                    });
                    if (!saved || !machine->commit(prepared)) return false;
                }
                if (!guard()) return false;
                QMutexLocker lock(&m_mutex);
                if (machine->state().synchronized && !machine->state().indeterminate) {
                    m_current[fingerprint]=source;
                    m_executionProofs[fingerprint]=work.guard;
                } else {
                    m_current.remove(fingerprint);
                    m_executionProofs.remove(fingerprint);
                }
            }
            return true;
        };
        try {
            if (!backend && m_backend && guard()) {
                auto connected=m_backend();
                if (connected) backend=connected.takeValue();
            }
            if (backend && guard()) {
                if (work.acknowledgement) {
                    success=work.acknowledgement(backend,timing ? &sqlNanos : nullptr);
                } else {
                    cacheHit=directory && directory->project==work.project && directory->revision==work.revision
                        && (!directory->executions.contains(work.point) || directory->executions.value(work.point)==execution);
                    if (!cacheHit) {
                        // Deleted points never submit again. Retire their negative
                        // matches when changing the directory's publication.
                        if (!directory || directory->project!=work.project || directory->revision!=work.revision) {
                            QMutexLocker lock(&m_mutex);
                            m_noRules.clear();
                        }
                        directory.reset();
                        auto loaded=retryBeforeWrite(backend,m_backend,guard,u"MYSQL_ALARM_RULE_LIST_FAILED",
                            nullptr,[&] { return backend->rules(work.project,work.revision); });
                        if (loaded && loaded.value().size()<=alarm::MaximumConfiguredAlarmRules && guard()) {
                            directory.emplace();
                            directory->project=work.project;
                            directory->revision=work.revision;
                            for (const auto &rule:loaded.value()) {
                                if (!rule.calculation || rule.projectId!=work.project || rule.configRevision!=work.revision
                                    || !alarm::validateAlarmRule(rule)) { directory.reset(); break; }
                                directory->byPoint[rule.pointId].append(rule);
                            }
                        }
                    }
                    const auto processing=std::chrono::steady_clock::now();
                    lookupUs=std::chrono::duration_cast<std::chrono::microseconds>(processing-started).count();
                    if (directory && guard()) {
                        if (!directory->executions.contains(work.point)
                            && directory->executions.size()>=rules::Calculations::MaximumDefinitions)
                            directory->executions.clear();
                        directory->executions[work.point]=execution;
                        success=evaluate();
                    }
                    processUs=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-processing).count();
                }
            } else if (work.cancel) {
                work.cancel();
            }
        } catch (...) { if (work.cancel) work.cancel(); success=false; }
        if (!success) {
            directory.reset();
            backend.reset();
            if (!work.acknowledgement) failSource(work.project,work.point);
        }
        {
            QMutexLocker lock(&m_mutex);
            m_bytes-=work.bytes;
            auto it=m_sourcePending.find(source);
            if (it!=m_sourcePending.end() && --it.value()==0) {
                m_sourcePending.erase(it);
                if (success && noMatch && !m_stopping && !m_overflow
                    && m_noRules.size()<rules::Calculations::MaximumDefinitions)
                    m_noRules.insert(source,{work.revision,execution});
            }
        }
        qCDebug(calculatedAlarmTiming).noquote() << "CALCULATED_ALARM_TIMING"
            << "queue_jobs" << jobs << "peak_jobs" << peakJobs << "peak_bytes" << peakBytes
            << "queue_wait_us" << waitUs << "max_wait_us" << maxWaitUs
            << "lookup_us" << lookupUs << "process_us" << processUs << "sql_us" << sqlNanos/1000
            << "total_us" << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count()
            << "cache_hit" << int(cacheHit) << "success" << int(success);
    }
}
QFuture<DbResult<alarm::AlarmRuntimeRecord>> CalculatedAlarmPipeline::acknowledge(alarm::AlarmRule rule,alarm::AlarmAcknowledgement acknowledgement,quint64 expected,std::function<bool()> authorize){
    using R=DbResult<alarm::AlarmRuntimeRecord>;auto promise=std::make_shared<QPromise<R>>();promise->start();auto future=promise->future();
    const auto cancel=[promise]{promise->addResult(R::failure(error("CALCULATED_ALARM_ACK_UNAVAILABLE")));promise->finish();};
    if(!rule.calculation||!alarm::validateAlarmRule(rule)||!authorize){cancel();return future;}
    Work work;work.project=rule.projectId;work.point=rule.pointId;work.revision=rule.configRevision;work.bytes=4096;work.guard=authorize;work.cancel=cancel;
    work.acknowledgement=[this,rule=std::move(rule),ack=std::move(acknowledgement),expected,authorize=std::move(authorize),promise](std::unique_ptr<ICalculatedAlarmBackend> &backend,qint64 *sqlNanos){
        const auto finish=[promise](R result){promise->addResult(std::move(result));promise->finish();};const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));auto found=m_machines.find(fingerprint);std::function<bool()> executionProof;{QMutexLocker lock(&m_mutex);executionProof=m_executionProofs.value(fingerprint);}
        if(!executionProof||!executionProof()||found==m_machines.end()||!found->second->state().synchronized||found->second->state().indeterminate||!running()||!authorize()){finish(R::failure(error("CALCULATED_ALARM_NOT_CURRENT",DbErrorCode::Conflict)));return false;}
        auto &machine=*found->second;if(machine.state().acknowledged&&machine.state().acknowledgementId==ack.acknowledgementId&&machine.state().acknowledgedBy==ack.operatorId&&machine.state().occurrenceId==ack.occurrenceId){finish(R::success({rule,machine.state(),machine.checkpoint()}));return true;}
        if(machine.state().rowVersion!=expected||ack.shelving){finish(R::failure(error("CALCULATED_ALARM_ACK_CONFLICT",DbErrorCode::Conflict)));return false;}
        const auto prepared=machine.prepareAcknowledgement(ack);if(prepared.decision!=alarm::AlarmDecision::Prepared){finish(R::failure(error("CALCULATED_ALARM_ACK_INVALID",DbErrorCode::InvalidData)));return false;}
        alarm::AlarmRuntimeRecord record{rule,prepared.state,machine.checkpoint(prepared)};const auto guard=[this,authorize,executionProof]{return running()&&executionProof&&executionProof()&&authorize();};
        auto saved=retryBeforeWrite(backend,m_backend,guard,u"MYSQL_ALARM_BEGIN_FAILED",sqlNanos,[&] {
            return backend->runtime().replaceStateGuarded(record,prepared.expectedRowVersion,prepared.transition,guard);
        });
        if(!saved){finish(R::failure(saved.error()));failSource(rule.projectId,rule.pointId);return false;}if(!machine.commit(prepared)||!guard()){finish(R::failure(error("CALCULATED_ALARM_ACK_UNKNOWN",DbErrorCode::CommitResultUnknown)));failSource(rule.projectId,rule.pointId);return false;}finish(R::success(record));return true;
    };
    submit(std::move(work));return future;
}
bool CalculatedAlarmPipeline::current(const alarm::AlarmRule &rule)const{if(!rule.calculation)return false;std::function<bool()> proof;{QMutexLocker lock(&m_mutex);const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));if(m_stopping||m_overflow||m_sourcePending.contains(key(rule.projectId,rule.pointId))||m_current.value(fingerprint)!=key(rule.projectId,rule.pointId))return false;proof=m_executionProofs.value(fingerprint);}try{return proof&&proof();}catch(...){return false;}}
void CalculatedAlarmPipeline::resume()
{
    QMutexLocker lock(&m_mutex);
    if (m_draining || !m_pending.empty()) return;
    m_stopping=false;
    m_overflow=false;
    m_current.clear();
    m_executionProofs.clear();
    m_noRules.clear();
    m_machines.clear();
}
void CalculatedAlarmPipeline::stop()
{
    std::deque<Work> pending;
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping) return;
        m_stopping=true;
        m_current.clear();
        m_executionProofs.clear();
        m_noRules.clear();
        m_workAvailable.wakeAll();
        pending.swap(m_pending);
        for (const auto &work:pending) {
            m_bytes-=work.bytes;
            auto it=m_sourcePending.find(key(work.project,work.point));
            if (it!=m_sourcePending.end() && --it.value()==0) m_sourcePending.erase(it);
        }
    }
    for (const auto &work:pending) if (work.cancel) work.cancel();
    m_pool.waitForDone();
    m_machines.clear();
}
quint64 CalculatedAlarmPipeline::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
quint64 CalculatedAlarmPipeline::failureCount()const{QMutexLocker lock(&m_mutex);return m_failures;}
}
