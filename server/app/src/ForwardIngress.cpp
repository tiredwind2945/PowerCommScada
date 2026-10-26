#include "powercommscada/app/HistoryInputRouting.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/PointCheckpointService.h"

#include <QFile>
#include <QHostAddress>
#include <QLoggingCategory>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QThread>
#include <QSemaphore>
#include <QSet>
#include <QScopeGuard>
#include <chrono>
#include <powercomm/forwardwire/RecoveryObservation.h>

namespace powercommscada::app {
Q_LOGGING_CATEGORY(lcForwardIngress, "scada.forward.ingress")
Q_LOGGING_CATEGORY(observationDispatchTiming, "powercommscada.recovery.dispatchTiming", QtWarningMsg)
namespace {
qint64 observationMonotonicNanos()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
qint64 observationElapsedMicros(qint64 begin,qint64 end)
{
    return begin?((end-begin)/1000):qint64(-1);
}
void pipelineFailure(QStringView node, QStringView stage, QStringView code)
{
    qCWarning(lcForwardIngress).noquote()
        << QStringLiteral("Forward 持久交接失败：节点 %1，阶段 %2，代码 %3")
               .arg(node.toString(), stage.toString(), code.toString());
}

QByteArray credential(const QString &path)
{
    QFile file(path);
    constexpr qint64 maximum = 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() < 1
        || file.size() > maximum) return {};
    const QByteArray bytes = file.read(maximum + 1);
    return bytes.size() == file.size() ? bytes : QByteArray{};
}

} // namespace

ForwardIngress::ForwardIngress(QObject *parent) : QObject(parent)
{
    m_observationFlush.setSingleShot(true);
    m_observationFlush.setTimerType(Qt::PreciseTimer);
    connect(&m_observationFlush,&QTimer::timeout,this,&ForwardIngress::dispatchObservations);
    m_bindingPool.setMaxThreadCount(1);
    m_bindingPool.setExpiryTimeout(-1);
    connect(&m_server, &transport::QtTlsFrameServer::peerConnected,
            this, &ForwardIngress::onPeer);
}

