#include "powercommscada/app/AlarmPipeline.h"

#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/persistence/mysql/MySqlObservationMonoRepository.h"
#include <powercomm/forwardwire/RecoveryObservation.h>

#include <QDateTime>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QMutexLocker>
#include <QPromise>
#include <QPointer>
#include <QUuid>
#include <chrono>
#include <algorithm>

namespace powercommscada::app {
namespace {
using persistence::DbResult;
Q_LOGGING_CATEGORY(alarmPipelineTiming, "powercommscada.alarm.pipelineTiming", QtWarningMsg)
persistence::DbError unavailable()
{
    return {persistence::DbErrorCode::Unavailable, QStringLiteral("告警处理不可用，需重新同步"),
            QStringLiteral("ALARM_PIPELINE_UNAVAILABLE"), true};
}
QString sourceKey(QStringView project, QStringView node)
{ return project.toString() + QChar(0x1f) + node.toString(); }
qsizetype pointBudget(const realtime::PointState &point)
{
    qsizetype bytes = 512;
    if (const auto *text = std::get_if<QString>(&point.value)) bytes += text->size() * 2;
    if (const auto *value = std::get_if<realtime::EnumerationValue>(&point.value)) bytes += value->code.size() * 2;
    return bytes;
}
struct Connection {
    persistence::mysql::MySqlProbeConfig config;
    QString password;
    ~Connection() { password.fill(QChar{}); }
};
bool connection(const AppConfig::IdentitySettings &settings,
                const std::shared_ptr<const ISecretProvider> &secrets, Connection *out)
{
    if (!settings.enabled || !secrets) return false;
    if (!settings.mysql.allowEmptyPassword) {
        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded()) return false;
        out->password = QString::fromUtf8(secret.value->bytes());
    }
    out->config.host = settings.mysql.host; out->config.port = settings.mysql.port;
    out->config.databaseName = settings.mysql.databaseName; out->config.username = settings.mysql.username;
    out->config.connectOptions = settings.mysql.connectOptions;
    for (const auto &option : {QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=3"),
                              QStringLiteral("MYSQL_OPT_READ_TIMEOUT=5"), QStringLiteral("MYSQL_OPT_WRITE_TIMEOUT=5")})
        if (!out->config.connectOptions.contains(option.section('=', 0, 0)))
            out->config.connectOptions += QLatin1Char(';') + option;
    return true;
}
}
AlarmPipeline::AlarmPipeline(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets, FailureHandler failure, QObject *parent, alarm::AlarmRuntimeProcessor::LiveObserver observer,ChannelRead channels)
    : QObject(parent), m_channels(std::move(channels)), m_settings(std::move(settings)), m_secrets(std::move(secrets)), m_failure(std::move(failure)), m_observer(std::move(observer)), m_connectionRuntime(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    m_pool.setMaxThreadCount(1); m_pool.setExpiryTimeout(-1);
}
AlarmPipeline::~AlarmPipeline() { stop(); }
bool AlarmPipeline::pointAckPressure(bool held) const
{
    // Leave room for a full in-flight batch and other producers. Admission
    // still checks all three hard limits under this same lock.
    QMutexLocker lock(&m_mutex);
    const auto busy = [held](qsizetype used, qsizetype limit) {
        return held ? used > limit / 2 : used >= 3 * limit / 4;
    };
    return m_stopping || busy(m_jobs, MaximumPendingJobs)
        || busy(m_updates, MaximumPendingUpdates) || busy(m_bytes, MaximumPendingBytes);
}
bool AlarmPipeline::submit(Work work)
{
    QMutexLocker lock(&m_mutex);
    if (m_stopping || !work.execute || work.bytes < 0 || work.bytes > MaximumPendingBytes
        || m_jobs >= MaximumPendingJobs || m_bytes + work.bytes > MaximumPendingBytes
        || m_updates + work.updates > MaximumPendingUpdates) {
        if (++m_rejected == 1)
            qWarning("ALARM_PIPELINE_REJECTED jobs=%lld updates=%lld bytes=%lld incomingUpdates=%lld incomingBytes=%lld stopping=%d",
                qlonglong(m_jobs), qlonglong(m_updates), qlonglong(m_bytes),
                qlonglong(work.updates), qlonglong(work.bytes), int(m_stopping));
        return false;
    }
    const auto source=sourceKey(work.projectId,work.nodeId);
    if(work.channel && std::any_of(m_pending.cbegin(),m_pending.cend(),[&](const Work &queued){return queued.channel&&queued.projectId==work.projectId&&queued.nodeId==work.nodeId&&queued.revisionId==work.revisionId;}))return true;
    if(work.connection&&!m_connectionGenerations.contains(source)&&m_connectionGenerations.size()>=ForwardNodeConnectionMonitor::MaximumNodes){++m_rejected;return false;}
    work.generation=work.connection ? ++m_connectionGenerations[source] : m_generations.value(source);
    if(work.scopedEvidence){for(const auto &point:work.points)++m_pointInputPending[source][point];}
    else if (work.liveInput || work.boundary || work.stale) ++m_inputPending[source];
    enqueueLocked(std::move(work));
    if (!m_running) { m_running = true; m_pool.start([this] { drain(); }); }
    m_workAvailable.wakeOne();
    return true;
}
void AlarmPipeline::enqueueLocked(Work work)
{
    work.queued=std::chrono::steady_clock::now();
    m_bytes+=work.bytes;
    m_updates+=work.updates;
    ++m_jobs;
    m_peakJobs=qMax(m_peakJobs,m_jobs);
    m_peakUpdates=qMax(m_peakUpdates,m_updates);
    m_peakBytes=qMax(m_peakBytes,m_bytes);
    m_pending.push_back(std::move(work));
}
bool AlarmPipeline::inputPendingLocked(QStringView source,const QSet<QString> &points) const {
    if(m_inputPending.contains(source.toString()))return true;
    const auto pending=m_pointInputPending.constFind(source.toString());
    if(pending==m_pointInputPending.cend())return false;
    for(const auto &point:points)if(pending->contains(point))return true;
    return false;
}
bool AlarmPipeline::evidence(realtime::PointEvidenceBatch batch,QSet<QString> affectedPoints,std::shared_ptr<realtime::EvidenceCommit> commit) {
    if(!batch.sessionEpoch||batch.changes.isEmpty()||batch.changes.size()>1024||affectedPoints.isEmpty())return false;
    Work work;work.projectId=batch.identity.projectId;work.nodeId=batch.identity.nodeId;
    work.revisionId=batch.identity.configRevision;work.liveInput=true;work.scopedEvidence=true;
    work.commit=std::move(commit);
    work.points=std::move(affectedPoints);work.updates=batch.changes.size();work.bytes=512;
    for(const auto &point:work.points)work.bytes+=128+point.size()*2;
    for(const auto &change:batch.changes)work.bytes+=change.observation?pointBudget(*change.observation):256;
    work.execute=[batch=std::move(batch)](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
        const auto now=QDateTime::currentMSecsSinceEpoch();
        const auto result=processor.processEvidence(batch,rules,{now/1000,quint32(now%1000)*1000000});
        return result?DbResult<void>::success():DbResult<void>::failure(result.error());
    };
    const auto project=work.projectId,node=work.nodeId;
    if(submit(std::move(work)))return true;
    invalidate(project,node);return false;
}
bool AlarmPipeline::boundary(std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot)
{
    if (!snapshot || snapshot->availability != realtime::PartitionAvailability::Current
        || !snapshot->sessionEpoch || !snapshot->nextSequence || snapshot->sequenceExhausted) return false;
    qsizetype bytes = 512;
    for (const auto &point : snapshot->points) bytes += pointBudget(point);
    if(snapshot->coverage)for(const auto &entry:snapshot->coverage->entries)
        bytes+=256+2*(entry.binding.pointId.size()+entry.binding.bindingId.size()+entry.binding.channelId.size());
    Work work; work.projectId = snapshot->identity.projectId; work.nodeId = snapshot->identity.nodeId;
    work.revisionId = snapshot->identity.configRevision; work.bytes = bytes; work.boundary = true;
    work.execute = [snapshot](alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &rules) {
        const auto result = processor.processBoundary(*snapshot, rules);
        return result ? DbResult<void>::success() : DbResult<void>::failure(result.error());
    };
    invalidate(work.projectId, work.nodeId);
    return submit(std::move(work));
}
bool AlarmPipeline::live(realtime::PointPartitionBatch batch)
{
    if (!batch.sessionEpoch || batch.updates.isEmpty() || batch.updates.size() > 1024) return false;
    Work work; work.projectId = batch.identity.projectId; work.nodeId = batch.identity.nodeId;
    work.liveInput = true;
    work.revisionId = batch.identity.configRevision; work.updates = batch.updates.size(); work.bytes = 512;
    for (const auto &update : batch.updates) {work.bytes += pointBudget(update.point);work.points.insert(update.point.pointId);}
    work.execute = [batch = std::move(batch)](alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &rules) {
        const auto now = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch();
        const auto result = processor.processBatch(batch, rules, {now / 1000, quint32(now % 1000) * 1000000});
        return result ? DbResult<void>::success() : DbResult<void>::failure(result.error());
    };
    const auto projectId = work.projectId, nodeId = work.nodeId;
    if (submit(std::move(work))) return true;
    invalidate(projectId, nodeId);
    return false;
}
QFuture<bool> AlarmPipeline::partitionBoundary(realtime::PointPartitionSnapshot snapshot)
{
    auto promise=std::make_shared<QPromise<bool>>();promise->start();auto future=promise->future();
    Work work;work.projectId=snapshot.identity.projectId;work.nodeId=snapshot.identity.nodeId;
    work.revisionId=snapshot.identity.configRevision;work.boundary=true;work.partitioned=true;work.bytes=512;
    for(const auto &point:snapshot.points){work.points.insert(point.pointId);work.bytes+=pointBudget(point);}
    work.execute=[snapshot=std::move(snapshot)](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
        const auto result=processor.processBoundary(snapshot,rules);
        return result?DbResult<void>::success():DbResult<void>::failure(result.error());
    };
    work.completed=[promise](bool success){promise->addResult(success);promise->finish();};
    const auto completed=work.completed;
    if(!submit(std::move(work)))completed(false);
    return future;
}
QFuture<bool> AlarmPipeline::partitionLive(realtime::PointPartitionBatch batch)
{
    auto promise=std::make_shared<QPromise<bool>>();promise->start();auto future=promise->future();
    Work work;work.projectId=batch.identity.projectId;work.nodeId=batch.identity.nodeId;
    work.revisionId=batch.identity.configRevision;work.liveInput=true;work.partitioned=true;work.bytes=512;
    work.updates=batch.updates.size();
    for(const auto &update:batch.updates){work.points.insert(update.point.pointId);work.bytes+=pointBudget(update.point);}
    work.execute=[batch=std::move(batch)](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
        const auto now=QDateTime::currentMSecsSinceEpoch();
        const auto result=processor.processBatch(batch,rules,{now/1000,quint32(now%1000)*1000000});
        return result?DbResult<void>::success():DbResult<void>::failure(result.error());
    };
    work.completed=[promise](bool success){promise->addResult(success);promise->finish();};
    const auto completed=work.completed;
    if(!submit(std::move(work)))completed(false);
    return future;
}
bool AlarmPipeline::observeObservationBatch(const QJsonObject &batch){
 namespace R=PowerComm::ForwardWire::Recovery;if(!R::batch(batch))return false;if(batch["schemaVersion"]!=QJsonValue(2))return true;
 if(!m_settings.enabled||!m_secrets)return false;
 const auto rows=batch["records"].toArray();const auto context=rows.first().toObject()["context"].toObject();const auto through=rows.last().toObject()["sequence"].toString().toULongLong()+1;
 // The persister has verified published original provenance and committed the
 // raw inbox before this handoff. Historical rows earn only that exact inbox
 // receipt; they never enter current-rule processing under a new session.
 if(context["configRevision"]!=batch["configRevision"]){QMutexLocker lock(&m_mutex);return !m_stopping;}
 Work work;work.projectId=context["projectId"].toString();work.nodeId=context["nodeId"].toString();work.revisionId=context["configRevision"].toString();work.bytes=R::encode(batch).size()+16*1024;work.mono=true;work.observationInput=true;work.updates=rows.size();
 work.execute=[this,context,stream=batch["streamId"].toString(),through](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
  if(std::none_of(rules.cbegin(),rules.cend(),[](const auto &r){return alarm::observationMono(r);}))return DbResult<void>::success();
  const auto sourceKeyValue=sourceKey(context["projectId"].toString(),context["nodeId"].toString());
  {QMutexLocker lock(&m_mutex);const auto proof=m_monoSources.constFind(sourceKeyValue);if(proof==m_monoSources.cend()||proof->streamId!=stream||proof->captureId!=context["captureId"].toString()||proof->generation!=m_generations.value(sourceKeyValue)||!m_availableSources.contains(sourceKeyValue)||m_faulted.contains(sourceKeyValue))return DbResult<void>::success();}
  Connection conn;if(!connection(m_settings,m_secrets,&conn))return DbResult<void>::failure(unavailable());auto repository=persistence::mysql::MySqlObservationMonoRepository::connect(conn.config,conn.password);if(!repository)return DbResult<void>::failure(repository.error());const auto now=QDateTime::currentDateTimeUtc();auto result=repository.value()->consume(stream,through,{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U});
  if(!result&&result.error().code==persistence::DbErrorCode::Conflict&&(result.error().diagnosticCode==u"MONO_CONSUMER_UNINITIALIZED"||result.error().diagnosticCode==u"MONO_FRESH_BOUNDARY_REQUIRED"))return DbResult<void>::success();
  if(!result&&result.error().code==persistence::DbErrorCode::CommitResultUnknown){repository=persistence::mysql::MySqlObservationMonoRepository::connect(conn.config,conn.password);if(repository){auto head=repository.value()->head(stream);if(head&&head.value()&&head.value()->nextSequence==through)result=DbResult<alarm::ObservationMonoCommit>::success({*head.value(),{},true});}}
  if(!result)return DbResult<void>::failure(result.error());
  const auto source=sourceKey(context["projectId"].toString(),context["nodeId"].toString());quint64 epoch=0;const auto current=[this,source,context,stream]{QMutexLocker lock(&m_mutex);const auto proof=m_monoSources.constFind(source);return !m_stopping&&proof!=m_monoSources.cend()&&proof->streamId==stream&&proof->captureId==context["captureId"].toString()&&proof->generation==m_generations.value(source)&&m_availableSources.contains(source)&&!m_faulted.contains(source);};
  if(!current())return DbResult<void>::success();{QMutexLocker lock(&m_mutex);epoch=m_monoSources.value(source).sessionEpoch;}
  return processor.adoptObservationMono(result.value().checkpoint,current,result.value().duplicate?QVector<alarm::AlarmTransitionRecord>{}:result.value().transitions,epoch);
 };
 const auto project=work.projectId,node=work.nodeId;if(submit(std::move(work)))return true;invalidate(project,node);return false;
}
AlarmPipeline::Work AlarmPipeline::channelWork(QString project,QString revision,QString node) {
    Work work;work.projectId=std::move(project);work.revisionId=std::move(revision);work.nodeId=std::move(node);work.bytes=512;work.channel=true;
    work.execute=[this](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
        for(const auto &rule:rules){
            const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));
            const auto observedAt=std::chrono::steady_clock::now();
            const auto publicValue=m_channels?m_channels(rule):QJsonObject{};
            alarm::AlarmConnectionEvidence evidence;
            if(!alarm::currentChannelAlarmEvidence(rule,publicValue,m_connectionRuntime,&evidence)){
                m_channelWatches.erase(fingerprint);m_channelWindows.erase(fingerprint);
                const auto stale=processor.staleConnection(rule);if(!stale)return stale;continue;
            }
            const auto proof=*evidence.channel;
            auto prior=m_channelWindows.find(fingerprint);
            if(prior!=m_channelWindows.end() && observedAt>=prior->second.expires){
                m_channelWatches.erase(fingerprint);
                const auto stale=processor.staleConnection(rule);if(!stale)return stale;
            }
            auto expires=observedAt+std::chrono::milliseconds(publicValue["validForMillis"].toInt());
            if(prior!=m_channelWindows.end() && prior->second.proof==proof)expires=std::min(expires,prior->second.expires);
            m_channelWindows.insert_or_assign(fingerprint,ChannelWindow{proof,expires});
            const auto current=[this,rule,proof,expires]{
                if(std::chrono::steady_clock::now()>=expires)return false;
                {QMutexLocker lock(&m_mutex);if(m_stopping)return false;}
                alarm::AlarmConnectionEvidence now;
                return m_channels && alarm::currentChannelAlarmEvidence(rule,m_channels(rule),m_connectionRuntime,&now) && now.channel==proof;
            };
            const auto now=QDateTime::currentDateTimeUtc();const realtime::UtcInstant processed{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U};
            auto observed=processor.processConnection({rule},evidence,processed,current);
            if(!observed){if(observed.error().code==persistence::DbErrorCode::Conflict){m_channelWatches.erase(fingerprint);m_channelWindows.erase(fingerprint);const auto stale=processor.staleConnection(rule);if(!stale)return stale;continue;}return DbResult<void>::failure(observed.error());}
            const auto found=m_state.machines.find(rule.projectId+QChar(0x1f)+rule.configRevision+QChar(0x1f)+rule.ruleId);
            if(found==m_state.machines.end())continue;
            const auto &state=found->second->state();
            if(!state.synchronized || state.indeterminate || !state.pendingActive || !state.pendingSince){m_channelWatches.erase(fingerprint);continue;}
            auto watch=m_channelWatches.find(fingerprint);
            if(watch==m_channelWatches.end() || watch->second.since.seconds!=state.pendingSince->seconds || watch->second.since.nanos!=state.pendingSince->nanos)
                watch=m_channelWatches.insert_or_assign(fingerprint,ChannelWatch{std::chrono::steady_clock::now(),*state.pendingSince}).first;
            const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-watch->second.started).count();
            if(elapsed<0 || quint64(elapsed)<rule.activationDelayMillis || !current())continue;
            const auto latest=QDateTime::currentDateTimeUtc();
            const auto changed=processor.processElapsed(rule,state.rowVersion,quint64(elapsed),{latest.toSecsSinceEpoch(),quint32(latest.time().msec())*1000000U},current);
            if(!changed && changed.error().code!=persistence::DbErrorCode::Conflict)return DbResult<void>::failure(changed.error());
        }
        return DbResult<void>::success();
    };
    return work;
}
bool AlarmPipeline::observeChannels(QString project,QString revision,QString node) {
    if(!m_channels || revision.isEmpty())return true;
    return submit(channelWork(std::move(project),std::move(revision),std::move(node)));
}
bool AlarmPipeline::observeConnection(QString project,QString revision,QString node,const ForwardNodeConnectionObservation &observation) {
    if(revision.isEmpty() || observation.status==ForwardNodeConnectionObservation::Status::Unknown)return true;
    alarm::AlarmConnectionEvidence e{m_connectionRuntime,observation.sessionEpoch,
        observation.status==ForwardNodeConnectionObservation::Status::Connected,
        {observation.observedTime.toSecsSinceEpoch(),quint32(observation.observedTime.time().msec())*1000000U},observation.disconnectReason};
    if(!alarm::validateAlarmConnectionEvidence(e))return false;
    Work work;work.projectId=std::move(project);work.revisionId=std::move(revision);work.nodeId=std::move(node);work.bytes=1024;work.connection=true;
    work.execute=[e](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
        const auto now=QDateTime::currentDateTimeUtc();const auto r=processor.processConnection(rules,e,{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U});
        return r?DbResult<void>::success():DbResult<void>::failure(r.error());
    };
    const auto source=sourceKey(work.projectId,work.nodeId);
    if(submit(std::move(work)))return true;
    QMutexLocker lock(&m_mutex);if(m_connectionGenerations.contains(source))++m_connectionGenerations[source];
    for(auto it=m_current.begin();it!=m_current.end();)if(it.value()==source)it=m_current.erase(it);else ++it;
    return false;
}
bool AlarmPipeline::stale(QString projectId, QString nodeId)
{
    invalidate(projectId, nodeId);
    Work work; work.projectId = projectId; work.nodeId = nodeId; work.bytes = 256; work.stale = true;
    work.execute = [projectId, nodeId](alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &) {
        return processor.markStale(projectId, nodeId);
    };
    return submit(std::move(work));
}
QFuture<DbResult<AlarmBoundaryCapture>> AlarmPipeline::captureBoundary(
    std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot,std::optional<integration::forward_::AlarmRecoveryAnchor> anchor)
{
    using Result = DbResult<AlarmBoundaryCapture>;
    auto promise = std::make_shared<QPromise<Result>>();
    promise->start(); auto future = promise->future();
    auto cancel = [promise] { promise->addResult(Result::failure(unavailable())); promise->finish(); };
    if (!snapshot || snapshot->availability != realtime::PartitionAvailability::Current
        || !snapshot->sessionEpoch || !snapshot->nextSequence || snapshot->sequenceExhausted) {
        cancel(); return future;
    }
    Work work; work.projectId = snapshot->identity.projectId;
    work.nodeId = snapshot->identity.nodeId; work.revisionId = snapshot->identity.configRevision;
    // Complete capture, including checkpoint encodings, has a declared budget.
    constexpr qsizetype captureRecordBudget = 32 * 1024 * 1024;
    work.bytes = captureRecordBudget;
    for (const auto &point : snapshot->points) work.bytes += pointBudget(point);
    work.cancel = cancel;work.mono=true;
    work.execute = [this, snapshot, anchor=std::move(anchor), promise](alarm::AlarmRuntimeProcessor &processor,
        const QVector<alarm::AlarmRule> &rules) {
        QVector<alarm::AlarmRule> legacy;bool hasMono=false;for(const auto &r:rules){if(alarm::observationMono(r))hasMono=true;else legacy.append(r);}
        auto records = processor.captureBoundary(*snapshot, legacy);
        if(records&&hasMono){
            Connection conn;if(!anchor||!anchor->observationCursor||!connection(m_settings,m_secrets,&conn)){promise->addResult(Result::failure(unavailable()));promise->finish();return DbResult<void>::failure(unavailable());}
            auto repository=persistence::mysql::MySqlObservationMonoRepository::connect(conn.config,conn.password);if(!repository){promise->addResult(Result::failure(repository.error()));promise->finish();return DbResult<void>::failure(repository.error());}
            auto capture=repository.value()->capture(*anchor,*snapshot);
            if(!capture&&capture.error().code==persistence::DbErrorCode::CommitResultUnknown){repository=persistence::mysql::MySqlObservationMonoRepository::connect(conn.config,conn.password);if(repository){auto found=repository.value()->monoBoundary(anchor->observationBoundaryId);if(found&&found.value())capture=DbResult<alarm::ObservationMonoBoundary>::success(*found.value());}}
            if(!capture){promise->addResult(Result::failure(capture.error()));promise->finish();return DbResult<void>::failure(capture.error());}
            const auto current=[this,snapshot]{QMutexLocker lock(&m_mutex);return !m_stopping&&m_availableSources.contains(sourceKey(snapshot->identity.projectId,snapshot->identity.nodeId))&&!m_faulted.contains(sourceKey(snapshot->identity.projectId,snapshot->identity.nodeId));};
            auto adopted=processor.adoptObservationMono(capture.value().checkpoint,current);if(!adopted){promise->addResult(Result::failure(adopted.error()));promise->finish();return adopted;}
            {QMutexLocker lock(&m_mutex);const auto source=sourceKey(snapshot->identity.projectId,snapshot->identity.nodeId);m_monoSources[source]={capture.value().checkpoint.streamId,capture.value().checkpoint.context["captureId"].toString(),snapshot->sessionEpoch,m_generations.value(source)};}
            auto all=records.takeValue();for(const auto &r:capture.value().checkpoint.states)if(!alarm::connectionAlarm(r.rule)&&r.rule.kind!=alarm::AlarmConditionKind::CrossPoint)all.append(r);records=DbResult<QVector<alarm::AlarmRuntimeRecord>>::success(std::move(all));
        }
        bool available = false;
        {
            QMutexLocker lock(&m_mutex);
            const auto source = sourceKey(snapshot->identity.projectId, snapshot->identity.nodeId);
            available = !m_stopping && m_availableSources.contains(source) && !m_faulted.contains(source);
        }
        if (!records || !available) {
            const auto reason = records ? unavailable() : records.error();
            promise->addResult(Result::failure(reason)); promise->finish();
            return DbResult<void>::failure(reason);
        }
        qsizetype recordBytes = 0;
        for (const auto &record : records.value()) {
            const auto encoded = alarm::encodeAlarmRuntimeRecord(record);
            if (encoded.isEmpty() || encoded.size() > captureRecordBudget - recordBytes) {
                const auto reason = persistence::DbError{persistence::DbErrorCode::CapacityExceeded,
                    QStringLiteral("告警边界记录超过字节预算"), QStringLiteral("ALARM_CAPTURE_BYTES_EXCEEDED"), false};
                promise->addResult(Result::failure(reason)); promise->finish();
                return DbResult<void>::failure(reason);
            }
            recordBytes += encoded.size();
        }
        const auto now = QDateTime::currentDateTimeUtc();
        promise->addResult(Result::success({records.takeValue(),
            {now.toSecsSinceEpoch(), quint32(now.time().msec()) * 1000000U}}));
        promise->finish(); return DbResult<void>::success();
    };
    if (!submit(std::move(work))) cancel();
    return future;
}
QFuture<DbResult<AlarmObservationInstallResult>> AlarmPipeline::installObservationRecovery(
    QString projectId,QString nodeId,QString revisionId,QString operationId,QString installationId,std::function<bool()> authorize,QString actorId,identity::audit::AuditContext audit)
{
    using Result=DbResult<AlarmObservationInstallResult>;
    auto promise=std::make_shared<QPromise<Result>>();promise->start();auto future=promise->future();
    auto cancel=[promise]{promise->addResult(Result::failure(unavailable()));promise->finish();};
    if(projectId.isEmpty()||nodeId.isEmpty()||revisionId.isEmpty()||operationId.isEmpty()||installationId.isEmpty()||!authorize){cancel();return future;}
    Work work;work.projectId=projectId;work.nodeId=nodeId;work.revisionId=revisionId;work.bytes=4*1024*1024;work.stale=true;work.cancel=cancel;
    work.execute=[this,projectId,nodeId,revisionId,operationId,installationId,authorize=std::move(authorize),actorId=std::move(actorId),audit=std::move(audit),promise](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &){
        const auto finish=[promise](Result result){promise->addResult(std::move(result));promise->finish();};
        if(!authorize()){finish(Result::failure({persistence::DbErrorCode::PermissionDenied,QStringLiteral("恢复安装当前授权已失效"),QStringLiteral("OBSERVATION_INSTALL_DENIED"),false}));return DbResult<void>::success();}
        Connection conn;if(!connection(m_settings,m_secrets,&conn)){finish(Result::failure(unavailable()));return DbResult<void>::success();}
        auto repository=persistence::mysql::MySqlRecoveryObservationRepository::connect(conn.config,conn.password);
        if(!repository){finish(Result::failure(repository.error()));return DbResult<void>::success();}
        const auto op=repository.value()->operation(operationId);
        if(!op||!op.value()||op.value()->projectId!=projectId||op.value()->nodeId!=nodeId
            ||std::any_of(op.value()->report.states.cbegin(),op.value()->report.states.cend(),[&](const auto &s){return s.rule.configRevision!=revisionId;})){
            finish(Result::failure(op?unavailable():op.error()));return DbResult<void>::success();}
        // A completed original operation remains completed after new input or a
        // fresh snapshot advances runtime state. Rebuild only the current SQL
        // state; never roll it back to the historical installation receipt.
        const auto existing=repository.value()->installation(installationId);
        if(!existing){finish(Result::failure(existing.error()));return DbResult<void>::success();}
        if(existing.value()){
            const auto &receipt=*existing.value();if(receipt.operationId!=operationId||receipt.projectId!=projectId||receipt.nodeId!=nodeId){finish(Result::failure(unavailable()));return DbResult<void>::success();}
            auto confirmed=repository.value()->install(operationId,installationId,authorize,actorId,audit);if(!confirmed){finish(Result::failure(alarm::observationCommittedReceiptFailure(confirmed.error())));return DbResult<void>::success();}
            auto head=repository.value()->stream(receipt.streamId);if(!head||!head.value()||head.value()->consumerRowVersion<receipt.consumerRowVersion||head.value()->consumerNextSequence<receipt.consumerNextSequence){const auto reason=alarm::observationInstallationHandoffFailure(head?unavailable():head.error());finish(Result::failure(reason));return DbResult<void>::failure(reason);}
            const auto adopted=processor.adoptCommittedInstallationCurrent(receipt,authorize);if(!adopted){const auto reason=alarm::observationInstallationHandoffFailure(adopted.error());finish(Result::failure(reason));return DbResult<void>::failure(reason);}
            bool requestFresh=false;{QMutexLocker lock(&m_mutex);const auto source=sourceKey(projectId,nodeId);bool stale=!m_availableSources.contains(source)||m_faulted.contains(source);for(const auto &r:receipt.states){const auto i=m_state.machines.find(r.rule.projectId+QChar(0x1f)+r.rule.configRevision+QChar(0x1f)+r.rule.ruleId);stale=stale||i==m_state.machines.end()||!i->second->state().synchronized;}requestFresh=stale&&!m_observationResyncRequested.contains(installationId);}
            finish(Result::success({confirmed.takeValue(),true,false,requestFresh?std::function<void()>([self=QPointer<AlarmPipeline>(this),installationId,projectId,nodeId]{if(self)self->requestObservationSnapshot(installationId,projectId,nodeId);}):std::function<void()>{}}));return DbResult<void>::success();
        }
        // This FIFO job already suppresses outbound automation through the
        // input-pending fence. Invalidate source availability before SQL install.
        invalidate(projectId,nodeId);quint64 generation=0;const auto source=sourceKey(projectId,nodeId);
        {QMutexLocker lock(&m_mutex);generation=m_generations.value(source);}
        const auto current=[this,source,generation,&authorize]{
            {QMutexLocker lock(&m_mutex);if(m_stopping||m_generations.value(source)!=generation)return false;}
            return authorize();
        };
        auto installed=repository.value()->install(operationId,installationId,current,actorId,audit);
        if(!installed){const auto reason=installed.error();finish(Result::failure(reason));return DbResult<void>::failure(reason);}
        const auto head=repository.value()->stream(installed.value().streamId);
        if(!head||!head.value()||head.value()->consumerInstallationId!=installed.value().installationId||head.value()->consumerRetainedFrom!=installed.value().consumerRetainedFrom||head.value()->consumerNextSequence!=installed.value().consumerNextSequence||head.value()->consumerRowVersion!=installed.value().consumerRowVersion){const auto reason=alarm::observationInstallationHandoffFailure(head?unavailable():head.error());finish(Result::failure(reason));return DbResult<void>::failure(reason);}
        if(installed.value().monoCheckpoint){auto mono=persistence::mysql::MySqlObservationMonoRepository::connect(conn.config,conn.password);auto proof=mono?mono.value()->head(installed.value().streamId):DbResult<std::optional<alarm::ObservationMonoCheckpoint>>::failure(mono.error());if(!proof||!proof.value()||proof.value()->context!=installed.value().monoCheckpoint->context||proof.value()->nextSequence!=installed.value().monoCheckpoint->nextSequence||proof.value()->rowVersion!=installed.value().monoCheckpoint->rowVersion||proof.value()->points!=installed.value().monoCheckpoint->points||proof.value()->lastFence!=installed.value().monoCheckpoint->lastFence||proof.value()->lastStoreSequence!=installed.value().monoCheckpoint->lastStoreSequence||proof.value()->lastMonotonicNanos!=installed.value().monoCheckpoint->lastMonotonicNanos||!alarm::ObservationMonoMachine::mergeConcurrent(*proof.value(),installed.value().states,false,true)){const auto reason=alarm::observationInstallationHandoffFailure(proof?unavailable():proof.error());finish(Result::failure(reason));return DbResult<void>::failure(reason);}}
        const auto adopted=processor.adoptRecoveryInstallation(installed.value(),current);
        if(!adopted){const auto reason=alarm::observationInstallationHandoffFailure(adopted.error());finish(Result::failure(reason));return DbResult<void>::failure(reason);}
        finish(Result::success({installed.takeValue(),true,false,[self=QPointer<AlarmPipeline>(this),installationId,projectId,nodeId]{if(self)self->requestObservationSnapshot(installationId,projectId,nodeId);}}));return DbResult<void>::success();
    };
    if(!submit(std::move(work)))cancel();return future;
}
void AlarmPipeline::requestObservationSnapshot(QString id,QString project,QString node){
 {QMutexLocker lock(&m_mutex);if(m_stopping||m_observationResyncRequested.contains(id))return;if(m_observationResyncOrder.size()>=1024){m_observationResyncRequested.remove(m_observationResyncOrder.front());m_observationResyncOrder.pop_front();}m_observationResyncRequested.insert(id);m_observationResyncOrder.push_back(id);}
 QMetaObject::invokeMethod(this,[this,project=std::move(project),node=std::move(node)]{if(m_failure)m_failure(project,node);},Qt::QueuedConnection);
}
QFuture<DbResult<alarm::AlarmRuntimeRecord>> AlarmPipeline::acknowledge(alarm::AlarmRule rule,
    alarm::AlarmAcknowledgement ack, quint64 expected, std::function<bool()> authorize)
{
    using Result = DbResult<alarm::AlarmRuntimeRecord>;
    auto promise = std::make_shared<QPromise<Result>>(); promise->start(); auto future = promise->future();
    Work work; work.projectId = rule.projectId; work.nodeId = rule.nodeId;
    work.revisionId = rule.configRevision; work.bytes = 8192; work.acknowledgement = true;
    const auto gateKey=rule.projectId+"/"+rule.configRevision+"/"+rule.ruleId;
    if(ack.shelving){QMutexLocker lock(&m_mutex);++m_gatePending[gateKey];}

    work.cancel = [this,promise,gateKey,hasShelving=bool(ack.shelving)] { if(hasShelving){QMutexLocker lock(&m_mutex);m_automationGates.remove(gateKey);if(--m_gatePending[gateKey]==0)m_gatePending.remove(gateKey);} promise->addResult(Result::failure(unavailable())); promise->finish(); };
    work.execute = [this, gateKey, rule, ack, expected, authorize = std::move(authorize), promise](
        alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &rules) {
        const bool trusted = std::any_of(rules.cbegin(), rules.cend(), [&rule](const alarm::AlarmRule &current) {
            return alarm::alarmRuleFingerprint(current) == alarm::alarmRuleFingerprint(rule);
        });
        auto result = trusted ? processor.acknowledge(rule, ack, expected, authorize) : Result::failure(unavailable());
        if(ack.shelving){QMutexLocker lock(&m_mutex);
            if(result)m_automationGates.remove(gateKey);
            if(--m_gatePending[gateKey]==0)m_gatePending.remove(gateKey);
            if(!result && result.error().code!=persistence::DbErrorCode::PermissionDenied && result.error().code!=persistence::DbErrorCode::Conflict)m_automationGates.remove(gateKey);
        }
        promise->addResult(result); promise->finish();
        // A denied/stale human request does not fault the point stream.
        if (!result && (result.error().code == persistence::DbErrorCode::Unavailable
            || result.error().code == persistence::DbErrorCode::CommitResultUnknown
            || result.error().code == persistence::DbErrorCode::Internal))
            return DbResult<void>::failure(result.error());
        return DbResult<void>::success();
    };
    const auto cancel = work.cancel;
    if (!submit(std::move(work))) cancel();
    return future;
}
void AlarmPipeline::invalidate(const QString &projectId, const QString &nodeId)
{
    QMutexLocker lock(&m_mutex);
    const auto source = sourceKey(projectId, nodeId);
    ++m_generations[source]; m_availableSources.remove(source);
    for (auto it = m_current.begin(); it != m_current.end();)
        if (it.value() == source) it = m_current.erase(it); else ++it;
}
void AlarmPipeline::failed(const QString &projectId, const QString &nodeId)
{
    invalidate(projectId, nodeId);
    for (auto it = m_state.machines.begin(); it != m_state.machines.end();)
        if (it->second->rule().projectId == projectId && it->second->rule().nodeId == nodeId)
            it = m_state.machines.erase(it); else ++it;
    { QMutexLocker lock(&m_mutex); ++m_failures; m_faulted.insert(sourceKey(projectId, nodeId)); }
    QMetaObject::invokeMethod(this, [this, projectId, nodeId] {
        if (m_failure) m_failure(projectId, nodeId);
    }, Qt::QueuedConnection);
}
void AlarmPipeline::drain()
{
    // Keep connections on this one worker, including across idle periods.
    // Reconnecting three repositories for every incoming point batch can fill
    // the bounded FIFO even when the published project has no alarm rules.
    // The repositories are destroyed here, on their owning thread, at stop.
    std::unique_ptr<persistence::mysql::MySqlAlarmRuntimeRepository> runtime;
    std::unique_ptr<persistence::mysql::MySqlAlarmRuleRepository> definitions;
    std::unique_ptr<persistence::mysql::MySqlProjectRepository> projects;
    struct DelayWatch {
        std::chrono::steady_clock::time_point started;
        realtime::UtcInstant pendingSince;
        quint64 generation = 0, sequence = 0;
        bool queued = false;
    };
    // Non-persistent and bounded by MaximumAlarmRuntimeRules runtime machines. Only live input
    // arms watches; snapshots/restarts never manufacture delayed occurrences.
    std::map<QString, DelayWatch> delays, connectionDelays;
    auto lastConnectionPoll=std::chrono::steady_clock::time_point{};
    // Called only while holding the queue mutex, including under sustained point traffic.
    const auto enqueueConnectionTimers=[&]{
        const auto now=std::chrono::steady_clock::now();
        if(now-lastConnectionPoll<std::chrono::milliseconds(250))return;
        lastConnectionPoll=now;
        if(m_channels){
            QSet<QString> retained;for(const auto &entry:m_state.machines)retained.insert(QString::fromLatin1(alarm::alarmRuleFingerprint(entry.second->rule())));
            for(auto it=m_channelWindows.begin();it!=m_channelWindows.end();)if(!retained.contains(it->first))it=m_channelWindows.erase(it);else ++it;
            for(auto it=m_channelWatches.begin();it!=m_channelWatches.end();)if(!retained.contains(it->first))it=m_channelWatches.erase(it);else ++it;
            QSet<QString> queued;
            for(const auto &entry:m_state.machines){
                const auto &machine=*entry.second;const auto &r=machine.rule();const auto &s=machine.state();
                if(alarm::observationMono(r)||r.kind!=alarm::AlarmConditionKind::ChannelConnectionLost)continue;
                const auto source=sourceKey(r.projectId,r.nodeId);
                if(queued.contains(source)||std::any_of(m_pending.cbegin(),m_pending.cend(),[&](const Work &w){return w.channel&&w.projectId==r.projectId&&w.nodeId==r.nodeId;}))continue;
                alarm::AlarmConnectionEvidence evidence;const bool current=alarm::currentChannelAlarmEvidence(r,m_channels(r),m_connectionRuntime,&evidence);
                const auto watch=m_channelWatches.find(QString::fromLatin1(alarm::alarmRuleFingerprint(r)));
                const bool due=s.pendingActive && watch!=m_channelWatches.end()
                    && now-watch->second.started>=std::chrono::milliseconds(r.activationDelayMillis);
                const bool changed=current?(!s.connection||s.connection->channel!=evidence.channel):s.synchronized;
                if((changed||due)&&m_jobs<MaximumPendingJobs&&m_bytes+512<=MaximumPendingBytes){
                    auto work=channelWork(r.projectId,r.configRevision,r.nodeId);enqueueLocked(std::move(work));queued.insert(source);
                }
            }
        }
        for(auto it=connectionDelays.begin();it!=connectionDelays.end();){
            const auto found=m_state.machines.find(it->first);
            if(found==m_state.machines.end()){it=connectionDelays.erase(it);continue;}
            const auto &machine=*found->second;const auto &state=machine.state();const auto rule=machine.rule();
            const auto source=sourceKey(rule.projectId,rule.nodeId);
            if(!state.connection||!state.synchronized||state.indeterminate||!state.pendingActive||!state.pendingSince
                ||!alarm::abnormalConnection(*state.connection)||m_connectionGenerations.value(source)!=it->second.generation){it=connectionDelays.erase(it);continue;}
            const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-it->second.started).count();
            if(it->second.queued||quint64(elapsed)<rule.activationDelayMillis||m_jobs>=MaximumPendingJobs||m_bytes+512>MaximumPendingBytes){++it;continue;}
            Work timer;timer.elapsed=true;timer.connection=true;timer.projectId=rule.projectId;timer.nodeId=rule.nodeId;
            timer.revisionId=rule.configRevision;timer.bytes=512;timer.generation=it->second.generation;
            const auto version=state.rowVersion,generation=timer.generation;
            timer.execute=[this,rule,source,version,generation,elapsed](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
                const auto current=[this,source,generation]{QMutexLocker lock(&m_mutex);return !m_stopping&&m_connectionGenerations.value(source)==generation;};
                if(!current())return DbResult<void>::success();
                if(!std::any_of(rules.cbegin(),rules.cend(),[&](const auto &r){return alarm::alarmRuleFingerprint(r)==alarm::alarmRuleFingerprint(rule);}))return DbResult<void>::success();
                for(const auto &entry:m_state.machines)
                    if(alarm::alarmRuleFingerprint(entry.second->rule())==alarm::alarmRuleFingerprint(rule)&&entry.second->state().rowVersion!=version)return DbResult<void>::success();
                const auto now=QDateTime::currentDateTimeUtc();const auto r=processor.processElapsed(rule,version,quint64(elapsed),{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U},current);
                return r || r.error().code==persistence::DbErrorCode::Conflict ? DbResult<void>::success():DbResult<void>::failure(r.error());
            };
            enqueueLocked(std::move(timer));it->second.queued=true;++it;
        }
    };
    auto stoppingSince = std::chrono::steady_clock::time_point{};
    qint64 maxWaitUs=0;
    while (true) {
        Work work;
        qsizetype jobs, peakJobs, peakUpdates, peakBytes;
        {
            QMutexLocker lock(&m_mutex);
            if(!m_stopping)enqueueConnectionTimers();
            while (m_pending.empty() && !m_stopping) {
                m_workAvailable.wait(&m_mutex, 250);
                if (!m_pending.empty() || m_stopping) continue;
                enqueueConnectionTimers();
                for (auto it=delays.begin(); it!=delays.end();) {
                    const auto found=m_state.machines.find(it->first);
                    if(found==m_state.machines.end()){it=delays.erase(it);continue;}
                    const auto &machine=*found->second;const auto &state=machine.state();
                    const auto rule=machine.rule();const auto source=sourceKey(rule.projectId,rule.nodeId);
                    if(!state.synchronized || !state.pendingActive || !state.pendingSince
                        || state.pendingSince->seconds!=it->second.pendingSince.seconds
                        || state.pendingSince->nanos!=it->second.pendingSince.nanos
                        || !m_availableSources.contains(source) || m_faulted.contains(source)
                        || m_generations.value(source)!=it->second.generation){it=delays.erase(it);continue;}
                    const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now()-it->second.started).count();
                    const auto delay=*state.pendingActive?rule.activationDelayMillis:rule.recoveryDelayMillis;
                    if(quint64(elapsed)<delay || m_jobs>=MaximumPendingJobs || m_bytes+512>MaximumPendingBytes){++it;continue;}
                    Work timer;timer.elapsed=true;timer.projectId=rule.projectId;timer.nodeId=rule.nodeId;
                    timer.revisionId=rule.configRevision;timer.bytes=512;timer.generation=it->second.generation;
                    const auto version=state.rowVersion;const auto generation=timer.generation;
                    timer.execute=[this,rule,source,version,generation,elapsed](alarm::AlarmRuntimeProcessor &processor,const QVector<alarm::AlarmRule> &rules){
                        QSet<QString> points{rule.pointId};for(const auto &ref:alarm::alarmRuleReferences(rule))points.insert(ref.pointId);
                        const auto current=[this,source,generation,points]{QMutexLocker lock(&m_mutex);
                            return !m_stopping && !inputPendingLocked(source,points)
                                && m_availableSources.contains(source) && !m_faulted.contains(source)
                                && m_generations.value(source)==generation;};
                        if(!current())return DbResult<void>::success();
                        if(!std::any_of(rules.cbegin(),rules.cend(),[&](const auto &r){return alarm::alarmRuleFingerprint(r)==alarm::alarmRuleFingerprint(rule);}))
                            return DbResult<void>::failure(unavailable());
                        const auto now=QDateTime::currentDateTimeUtc().toMSecsSinceEpoch();
                        const auto result=processor.processElapsed(rule,version,quint64(elapsed),
                            {now/1000,quint32(now%1000)*1000000},current);
                        // A queued newer input or expired proof cancels only this timer.
                        return result || result.error().code==persistence::DbErrorCode::Conflict ? DbResult<void>::success():DbResult<void>::failure(result.error());
                    };
                    enqueueLocked(std::move(timer));
                    it=delays.erase(it);
                }
            }
            if (m_stopping && stoppingSince == std::chrono::steady_clock::time_point{})
                stoppingSince = std::chrono::steady_clock::now();
            if (m_pending.empty()) { m_running = false; return; }
            jobs=m_jobs;
            peakJobs=m_peakJobs;
            peakUpdates=m_peakUpdates;
            peakBytes=m_peakBytes;
            work = std::move(m_pending.front()); m_pending.pop_front();
        }
        const bool timing=alarmPipelineTiming().isDebugEnabled();
        QElapsedTimer total, phase;
        if (timing) total.start();
        const auto waitUs=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-work.queued).count();
        maxWaitUs=qMax<qint64>(maxWaitUs,waitUs);
        qint64 lookupUs=0, processUs=0, sqlNanos=0;
        bool success = false, cancelled = false, retiredObservation = false;
        QVector<std::pair<alarm::AlarmTransition, quint64>> notifications;
        QHash<QString, QString> notificationConditions;
        bool notificationOverflow = false;
        try {
            bool faulted = false;
            { QMutexLocker lock(&m_mutex); faulted = m_faulted.contains(sourceKey(work.projectId, work.nodeId)); }
            if ((work.commit&&!work.commit->wait())
                || (faulted && !work.mono && !work.connection && !work.channel && !work.boundary && !work.stale && !work.acknowledgement)
                || (stoppingSince != std::chrono::steady_clock::time_point{}
                    && std::chrono::steady_clock::now() - stoppingSince > std::chrono::seconds(10))) {
                if (work.cancel) work.cancel(); cancelled = true;
            } else {
                if (timing) phase.start();
                if (!runtime || !definitions || !projects) {
                    Connection conn;
                    if (connection(m_settings, m_secrets, &conn)) {
                        auto connectedRuntime = persistence::mysql::MySqlAlarmRuntimeRepository::connect(conn.config, conn.password);
                        auto connectedDefinitions = persistence::mysql::MySqlAlarmRuleRepository::connect(conn.config, conn.password);
                        auto connectedProjects = persistence::mysql::MySqlProjectRepository::connect(conn.config, conn.password);
                        if (connectedRuntime && connectedDefinitions && connectedProjects) {
                            runtime = connectedRuntime.takeValue();
                            definitions = connectedDefinitions.takeValue();
                            projects = connectedProjects.takeValue();
                        }
                    }
                }
                if (runtime && definitions && projects) {
                    QVector<alarm::AlarmRule> rules;
                    bool trusted = work.stale;
                    if (runtime && definitions && projects && !work.stale) {
                        const auto project = projects->findById(work.projectId);
                        retiredObservation = work.observationInput && project && project.value()
                            && project.value()->status == project::ProjectStatus::Active
                            && !project.value()->activeRevisionId.isEmpty()
                            && project.value()->activeRevisionId != work.revisionId;
                        if(retiredObservation)cancelled=true;
                        else {
                            const auto loaded = definitions->list(work.projectId, work.revisionId);
                            trusted = project && project.value() && project.value()->activeRevisionId == work.revisionId
                                && project.value()->status == project::ProjectStatus::Active && loaded;
                            if (trusted) for (const auto &record : loaded.value())
                                if (record.enabled && record.rule.nodeId == work.nodeId
                                    && (!work.partitioned || work.points.contains(record.rule.pointId))
                                    && (!alarm::observationMono(record.rule)||work.mono||work.acknowledgement)
                                    && (work.channel ? record.rule.kind==alarm::AlarmConditionKind::ChannelConnectionLost
                                        : work.connection ? record.rule.kind==alarm::AlarmConditionKind::NodeConnectionLost
                                        : work.mono || work.acknowledgement || !alarm::connectionAlarm(record.rule))) rules.push_back(record.rule);
                        }
                    }
                    if (timing) lookupUs=phase.nsecsElapsed()/1000;
                    // Publication and the complete rule directory were read
                    // above for this work item. An unrelated live batch cannot
                    // change a point machine, its composite inputs or its
                    // inhibition source. Keep the FIFO acknowledgement and
                    // input-pending fence, but avoid recomputing every machine
                    // and action gate for these observations.
                    const bool unrelatedLive = work.liveInput && !work.scopedEvidence && std::none_of(rules.cbegin(), rules.cend(),
                        [&](const alarm::AlarmRule &rule) {
                            if (work.points.contains(rule.pointId)) return true;
                            const auto references = alarm::alarmRuleReferences(rule);
                            return std::any_of(references.cbegin(), references.cend(),
                                [&](const auto &reference) { return work.points.contains(reference.pointId); });
                        });
                    if (runtime && trusted && unrelatedLive) {
                        success = true;
                    } else if (runtime && trusted) {
                        alarm::AlarmRuntimeProcessor processor(*runtime, m_state,
                            [&](const auto &transition, quint64 epoch) {
                                if (!m_observer || notificationOverflow) return;
                                if (notifications.size() >= MaximumDeferredTransitions) {
                                    notifications.clear(); notificationConditions.clear(); notificationOverflow = true; return;
                                }
                                const auto target = m_state.machines.find(transition.projectId+QChar(0x1f)+transition.configRevision+QChar(0x1f)+transition.ruleId);
                                if (target == m_state.machines.end()) return;
                                const auto &rule = target->second->rule();
                                if (rule.inhibition) {
                                    const auto source = m_state.machines.find(rule.projectId+QChar(0x1f)+rule.configRevision+QChar(0x1f)+rule.inhibition->ruleId);
                                    if (source == m_state.machines.end() || alarm::evaluateAlarmInhibition(rule,target->second->state(),
                                        &source->second->rule(),&source->second->state()) != alarm::AlarmInhibitionStatus::Allowed) return;
                                    notificationConditions[transition.transitionId] = QString::fromLatin1(alarm::alarmRuleFingerprint(source->second->rule()))
                                        +"/"+QString::number(source->second->state().rowVersion);
                                }
                                notifications.append({transition, epoch});
                            }, timing ? &sqlNanos : nullptr);
                        if (timing) phase.start();
                        const auto result = work.execute(processor, rules);
                        if (timing) processUs=phase.nsecsElapsed()/1000;
                        success = bool(result);
                        if(!result)qWarning().noquote()<<"ALARM_PIPELINE_WRITE_REJECTED"<<work.projectId<<work.nodeId
                            <<"partitioned"<<work.partitioned<<"boundary"<<work.boundary<<"updates"<<work.updates
                            <<result.error().diagnosticCode<<"retryable"<<result.error().retryable;
                        if (success && !processor.advancedUnrelatedEvidence()) {
                            QMutexLocker lock(&m_mutex);
                            const auto source = sourceKey(work.projectId, work.nodeId);
                            if (work.boundary && work.generation == m_generations.value(source)) {
                                m_faulted.remove(source); m_availableSources.insert(source);
                            }
                            QSet<QString> retained;
                            for(const auto &entry:m_state.machines)retained.insert(QString::fromLatin1(alarm::alarmRuleFingerprint(entry.second->rule())));
                            for(auto it=m_currentChannelProof.begin();it!=m_currentChannelProof.end();)if(!retained.contains(it.key()))it=m_currentChannelProof.erase(it);else ++it;
                            for(auto it=m_connectionRuleGenerations.begin();it!=m_connectionRuleGenerations.end();)
                                if(!retained.contains(it.key()))it=m_connectionRuleGenerations.erase(it);else ++it;
                            for (const auto &entry : m_state.machines) {
                                const auto &machine = *entry.second;
                                if (machine.rule().projectId != work.projectId || machine.rule().nodeId != work.nodeId) continue;
                                if(work.partitioned && !work.points.contains(machine.rule().pointId))continue;
                                if(work.scopedEvidence){
                                    bool affected=work.points.contains(machine.rule().pointId);
                                    for(const auto &ref:alarm::alarmRuleReferences(machine.rule()))affected|=work.points.contains(ref.pointId);
                                    if(!affected)continue;
                                }
                                if(alarm::observationMono(machine.rule())){const auto &state=machine.state();const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(machine.rule()));const auto proof=m_monoSources.constFind(source);if(proof!=m_monoSources.cend()&&proof->generation==m_generations.value(source)&&state.identity.streamId==proof->streamId&&state.identity.instanceId==proof->captureId&&state.synchronized&&!state.indeterminate&&m_availableSources.contains(source)&&!m_faulted.contains(source))m_current.insert(fingerprint,source);else m_current.remove(fingerprint);delays.erase(entry.first);continue;}
                                if(machine.rule().kind==alarm::AlarmConditionKind::ChannelConnectionLost){
                                    const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(machine.rule()));
                                    alarm::AlarmConnectionEvidence current;
                                    if(machine.state().connection && machine.state().synchronized && m_channels
                                        && alarm::currentChannelAlarmEvidence(machine.rule(),m_channels(machine.rule()),m_connectionRuntime,&current)
                                        && current.channel==machine.state().connection->channel){m_current.insert(fingerprint,source);const auto window=m_channelWindows.find(fingerprint);if(window!=m_channelWindows.end())m_currentChannelProof.insert(fingerprint,window->second);}
                                    else {m_current.remove(fingerprint);m_currentChannelProof.remove(fingerprint);}
                                    continue;
                                }
                                if(machine.rule().kind==alarm::AlarmConditionKind::NodeConnectionLost){
                                    const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(machine.rule()));
                                    const auto &state=machine.state();
                                    if(work.connection&&!work.elapsed)m_connectionRuleGenerations[fingerprint]=work.generation;
                                    if(state.connection&&state.connection->runtimeId==m_connectionRuntime&&state.synchronized
                                        &&m_connectionRuleGenerations.value(fingerprint)==m_connectionGenerations.value(source))m_current.insert(fingerprint,source);
                                    else m_current.remove(fingerprint);
                                    if(!state.pendingActive||!state.pendingSince||!state.synchronized||state.indeterminate)connectionDelays.erase(entry.first);
                                    else if(work.connection&&work.elapsed){const auto watch=connectionDelays.find(entry.first);if(watch!=connectionDelays.end())watch->second.queued=false;}
                                    else if(work.connection&&!work.elapsed&&work.generation==m_connectionGenerations.value(source))
                                        connectionDelays[entry.first]={std::chrono::steady_clock::now(),*state.pendingSince,work.generation,state.lastSequence};
                                    continue;
                                }
                                if(work.boundary || work.stale) delays.erase(entry.first);
                                const auto &state=machine.state();
                                if(!state.pendingActive || !state.pendingSince || !state.synchronized) delays.erase(entry.first);
                                else if(((work.liveInput && work.points.contains(machine.rule().pointId)) || work.elapsed) && work.generation==m_generations.value(source) && m_availableSources.contains(source)) {
                                    // Restart the quiet-period clock on every observed
                                    // sample, including same-timestamp reversals inside
                                    // one batch. Live samples retain the original delay
                                    // calculation; the timer is a conservative fallback.
                                    const auto existing=delays.find(entry.first);
                                    if(existing==delays.end() || existing->second.sequence!=state.lastSequence || work.elapsed)
                                        delays[entry.first]={std::chrono::steady_clock::now(),*state.pendingSince,work.generation,state.lastSequence};
                                }
                                const auto fingerprint = QString::fromLatin1(alarm::alarmRuleFingerprint(machine.rule()));
                                if (machine.state().synchronized && m_availableSources.contains(source)
                                    && !m_faulted.contains(source))
                                    m_current.insert(fingerprint, sourceKey(work.projectId, work.nodeId));
                                else m_current.remove(fingerprint);
                            }
                            m_automationGates.clear();
                            for (const auto &entry : m_state.machines) {
                                const auto &machine = *entry.second;
                                const auto &rule = machine.rule();
                                AutomationGate gate{QString::fromLatin1(alarm::alarmRuleFingerprint(rule)), machine.state().shelving,
                                    alarm::AlarmInhibitionStatus::Allowed, {}, bool(rule.inhibition)};
                                if (machine.state().active && machine.state().synchronized && !machine.state().indeterminate)
                                    gate.activeOccurrence = machine.state().occurrenceId;
                                gate.points.insert(rule.pointId);
                                for(const auto &ref:alarm::alarmRuleReferences(rule))gate.points.insert(ref.pointId);
                                const auto coverage=m_state.coveragePlans.value(rule.projectId+QChar(0x1f)+rule.nodeId);
                                if(coverage && coverage->rules.contains(rule.ruleId)
                                    && alarm::alarmRuleFingerprint(coverage->rules.value(rule.ruleId))==alarm::alarmRuleFingerprint(rule)) {
                                    gate.points.clear();
                                    for(const auto &source:coverage->index.sources(rule.ruleId))gate.points.insert(source.pointId);
                                }
                                if (rule.inhibition) {
                                    const auto id = rule.projectId+QChar(0x1f)+rule.configRevision+QChar(0x1f)+rule.inhibition->ruleId;
                                    const auto sourceMachine = m_state.machines.find(id);
                                    gate.inhibition = alarm::AlarmInhibitionStatus::Unknown;
                                    if (sourceMachine != m_state.machines.end()) {
                                        const auto &condition = *sourceMachine->second;
                                        const auto fingerprint = QString::fromLatin1(alarm::alarmRuleFingerprint(condition.rule()));
                                        if (m_current.contains(gate.fingerprint) && m_current.contains(fingerprint))
                                            gate.inhibition = alarm::evaluateAlarmInhibition(rule, machine.state(), &condition.rule(), &condition.state());
                                        gate.conditionEvidence = fingerprint+"/"+QString::number(condition.state().rowVersion);
                                    }
                                }
                                m_automationGates[rule.projectId+"/"+rule.configRevision+"/"+rule.ruleId] = std::move(gate);
                            }
                        }
                    } else if(work.connection || work.channel) success=true;
                    else if (work.cancel) { work.cancel(); cancelled = true; }
                } else if (work.cancel) { work.cancel(); cancelled = true; }
            }
        } catch (...) { if (work.cancel) { work.cancel(); cancelled = true; } }
        // A failed operation must not keep a broken connection for recovery.
        if (!success && !retiredObservation) { projects.reset(); definitions.reset(); runtime.reset(); }
        if (!success && !cancelled) failed(work.projectId, work.nodeId);
        {
            QMutexLocker lock(&m_mutex);
            if (success) ++m_committed;
            if (cancelled) ++m_cancelled;
            if (notificationOverflow) ++m_rejected;
            m_bytes -= work.bytes; m_updates -= work.updates; --m_jobs;
            if(work.scopedEvidence){
                const auto source=sourceKey(work.projectId,work.nodeId);
                auto found=m_pointInputPending.find(source);
                if(found!=m_pointInputPending.end()){
                    for(const auto &point:work.points){auto count=found->find(point);if(count!=found->end()&&--count.value()==0)found->erase(count);}
                    if(found->isEmpty())m_pointInputPending.erase(found);
                }
            } else if (work.liveInput || work.boundary || work.stale) {
                const auto source = sourceKey(work.projectId, work.nodeId);
                if (--m_inputPending[source] == 0) m_inputPending.remove(source);
            }
        }
        if (timing) qCDebug(alarmPipelineTiming).noquote() << "ALARM_PIPELINE_TIMING"
            << "queue_jobs" << jobs << "peak_jobs" << peakJobs << "peak_bytes" << peakBytes
            << "updates" << work.updates << "peak_updates" << peakUpdates
            << "queue_wait_us" << waitUs << "max_wait_us" << maxWaitUs
            << "lookup_us" << lookupUs << "process_us" << processUs << "sql_us" << sqlNanos/1000
            << "total_us" << total.nsecsElapsed()/1000 << "success" << int(success && !cancelled);
        if(work.completed)work.completed(success && !cancelled);
        // Publish action candidates only after every input in this FIFO job is
        // durably reflected in the gate. A later queued input still blocks it.
        if (success && m_observer) for (const auto &notification : notifications) {
            const auto expected = notificationConditions.constFind(notification.first.transitionId);
            if (expected != notificationConditions.cend()) {
                QMutexLocker lock(&m_mutex);
                const auto gate = m_automationGates.constFind(notification.first.projectId+"/"+notification.first.configRevision+"/"+notification.first.ruleId);
                if (gate == m_automationGates.cend() || gate->conditionEvidence != *expected) continue;
            }
            try { m_observer(notification.first, notification.second); }
            catch (...) { failed(work.projectId, work.nodeId); break; }
        }
    }
}
QString AlarmPipeline::automationPermit(const alarm::AlarmTransition &transition) const
{
    QMutexLocker lock(&m_mutex);
    return automationPermitLocked(transition);
}
QString AlarmPipeline::activeAutomationPermit(const alarm::AlarmTransition &transition) const
{
    QMutexLocker lock(&m_mutex);
    const auto gate = m_automationGates.constFind(transition.projectId+"/"+transition.configRevision+"/"+transition.ruleId);
    if (gate == m_automationGates.cend() || transition.occurrenceId.isEmpty()
        || gate->activeOccurrence != transition.occurrenceId) return {};
    return automationPermitLocked(transition);
}
QSet<realtime::PointDependencySource> AlarmPipeline::automationDependencies(const alarm::AlarmTransition &transition,QStringView permit) const
{
    QMutexLocker lock(&m_mutex);
    if(permit.isEmpty() || automationPermitLocked(transition)!=permit)return {};
    const auto gate=m_automationGates.constFind(transition.projectId+"/"+transition.configRevision+"/"+transition.ruleId);
    if(gate==m_automationGates.cend() || gate->points.isEmpty() || gate->points.size()>128)return {};
    if(transition.identity.projectId!=transition.projectId || transition.identity.configRevision!=transition.configRevision
        || m_current.value(gate->fingerprint)!=sourceKey(transition.projectId,transition.identity.nodeId))return {};
    QSet<realtime::PointDependencySource> result;
    for(const auto &point:gate->points)result.insert({transition.identity.nodeId,point});
    return result;
}
QString AlarmPipeline::automationPermitLocked(const alarm::AlarmTransition &transition) const
{
    if(transition.calculationEvidence)return {};
    const auto key=transition.projectId+"/"+transition.configRevision+"/"+transition.ruleId;
    const auto gate=m_automationGates.constFind(key);
    if(transition.composite || transition.connection)return {};
    if(m_stopping || m_gatePending.contains(key) || gate==m_automationGates.cend() || !m_current.contains(gate->fingerprint))return {};
    if (gate->inhibition != alarm::AlarmInhibitionStatus::Allowed
        || inputPendingLocked(m_current.value(gate->fingerprint),gate->points)) return {};
    const auto now=QDateTime::currentDateTimeUtc();
    if(gate->shelving && gate->shelving->ruleScope && alarm::alarmShelvingActive(*gate->shelving,transition.occurrenceId,{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U}))return {};
    return gate->fingerprint+"/"+(gate->shelving?gate->shelving->operationId:QStringLiteral("none"))+"/"+gate->conditionEvidence;
}
alarm::AlarmInhibitionStatus AlarmPipeline::inhibitionStatus(const alarm::AlarmRule &rule) const
{
    QMutexLocker lock(&m_mutex);
    const auto gate = m_automationGates.constFind(rule.projectId+"/"+rule.configRevision+"/"+rule.ruleId);
    if (m_stopping || gate == m_automationGates.cend() || gate->fingerprint != QString::fromLatin1(alarm::alarmRuleFingerprint(rule))
        || !m_current.contains(gate->fingerprint) || inputPendingLocked(m_current.value(gate->fingerprint),gate->points))
        return alarm::AlarmInhibitionStatus::Unknown;
    return gate->inhibition;
}
bool AlarmPipeline::current(const alarm::AlarmRule &rule) const
{
    if(rule.calculation)return false;
    std::optional<QJsonObject> channel;
    if(rule.kind==alarm::AlarmConditionKind::ChannelConnectionLost&&!alarm::observationMono(rule)){
        alarm::AlarmConnectionEvidence e;if(!m_channels||!alarm::currentChannelAlarmEvidence(rule,m_channels(rule),m_connectionRuntime,&e))return false;
        channel=e.channel;
    }
    QMutexLocker lock(&m_mutex);
    const auto fingerprint=QString::fromLatin1(alarm::alarmRuleFingerprint(rule));
    return !m_stopping && m_current.contains(fingerprint) && (!channel || (m_currentChannelProof.value(fingerprint).proof==*channel && std::chrono::steady_clock::now()<m_currentChannelProof.value(fingerprint).expires));
}
void AlarmPipeline::stop()
{
    { QMutexLocker lock(&m_mutex); m_stopping = true; m_current.clear(); m_currentChannelProof.clear(); m_workAvailable.wakeAll(); }
    m_pool.waitForDone();
    m_state.machines.clear();
}
qsizetype AlarmPipeline::pendingJobs() const { QMutexLocker lock(&m_mutex); return m_jobs; }
quint64 AlarmPipeline::committedCount() const { QMutexLocker lock(&m_mutex); return m_committed; }
quint64 AlarmPipeline::rejectedCount() const { QMutexLocker lock(&m_mutex); return m_rejected; }
quint64 AlarmPipeline::failureCount() const { QMutexLocker lock(&m_mutex); return m_failures; }
quint64 AlarmPipeline::cancelledCount() const { QMutexLocker lock(&m_mutex); return m_cancelled; }
} // namespace powercommscada::app
