#include "powercommscada/app/CalculatedAlarmPipeline.h"
#include "powercommscada/alarm/CalculatedAlarmEvidence.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QPromise>
#include <QMutexLocker>
#include <QSet>
namespace powercommscada::app {
namespace {
using namespace persistence;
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
bool CalculatedAlarmPipeline::submit(Work work){
    bool rejected=false;{QMutexLocker lock(&m_mutex);if(m_stopping||m_overflow||m_pending.size()>=size_t(MaximumPendingJobs)||work.bytes>MaximumPendingBytes-m_bytes){++m_rejected;rejected=true;if(!m_stopping&&!m_overflow){m_overflow=true;++m_failures;m_current.clear();m_executionProofs.clear();}}
    else {m_bytes+=work.bytes;++m_sourcePending[key(work.project,work.point)];m_pending.push_back(std::move(work));if(!m_draining){m_draining=true;m_pool.start([this]{drain();});}}}
    if(rejected&&work.cancel)work.cancel();return !rejected;
}
bool CalculatedAlarmPipeline::observe(QJsonObject evidence,std::function<bool()> current,bool boundary){
    history::HistorySample sample;if(!current||!history::HistorySampleCodec::fromCalculated(evidence,&sample)){QMutexLocker lock(&m_mutex);++m_rejected;return false;}
    Work work;work.project=sample.identity.projectId;work.point=sample.point.pointId;work.revision=sample.identity.configRevision;work.bytes=QJsonDocument(evidence).toJson(QJsonDocument::Compact).size();work.evidence=std::move(evidence);work.guard=std::move(current);work.boundary=boundary;return submit(std::move(work));
}
void CalculatedAlarmPipeline::failSource(QStringView project,QStringView point){
    const auto source=key(project,point);{QMutexLocker lock(&m_mutex);++m_failures;for(auto it=m_current.begin();it!=m_current.end();)if(it.value()==source){m_executionProofs.remove(it.key());it=m_current.erase(it);}else ++it;}
    for(auto it=m_machines.begin();it!=m_machines.end();)if(key(it->second->rule().projectId,it->second->rule().pointId)==source)it=m_machines.erase(it);else ++it;
    if(m_failure){const auto p=project.toString(),id=point.toString();QMetaObject::invokeMethod(this,[this,p,id]{if(m_failure)m_failure(p,id);},Qt::QueuedConnection);}
}
void CalculatedAlarmPipeline::drain(){
    while(true){Work work;{QMutexLocker lock(&m_mutex);if(m_pending.empty()){m_draining=false;return;}work=std::move(m_pending.front());m_pending.pop_front();}
        bool success=false;try{auto backend=running()&&m_backend?m_backend():DbResult<std::unique_ptr<ICalculatedAlarmBackend>>::failure(error("CALCULATED_ALARM_BACKEND_MISSING"));
            if(backend&&running()&&work.guard&&work.guard()){
                if(work.acknowledgement){work.acknowledgement(*backend.value());success=true;}
                else {const auto source=key(work.project,work.point);{QMutexLocker lock(&m_mutex);for(auto it=m_current.begin();it!=m_current.end();)if(it.value()==source){m_executionProofs.remove(it.key());it=m_current.erase(it);}else ++it;}
                    auto rules=backend.value()->rules(work.project,work.revision);if(rules){QSet<QString> active;for(const auto &rule:rules.value())if(rule.pointId==work.point)active.insert(QString::fromLatin1(alarm::alarmRuleFingerprint(rule)));
                    for(auto it=m_machines.begin();it!=m_machines.end();)if(key(it->second->rule().projectId,it->second->rule().pointId)==source&&!active.contains(it->first))it=m_machines.erase(it);else ++it;
                    success=true;for(const auto &rule:rules.value())if(rule.pointId==work.point){
                    if(!alarm::calculatedAlarmEvidence(rule,work.evidence)){success=false;break;}const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));if(!m_machines.count(fingerprint)&&m_machines.size()>=size_t(MaximumRuntimeRules)){success=false;break;}auto &machine=m_machines[fingerprint];
                    if(!machine){machine=std::make_unique<alarm::AlarmStateMachine>(rule);auto stored=backend.value()->runtime().findState(rule);if(!stored){success=false;break;}if(stored.value()&&!machine->restoreStale(stored.value()->checkpointBytes)){success=false;break;}}
                    const bool boundary=work.boundary||!machine->state().synchronized||!machine->state().calculationEvidence||(*machine->state().calculationEvidence)["executionId"]!=work.evidence["executionId"];
                    const auto now=QDateTime::currentDateTimeUtc();auto prepared=machine->prepareCalculated(work.evidence,{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U},boundary);
                    if(prepared.decision==alarm::AlarmDecision::DuplicateOrOld){if(machine->state().synchronized&&!machine->state().indeterminate){QMutexLocker lock(&m_mutex);m_current[fingerprint]=source;m_executionProofs[fingerprint]=work.guard;}continue;}
                    if(prepared.decision!=alarm::AlarmDecision::Prepared&&prepared.decision!=alarm::AlarmDecision::ResyncRequired){success=false;break;}
                    alarm::AlarmRuntimeRecord record{rule,prepared.state,machine->checkpoint(prepared)};const auto guard=[this,current=work.guard]{return running()&&current&&current();};
                    auto saved=backend.value()->runtime().replaceStateGuarded(record,prepared.expectedRowVersion,prepared.transition,guard);
                    if(!saved||!machine->commit(prepared)||!guard()){success=false;break;}
                    QMutexLocker lock(&m_mutex);if(record.state.synchronized&&!record.state.indeterminate){m_current[fingerprint]=key(work.project,work.point);m_executionProofs[fingerprint]=work.guard;}else {m_current.remove(fingerprint);m_executionProofs.remove(fingerprint);}
                }}}
            }
            else if(work.cancel){work.cancel();if(work.acknowledgement)success=true;}
        }catch(...){if(work.cancel)work.cancel();success=false;}
        if(!success)failSource(work.project,work.point);
        {QMutexLocker lock(&m_mutex);m_bytes-=work.bytes;auto it=m_sourcePending.find(key(work.project,work.point));if(it!=m_sourcePending.end()&&--it.value()==0)m_sourcePending.erase(it);}
    }
}
QFuture<DbResult<alarm::AlarmRuntimeRecord>> CalculatedAlarmPipeline::acknowledge(alarm::AlarmRule rule,alarm::AlarmAcknowledgement acknowledgement,quint64 expected,std::function<bool()> authorize){
    using R=DbResult<alarm::AlarmRuntimeRecord>;auto promise=std::make_shared<QPromise<R>>();promise->start();auto future=promise->future();
    const auto cancel=[promise]{promise->addResult(R::failure(error("CALCULATED_ALARM_ACK_UNAVAILABLE")));promise->finish();};
    if(!rule.calculation||!alarm::validateAlarmRule(rule)||!authorize){cancel();return future;}
    Work work;work.project=rule.projectId;work.point=rule.pointId;work.revision=rule.configRevision;work.bytes=4096;work.guard=authorize;work.cancel=cancel;
    work.acknowledgement=[this,rule=std::move(rule),ack=std::move(acknowledgement),expected,authorize=std::move(authorize),promise](ICalculatedAlarmBackend &backend){
        const auto finish=[promise](R result){promise->addResult(std::move(result));promise->finish();};const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));auto found=m_machines.find(fingerprint);std::function<bool()> executionProof;{QMutexLocker lock(&m_mutex);executionProof=m_executionProofs.value(fingerprint);}
        if(!executionProof||!executionProof()||found==m_machines.end()||!found->second->state().synchronized||found->second->state().indeterminate||!running()||!authorize()){finish(R::failure(error("CALCULATED_ALARM_NOT_CURRENT",DbErrorCode::Conflict)));return;}
        auto &machine=*found->second;if(machine.state().acknowledged&&machine.state().acknowledgementId==ack.acknowledgementId&&machine.state().acknowledgedBy==ack.operatorId&&machine.state().occurrenceId==ack.occurrenceId){finish(R::success({rule,machine.state(),machine.checkpoint()}));return;}
        if(machine.state().rowVersion!=expected||ack.shelving){finish(R::failure(error("CALCULATED_ALARM_ACK_CONFLICT",DbErrorCode::Conflict)));return;}
        const auto prepared=machine.prepareAcknowledgement(ack);if(prepared.decision!=alarm::AlarmDecision::Prepared){finish(R::failure(error("CALCULATED_ALARM_ACK_INVALID",DbErrorCode::InvalidData)));return;}
        alarm::AlarmRuntimeRecord record{rule,prepared.state,machine.checkpoint(prepared)};const auto guard=[this,authorize,executionProof]{return running()&&executionProof&&executionProof()&&authorize();};auto saved=backend.runtime().replaceStateGuarded(record,prepared.expectedRowVersion,prepared.transition,guard);
        if(!saved){finish(R::failure(saved.error()));failSource(rule.projectId,rule.pointId);return;}if(!machine.commit(prepared)||!guard()){finish(R::failure(error("CALCULATED_ALARM_ACK_UNKNOWN",DbErrorCode::CommitResultUnknown)));failSource(rule.projectId,rule.pointId);return;}finish(R::success(record));
    };
    submit(std::move(work));return future;
}
bool CalculatedAlarmPipeline::current(const alarm::AlarmRule &rule)const{if(!rule.calculation)return false;std::function<bool()> proof;{QMutexLocker lock(&m_mutex);const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));if(m_stopping||m_overflow||m_sourcePending.contains(key(rule.projectId,rule.pointId))||m_current.value(fingerprint)!=key(rule.projectId,rule.pointId))return false;proof=m_executionProofs.value(fingerprint);}try{return proof&&proof();}catch(...){return false;}}
void CalculatedAlarmPipeline::resume(){QMutexLocker lock(&m_mutex);if(m_draining||!m_pending.empty())return;m_stopping=false;m_overflow=false;m_current.clear();m_executionProofs.clear();}
void CalculatedAlarmPipeline::stop(){std::deque<Work> pending;{QMutexLocker lock(&m_mutex);if(m_stopping)return;m_stopping=true;m_current.clear();m_executionProofs.clear();pending.swap(m_pending);for(const auto &work:pending){m_bytes-=work.bytes;auto it=m_sourcePending.find(key(work.project,work.point));if(it!=m_sourcePending.end()&&--it.value()==0)m_sourcePending.erase(it);}}for(const auto &work:pending)if(work.cancel)work.cancel();m_pool.waitForDone();m_machines.clear();}
quint64 CalculatedAlarmPipeline::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
quint64 CalculatedAlarmPipeline::failureCount()const{QMutexLocker lock(&m_mutex);return m_failures;}
}