bool ForwardIngress::setAlarmAnchorPersister(AlarmAnchorPersister persist)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() != 0) return false;
    m_alarmAnchorPersister = std::move(persist);
    return true;
}
bool ForwardIngress::setRecoveryObservationPersister(RecoveryObservationPersister persist){
    if(!persist)return setValidatedRecoveryObservationPersister({});
    return setValidatedRecoveryObservationPersister([persist=std::move(persist)](const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch){
        return persist(PowerComm::ForwardWire::Recovery::encode(batch.object()));
    });
}
bool ForwardIngress::setValidatedRecoveryObservationPersister(ValidatedRecoveryObservationPersister persist){
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0)return false;
    m_groupedObservationPersistence=false;
    if(!persist){m_observationPersister={};return true;}
    m_observationPersister=[persist=std::move(persist)](const PowerComm::ForwardWire::Recovery::ValidatedGroup &group)->RecoveryObservationInputResult{
        auto batch=group.frames().first();
        for(qsizetype index=1;index<group.frameCount();++index)if(!batch.append(group.frames()[index]))return std::nullopt;
        return persist(batch);
    };return true;
}
bool ForwardIngress::setRecoveryObservationGroupPersister(ValidatedRecoveryObservationGroupPersister persist){
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0)return false;
    m_observationPersister=std::move(persist);m_groupedObservationPersistence=true;return true;
}
QJsonObject ForwardIngress::observationTransportStats()const{
    qsizetype deferredStreams=0;for(const auto &session:m_activeNodes)if(session)deferredStreams+=session->deferredObservationStreams();
    return {{"deferredStreams",qint64(deferredStreams)},{"pendingFrames",qint64(m_pendingObservations)},{"pendingBytes",qint64(m_pendingObservationBytes)},
        {"peakFrames",qint64(m_peakObservationFrames)},{"peakBytes",qint64(m_peakObservationBytes)},
        {"committedGroups",QString::number(m_observationGroups)},{"committedFrames",QString::number(m_observationFrames)},
        {"deferredGroups",QString::number(m_observationDeferredGroups)},{"deferredFrames",QString::number(m_observationDeferredFrames)},{"failures",QString::number(m_observationFailures)},{"overflows",QString::number(m_observationOverflows)}};
}
void ForwardIngress::enqueueObservations(QPointer<integration::forward_::ForwardTlsSession> session,QString node,
    const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch,qsizetype wireBytes){
    namespace R=PowerComm::ForwardWire::Recovery;
    if(!session||m_activeNodes.value(node)!=session||!m_observationPersister)return;
    if(m_pendingObservations>=R::MaximumPendingFrames||m_pendingObservationBytes+wireBytes>R::MaximumPendingBytes){
        ++m_observationOverflows;pipelineFailure(node,u"observation.enqueue",u"OBSERVATION_PENDING_BUDGET");
        session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);return;
    }
    ++m_pendingObservations;m_pendingObservationBytes+=wireBytes;
    m_peakObservationFrames=qMax(m_peakObservationFrames,m_pendingObservations);
    m_peakObservationBytes=qMax(m_peakObservationBytes,m_pendingObservationBytes);
    const bool timed=observationDispatchTiming().isDebugEnabled();
    const auto enqueuedNanos=timed?observationMonotonicNanos():0;
    m_observationQueue.append({session,std::move(node),batch,wireBytes,QDeadlineTimer(R::GroupWaitMilliseconds,Qt::PreciseTimer),enqueuedNanos});
    if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_ENQUEUE"<<"mono_ns"<<enqueuedNanos
        <<"records"<<batch.object()["records"].toArray().size()<<"bytes"<<wireBytes
        <<"queue_frames"<<m_observationQueue.size()<<"pending_frames"<<m_pendingObservations
        <<"group_in_flight"<<m_observationGroupInFlight;
    if(!m_observationGroupInFlight&&!m_observationFlush.isActive())m_observationFlush.start(R::GroupWaitMilliseconds);
}
void ForwardIngress::dispatchObservations(){
    namespace R=PowerComm::ForwardWire::Recovery;
    if(m_observationGroupInFlight)return;
    while(!m_observationQueue.isEmpty()){
        const auto &front=m_observationQueue.first();
        if(front.session&&m_activeNodes.value(front.node)==front.session)break;
        m_pendingObservationBytes-=front.bytes;--m_pendingObservations;m_observationQueue.removeFirst();
    }
    if(m_observationQueue.isEmpty())return;
    const bool timed=observationDispatchTiming().isDebugEnabled();
    if(!m_observationQueue.first().readyAfter.hasExpired()){
        const auto remaining=int(qMax(qint64(1),m_observationQueue.first().readyAfter.remainingTime()));
        if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_WAIT"<<"mono_ns"<<observationMonotonicNanos()
            <<"remaining_ms"<<remaining<<"queue_frames"<<m_observationQueue.size();
        m_observationFlush.start(remaining);return;
    }
    const auto dispatchNanos=timed?observationMonotonicNanos():0;
    const auto queueBefore=m_observationQueue.size();
    auto first=m_observationQueue.takeFirst();R::ValidatedGroup combined(first.batch);auto legacyCombined=first.batch;
    qsizetype frames=1,chargedBytes=first.bytes;
    auto newestEnqueuedNanos=first.enqueuedMonotonicNanos;
    qsizetype sameSessionBefore=1,otherSessionSkipped=0;
    if(timed)for(const auto &queued:m_observationQueue)if(queued.session==first.session&&queued.node==first.node)++sameSessionBefore;
    const char *selectionStop="queue_exhausted";
    // Select only a continuous prefix of this session's FIFO. Other sessions
    // retain their relative position and get the next turn after this group.
    for(qsizetype i=0;i<m_observationQueue.size();){
        const auto &next=m_observationQueue[i];
        if(next.session!=first.session||next.node!=first.node){++otherSessionSkipped;++i;continue;}
        if(!m_groupedObservationPersistence&&!legacyCombined.append(next.batch)){selectionStop="legacy_batch_budget_or_context";break;}
        if(chargedBytes+next.bytes>R::MaximumGroupBytes){selectionStop="wire_byte_budget";break;}
        if(!combined.append(next.batch)){
            selectionStop=frames>=R::MaximumGroupFrames?"frame_budget":
                combined.recordCount()+next.batch.object()["records"].toArray().size()>R::MaximumGroupRecords?"record_budget":
                combined.encodedSize()+next.batch.encodedSize()>R::MaximumGroupBytes?"canonical_byte_budget":"context_or_sequence";
            break;
        }
        newestEnqueuedNanos=next.enqueuedMonotonicNanos;
        chargedBytes+=next.bytes;++frames;m_observationQueue.removeAt(i);
    }
    const auto records=combined.recordCount();
    const auto enqueuedNanos=first.enqueuedMonotonicNanos;
    if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_SELECTED"<<"mono_ns"<<observationMonotonicNanos()
        <<"dispatch_ns"<<dispatchNanos<<"first_enqueue_ns"<<enqueuedNanos<<"last_enqueue_ns"<<newestEnqueuedNanos
        <<"enqueue_to_dispatch_us"<<observationElapsedMicros(enqueuedNanos,dispatchNanos)
        <<"newest_to_dispatch_us"<<observationElapsedMicros(newestEnqueuedNanos,dispatchNanos)
        <<"frames"<<frames<<"records"<<records<<"wire_bytes"<<chargedBytes
        <<"queue_before"<<queueBefore<<"queue_after"<<m_observationQueue.size()<<"same_session_before"<<sameSessionBefore
        <<"other_session_skipped"<<otherSessionSkipped<<"pending_frames"<<m_pendingObservations<<"stop"<<selectionStop;
    const auto persist=m_observationPersister;const auto generation=m_bindingGeneration;
    const auto target=first.session;const auto node=first.node;const auto stream=combined.streamId();
    m_observationGroupInFlight=true;
    m_bindingPool.start([this,persist,combined=std::move(combined),generation,target,node,stream,frames,chargedBytes,records,timed,enqueuedNanos,dispatchNanos]{
        const auto workerNanos=timed?observationMonotonicNanos():0;
        if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_WORKER"<<"mono_ns"<<workerNanos<<"dispatch_ns"<<dispatchNanos
            <<"enqueue_to_worker_us"<<observationElapsedMicros(enqueuedNanos,workerNanos)
            <<"dispatch_to_worker_us"<<observationElapsedMicros(dispatchNanos,workerNanos)<<"frames"<<frames<<"records"<<records;
        RecoveryObservationInputResult receipt;
        const auto persistStartNanos=timed?observationMonotonicNanos():0;
        try{receipt=persist(combined);}catch(...){}
        const auto persistEndNanos=timed?observationMonotonicNanos():0;
        if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_PERSISTED"<<"mono_ns"<<persistEndNanos<<"dispatch_ns"<<dispatchNanos
            <<"persist_us"<<observationElapsedMicros(persistStartNanos,persistEndNanos)
            <<"frames"<<frames<<"records"<<records<<"receipt"<<bool(receipt)<<"deferred"<<receipt.publishedSourceUnavailable;
        QMetaObject::invokeMethod(this,[this,receipt,generation,target,node,stream,frames,chargedBytes,records,timed,enqueuedNanos,dispatchNanos,persistEndNanos]{
            const auto callbackNanos=timed?observationMonotonicNanos():0;
            const char *outcome="obsolete_generation";
            const auto timingScope=qScopeGuard([&]{if(!timed)return;const auto completedNanos=observationMonotonicNanos();
                qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_COMPLETED"<<"mono_ns"<<completedNanos<<"dispatch_ns"<<dispatchNanos
                    <<"persist_to_callback_us"<<observationElapsedMicros(persistEndNanos,callbackNanos)
                    <<"callback_us"<<observationElapsedMicros(callbackNanos,completedNanos)
                    <<"enqueue_to_complete_us"<<observationElapsedMicros(enqueuedNanos,completedNanos)
                    <<"dispatch_to_complete_us"<<observationElapsedMicros(dispatchNanos,completedNanos)
                    <<"frames"<<frames<<"records"<<records<<"queue_after"<<m_observationQueue.size()
                    <<"pending_frames"<<m_pendingObservations<<"outcome"<<outcome;});
            if(generation!=m_bindingGeneration)return;
            m_pendingObservations-=frames;m_pendingObservationBytes-=chargedBytes;m_observationGroupInFlight=false;
            if(receipt.publishedSourceUnavailable){
                outcome="deferred";
                ++m_observationDeferredGroups;m_observationDeferredFrames+=frames;
                for(qsizetype i=0;i<m_observationQueue.size();){
                    const auto &queued=m_observationQueue[i];
                    if(queued.session!=target||queued.batch.object()["streamId"]!=QJsonValue(stream)){++i;continue;}
                    --m_pendingObservations;m_pendingObservationBytes-=queued.bytes;++m_observationDeferredFrames;m_observationQueue.removeAt(i);
                }
                if(target&&m_activeNodes.value(node)==target&&!target->deferRecoveryObservationInput(stream)){
                    outcome="defer_rejected";
                    ++m_observationFailures;pipelineFailure(node,u"observation.defer",u"OBSERVATION_DEFERRAL_REJECTED");target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                }
                dispatchObservations();return;
            }
            if(receipt){++m_observationGroups;m_observationFrames+=frames;}else ++m_observationFailures;
            outcome=receipt?"persisted_old_session":"failed_old_session";
            if(target&&m_activeNodes.value(node)==target){
                outcome="ack_accepted";
                if(!receipt||!target->completeRecoveryObservationInput(receipt->checkpointId,receipt->nextSequence)){
                    outcome=receipt?"ack_rejected":"persist_failed";
                    pipelineFailure(node,receipt?u"observation.input.ack":u"observation.input.persist",receipt?u"OBSERVATION_ACK_REJECTED":u"OBSERVATION_INPUT_REJECTED");
                    target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                }
            }
            dispatchObservations();
        },Qt::QueuedConnection);
    });
}
bool ForwardIngress::setObservationBoundaryPersister(ObservationBoundaryPersister persist){
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0)return false;m_observationBoundaryPersister=std::move(persist);return true;
}
void ForwardIngress::persistObservationBoundary(QPointer<integration::forward_::ForwardTlsSession> target,QString node,QJsonObject boundary,quint64 generation,QDeadlineTimer deadline){
    if(generation!=m_bindingGeneration)return;
    if(!target||m_activeNodes.value(node)!=target||deadline.hasExpired()){--m_pendingObservationBoundaries;if(target){pipelineFailure(node,u"observation.boundary",deadline.hasExpired()?u"RAW_PREFIX_DEADLINE":u"SESSION_CHANGED");target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);}return;}
    const auto persist=m_observationBoundaryPersister;
    m_bindingPool.start([this,target,node,boundary,generation,deadline,persist]{
        auto result=persistence::DbResult<bool>::failure({persistence::DbErrorCode::Unavailable,{},QStringLiteral("OBSERVATION_BOUNDARY_FAILED"),true});
        try{result=persist(boundary);}catch(...){}
        QMetaObject::invokeMethod(this,[this,target,node,boundary,generation,deadline,result]{
            if(generation!=m_bindingGeneration)return;
            if(result&&!result.value()&&!deadline.hasExpired()&&target&&m_activeNodes.value(node)==target){QTimer::singleShot(25,this,[this,target,node,boundary,generation,deadline]{persistObservationBoundary(target,node,boundary,generation,deadline);});return;}
            --m_pendingObservationBoundaries;
            if(!target||m_activeNodes.value(node)!=target)return;
            if(!result||!result.value()){pipelineFailure(node,u"observation.boundary.persist",result?QStringView(u"RAW_PREFIX_DEADLINE"):QStringView(result.error().diagnosticCode));target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);}
            else if(!target->completeRecoveryObservationBoundary(boundary["boundaryId"].toString())){pipelineFailure(node,u"observation.boundary.ack",u"BOUNDARY_ACK_REJECTED");target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);}
        },Qt::QueuedConnection);
    });
}

bool ForwardIngress::setSupportedOptionalCapabilities(QSet<QString> capabilities)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() != 0
        || !(capabilities - integration::forward_::knownOptionalForwardCapabilities()).isEmpty())
        return false;
    m_supportedOptionalCapabilities = std::move(capabilities);
    return true;
}

std::optional<QHash<QString, integration::forward_::TrustedSnapshotBinding>>
ForwardIngress::loadPublishedBindings(QStringView projectId, QStringView nodeId,
                                      QStringView revisionId, QString *error)
{
    struct Result {
        QSemaphore done;
        std::optional<QHash<QString,
            integration::forward_::TrustedSnapshotBinding>> bindings;
        QString error;
    };
    if (!m_bindingsLoader) {
        if (error) *error = QStringLiteral("已生效工程缺少可信点位加载器");
        return std::nullopt;
    }
    auto result = std::make_shared<Result>();
    const auto loader = m_bindingsLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    const QString revision = revisionId.toString();
    m_bindingPool.start([result, loader, project, node, revision] {
        result->bindings = loader(project, node, revision, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("已发布点位读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->bindings);
}

std::optional<QHash<QString, history::HistoryRecordPolicy>>
ForwardIngress::loadPublishedHistoryPolicies(
    QStringView projectId, QStringView nodeId, QStringView revisionId,
    QString *error)
{
    if (!m_historyPoliciesLoader) return QHash<QString, history::HistoryRecordPolicy>{};
    struct Result {
        QSemaphore done;
        std::optional<QHash<QString, history::HistoryRecordPolicy>> policies;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const auto loader = m_historyPoliciesLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    const QString revision = revisionId.toString();
    m_bindingPool.start([result, loader, project, node, revision] {
        result->policies = loader(project, node, revision, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("已发布历史策略读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->policies);
}

std::optional<realtime::PointCheckpoint> ForwardIngress::loadStoredCheckpoint(
    QStringView projectId, QStringView nodeId, QString *error)
{
    if (!m_checkpointLoader) return std::nullopt;
    struct Result {
        QSemaphore done;
        std::optional<realtime::PointCheckpoint> checkpoint;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const auto loader = m_checkpointLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    m_bindingPool.start([result, loader, project, node] {
        result->checkpoint = loader(project, node, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("实时检查点读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->checkpoint);
}

bool ForwardIngress::start(const AppConfig::ForwardIngressSettings &settings,
                           const QHash<QString, QString> &activeRevisions,
                           QString *error, PublishedBindingsLoader bindingsLoader,
                           CheckpointLoader checkpointLoader,
                           PointCheckpointService *checkpointService,
                           HistoryPoliciesLoader historyPoliciesLoader)
{
    if (m_server.serverPort() != 0 || !settings.enabled
        || settings.registrations.isEmpty()) {
        if (error) *error = QStringLiteral("Forward 监听配置或生命周期无效");
        return false;
    }
    const QByteArray certificate = credential(settings.serverCertificatePath);
    const QByteArray keyBytes = credential(settings.serverPrivateKeyPath);
    const QByteArray ca = credential(settings.caCertificatePath);
    QSslKey key(keyBytes, QSsl::Rsa, QSsl::Pem);
    if (key.isNull()) key = QSslKey(keyBytes, QSsl::Ec, QSsl::Pem);
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setProtocol(QSsl::TlsV1_3OrLater);
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls.setLocalCertificate(QSslCertificate(certificate, QSsl::Pem));
    tls.setPrivateKey(key);
    tls.setCaCertificates(QSslCertificate::fromData(ca, QSsl::Pem));
    QHostAddress address;
    if (!QSslSocket::supportsSsl() || !address.setAddress(settings.listenAddress)
        || tls.localCertificate().isNull() || key.isNull()
        || tls.caCertificates().isEmpty()) {
        if (error) *error = QStringLiteral("Forward TLS 凭据或监听地址无效");
        return false;
    }
    QHash<QByteArray, integration::forward_::TrustedForwardPeer> peers;
    QSet<QString> nodes;
    m_bindingsLoader = std::move(bindingsLoader);
    m_checkpointLoader = std::move(checkpointLoader);
    m_historyPoliciesLoader = std::move(historyPoliciesLoader);
    m_checkpointService = checkpointService;
    for (const auto &registration : settings.registrations) {
        if (registration.certificateSha256.size() != 64
            || registration.nodeId.isEmpty()
            || registration.machineIdentityId.isEmpty()
            || registration.projectIds.isEmpty()
            || peers.contains(registration.certificateSha256)
            || nodes.contains(registration.nodeId)) {
            if (error) *error = QStringLiteral("Forward 节点登记无效或重复");
            return false;
        }
        integration::forward_::TrustedForwardPeer peer;
        peer.supportedOptionalCapabilities = m_supportedOptionalCapabilities;
        // Transport support belongs to this binary even without a raw writer.
        // The durable-input capabilities still require their actual persisters.
        peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationTransportV2"));
        if(m_observationPersister){peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationsV1"));peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationTransportV2"));peer.requiredCapabilities.insert(QStringLiteral("recoveryObservationTransportV2"));}
        else peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryObservationsV1"));
        if(m_observationPersister&&m_observationBoundaryPersister&&m_alarmAnchorPersister){peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationBoundariesV1"));peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationsV2"));}
        else {peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryObservationBoundariesV1"));peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryObservationsV2"));}
        if (m_alarmAnchorPersister)
            peer.supportedOptionalCapabilities.insert(QStringLiteral("alarmRecoveryAnchorV1"));
        else peer.supportedOptionalCapabilities.remove(QStringLiteral("alarmRecoveryAnchorV1"));
        peer.registration = {registration.nodeId, registration.machineIdentityId,
                             true, true,
                             QSet<QString>(registration.projectIds.begin(),
                                           registration.projectIds.end())};
        qsizetype publishedPoints = 0;
        for (const QString &projectId : peer.registration.projectIds) {
            const auto revision = activeRevisions.constFind(projectId);
            if (revision != activeRevisions.cend()) {
                peer.trustedConfigRevisions.insert(projectId, revision.value());
                const auto bindings = loadPublishedBindings(
                    projectId, registration.nodeId, revision.value(), error);
                if (!bindings) return false;
                const auto policies = loadPublishedHistoryPolicies(
                    projectId, registration.nodeId, revision.value(), error);
                if (!policies) return false;
                for (auto policy = policies->cbegin(); policy != policies->cend(); ++policy)
                    if (!bindings->contains(policy.key())
                        || !history::validateHistoryRecordPolicy(policy.value())) {
                        if (error) *error = QStringLiteral("历史策略引用了非可信节点点位");
                        return false;
                    }
                publishedPoints += bindings->size();
                if (publishedPoints > MaximumPublishedPointsPerNode) {
                    if (error) *error = QStringLiteral("节点已发布点位超过接收容量");
                    return false;
                }
                peer.publishedPointBindings.insert(projectId, *bindings);
                peer.publishedHistoryPolicies.insert(projectId, *policies);
                auto partition = std::make_shared<realtime::PointPartitionStore>();
                QString checkpointError;
                const auto checkpoint = loadStoredCheckpoint(
                    projectId, registration.nodeId, &checkpointError);
                if (!checkpointError.isEmpty()) {
                    if (error) *error = checkpointError;
                    return false;
                }
                if (checkpoint && checkpoint->configRevision == revision.value()) {
                    realtime::PointPartitionSnapshot restored;
                    if (!realtime::validatePointCheckpoint(*checkpoint, &restored,
                                                           &checkpointError)) {
                        if (error) *error = checkpointError;
                        return false;
                    }
                    QSet<QString> trustedBindingIds;
                    for (auto it = bindings->cbegin(); it != bindings->cend(); ++it)
                        trustedBindingIds.insert(it->bindingId);
                    bool trusted = restored.identity.projectId == projectId
                        && restored.identity.nodeId == registration.nodeId
                        && restored.identity.configRevision == revision.value();
                    for (auto it = restored.points.cbegin();
                         trusted && it != restored.points.cend(); ++it) {
                        const auto binding = bindings->constFind(it.key());
                        trusted = binding != bindings->cend()
                            && binding->bindingId == it->bindingId
                            && binding->channelId == it->channelId;
                    }
                    for (auto it = restored.sourceGenerations.cbegin();
                         trusted && it != restored.sourceGenerations.cend(); ++it)
                        trusted = trustedBindingIds.contains(it.key());
                    if (!trusted || !partition->restoreStale(std::move(restored),
                                                              &checkpointError)) {
                        if (error) *error = checkpointError.isEmpty()
                            ? QStringLiteral("实时检查点与当前已发布点位绑定不一致")
                            : checkpointError;
                        return false;
                    }
                }
                peer.pointPartitions.insert(projectId, std::move(partition));
            }
        }
        peers.insert(registration.certificateSha256, peer);
        nodes.insert(registration.nodeId);
    }
    if (!m_connections.reset(nodes) || !m_channelStates.reset(nodes)) {
        if (error) *error = QStringLiteral("Forward节点连接观测容量无效");
        return false;
    }
    if (!m_server.listen(address, settings.port, tls)) {
        m_connections.reset();
        m_channelStates.reset();
        if (error) *error = QStringLiteral("Forward TLS 监听失败");
        return false;
    }
    m_trustedPeers = std::move(peers);
    return true;
}

void ForwardIngress::stop()
{
    ++m_bindingGeneration;
    m_observationFlush.stop();m_observationQueue.clear();
    const auto sessions = m_activeNodes.values();
    for (const auto &session : sessions)
        if (session) session->revoke(integration::forward_::ForwardSessionCloseReason::ServiceStopped);
    m_server.close();
    m_activeNodes.clear();
    m_trustedPeers.clear();
    m_connections.reset();
    m_channelStates.reset();
    m_bindingsLoader = {};
    m_checkpointLoader = {};
    m_historyPoliciesLoader = {};
    m_checkpointService = nullptr;
    m_bindingPool.waitForDone();
    m_pendingBindingLoads = 0;
    m_pendingEvents = 0;
    m_pendingObservations=0;m_pendingObservationBytes=0;m_observationGroupInFlight=false;
    m_pendingObservationBoundaries=0;
    m_pendingAnchors = 0;
}

QPointer<integration::forward_::ForwardTlsSession>
ForwardIngress::activeSession(QStringView nodeId) const
{
    if (QThread::currentThread() != thread()) return {};
    const auto session = m_activeNodes.value(nodeId.toString());
    return session && session->welcome() ? session
                                         : QPointer<integration::forward_::ForwardTlsSession>{};
}

realtime::PointPartitionMetrics ForwardIngress::pointStoreMetrics() const
{
    realtime::PointPartitionMetrics total;
    if (QThread::currentThread() != thread()) return total;
    for (const auto &peer : m_trustedPeers) for (const auto &partition : peer.pointPartitions) {
        if (!partition) continue;
        const auto metrics = partition->metrics();
        total.residentRoots += metrics.residentRoots; total.residentPages += metrics.residentPages;
        total.copiedPages += metrics.copiedPages; total.capacityRejections += metrics.capacityRejections;
        total.materializations += metrics.materializations;
    }
    return total;
}

realtime::PointPartitionView ForwardIngress::pointView(QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return {};
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId != nodeId) continue;
        const auto partition = it->pointPartitions.value(projectId.toString());
        return partition ? partition->readView() : realtime::PointPartitionView{};
    }
    return {};
}

std::shared_ptr<const realtime::PointPartitionSnapshot>
ForwardIngress::pointSnapshot(QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return nullptr;
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId != nodeId) continue;
        const auto partition = it->pointPartitions.value(projectId.toString());
        return partition ? partition->readSnapshot() : nullptr;
    }
    return nullptr;
}

bool ForwardIngress::adoptCommittedBatch(const project::PublicationBatch &batch)
{
    if(!project::validatePublicationBatch(batch)||batch.status!=u"committed_waiting_ready")return false;
    QSet<QString> registered;
    for(const auto &peer:m_trustedPeers)if(peer.registration.projectIds.contains(batch.projectId))registered.insert(peer.registration.nodeId);
    for(const auto &n:batch.nodes)if(n.task.status!=project::PublicationTaskStatus::Completed||!registered.contains(n.task.nodeId)||n.appliedProof.isEmpty())return false;
    // The existing installation operation reloads every registered peer in the
    // project, each with that peer's own authoritative bindings and policies.
    return adoptCommittedSingleNode(batch.nodes.first().task);
}

bool ForwardIngress::adoptCommittedSingleNode(
    const project::PublicationTask &task)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() == 0
        || task.status != project::PublicationTaskStatus::Completed
        || !project::validatePublicationTask(task)) return false;
    bool registeredNode = false;
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId == task.nodeId
            && it->registration.projectIds.contains(task.projectId)) {
            registeredNode = true;
            break;
        }
    }
    if (!registeredNode) return false;
    bool queued = true;
    for (auto it = m_trustedPeers.begin(); it != m_trustedPeers.end(); ++it)
        if (it->registration.projectIds.contains(task.projectId)) {
            it->trustedConfigRevisions.insert(task.projectId, task.revisionId);
            it->publishedPointBindings.remove(task.projectId);
            it->publishedHistoryPolicies.remove(task.projectId);
            if (const auto partition = it->pointPartitions.value(task.projectId))
                partition->markStale();
            else
                it->pointPartitions.insert(task.projectId,
                    std::make_shared<realtime::PointPartitionStore>());
            emit pointStateChanged(it->registration.nodeId, task.projectId);
            emit pointPartitionChanged(it->registration.nodeId, task.projectId);
            if (!m_bindingsLoader
                || m_pendingBindingLoads >= MaximumPendingBindingLoads) {
                queued = false;
                continue;
            }
            ++m_pendingBindingLoads;
            const quint64 generation = m_bindingGeneration;
            const QByteArray fingerprint = it.key();
            const QString projectId = task.projectId;
            const QString nodeId = it->registration.nodeId;
            const QString revisionId = task.revisionId;
            const QString publicationNode=task.nodeId;
            const auto loader = m_bindingsLoader;
            const auto policiesLoader = m_historyPoliciesLoader;
            m_bindingPool.start([this, generation, fingerprint, projectId,
                                 nodeId, revisionId, publicationNode, loader, policiesLoader] {
                QString error;
                const auto bindings = loader(projectId, nodeId, revisionId, &error);
                const auto policies = bindings && policiesLoader
                    ? policiesLoader(projectId, nodeId, revisionId, &error)
                    : std::optional<QHash<QString, history::HistoryRecordPolicy>>{
                        QHash<QString, history::HistoryRecordPolicy>{}};
                QMetaObject::invokeMethod(this,
                    [this, generation, fingerprint, projectId, nodeId,
                     revisionId, publicationNode, bindings, policies] {
                    if (generation != m_bindingGeneration) return;
                    --m_pendingBindingLoads;
                    auto peer = m_trustedPeers.find(fingerprint);
                    if (peer == m_trustedPeers.end()
                        || peer->trustedConfigRevisions.value(projectId)
                               != revisionId) return;
                    qsizetype total = bindings ? bindings->size()
                        : MaximumPublishedPointsPerNode + 1;
                    for (auto current = peer->publishedPointBindings.cbegin();
                         current != peer->publishedPointBindings.cend(); ++current)
                        if (current.key() != projectId)
                            total += current.value().size();
                    bool trustedPolicies = bindings && policies;
                    if (trustedPolicies)
                        for (auto it = policies->cbegin(); it != policies->cend(); ++it)
                            if (!bindings->contains(it.key())
                                || !history::validateHistoryRecordPolicy(it.value())) {
                                trustedPolicies = false;
                                break;
                            }
                    if (trustedPolicies && total <= MaximumPublishedPointsPerNode) {
                        peer->publishedPointBindings.insert(projectId, *bindings);
                        peer->publishedHistoryPolicies.insert(projectId, *policies);
                    } else
                        qCWarning(lcForwardIngress).noquote()
                            << QStringLiteral("已发布点位归属刷新失败或容量超限：工程 %1，节点 %2")
                                   .arg(projectId, nodeId);
                    if(nodeId==publicationNode)emit committedBindingsInstalled(projectId,revisionId,trustedPolicies&&total<=MaximumPublishedPointsPerNode);
                    if (auto session = m_activeNodes.value(nodeId))
                        session->revoke(trustedPolicies && total <= MaximumPublishedPointsPerNode
                            ? integration::forward_::ForwardSessionCloseReason::ConfigurationChanged
                            : integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                    }, Qt::QueuedConnection);
            });
        }
    const auto sessions = m_activeNodes.values();
    for (const auto &session : sessions)
        if (session && session->welcome()
            && session->welcome()->expectedConfigRevisions.contains(task.projectId))
            session->revoke(integration::forward_::ForwardSessionCloseReason::ConfigurationChanged);
    return queued;
}

bool ForwardIngress::setConnectionObserver(ConnectionObserver observer)
{
    if (QThread::currentThread()!=thread() || m_server.serverPort()!=0) return false;
    m_connectionObserver=std::move(observer); return true;
}

void ForwardIngress::onPeer(transport::QtTlsFrameConnection *connection)
{
    if (m_nextEpoch == 0) {
        connection->close();
        return;
    }
    const auto epoch = m_nextEpoch++;
    auto *session = new integration::forward_::ForwardTlsSession(
        connection,
        [this](QByteArrayView fingerprint)
            -> std::optional<integration::forward_::TrustedForwardPeer> {
            const auto it = m_trustedPeers.constFind(fingerprint.toByteArray());
            return it == m_trustedPeers.cend() ? std::nullopt
                                               : std::optional{it.value()};
        }, epoch, this);
    connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationWindowOverflow,this,[this]{++m_observationOverflows;});
    connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationDeferredFrameReceived,this,[this]{++m_observationDeferredFrames;});
    auto observedRevisions=std::make_shared<QHash<QString,QString>>();
    connect(session, &integration::forward_::ForwardTlsSession::admitted,
            this, [this, session, epoch, observedRevisions] {
        const auto *welcome = session->welcome();
        if (!welcome) return;
        const QString nodeId = welcome->nodeId;
        *observedRevisions=welcome->expectedConfigRevisions;
        if (auto previous = m_activeNodes.value(nodeId))
            previous->revoke(integration::forward_::ForwardSessionCloseReason::SessionReplaced);
        m_activeNodes.insert(nodeId, session);
        m_channelStates.begin(nodeId,epoch);
        connect(session,&integration::forward_::ForwardTlsSession::channelStatesReceived,this,[this,session,nodeId](const QJsonObject &batch,quint32 roundTrip){
            if(m_activeNodes.value(nodeId)==session && m_channelStates.accept(batch,roundTrip) && m_channelObserver)
                m_channelObserver(batch["projectId"].toString(),batch["configRevision"].toString(),nodeId);
        });
        connect(session,&integration::forward_::ForwardTlsSession::channelStateProbeExpired,this,[this,session,nodeId]{if(m_activeNodes.value(nodeId)==session)m_channelStates.probeExpired();});
        connect(session,&integration::forward_::ForwardTlsSession::channelStatesUnavailable,this,[this,session,nodeId,epoch]{
            if(m_activeNodes.value(nodeId)==session)m_channelStates.invalidate(nodeId,epoch,true);
        });
        m_connections.observe(nodeId, epoch, true, QDateTime::currentDateTimeUtc());
        if (m_connectionObserver)
            for (auto it=observedRevisions->cbegin();it!=observedRevisions->cend();++it)
                m_connectionObserver(it.key(),it.value(),nodeId,m_connections.read(nodeId));
        connect(session, &integration::forward_::ForwardTlsSession::pointSnapshotInstalled,
            this, [this, session, nodeId](const QString &projectId) {
                if (m_activeNodes.value(nodeId) == session) {
                    emit alarmBoundaryAccepted(session->pointSnapshot(projectId));
                    emit pointPartitionChanged(nodeId, projectId);
                }
            });
        connect(session, &integration::forward_::ForwardTlsSession::eventBatchReceived,
            this, [this, session, nodeId](const QByteArray &payload) {
                if (m_activeNodes.value(nodeId) != session || !m_eventPersister
                    || m_pendingEvents >= 16) { session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed); return; }
                ++m_pendingEvents;
                const auto persist = m_eventPersister;
                const auto generation = m_bindingGeneration;
                const QPointer<integration::forward_::ForwardTlsSession> target(session);
                m_bindingPool.start([this, persist, payload, generation, target, nodeId] {
                    const auto receipt = persist(payload);
                    QMetaObject::invokeMethod(this, [this, receipt, generation, target, nodeId] {
                        if (generation != m_bindingGeneration) return;
                        --m_pendingEvents;
                        if (!target || m_activeNodes.value(nodeId) != target) return;
                        if (!receipt || !target->completeEventInput(receipt->checkpointId, receipt->nextSequence)) {
                            pipelineFailure(nodeId, receipt ? u"event.input.ack" : u"event.input.persist",
                                            receipt ? u"EVENT_ACK_REJECTED" : u"EVENT_INPUT_REJECTED");
                            target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                        }
                    }, Qt::QueuedConnection);
                });
            });
        connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationBatchReceived,this,
            [this,session,nodeId](const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch,qsizetype wireBytes){enqueueObservations(session,nodeId,batch,wireBytes);});
        connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationBoundaryReceived,this,[this,session,nodeId](const QJsonObject &boundary){
            if(m_activeNodes.value(nodeId)!=session||!m_observationBoundaryPersister||m_pendingObservationBoundaries>=16){session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);return;}
            ++m_pendingObservationBoundaries;persistObservationBoundary(session,nodeId,boundary,m_bindingGeneration,QDeadlineTimer(8000));
        });
        connect(session, &integration::forward_::ForwardTlsSession::alarmAnchorReceived,
            this, [this, session, nodeId](const integration::forward_::AlarmRecoveryAnchor &anchor,
                std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot) {
                if (m_activeNodes.value(nodeId) != session || !m_alarmAnchorPersister || !snapshot
                    || m_pendingAnchors >= 16) { ++m_rejectedAnchors; pipelineFailure(nodeId,u"alarm.anchor.queue",m_pendingAnchors>=16?u"ANCHOR_QUEUE_FULL":!snapshot?u"ANCHOR_SNAPSHOT_MISSING":!m_alarmAnchorPersister?u"ANCHOR_PORT_UNAVAILABLE":u"SESSION_CHANGED");session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed); return; }
                ++m_pendingAnchors;
                const auto persist = m_alarmAnchorPersister;
                const auto generation = m_bindingGeneration;
                const QPointer<integration::forward_::ForwardTlsSession> target(session);
                m_bindingPool.start([this,persist,anchor,snapshot,generation,target,nodeId] {
                    bool committed = false;
                    try { committed = persist(anchor,*snapshot); } catch (...) { committed = false; }
                    QMetaObject::invokeMethod(this,[this,committed,anchor,generation,target,nodeId] {
                        if (generation != m_bindingGeneration) return;
                        --m_pendingAnchors;
                        if (!target || m_activeNodes.value(nodeId) != target) return;
                        if (!committed || !target->completeAlarmAnchor(anchor.identity.projectId,anchor.anchorId)) {
                            pipelineFailure(nodeId,committed?u"alarm.anchor.ack":u"alarm.anchor.persist",committed?u"ANCHOR_ACK_REJECTED":u"ANCHOR_CAPTURE_REJECTED");
                            ++m_failedAnchors; target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                        }
                    },Qt::QueuedConnection);
                });
            });
        connect(session,
                &integration::forward_::ForwardTlsSession::pointStateChanged,
                this, [this, session, nodeId](const QString &projectId) {
            if (m_activeNodes.value(nodeId) == session) {
                const auto snapshot = session->pointView(projectId);
                if (snapshot && snapshot.availability()
                        == realtime::PartitionAvailability::Current
                    && m_checkpointService
                    && !m_checkpointService->submit(snapshot)) {
                    qCWarning(lcForwardIngress).noquote()
                        << QStringLiteral("实时检查点待写队列已满：节点 %1，工程 %2")
                               .arg(nodeId, projectId);
                    session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                    return;
                }
                emit pointStateChanged(nodeId, projectId);
            }
        });
        connect(session,
                &integration::forward_::ForwardTlsSession::pointBatchApplied,
                this, [this, session, nodeId](
                    const realtime::PointPartitionBatch &batch) {
            if (m_activeNodes.value(nodeId) != session) return;
            emit pointValuesChanged(batch);
            emit alarmBatchAccepted(batch);
            for (auto peer = m_trustedPeers.cbegin(); peer != m_trustedPeers.cend(); ++peer) {
                if (peer->registration.nodeId != nodeId) continue;
                const auto policies = peer->publishedHistoryPolicies.value(
                    batch.identity.projectId);
                if (hasRealtimeHistoryInput(batch, policies)) emit pointBatchAccepted(batch, policies);
                return;
            }
        });
    });
    connect(session, &integration::forward_::ForwardTlsSession::closed,
            this, [this, session, epoch, observedRevisions] {
        for (auto it = m_activeNodes.begin(); it != m_activeNodes.end();) {
            if (it.value() != session) { ++it; continue; }
            const QString nodeId = it.key();
            it = m_activeNodes.erase(it);
            qCInfo(lcForwardIngress).noquote()
                << QStringLiteral("Forward 会话结束：节点 %1，代次 %2，原因 %3")
                       .arg(nodeId, QString::number(epoch),
                            integration::forward_::forwardSessionCloseReasonName(session->closeReason()));
            m_connections.observe(nodeId, epoch, false, QDateTime::currentDateTimeUtc(), session->closeReason());
            m_channelStates.invalidate(nodeId,epoch);
            if (m_connectionObserver)
                for (auto scope=observedRevisions->cbegin();scope!=observedRevisions->cend();++scope)
                    m_connectionObserver(scope.key(),scope.value(),nodeId,m_connections.read(nodeId));
            for (auto peer = m_trustedPeers.cbegin();
                 peer != m_trustedPeers.cend(); ++peer) {
                if (peer->registration.nodeId != nodeId) continue;
                for (auto partition = peer->pointPartitions.cbegin();
                     partition != peer->pointPartitions.cend(); ++partition)
                    if (partition.value() && partition.value()->readView()) {
                        emit pointStateChanged(nodeId, partition.key());
                        emit pointPartitionChanged(nodeId, partition.key());
                    }
            }
        }
    });
}

} // namespace powercommscada::app
