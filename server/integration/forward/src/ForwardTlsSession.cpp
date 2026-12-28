#include "ParsedFrame_p.h"
#include <powercomm/forwardwire/DerivedPoint.h>
#include <powercomm/controlwire/ProtocolRecovery.h>
#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include <powercomm/controlwire/ProtocolContext.h>
#include <powercomm/controlwire/ProtocolCommand.h>
#include <powercomm/forwardwire/ChannelState.h>
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QJsonDocument>
#include <QUuid>
#include <QJsonObject>

#include <QJsonDocument>
#include <QUuid>
#include <QJsonObject>
#include <QThread>
#include <QDateTime>
#include <QDebug>
#include <QCryptographicHash>
#include <utility>

namespace powercommscada::integration::forward_ {

namespace {
bool sameContext(const ForwardConfigContext &left,
                 const ForwardConfigContext &right)
{
    return left.projectId == right.projectId && left.nodeId == right.nodeId
        && left.instanceId == right.instanceId
        && left.sessionEpoch == right.sessionEpoch
        && left.publicationId == right.publicationId
        && left.configRevision == right.configRevision
        && left.modelSha256 == right.modelSha256;
}

bool sameResultContext(const ForwardConfigContext &left,
                       const ForwardConfigContext &right)
{
    return left.projectId == right.projectId && left.nodeId == right.nodeId
        && left.instanceId == right.instanceId
        && left.sessionEpoch == right.sessionEpoch
        && left.publicationId == right.publicationId
        && left.configRevision == right.configRevision;
}
} // namespace

ForwardTlsSession::ForwardTlsSession(
    transport::QtTlsFrameConnection *connection, PeerResolver resolver,
    quint64 sessionEpoch, QObject *parent)
    : QObject(parent), m_connection(connection), m_resolver(std::move(resolver)),
      m_sessionEpoch(sessionEpoch)
{
    m_nodeTrustTimer.setInterval(100);
    m_pointAckTimer.setInterval(20);
    connect(&m_pointAckTimer, &QTimer::timeout, this, &ForwardTlsSession::resumePointAcks);
    connect(&m_nodeTrustTimer,&QTimer::timeout,this,[this] { withNodeTrust([]{}); });
    m_channelProbeTimer.setTimerType(Qt::PreciseTimer);
    m_channelProbeTimer.setInterval(int(PowerComm::ForwardWire::ChannelStateRequestMillis));
    connect(&m_channelProbeTimer,&QTimer::timeout,this,&ForwardTlsSession::probeChannelStates);
    m_helloDeadline.setSingleShot(true);
    m_helloDeadline.setInterval(5000);
    connect(&m_helloDeadline, &QTimer::timeout, this,
        [this] { closeWithReason(ForwardSessionCloseReason::SessionTimeout); });
    m_bundleDeadline.setSingleShot(true);
    m_bundleDeadline.setInterval(30000);
    connect(&m_bundleDeadline, &QTimer::timeout, this,
        [this] { closeWithReason(ForwardSessionCloseReason::SessionTimeout); });
    m_quiesceDeadline.setSingleShot(true);
    m_quiesceDeadline.setInterval(10000);
    connect(&m_quiesceDeadline, &QTimer::timeout, this,
        [this] { closeWithReason(ForwardSessionCloseReason::SessionTimeout); });
    if (!connection || !m_resolver || sessionEpoch == 0) {
        QTimer::singleShot(0, this, &ForwardTlsSession::close);
        return;
    }
    connect(connection, &transport::QtTlsFrameConnection::frameReceived,
            this, &ForwardTlsSession::receive);
    connect(connection, &transport::QtTlsFrameConnection::disconnected,
            this, [this] { closeWithReason(ForwardSessionCloseReason::TransportDisconnected); });
    connect(connection, &transport::QtTlsFrameConnection::writeCapacityAvailable,
            this, &ForwardTlsSession::pumpBundle);
    m_helloDeadline.start();
}

bool ForwardTlsSession::setIsolatedPartitionReceiver(IsolatedPartitionReceiver receiver)
{
    if (QThread::currentThread()!=thread() || m_stage!=Stage::Hello || !receiver) return false;
    m_isolatedPartitionReceiver=std::move(receiver);return true;
}

bool ForwardTlsSession::setPointAckPressure(std::function<bool(bool)> pressure)
{
    if (QThread::currentThread() != thread() || m_stage != Stage::Hello
        || !pressure || m_pointAckPressure) return false;
    m_pointAckPressure = std::move(pressure);
    return true;
}

bool ForwardTlsSession::setPointEvidenceConsumer(PointEvidenceConsumer consumer)
{
    if (QThread::currentThread() != thread() || m_stage != Stage::Hello || !consumer
        || m_pointEvidenceConsumer) return false;
    m_pointEvidenceConsumer = std::move(consumer);
    return true;
}

bool ForwardTlsSession::sendIsolatedPartitionReply(const PowerComm::ForwardWire::PartitionDataFrame &frame)
{
    using namespace PowerComm::ForwardWire;
    const auto *w=m_guard.welcome();const auto &id=frame.identity;
    if(QThread::currentThread()!=thread() || !w || m_stage==Stage::Closed || !m_isolatedPartitionReceiver
        || !w->negotiatedCapabilities.contains("partitionedPointStreamV1")
        || (frame.kind!=PartitionDataKind::SnapshotAck && frame.kind!=PartitionDataKind::DeltaAck
            && frame.kind!=PartitionDataKind::SyncBarrierAck && frame.kind!=PartitionDataKind::ResyncAck
            && frame.kind!=PartitionDataKind::SnapshotProgressAck)
        || (frame.kind==PartitionDataKind::SnapshotProgressAck && !w->negotiatedCapabilities.contains("pointSnapshotCompactV2"))
        || id.sessionEpoch!=w->sessionEpoch || id.instanceId!=w->instanceId
        || m_hello.appliedConfigRevision!=id.revisionId
        || !m_guard.allowsPointStream({id.projectId,id.nodeId,id.instanceId,id.revisionId,"partition-context"})) return false;
    const auto encoded=encodePartitionDataFrame(frame);
    return !encoded.isEmpty() && encoded.size()+4<=w->maxBatchBytes && sendTrusted(encoded);
}

bool ForwardTlsSession::matchingContext(const ForwardConfigContext &context) const
{
    const ForwardWelcome *active = m_guard.welcome();
    return active && context.nodeId == active->nodeId
        && context.instanceId == active->instanceId
        && context.sessionEpoch == active->sessionEpoch
        && active->expectedConfigRevisions.contains(context.projectId);
}

bool ForwardTlsSession::publicationRecoveryPending(QStringView projectId) const
{
    // Publication changes the stage of the entire session. Even after the
    // boundary ACK, Prepare must not hide the preview or interrupt its replay.
    if (!m_deferredPointAcks.isEmpty()) return true;
    for (const auto &receiver : m_pointReceivers)
        if (receiver->previewing()) return true;
    const auto *active = m_guard.welcome();
    return active && active->negotiatedCapabilities.contains("recoveryObservationBoundariesV1")
        && !m_observationBoundaryProjects.contains(projectId.toString());
}

bool ForwardTlsSession::canQuiescePublication() const
{
    for (const auto &receiver : m_pointReceivers)
        if (receiver->previewing()) return false;
    const auto *active = welcome();
    return active && active->negotiatedCapabilities.contains(QStringLiteral("publicationQuiesceV1"))
        && m_stage == Stage::Ready && m_quiesceRequest.isEmpty() && m_quiescedProject.isEmpty()
        && m_protocolPending.isEmpty() && m_releasePending.isEmpty() && m_journalQuery.isEmpty()
        && m_contextQuery.isEmpty() && m_controlPending.isEmpty() && m_derivedPending.isEmpty()
        && !m_stateQuery && m_anchorPending.isEmpty() && m_observationBoundaryPending.isEmpty()
        && m_deferredPointAcks.isEmpty();
}

bool ForwardTlsSession::publicationQuiescedFor(QStringView projectId, QStringView publicationId) const
{
    return !m_quiescedProject.isEmpty() && m_quiescedProject == projectId
        && m_quiescedPublication == publicationId;
}

bool ForwardTlsSession::requestPublicationQuiesce(QStringView projectId, QStringView publicationId)
{
    const auto *active = welcome();
    if (!active || !canQuiescePublication() || m_stage != Stage::Ready
        || !m_quiesceRequest.isEmpty() || !m_quiescedProject.isEmpty()
        || !m_protocolPending.isEmpty() || !m_releasePending.isEmpty() || !m_journalQuery.isEmpty()
        || !m_contextQuery.isEmpty() || !m_controlPending.isEmpty()
        || !m_derivedPending.isEmpty() || m_stateQuery || !m_anchorPending.isEmpty()
        || !m_observationBoundaryPending.isEmpty()
        || !active->expectedConfigRevisions.contains(projectId.toString())
        || active->expectedConfigRevisions.value(projectId.toString()) != m_hello.appliedConfigRevision
        || projectId.isEmpty() || publicationId.isEmpty()) return false;
    m_quiesceRequest = {{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "PublicationQuiesce"}, {"projectId", projectId.toString()},
        {"nodeId", active->nodeId}, {"instanceId", active->instanceId},
        {"sessionEpoch", QString::number(active->sessionEpoch)},
        {"configRevision", m_hello.appliedConfigRevision}, {"publicationId", publicationId.toString()}};
    if (!sendTrusted(QJsonDocument(m_quiesceRequest).toJson(QJsonDocument::Compact))) {
        m_quiesceRequest = {}; return false;
    }
    m_channelProbeTimer.stop(); m_channelProbes.clear();
    emit channelStatesUnavailable();
    m_quiesceDeadline.start();
    return true;
}

void ForwardTlsSession::finishPublicationQuiesce()
{
    if (!m_quiesceAcknowledged || m_quiesceRequest.isEmpty()
        || !m_anchorPending.isEmpty() || !m_observationBoundaryPending.isEmpty()) return;
    m_quiescedProject = m_quiesceRequest.value("projectId").toString();
    m_quiescedPublication = m_quiesceRequest.value("publicationId").toString();
    m_quiesceRequest = {};
    emit publicationQuiesced(m_quiescedProject, m_quiescedPublication);
}

bool ForwardTlsSession::sendPrepare(const PrepareForwardConfig &request)
{
    if (!m_deferredPointAcks.isEmpty()) return false;
    if (!m_protocolPending.isEmpty() || m_stateQuery || !m_anchorPending.isEmpty() || !m_observationBoundaryPending.isEmpty() || m_stage != Stage::Ready || !matchingContext(request.context)
        || m_guard.welcome()->expectedConfigRevisions.value(request.context.projectId)
               != request.expectedActualRevision
        || m_hello.appliedConfigRevision != request.expectedActualRevision) return false;
    if (publicationRecoveryPending(request.context.projectId)
        && !publicationQuiescedFor(request.context.projectId, request.context.publicationId)) return false;
    // Old Framework decoders accept at most 16 MiB even when the frame fits.
    if (request.projectModelJson.size() > 16 * 1024 * 1024
        && !m_guard.welcome()->negotiatedCapabilities.contains(QStringLiteral("largeSingleModelV1"))) return false;
    for (const QString &capability : request.requiredCapabilities)
        if (!m_hello.capabilities.contains(capability)
            || (knownOptionalForwardCapabilities().contains(capability)
                && !m_guard.welcome()->negotiatedCapabilities.contains(capability))) return false;
    const auto model=QJsonDocument::fromJson(request.projectModelJson).object();
    if(model.contains("scadaMmsAcquisitionV1")&&(!request.requiredCapabilities.contains("iec61850EngineeringV1")
        ||!m_guard.welcome()->negotiatedCapabilities.contains("iec61850EngineeringV1")))return false;
    if (model.contains("iec61850Resources")
        && (!m_guard.welcome()->negotiatedCapabilities.contains("iec61850ResourcesV1")
            || !m_guard.welcome()->negotiatedCapabilities.contains("iec61850DataV1")
            || !request.requiredCapabilities.contains("iec61850ResourcesV1")
            || !request.requiredCapabilities.contains("iec61850DataV1"))) return false;
    QByteArray payload;
    if (!ForwardConfigCodec::encodePrepare(request, &payload)
        || !sendTrusted(payload)) return false;
    m_pending = request.context;
    m_stage = Stage::Preparing;
    m_quiesceDeadline.stop();
    return true;
}

bool ForwardTlsSession::sendPrepareBundle(const PrepareForwardConfig &request,
                                         const PowerComm::ForwardWire::RuntimeBundle &bundle)
{
    using namespace PowerComm::ForwardWire;
    const auto *w = welcome();
    if (!w || m_stage != Stage::Ready || !m_protocolPending.isEmpty() || m_stateQuery
        || !m_deferredPointAcks.isEmpty() || !m_anchorPending.isEmpty() || !m_observationBoundaryPending.isEmpty()
        || !matchingContext(request.context) || !request.projectModelJson.isEmpty()
        || w->expectedConfigRevisions.value(request.context.projectId) != request.expectedActualRevision
        || m_hello.appliedConfigRevision != request.expectedActualRevision
        || !validateRuntimeBundleManifest(bundle.manifest)
        || bundle.blocks.size() != bundle.manifest.blocks.size()) return false;
    for (qsizetype i = 0; i < bundle.blocks.size(); ++i)
        if (bundle.blocks[i].size() != bundle.manifest.blocks[i].byteCount) return false;
    if (publicationRecoveryPending(request.context.projectId)
        && !publicationQuiescedFor(request.context.projectId, request.context.publicationId)) return false;
    for (const QString &cap : request.requiredCapabilities)
        if (!m_hello.capabilities.contains(cap)
            || (knownOptionalForwardCapabilities().contains(cap)
                && !w->negotiatedCapabilities.contains(cap))) return false;
    if(!bundle.manifest.iec104ControlInventory.isEmpty()
        && (!request.requiredCapabilities.contains("iec104ControlInventoryV1")
            || !w->negotiatedCapabilities.contains("iec104ControlInventoryV1"))) return false;
    if(runtimeBundleHasMms(bundle))
        for(const auto cap:{"iec61850BundleV1","iec61850ResourcesV1","iec61850DataV1"})
            if(!request.requiredCapabilities.contains(cap)||!w->negotiatedCapabilities.contains(cap))return false;
    RuntimeBundleMessage begin;
    begin.identity = {request.context.projectId, request.context.nodeId, request.context.instanceId,
        request.context.publicationId, request.context.configRevision, request.context.sessionEpoch,
        request.context.modelSha256};
    begin.manifest = bundle.manifest;
    begin.expectedActualRevision = request.expectedActualRevision;
    begin.initiatedBy = request.initiatedBy;
    begin.requiredCapabilities = request.requiredCapabilities;
    const auto payload = encodeRuntimeBundleMessage(begin);
    if (payload.isEmpty() || payload.size() + 4 > w->maxBatchBytes
        ) return false;
    // Check every eventual block before sending Begin, including both base64
    // expansion and the outer length prefix. No partial transfer starts if the
    // peer's negotiated frame budget cannot carry this artifact.
    for (qsizetype i=0; i<bundle.blocks.size(); ++i) {
        const auto bytes=runtimeBundleBlockFrameBytes(begin.identity,i,bundle.blocks[i].size());
        if (bytes<0 || bytes>w->maxBatchBytes) return false;
    }
    m_pending = request.context;
    m_bundleIdentity = begin.identity;
    m_sendingBundle = bundle;
    m_bundleBeginPayload = payload;
    m_bundleBeginSent = false;
    m_bundleAcknowledged.clear();
    m_nextBundleBlock = 0;
    m_bundleBeginAcknowledged = false;
    m_stage = Stage::Preparing;
    m_bundleDeadline.start(30000);
    pumpBundle();
    return m_stage == Stage::Preparing;
}

void ForwardTlsSession::pumpBundle()
{
    using namespace PowerComm::ForwardWire;
    if (m_stage != Stage::Preparing || !m_sendingBundle || !m_connection) return;
    if (!m_bundleBeginSent) {
        const auto outcome=trySendTrusted(m_bundleBeginPayload);
        if(outcome==transport::QtTlsFrameConnection::SendResult::Backpressure)return;
        if(outcome!=transport::QtTlsFrameConnection::SendResult::Sent){close();return;}
        m_bundleBeginPayload.clear();m_bundleBeginSent=true;
    }
    if (!m_bundleBeginAcknowledged) return;
    while (m_nextBundleBlock < m_sendingBundle->blocks.size()
           && m_nextBundleBlock - m_bundleAcknowledged.size() < 4) {
        RuntimeBundleMessage block;
        block.kind = RuntimeBundleMessageKind::Block;
        block.identity = m_bundleIdentity;
        block.blockIndex = m_nextBundleBlock;
        block.block = m_sendingBundle->blocks.at(m_nextBundleBlock);
        if (QCryptographicHash::hash(block.block, QCryptographicHash::Sha256).toHex()
            != m_sendingBundle->manifest.blocks.at(m_nextBundleBlock).sha256) { close(); return; }
        const auto payload = encodeRuntimeBundleMessage(block);
        const auto *w = welcome();
        if (!w || payload.isEmpty() || payload.size() + 4 > w->maxBatchBytes) { close(); return; }
        const auto outcome=trySendTrusted(payload);
        if(outcome==transport::QtTlsFrameConnection::SendResult::Backpressure)return;
        if(outcome!=transport::QtTlsFrameConnection::SendResult::Sent){close();return;}
        ++m_nextBundleBlock;
    }
}

bool ForwardTlsSession::receiveBundleAck(QByteArrayView payload)
{
    using namespace PowerComm::ForwardWire;
    const auto ack = decodeRuntimeBundleMessage(payload);
    if (!ack || ack->kind != RuntimeBundleMessageKind::Ack || !m_sendingBundle
        || m_stage != Stage::Preparing || !(ack->identity == m_bundleIdentity)) return false;
    if (ack->blockIndex == -1) {
        if (!m_bundleBeginSent || ack->ackSha256 != m_bundleIdentity.manifestSha256) return false;
        // A replayed acknowledgement must not keep an expired transfer alive.
        if (m_bundleBeginAcknowledged) return true;
        m_bundleBeginAcknowledged = true;
    } else {
        const auto i = ack->blockIndex;
        if (!m_bundleBeginAcknowledged || i >= m_nextBundleBlock
            || ack->ackSha256 != m_sendingBundle->manifest.blocks.at(i).sha256) return false;
        if (m_bundleAcknowledged.contains(i)) return true;
        m_bundleAcknowledged.insert(i);
    }
    m_bundleDeadline.start(30000);
    pumpBundle();
    if (m_sendingBundle && m_bundleAcknowledged.size() == m_sendingBundle->blocks.size())
        m_bundleDeadline.start(120000);
    return true;
}

bool ForwardTlsSession::sendActivate(const ForwardConfigContext &context)
{
    if (m_stage != Stage::Prepared || !matchingContext(context)
        || !sameContext(context, m_pending))
        return false;
    QByteArray payload;
    if (!ForwardConfigCodec::encodeActivate(context, &payload)
        || !sendTrusted(payload)) return false;
    m_stage = Stage::Activating;
    m_channelProbeTimer.stop();m_channelProbes.clear();
    emit channelStatesUnavailable();
    return true;
}

bool ForwardTlsSession::queryConfigState(const ConfigStateQuery &query)
{
    return beginConfigStateQuery(query, false);
}

bool ForwardTlsSession::queryConfigurationApplied(const ConfigStateQuery &query)
{
    return beginConfigStateQuery(query, true);
}

bool ForwardTlsSession::beginConfigStateQuery(const ConfigStateQuery &query, bool configurationProof)
{
    const auto *active = welcome();
    if (publicationQuiesceActive() || !m_protocolPending.isEmpty() || m_stage != Stage::Ready
        || (!configurationProof && (!m_anchorPending.isEmpty() || !m_observationBoundaryPending.isEmpty())) || m_stateQuery || !active
        || !m_hello.capabilities.contains(QStringLiteral("configStateQuery"))
        || query.nodeId != active->nodeId || query.instanceId != active->instanceId
        || query.sessionEpoch != active->sessionEpoch
        || !active->expectedConfigRevisions.contains(query.projectId)) return false;
    if (configurationProof && (!active->negotiatedCapabilities.contains("pointDependencyIsolationV1")
        || active->expectedConfigRevisions.value(query.projectId).isEmpty()
        || reportedActualRevision() != active->expectedConfigRevisions.value(query.projectId))) return false;
    if(!configurationProof&&active->negotiatedCapabilities.contains("recoveryObservationBoundariesV1")&&!m_controlBindings.value(query.projectId).isEmpty()&&!m_observationBoundaryProjects.contains(query.projectId)
        &&!active->expectedConfigRevisions.value(query.projectId).isEmpty()&&reportedActualRevision()==active->expectedConfigRevisions.value(query.projectId))return false;
    QByteArray payload;
    if (!ConfigStateCodec::encodeQuery(query, &payload) || !sendTrusted(payload)) return false;
    // Reconciliation retains its original read-only fence. Configuration proof
    // is independent of live/recovery input; no input ACK or readiness is implied.
    m_stateQuery = query;
    m_configurationProofQuery = configurationProof;
    if (!configurationProof) {
        m_channelProbeTimer.stop();m_channelProbes.clear();
        emit channelStatesUnavailable();
    }
    return true;
}

bool ForwardTlsSession::releaseConfigStateRead(const ConfigStateQuery &query)
{
    const auto *w=welcome();
    if(m_stage!=Stage::Ready||!m_stateQuery||!m_stateReplyReceived||!w
        ||!ConfigStateCodec::matches(*m_stateQuery,query)
        ||w->expectedConfigRevisions.value(query.projectId)!=reportedActualRevision())return false;
    m_stateQuery.reset();m_stateReplyReceived=false;
    if (!m_configurationProofQuery) m_channelProbeTimer.start();
    m_configurationProofQuery=false;return true;
}

bool ForwardTlsSession::protocolContextCurrent(const QJsonObject &q) const {
    const auto *w=welcome();if(publicationQuiesceActive()||!PowerComm::ControlWire::validContextQuery(q)||m_stage!=Stage::Ready||m_stateQuery||!w
        ||!w->negotiatedCapabilities.contains("controlContextV1")||q["nodeId"]!=QJsonValue(w->nodeId)||q["instanceId"]!=QJsonValue(w->instanceId)
        ||q["sessionEpoch"]!=QJsonValue(QString::number(w->sessionEpoch)))return false;
    const auto project=q["projectId"].toString();const auto revision=q["configRevision"].toString();
    if(w->expectedConfigRevisions.value(project)!=revision||reportedActualRevision()!=revision)return false;
    const auto bindings=m_controlBindings.constFind(project);if(bindings==m_controlBindings.cend())return false;
    const auto binding=bindings->constFind(q["pointId"].toString());
    if(binding==bindings->cend()||binding->bindingId!=q["bindingId"].toString()||binding->channelId!=q["channelId"].toString()||binding->sourceProtocol!="iec104")return false;
    const auto view=pointView(project);if(pointDisplayOnly(project)||!view||view.availability()!=realtime::PartitionAvailability::Current
        ||view.sessionEpoch()!=w->sessionEpoch||view.identity().configRevision!=revision)return false;
    const auto point=view.point(q["pointId"].toString());
    return point&&point->bindingId==binding->bindingId&&QString::number(point->sourceGeneration)==q["sourceGeneration"].toString()
        &&point->quality.validity==realtime::Validity::Good&&point->quality.freshness==realtime::Freshness::Fresh&&!point->quality.test&&!point->quality.substituted;
}
bool ForwardTlsSession::queryProtocolControlContext(const QJsonObject &query){
    if(QThread::currentThread()!=thread()||!m_contextQuery.isEmpty()||!m_protocolPending.isEmpty()||!protocolContextCurrent(query))return false;
    if(!sendTrusted(QJsonDocument(query).toJson(QJsonDocument::Compact)))return false;
    m_protocolContext={};m_protocolContextElapsed.invalidate();
    m_contextQuery=query;m_contextElapsed.start();const auto id=query["requestId"];
    QTimer::singleShot(1500,this,[this,id]{if(!m_contextQuery.isEmpty()&&m_contextQuery.value("requestId")==id)closeWithReason(ForwardSessionCloseReason::SessionTimeout);});
    return true;
}

#include "ForwardControlRecoverySession.inc"

bool ForwardTlsSession::sendProtocolControl(const QJsonObject &request){
    if(QThread::currentThread()!=thread()||!welcome()||!welcome()->negotiatedCapabilities.contains("controlProtocolV1")
        ||!m_protocolPending.isEmpty()||!m_controlPending.isEmpty()||!m_protocolContextElapsed.isValid()||m_protocolContextElapsed.elapsed()>=1500)return false;
    const auto execution=PowerComm::ControlWire::requestExecution(request,false,
        welcome()->negotiatedCapabilities.contains("controlManagedDirectV1"));if(!execution)return false;
    // Both hosts must explicitly negotiate the narrow v2 capability; it
    // cannot be inferred from the v1 control path.
    if(execution->command["schemaVersion"]==QJsonValue(2)
        &&!welcome()->negotiatedCapabilities.contains("controlTypedDeviceV2"))return false;
    auto query=m_protocolContext;query.remove("available");query.remove("channelGeneration");query["messageType"]="ProtocolControlContextQuery";
    const auto &e=*execution;const auto t=e.command["target"].toObject();
    if(e.command["idempotencyKey"].toString().startsWith("s.")&&!welcome()->negotiatedCapabilities.contains("controlProtocolSceneV1"))return false;
    if(e.command["actor"].toObject()["subjectType"]==QJsonValue("system")&&!welcome()->negotiatedCapabilities.contains("controlAutomaticProtocolV1"))return false;
    if(t.contains("feedback")&&!welcome()->negotiatedCapabilities.contains("controlProtocolFeedbackV1"))return false;
    if(!protocolContextCurrent(query)||m_protocolContext["available"]!=QJsonValue(true)||m_protocolContext["channelGeneration"]!=request["channelGeneration"]
        ||query["projectId"]!=request["projectId"]||query["nodeId"]!=request["nodeId"]||query["instanceId"]!=request["instanceId"]||query["sessionEpoch"]!=request["sessionEpoch"]
        ||query["configRevision"]!=QJsonValue(e.configRevision)||query["channelId"]!=QJsonValue(e.channelId)||query["pointId"]!=t["pointId"]
        ||query["bindingId"]!=QJsonValue(e.bindingId)||query["sourceGeneration"]!=QJsonValue(e.sourceGeneration)||query["commonAddress"]!=QJsonValue(e.commonAddress))return false;
    const auto now=QDateTime::currentDateTimeUtc();if(e.deadline<=now||e.deadline>now.addSecs(300))return false;
    m_protocolContext={};m_protocolContextElapsed.invalidate();
    if(!sendTrusted(QJsonDocument(request).toJson(QJsonDocument::Compact)))return false;
    m_protocolPending=request;m_protocolQuery=query;m_protocolCheck={};m_protocolPhase=e.managedDirect()?"execute":"select";m_protocolDenied=false;m_protocolSelectNonce.clear();
    const auto serial=++m_protocolSerial;
    QTimer::singleShot(int(now.msecsTo(e.deadline)),this,[this,serial]{if(!m_protocolPending.isEmpty()&&m_protocolSerial==serial)closeWithReason(ForwardSessionCloseReason::SessionTimeout);});
    return true;
}
bool ForwardTlsSession::sendProtocolControlAuthorization(const QJsonObject &result){
    if(QThread::currentThread()!=thread()||m_stage!=Stage::Ready||m_stateQuery||m_protocolPending.isEmpty()||m_protocolCheck.isEmpty()
        ||!m_protocolCheckElapsed.isValid()||m_protocolCheckElapsed.elapsed()>=1500||!protocolContextCurrent(m_protocolQuery))return false;
    auto echo=result;echo.remove("authorized");echo.remove("grantUntil");echo["messageType"]="ProtocolControlAuthorizationCheck";
    if(result.size()!=13||result["messageType"]!=QJsonValue("ProtocolControlAuthorizationResult")||!result["authorized"].isBool()||echo!=m_protocolCheck)return false;
    const auto deadline=QDateTime::fromString(m_protocolPending["command"].toObject()["deadline"].toString(),Qt::ISODateWithMs);
    if(result["authorized"].toBool()? !PowerComm::ControlWire::granted(result,m_protocolCheck,QDateTime::currentDateTimeUtc(),deadline):result["grantUntil"]!=QJsonValue(""))return false;
    if(!sendTrusted(QJsonDocument(result).toJson(QJsonDocument::Compact)))return false;
    if(!result["authorized"].toBool())m_protocolDenied=true;
    if(m_protocolPhase=="select"){m_protocolSelectNonce=m_protocolCheck["requestId"].toString();m_protocolPhase="execute";}else m_protocolPhase="done";
    m_protocolCheck={};m_protocolCheckElapsed.invalidate();return true;
}

bool ForwardTlsSession::sendDerivedPoint(const QJsonObject &request) {
    const auto *w=welcome();const auto project=request["projectId"].toString(),route=request["routeId"].toString();
    if(QThread::currentThread()!=thread()||publicationQuiesceActive()||m_stage!=Stage::Ready||m_stateQuery||!w
        ||pointDisplayOnly(project)||!w->negotiatedCapabilities.contains("derivedPointInputV1")||!PowerComm::ForwardWire::validDerivedPointInput(request)
        ||m_derivedPending.contains(route)||m_derivedPending.size()>=128
        ||request["nodeId"]!=QJsonValue(w->nodeId)||request["instanceId"]!=QJsonValue(w->instanceId)
        ||request["sessionEpoch"]!=QJsonValue(QString::number(w->sessionEpoch))
        ||w->expectedConfigRevisions.value(project)!=request["configRevision"].toString()
        ||reportedActualRevision()!=request["configRevision"].toString())return false;
    if(!sendTrusted(QJsonDocument(request).toJson(QJsonDocument::Compact)))return false;
    m_derivedPending.insert(route,request);const auto execution=request["executionId"],sequence=request["sequence"];
    QTimer::singleShot(750,this,[this,route,execution,sequence]{const auto current=m_derivedPending.constFind(route);
        if(current!=m_derivedPending.cend()&&current->value("executionId")==execution&&current->value("sequence")==sequence){
            const auto failed=PowerComm::ForwardWire::derivedPointInputResult(*current,"rejected","DERIVED_RECEIPT_TIMEOUT");
            m_derivedPending.erase(current);emit derivedPointResultReceived(failed);
        }});return true;
}

bool ForwardTlsSession::sendControl(const QJsonObject &request)
{
    const auto *active = welcome();
    const auto id = request.value("commandId").toString();
    const auto project = request.value("projectId").toString();
    if (publicationQuiesceActive() || m_stage != Stage::Ready || m_stateQuery || !m_protocolPending.isEmpty() || !active || id.isEmpty()
        || m_controlPending.size() >= 16 || m_controlPending.contains(id)
        || !active->negotiatedCapabilities.contains("controlSimulationV1")
        || request.value("nodeId").toString() != active->nodeId
        || request.value("instanceId").toString() != active->instanceId
        || request.value("sessionEpoch").toString() != QString::number(active->sessionEpoch)
        || !active->expectedConfigRevisions.contains(project) || pointDisplayOnly(project)) return false;
    const auto payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
    if (payload.size() > 32 * 1024 || !sendTrusted(payload)) return false;
    m_controlPending.insert(id, project);
    m_controlHashes.insert(id, request.value("command").toObject().value("requestSha256").toString());
    return true;
}

bool ForwardTlsSession::sendControlAuthorization(const QJsonObject &result)
{
    const auto *active=welcome();const auto id=result.value("commandId").toString();
    if(!active || m_stage!=Stage::Ready || !m_controlPending.contains(id)
        || result.value("projectId").toString()!=m_controlPending.value(id)
        || result.value("requestSha256").toString()!=m_controlHashes.value(id)
        || result.value("sessionEpoch").toString()!=QString::number(active->sessionEpoch))return false;
    return sendTrusted(QJsonDocument(result).toJson(QJsonDocument::Compact));
}

bool ForwardTlsSession::pointDisplayOnly(QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return true;
    const auto receiver = m_pointReceivers.value(projectId.toString());
    return receiver && receiver->displayOnly();
}

realtime::PointPartitionView ForwardTlsSession::handoffPreview(QStringView projectId) const
{
    if (QThread::currentThread() != thread() || m_stage != Stage::Ready || m_quiesceAcknowledged) return {};
    const auto project = projectId.toString();
    const auto receiver = m_pointReceivers.value(project);
    if (!receiver || !receiver->previewing()) return {};
    const auto view = receiver->previewView();
    // A socket or read callback may run before an overdue timeout event.
    // Preserve a stale view so readers cannot fall back to an older current value.
    const auto *deadline = m_displayTransfers.value(project);
    const auto held = m_deferredPointAcks.constFind(project);
    return deadline && deadline->remainingTime() > 0
        && (held == m_deferredPointAcks.cend() || !held->deadline.hasExpired())
        ? view : view.asStale();
}

realtime::PointPartitionView ForwardTlsSession::pointView(QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return {};
    const auto receiver = m_pointReceivers.value(projectId.toString());
    return receiver ? receiver->readView() : realtime::PointPartitionView{};
}

std::shared_ptr<const realtime::PointPartitionSnapshot>
ForwardTlsSession::pointSnapshot(QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return nullptr;
    const auto receiver = m_pointReceivers.value(projectId.toString());
    return receiver ? receiver->readSnapshot() : nullptr;
}

QByteArray ForwardTlsSession::receivedPointAck(const QString &projectId) const
{
    const auto snapshot = pointView(projectId);
    const ForwardWelcome *active = m_guard.welcome();
    if (!snapshot || !active
        || snapshot.availability() != realtime::PartitionAvailability::Current
        || snapshot.sessionEpoch() != active->sessionEpoch)
        return {};
    DataAck ack;
    ack.identity = {snapshot.identity().projectId, snapshot.identity().nodeId,
                    snapshot.identity().instanceId,
                    snapshot.identity().configRevision,
                    snapshot.identity().streamId};
    ack.streamKind = AckStreamKind::Point;
    ack.sessionEpoch = active->sessionEpoch;
    ack.nextSequence = snapshot.nextSequence();
    ack.level = DataAckLevel::Received;
    QByteArray encoded;
    if (!m_guard.allowsPointStream(ack.identity) || !DataAckCodec::encode(ack, &encoded)) return {};
    return encoded;
}

QTimer *ForwardTlsSession::displayDeadline(const QString &projectId)
{
    if (auto *existing = m_displayTransfers.value(projectId)) return existing;
    auto *timer = new QTimer(this);
    timer->setObjectName(QStringLiteral("recoveryDisplayTransferDeadline"));
    timer->setSingleShot(true);
    timer->setTimerType(Qt::PreciseTimer);
    connect(timer, &QTimer::timeout, this, [this] {
        closeWithReason(ForwardSessionCloseReason::SessionTimeout);
    });
    m_displayTransfers.insert(projectId, timer);
    return timer;
}

bool ForwardTlsSession::sendReceivedPointAck(const QString &projectId, bool mayDefer)
{
    const auto encoded = receivedPointAck(projectId);
    if (encoded.isEmpty()) return false;
    const auto previous = m_deferredPointAcks.constFind(projectId);
    if (previous != m_deferredPointAcks.cend()) return previous->encoded == encoded;
    if (!mayDefer || m_stage != Stage::Ready || publicationQuiesceActive()
        || !m_pointAckPressure || !m_pointAckPressure(false)) return sendTrusted(encoded);

    // The sender waits for this one received watermark before sending another
    // point batch. Keep the socket available for raw receipts, events and probes.
    const auto view = pointView(projectId);
    if (!view) return false;
    const auto receiver = m_pointReceivers.value(projectId);
    const auto *active = m_guard.welcome();
    const bool request = receiver && active && m_observationBoundaryProjects.contains(projectId)
        && receiver->allowDeferredPreview(*active);
    m_deferredPointAcks.insert(projectId, {encoded, view.nextSequence(), QDeadlineTimer(8000), request});
    if (request) {
        // TLS orders this notice ahead of the real ACK. No point data or
        // confirmation is sent here. Reserve one deadline even on cold start.
        displayDeadline(projectId);
        const auto &id = view.identity();
        const QJsonObject notice{{"protocolVersion", "1"}, {"schemaVersion", 1},
            {"messageType", "PointAckDeferred"}, {"projectId", projectId}, {"nodeId", id.nodeId},
            {"instanceId", id.instanceId}, {"configRevision", id.configRevision},
            {"streamId", id.streamId}, {"sessionEpoch", QString::number(view.sessionEpoch())},
            {"nextSequence", QString::number(view.nextSequence())}};
        if (!sendTrusted(QJsonDocument(notice).toJson(QJsonDocument::Compact))) return false;
    }
    ++m_pointAckDeferrals;
    if (!m_pointAckTimer.isActive()) m_pointAckTimer.start();
    return true;
}

void ForwardTlsSession::resumePointAcks()
{
    if (m_stage == Stage::Closed || m_deferredPointAcks.isEmpty()) return;
    for (const auto &pending : std::as_const(m_deferredPointAcks)) {
        if (pending.deadline.hasExpired()) {
            closeWithReason(ForwardSessionCloseReason::SessionTimeout);
            return;
        }
    }
    if (m_pointAckPressure(true)) return;
    m_pointAckTimer.stop();
    const auto pending = std::exchange(m_deferredPointAcks, {});
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        const auto receiver = m_pointReceivers.value(it.key());
        const auto *preview = receiver ? receiver->m_preview.get() : nullptr;
        qInfo() << "POINT_ACK_RELEASE" << "at_ms" << QDateTime::currentMSecsSinceEpoch()
                << "held_ms" << 8000 - it->deadline.remainingTime()
                << "requested" << it->previewRequested
                << "preview_batches" << (preview ? preview->batches : 0)
                << "preview_updates" << (preview ? preview->updates : 0);
        // Rebuild from the current, authorized stream. An exact match binds
        // the revision, node, instance, epoch and sequence to the original ACK.
        if (m_stage != Stage::Ready || receivedPointAck(it.key()) != it->encoded
            || !sendTrusted(it->encoded)) {
            closeWithReason(ForwardSessionCloseReason::CenterProcessingFailed);
            return;
        }
    }
}

bool ForwardTlsSession::completeEventInput(QString checkpointId, quint64 nextSequence)
{
    if (!m_eventPending || !m_guard.welcome() || m_stage == Stage::Closed
        || nextSequence != m_eventPending->nextSequence) return false;
    auto ack = *m_eventPending;
    ack.checkpointId = std::move(checkpointId);
    ack.level = DataAckLevel::LocallyPersisted;
    QByteArray encoded;
    if (!DataAckCodec::encode(ack, &encoded) || !sendTrusted(encoded)) return false;
    m_eventPending.reset();
    return true;
}

bool ForwardTlsSession::completeRecoveryObservationInput(QString checkpointId,quint64 nextSequence){
    namespace R=PowerComm::ForwardWire::Recovery;
    const bool acceptsRaw=m_stage==Stage::Ready||m_stage==Stage::Preparing
        ||m_stage==Stage::Prepared||m_stage==Stage::Activating;
    if(!acceptsRaw||m_observationPending.isEmpty()||!m_guard.welcome())return false;
    qsizetype through=-1;
    for(qsizetype i=0;i<m_observationPending.size();++i)
        if(m_observationPending[i].ack["nextSequence"]==QJsonValue(QString::number(nextSequence))){through=i;break;}
    if(through<0)return false;
    auto ack=m_observationPending[through].ack;ack["checkpointId"]=checkpointId;
    if(!R::ack(ack)||!m_connection||!sendTrusted(R::encode(ack)))return false;
    const auto project=ack["projectId"].toString();
    if(ack["schemaVersion"]==QJsonValue(2))m_observationCommitted[project]={ack["streamId"].toString(),m_observationPending[through].context,nextSequence};
    for(qsizetype i=0;i<=through;++i)m_observationPendingBytes-=m_observationPending.takeFirst().bytes;
    releaseAlarmAnchor(project);return true;
}
bool ForwardTlsSession::deferRecoveryObservationInput(QStringView streamId){
    namespace R=PowerComm::ForwardWire::Recovery;
    const bool accepts=m_stage==Stage::Ready||m_stage==Stage::Preparing||m_stage==Stage::Prepared||m_stage==Stage::Activating;
    if(m_observationDeferred.size()>=R::MaximumDeferredStreams){emit recoveryObservationWindowOverflow();return false;}
    if(!accepts||!m_connection||m_observationPending.isEmpty()
        ||m_observationPending.first().ack["streamId"]!=QJsonValue(streamId.toString()))return false;
    const auto &last=m_observationPending.last();const auto notice=R::deferred(last.ack);
    if(!R::validDeferred(notice)||!sendTrusted(R::encode(notice)))return false;
    m_observationDeferred.insert(streamId.toString(),{last.ack,last.context,last.ack["nextSequence"].toString().toULongLong(),
        R::MaximumInFlightFrames-m_observationPending.size(),R::MaximumInFlightBytes-m_observationPendingBytes});
    m_observationPending.clear();m_observationPendingBytes=0;return true;
}
void ForwardTlsSession::releaseAlarmAnchor(QStringView projectId){
    const auto pending=m_anchorPending.constFind(projectId.toString());
    if(m_stage!=Stage::Ready||pending==m_anchorPending.cend()||m_anchorReleased.contains(projectId.toString()))return;
    const auto anchor=*pending;
    if(anchor.observationCursor){
        const auto &cursor=*anchor.observationCursor;const auto prefix=m_observationCommitted.constFind(projectId.toString());
        if(prefix==m_observationCommitted.cend()||prefix->streamId!=cursor["streamId"].toString()
            ||prefix->context!=cursor["context"].toObject()||prefix->nextSequence<cursor["nextSequence"].toString().toULongLong())return;
    }
    const auto snapshot=pointSnapshot(projectId);
    if(!snapshot||!AlarmRecoveryAnchorCodec::matchesSnapshot(anchor,*snapshot,m_snapshotHashes.value(projectId.toString()))){close();return;}
    m_anchorReleased.insert(projectId.toString());emit alarmAnchorReceived(anchor,snapshot);
}
void ForwardTlsSession::releaseObservationBoundary(){
    if(m_stage==Stage::Ready&&!m_observationBoundaryPending.isEmpty()&&!m_observationBoundaryReleased
        &&m_anchorProjects.contains(m_observationBoundaryPending["projectId"].toString())){
        m_observationBoundaryReleased=true;const auto boundary=m_observationBoundaryPending;emit recoveryObservationBoundaryReceived(boundary);
    }
}
bool ForwardTlsSession::completeRecoveryObservationBoundary(QStringView id){
    if(m_stage!=Stage::Ready||!m_observationBoundaryReleased||m_observationBoundaryPending.isEmpty()||m_observationBoundaryPending["boundaryId"]!=QJsonValue(id.toString()))return false;
    const auto b=m_observationBoundaryPending;const auto snapshot=pointSnapshot(b["projectId"].toString());
    if(!snapshot||snapshot->nextSequence!=1||snapshot->snapshotId!=b["snapshotId"].toString()||snapshot->availability!=realtime::PartitionAvailability::Current)return false;
    QJsonObject ack;for(const auto k:{"protocolVersion","schemaVersion","boundaryId","anchorId","projectId","nodeId","instanceId","configRevision","sessionEpoch"})ack[k]=b[k];
    ack["messageType"]="RecoveryObservationBoundaryAck";ack["status"]="locallyPersisted";
    if(!m_connection||!sendTrusted(PowerComm::ForwardWire::Recovery::encode(ack)))return false;
    m_observationBoundaryProjects.insert(b["projectId"].toString());m_observationBoundaryPending={};m_observationBoundaryReleased=false;finishPublicationQuiesce();return true;
}

bool ForwardTlsSession::withNodeTrust(const std::function<void()> &action)
{
    if (m_stage == Stage::Closed || !action) return false;
    bool allowed = false;
    try {
        if (m_nodeTrustGuard) allowed = m_nodeTrustGuard(action);
        else { action(); allowed = true; }
    } catch (...) { allowed = false; }
    if (!allowed) closeWithReason(ForwardSessionCloseReason::CenterRevoked);
    return allowed;
}

transport::QtTlsFrameConnection::SendResult ForwardTlsSession::trySendTrusted(QByteArrayView payload)
{
    auto result=transport::QtTlsFrameConnection::SendResult::Invalid;
    withNodeTrust([&] { if (m_connection) result=m_connection->trySend(payload); });
    return result;
}

bool ForwardTlsSession::sendTrusted(QByteArrayView payload)
{
    bool sent=false;
    withNodeTrust([&] { if (m_connection) sent=m_connection->send(payload); });
    return sent;
}

void ForwardTlsSession::receive(const QByteArray &payload)
{
    if (m_stage == Stage::Closed) return;
    std::optional<TrustedForwardPeer> peer;
    if (m_stage == Stage::Hello) {
        try { peer=m_resolver(m_connection->peerCertificateSha256()); }
        catch (...) { close(); return; }
        if (!peer) { close(); return; }
        m_nodeTrustGuard=peer->nodeTrustGuard;
        if (m_nodeTrustGuard) m_nodeTrustTimer.start();
    }
    // Serializes the bounded frame handoff with the local mutation fence.
    withNodeTrust([&] { receiveAuthorized(payload,peer); });
}

void ForwardTlsSession::receiveAuthorized(const QByteArray &payload,
    const std::optional<TrustedForwardPeer> &peer)
{
    if (m_stage == Stage::Hello) {
        m_lastMessageType = QStringLiteral("ForwardHello");
        ForwardHello hello;
        if (!ForwardHelloCodec::decode(payload, &hello)) {
            close();
            return;
        }
        auto optional=peer?peer->supportedOptionalCapabilities:QSet<QString>{};
        QHash<QString,QSet<QString>> trustedChannels=peer?peer->publishedChannelBindings:QHash<QString,QSet<QString>>{};
        if(peer&&optional.contains("channelStateV1")){
            for(auto project=peer->publishedPointBindings.cbegin();project!=peer->publishedPointBindings.cend();++project){
                auto &channels=trustedChannels[project.key()];
                for(const auto &binding:project.value()){
                    if(binding.sourceProtocol=="iec104"||binding.sourceProtocol=="iec61850")channels.insert(binding.channelId);
                    if(channels.size()>PowerComm::ForwardWire::MaximumChannelStates)break;
                }
            }
            qsizetype total=0;
            for(const auto &channels:trustedChannels){total+=channels.size();if(total>PowerComm::ForwardWire::MaximumChannelStates){optional.remove("channelStateV1");break;}}
        }
        if(peer&&peer->supportedOptionalCapabilities.contains("recoveryObservationsV1")
            &&!hello.capabilities.contains("recoveryObservationTransportV2")){
            qWarning()<<"RECOVERY_OBSERVATION_TRANSPORT_V2_REQUIRED";closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;
        }
        if (!peer || !m_guard.open(
                hello, peer->registration.machineIdentityId, peer->registration,
                peer->requiredCapabilities, peer->requiredValueKinds,
                peer->requiredSourceProtocols, peer->trustedConfigRevisions,
                m_sessionEpoch, optional)) {
            close();
            return;
        }
        QByteArray welcomePayload;
        if (!ForwardWelcomeCodec::encode(*m_guard.welcome(), &welcomePayload)
            || !sendTrusted(welcomePayload)) {
            close();
            return;
        }
        m_hello = std::move(hello);
        m_controlBindings=peer->publishedPointBindings;
        if(m_guard.welcome()->negotiatedCapabilities.contains("channelStateV1"))
            for(auto project=trustedChannels.cbegin();project!=trustedChannels.cend();++project){
                if(!project.value().isEmpty())m_channelBindings.insert(project.key(),project.value());
            }
        for (auto it = peer->publishedPointBindings.cbegin();
             it != peer->publishedPointBindings.cend(); ++it) {
            if (m_guard.welcome()->expectedConfigRevisions.value(it.key()).isEmpty()
                || it.value().size() > realtime::PointPartitionStore::MaximumPoints
                || !peer->pointPartitions.value(it.key())) {
                close();
                return;
            }
            for (const auto &binding:it.value()) {
                if (binding.sourceProtocol=="iec61850" && !m_guard.welcome()->negotiatedCapabilities.contains("iec61850DataV1")) {
                    close();return;
                }
            }
            m_pointReceivers.insert(it.key(),
                std::make_shared<PointStreamReceiver>(
                    it.value(), peer->pointPartitions.value(it.key())));
        }
        m_helloDeadline.stop();
        m_connection->setReceiveLimit(PointUpdateBatchCodec::MaximumPayloadBytes);
        m_stage = Stage::Ready;
        if (m_guard.welcome()->negotiatedCapabilities.contains(QStringLiteral("pointAckPreviewV1")))
            qInfo() << "POINT_ACK_PREVIEW_NEGOTIATED";
        if(m_guard.welcome()->negotiatedCapabilities.contains("channelStateV1")){m_channelProbeTimer.start();QTimer::singleShot(0,this,&ForwardTlsSession::probeChannelStates);}
        emit admitted();
        return;
    }
    if (payload.size() > PointUpdateBatchCodec::MaximumPayloadBytes) {
        close();
        return;
    }
    if (payload.startsWith("PDP1")) {
        if (m_quiesceAcknowledged || !m_isolatedPartitionReceiver || !m_guard.welcome()
            || !m_guard.welcome()->negotiatedCapabilities.contains("partitionedPointStreamV1")
            || !m_isolatedPartitionReceiver(PartitionFrameSessionSnapshot(m_guard),payload)) close();
        return;
    }
    const wire::ParsedFrame frame(payload);
    const QJsonObject object = frame.document.object();
    const QString type = object.value(QStringLiteral("messageType")).toString();
    m_lastMessageType = PowerComm::ForwardWire::identifier(type)
        ? type : QStringLiteral("invalid");
    if (type == QStringLiteral("PublicationQuiesceAck")) {
        if (m_stage != Stage::Ready || m_quiesceRequest.isEmpty() || m_quiesceAcknowledged) {
            closeWithReason(ForwardSessionCloseReason::ProtocolRejected); return;
        }
        auto expected = m_quiesceRequest; expected["messageType"] = "PublicationQuiesceAck";
        if (object != expected) { closeWithReason(ForwardSessionCloseReason::ProtocolRejected); return; }
        m_quiesceAcknowledged = true;
        // Forward has stopped all point delivery. Configuration exchange can
        // continue, but a display-only view can no longer be current.
        for (auto timer : std::as_const(m_displayTransfers)) timer->stop();
        for (auto it = m_pointReceivers.cbegin(); it != m_pointReceivers.cend(); ++it) {
            if (!it.value()->displayOnly()) continue;
            it.value()->disconnect();
            emit pointStateChanged(it.key());
            if (m_stage == Stage::Closed) return;
        }
        finishPublicationQuiesce();
        return;
    }
    // The peer's acknowledgement follows every old-data frame on this TLS
    // stream. Accepting another one would invalidate the handoff fence.
    if (m_quiesceAcknowledged && (type == QStringLiteral("RecoveryObservationBatch")
        || type == QStringLiteral("RecoveryObservationBoundary") || type == QStringLiteral("AlarmRecoveryAnchor")
        || type == QStringLiteral("EventBatch") || type == QStringLiteral("BeginPointSnapshot")
        || type == QStringLiteral("PointSnapshotChunk") || type == QStringLiteral("PointSnapshotCursor")
        || type == QStringLiteral("EndPointSnapshot") || type == QStringLiteral("PointUpdateBatch")
        || type == QStringLiteral("PointDependencyEvidenceBatch"))) {
        closeWithReason(ForwardSessionCloseReason::ProtocolRejected); return;
    }
    if (type == QStringLiteral("PointPreviewBatch")) {
        const auto project = object["projectId"].toString();
        const auto receiver = m_pointReceivers.value(project);
        auto *timeout = m_displayTransfers.value(project);
        // Either ACK may cross an in-flight preview. After the business
        // stream catches up, only a fresh deferral may open another window.
        if (m_stage != Stage::Ready || !m_quiesceRequest.isEmpty() || m_quiesceAcknowledged
            || !receiver || !timeout || (m_observationBoundaryPending.value("projectId") != QJsonValue(project)
                && !m_observationBoundaryProjects.contains(project))) {
            close(); return;
        }
        const bool starting = !receiver->previewing();
        const auto held = m_deferredPointAcks.constFind(project);
        if ((!starting && timeout->remainingTime() <= 0)
            || (held != m_deferredPointAcks.cend() && held->deadline.hasExpired())) {
            closeWithReason(ForwardSessionCloseReason::SessionTimeout); return;
        }
        realtime::PointPartitionBatch batch;
        if (!receiver->applyPreview(frame, m_guard, &batch)) { close(); return; }
        if (starting) timeout->start(30000);
        emit pointPreviewApplied(batch);
        return;
    }
    if (type == QStringLiteral("RuntimeBundleAck")) {
        if (!receiveBundleAck(payload)) close();
        return;
    }
    if(type=="DerivedPointInputResult"){
        const auto route=object["routeId"].toString();const auto pending=m_derivedPending.constFind(route);
        if(!PowerComm::ForwardWire::validDerivedPointInputResult(object)||pending==m_derivedPending.cend()) {close();return;}
        for(const auto key:{"protocolVersion","schemaVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","routeId","pointId","executionId","sequence"})
            if(object[key]!=pending->value(key)){close();return;}
        m_derivedPending.erase(pending);emit derivedPointResultReceived(object);return;
    }
    if(type=="RecoveryObservationBoundary"){
        namespace R=PowerComm::ForwardWire::Recovery;const auto w=m_guard.welcome();const auto project=object["projectId"].toString();
        if (pointDisplayOnly(project)) { close(); return; }
        const auto snapshot=pointSnapshot(project);const auto anchor=m_observationAnchors.constFind(project);
        if(m_stage!=Stage::Ready||!w||!w->negotiatedCapabilities.contains("recoveryObservationBoundariesV1")||!R::boundary(object)||!m_observationBoundaryPending.isEmpty()||m_observationBoundaryProjects.contains(project)
            ||object["sessionEpoch"]!=QJsonValue(QString::number(m_sessionEpoch))||!snapshot||snapshot->nextSequence!=1||snapshot->snapshotId!=object["snapshotId"].toString()
            ||snapshot->identity.streamId!=object["pointStreamId"].toString()||m_snapshotHashes.value(project).toHex()!=object["snapshotChunksSha256"].toString().toLatin1()
            ||anchor==m_observationAnchors.cend()||anchor->anchorId!=object["anchorId"].toString()||anchor->captureId!=object["cursor"].toObject()["context"].toObject()["captureId"].toString()
            ||!m_guard.allowsPointStream({project,object["nodeId"].toString(),object["instanceId"].toString(),object["configRevision"].toString(),object["pointStreamId"].toString()})){close();return;}
        m_observationBoundaryPending=object;releaseObservationBoundary();return;
    }
    if(type=="RecoveryObservationBatch"){
        namespace R=PowerComm::ForwardWire::Recovery;
        const auto validated=R::ValidatedBatch::fromObject(object);
        const auto w=m_guard.welcome();
        const bool acceptsRaw=m_stage==Stage::Ready||m_stage==Stage::Preparing
            ||m_stage==Stage::Prepared||m_stage==Stage::Activating;
        if(!acceptsRaw||!w||!w->negotiatedCapabilities.contains(R::TransportCapability)||!w->negotiatedCapabilities.contains("recoveryObservationsV1")
            ||!validated||object["sessionEpoch"]!=QJsonValue(QString::number(m_sessionEpoch))||payload.size()>w->maxBatchBytes
            ||!m_guard.allowsPointStream({object["projectId"].toString(),object["nodeId"].toString(),object["instanceId"].toString(),object["configRevision"].toString(),object["streamId"].toString()})){
            close();return;
        }
        const auto end=object["records"].toArray().last().toObject()["sequence"].toString().toULongLong()+1;
        const auto first=object["records"].toArray().first().toObject();
        const auto context=first["context"].toObject();
        auto deferred=m_observationDeferred.find(object["streamId"].toString());
        if(deferred!=m_observationDeferred.end()){
            bool same=deferred->remainingFrames>0&&payload.size()<=deferred->remainingBytes
                &&context==deferred->context&&first["sequence"]==QJsonValue(QString::number(deferred->nextSequence));
            for(const auto key:{"schemaVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId"})same=same&&object[key]==deferred->envelope[key];
            if(!same){closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;}
            --deferred->remainingFrames;deferred->remainingBytes-=payload.size();deferred->nextSequence=end;
            emit recoveryObservationDeferredFrameReceived();
            return; // Explicitly deferred; no inbox write and no durability ACK.
        }
        if(m_observationPending.size()>=R::MaximumInFlightFrames||m_observationPendingBytes+payload.size()>R::MaximumInFlightBytes){
            emit recoveryObservationWindowOverflow();
            qWarning()<<"RECOVERY_OBSERVATION_WINDOW_EXCEEDED";
            closeWithReason(ForwardSessionCloseReason::CenterProcessingFailed);return;
        }
        if(!m_observationPending.isEmpty()){
            const auto &prior=m_observationPending.last();
            bool same=context==prior.context&&first["sequence"]==prior.ack["nextSequence"];
            for(const auto key:{"schemaVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId"})same=same&&object[key]==prior.ack[key];
            if(!same){closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;}
        }
        m_observationPending.append({R::receipt(object,"pending",end),context,payload.size()});
        m_observationPendingBytes+=payload.size();emit recoveryObservationBatchReceived(*validated,payload.size());return;
    }
    if(type=="ProtocolEventBatch"){receiveProtocolEvents(object);return;}
    if(type=="ChannelStateBatch"){if(payload.size()>PowerComm::ForwardWire::MaximumChannelStateBytes){closeWithReason(ForwardSessionCloseReason::ProtocolRejected);return;}receiveChannelStates(object);return;}
    if(type=="ProtocolControlJournalResult"){
        if(m_stage!=Stage::Ready||m_journalQuery.isEmpty()||!m_recoveryElapsed.isValid()||m_recoveryElapsed.elapsed()>=4000
            ||!PowerComm::ControlWire::journalResultMatchesRequest(object,m_journalQuery)){close();return;}
        m_journalQuery={};m_recoveryElapsed.invalidate();emit protocolControlJournalReceived(object);return;
    }
    if(type=="ProtocolControlReleaseAuthorizationCheck"){
        auto request=object;request.remove("authorizationId");request["messageType"]="ProtocolControlReleaseRequest";
        if(m_stage!=Stage::Ready||m_releasePending.isEmpty()||!m_releaseCheck.isEmpty()||!PowerComm::ControlWire::validReleaseAuthorizationCheck(object)
            ||request!=m_releasePending){close();return;}
        m_releaseCheck=object;m_releaseCheckElapsed.start();emit protocolControlReleaseAuthorizationRequested(object);return;
    }
    if(type=="ProtocolControlReleaseResult"){
        if(m_stage!=Stage::Ready||m_releasePending.isEmpty()||!PowerComm::ControlWire::releaseResultMatchesRequest(object,m_releasePending)){close();return;}
        m_releasePending={};m_releaseCheck={};m_recoveryElapsed.invalidate();m_releaseCheckElapsed.invalidate();emit protocolControlReleaseReceived(object);return;
    }
    if(type=="ProtocolControlAuthorizationCheck"){
        if(m_stage!=Stage::Ready||m_stateQuery||m_protocolPending.isEmpty()||m_protocolDenied||!m_protocolCheck.isEmpty()
            ||!protocolContextCurrent(m_protocolQuery)||QDateTime::fromString(m_protocolPending["command"].toObject()["deadline"].toString(),Qt::ISODateWithMs)<=QDateTime::currentDateTimeUtc()
            ||!PowerComm::ControlWire::checkMatchesRequest(object,m_protocolPending)||object["phase"].toString()!=m_protocolPhase
            ||object["requestId"].toString()==m_protocolSelectNonce){close();return;}
        m_protocolCheck=object;m_protocolCheckElapsed.start();const auto nonce=object["requestId"];const auto serial=m_protocolSerial;
        QTimer::singleShot(1500,this,[this,nonce,serial]{if(m_protocolSerial==serial&&!m_protocolCheck.isEmpty()&&m_protocolCheck.value("requestId")==nonce)closeWithReason(ForwardSessionCloseReason::SessionTimeout);});
        emit protocolControlAuthorizationRequested(object);return;
    }
    if(type=="ProtocolControlResult"){
        if(m_stage!=Stage::Ready||m_protocolPending.isEmpty()||!PowerComm::ControlWire::resultMatchesRequest(object,m_protocolPending)
            ||(object["state"]==QJsonValue("protocol_completed")&&(m_protocolPhase!="done"||m_protocolDenied))){close();return;}
        m_protocolPending={};m_protocolCheck={};m_protocolQuery={};m_protocolCheckElapsed.invalidate();emit protocolControlResultReceived(object);return;
    }
    if(type=="ProtocolControlContextResult"){
        if(m_contextQuery.isEmpty()||!m_contextElapsed.isValid()||m_contextElapsed.elapsed()>=1500
            ||!PowerComm::ControlWire::matchesContextResult(object,m_contextQuery)||!protocolContextCurrent(m_contextQuery)){close();return;}
        m_protocolContext=object;m_protocolContextElapsed.start();
        m_contextQuery={};m_contextElapsed.invalidate();emit protocolControlContextReceived(object);return;
    }
    if (type == QStringLiteral("ControlAuthorizationCheck")) {
        const auto *active=welcome();const auto id=object.value("commandId").toString();
        if(!active || m_stage!=Stage::Ready || object.size()!=9 || object.value("protocolVersion")!=QJsonValue(1)
            || !m_controlPending.contains(id) || object.value("projectId").toString()!=m_controlPending.value(id)
            || object.value("requestSha256").toString()!=m_controlHashes.value(id)
            || object.value("nodeId").toString()!=active->nodeId || object.value("instanceId").toString()!=active->instanceId
            || object.value("sessionEpoch").toString()!=QString::number(active->sessionEpoch)
            || QUuid(object.value("requestId").toString()).isNull()
            || QUuid(object.value("requestId").toString()).toString(QUuid::WithoutBraces)!=object.value("requestId").toString()) {close();return;}
        emit controlAuthorizationRequested(object);return;
    }
    if (type == QStringLiteral("ControlResult")) {
        const auto *active = welcome();
        const auto id = object.value("commandId").toString();
        if (!active || !m_controlPending.contains(id) || object.value("protocolVersion") != QJsonValue(1)
            || object.value("projectId").toString() != m_controlPending.value(id)
            || object.value("nodeId").toString() != active->nodeId
            || object.value("instanceId").toString() != active->instanceId
            || object.value("sessionEpoch").toString() != QString::number(active->sessionEpoch)
            || object.value("requestSha256").toString() != m_controlHashes.value(id)
            || object.value("simulation") != QJsonValue(true)) { close(); return; }
        m_controlPending.remove(id);
        m_controlHashes.remove(id);
        emit controlResultReceived(object);
        return;
    }
    if (type == QStringLiteral("AlarmRecoveryAnchor")) {
        AlarmRecoveryAnchor anchor;
        const auto *active = m_guard.welcome();
        if (m_stage != Stage::Ready || !active || (m_stateQuery && !m_configurationProofQuery)
            || !active->negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))
            || !AlarmRecoveryAnchorCodec::decode(payload,&anchor)
            || (!anchor.catalogDigest.isEmpty()&&!active->negotiatedCapabilities.contains("pointDependencyIsolationV1"))
            || (anchor.observationCursor&&!active->negotiatedCapabilities.contains("recoveryObservationsV2"))
            || anchor.sessionEpoch != m_sessionEpoch || !m_guard.allowsPointStream(anchor.identity)
            || m_anchorPending.contains(anchor.identity.projectId) || m_anchorProjects.contains(anchor.identity.projectId)) {
            qWarning() << "ALARM_ANCHOR_CONTEXT_REJECTED";
            close(); return;
        }
        if (pointDisplayOnly(anchor.identity.projectId)) { close(); return; }
        const auto snapshot = pointSnapshot(anchor.identity.projectId);
        if (!snapshot || !AlarmRecoveryAnchorCodec::matchesSnapshot(anchor,*snapshot,
                m_snapshotHashes.value(anchor.identity.projectId))) {
            qWarning() << "ALARM_ANCHOR_SNAPSHOT_REJECTED";
            close(); return;
        }
        m_anchorPending.insert(anchor.identity.projectId,anchor);
        m_observationAnchors.insert(anchor.identity.projectId,anchor);
        if(anchor.observationCursor){
            // Raw pages and this anchor travel independently. Waiting on this
            // QObject yields the SQL worker to the remaining durable prefix.
            // Only this session's exact stream/capture/epoch receipt may release
            // capture; the repository still revalidates every original byte.
            QTimer::singleShot(8000,this,[this,project=anchor.identity.projectId,id=anchor.anchorId]{
                const auto pending=m_anchorPending.constFind(project);
                if(pending!=m_anchorPending.cend()&&pending->anchorId==id&&!m_anchorReleased.contains(project)){
                    qWarning()<<"ALARM_ANCHOR_RAW_PREFIX_TIMEOUT";
                    closeWithReason(ForwardSessionCloseReason::CenterProcessingFailed);
                }
            });
        }
        releaseAlarmAnchor(anchor.identity.projectId);
        return;
    }
    if (type == QStringLiteral("ConfigState")) {
        ConfigState state;
        if (m_stage != Stage::Ready || !m_stateQuery || m_stateReplyReceived
            || !ConfigStateCodec::decodeState(payload, &state)
            || (state.empty && (!welcome() || !welcome()->negotiatedCapabilities.contains("configEmptyStateV1")))
            || !ConfigStateCodec::matches(state.query, *m_stateQuery)) { close(); return; }
        m_stateReplyReceived = true;
        emit configStateReceived(state);
        return;
    }
    if (type == QStringLiteral("EventBatch")) {
        EventBatch batch;
        if (m_eventPending || m_stage == Stage::Closed || m_stage == Stage::ActualUnknown
            || !EventBatchCodec::decode(payload, &batch) || batch.events.size() > 100
            || !m_guard.allowsEventBatch(batch, payload.size())) { close(); return; }
        DataAck ack;
        ack.identity = {batch.projectId,batch.nodeId,batch.instanceId,batch.configRevision,batch.streamId};
        ack.streamKind = AckStreamKind::Event;
        ack.sessionEpoch = m_sessionEpoch;
        ack.nextSequence = batch.events.back().sequence + 1;
        m_eventPending = ack;
        emit eventBatchReceived(payload);
        return;
    }
    if (type == QStringLiteral("BeginPointSnapshot")
        || type == QStringLiteral("PointSnapshotChunk")
        || type == QStringLiteral("PointSnapshotCursor")
        || type == QStringLiteral("EndPointSnapshot")
        || type == QStringLiteral("PointUpdateBatch")
        || type == QStringLiteral("PointDependencyEvidenceBatch")) {
        const bool evidenceInput = type == QStringLiteral("PointDependencyEvidenceBatch");
        const bool liveInput = type == QStringLiteral("PointUpdateBatch") || evidenceInput;
        const QString projectId = object.value(QStringLiteral("projectId")).toString();
        const bool displayUpdate = liveInput && !evidenceInput && pointDisplayOnly(projectId);
        const auto held = m_deferredPointAcks.constFind(projectId);
        if (held != m_deferredPointAcks.cend()) {
            // A retry still goes through the normal decoder and sequence gate.
            // Never apply a second batch or install a new snapshot behind a held ACK.
            const auto items = object[evidenceInput ? "changes" : "updates"].toArray();
            bool valid = false;
            const auto last = items.isEmpty() ? 0
                : items.last().toObject()["sequence"].toString().toULongLong(&valid);
            if (!liveInput || !valid || last >= held->nextSequence) {
                closeWithReason(ForwardSessionCloseReason::CenterProcessingFailed);
                return;
            }
        }
        if ((evidenceInput || (type == QStringLiteral("BeginPointSnapshot")
                && object["schemaVersion"] == QJsonValue(3))) && !m_pointEvidenceConsumer) {
            closeWithReason(ForwardSessionCloseReason::CenterProcessingFailed); return;
        }
        // A display-only snapshot does not produce recovery evidence. Its
        // updates stay in the display store and do not feed business consumers.
        if (liveInput && !displayUpdate && m_guard.welcome()
            && m_guard.welcome()->negotiatedCapabilities.contains("recoveryObservationBoundariesV1")
            && !m_observationBoundaryProjects.contains(projectId)) { close(); return; }
        if (m_stage == Stage::ActualUnknown || m_stage == Stage::Closed || (liveInput&&!m_observationBoundaryPending.isEmpty())) {
            close();
            return;
        }
        if (type == QStringLiteral("BeginPointSnapshot") && m_guard.welcome()
            && m_guard.welcome()->negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))
            && (m_snapshotHashes.contains(projectId) || m_anchorPending.contains(projectId) || m_anchorProjects.contains(projectId))) {
            close(); return;
        }
        if (liveInput && m_guard.welcome()
            && m_guard.welcome()->negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))
            && !m_anchorProjects.contains(projectId) && !displayUpdate) { close(); return; }
        const auto receiver = m_pointReceivers.value(projectId);
        if (!receiver) {
            close();
            return;
        }
        realtime::PointPartitionBatch applied;
        realtime::PointEvidenceBatch evidence;
        bool consumerCalled=false,consumerAdmitted=false;
        realtime::PointPartitionView evidenceBefore;
        PointEvidenceConsumer admission;
        if(evidenceInput)admission=[&](const auto &batch,const auto &before){
            consumerCalled=true;
            evidenceBefore=before;
            auto decision=m_pointEvidenceConsumer?m_pointEvidenceConsumer(batch,before):realtime::EvidenceAdmissionResult{false};
            consumerAdmitted=decision;
            return decision;
        };
        const bool previewing = receiver->previewing();
        auto *previewDeadline = previewing ? m_displayTransfers.value(projectId) : nullptr;
        if (previewing && (!previewDeadline || previewDeadline->remainingTime() <= 0)) {
            closeWithReason(ForwardSessionCloseReason::SessionTimeout); return;
        }
        const auto outcome = receiver->receiveFrame(frame, m_guard, nullptr, &applied,
            evidenceInput ? &evidence : nullptr, admission);
        if (outcome == PointStreamReceiver::Outcome::Rejected
            || outcome == PointStreamReceiver::Outcome::ResyncRequired
            || (liveInput
                && outcome == PointStreamReceiver::Outcome::AwaitingSnapshot)) {
            if(consumerCalled&&!consumerAdmitted)closeWithReason(ForwardSessionCloseReason::CenterProcessingFailed);
            else close();
            return;
        }
        // Only validated snapshot progress renews the transfer timeout.
        // Static points need no periodic changes, and raw replay traffic
        // must never keep a stalled handoff alive.
        if (outcome == PointStreamReceiver::Outcome::AwaitingSnapshot) {
            if (type == QStringLiteral("BeginPointSnapshot") && object.contains("recoveryDisplayOnly"))
                displayDeadline(projectId);
            if (auto *timer = m_displayTransfers.value(projectId)) timer->start(10000);
        }
        if (previewDeadline && !receiver->previewing()) previewDeadline->stop();
        if (outcome == PointStreamReceiver::Outcome::BatchApplied)
            emit pointBatchApplied(applied);
        if(outcome==PointStreamReceiver::Outcome::EvidenceApplied)
            emit pointEvidenceApplied(evidence,evidenceBefore);
        if (outcome == PointStreamReceiver::Outcome::SnapshotInstalled) {
            if (auto *timer = m_displayTransfers.value(projectId)) timer->stop();
            PointSnapshotEnd end;
            if (!PointSnapshotTransferCodec::decodeEnd(payload,&end)) { close(); return; }
            // Legacy snapshot codec exposes the wire digest as hex text;
            // the anchor value object uses the corresponding 32 digest bytes.
            if (!pointDisplayOnly(projectId))
                m_snapshotHashes.insert(projectId,QByteArray::fromHex(end.chunksSha256));
            emit pointSnapshotInstalled(projectId);
        }
        if (m_stage == Stage::Closed) return;
        if ((outcome == PointStreamReceiver::Outcome::SnapshotInstalled
             || outcome == PointStreamReceiver::Outcome::BatchApplied
             || outcome == PointStreamReceiver::Outcome::EvidenceApplied
             || outcome == PointStreamReceiver::Outcome::Duplicate)
            && !sendReceivedPointAck(projectId, liveInput && !displayUpdate
                && outcome != PointStreamReceiver::Outcome::Duplicate)) {
            closeWithReason(ForwardSessionCloseReason::CenterProcessingFailed);
            return;
        }
        if (outcome == PointStreamReceiver::Outcome::SnapshotInstalled
            || outcome == PointStreamReceiver::Outcome::BatchApplied
            || outcome == PointStreamReceiver::Outcome::EvidenceApplied)
            emit pointStateChanged(projectId);
        return;
    }
    if (m_stage != Stage::Preparing && m_stage != Stage::Activating) {
        close();
        return;
    }
    ForwardConfigResult result;
    if (!ForwardConfigCodec::decodeResult(payload, &result)
        || !matchingContext(result.context)
        || !sameResultContext(result.context, m_pending)) {
        close();
        return;
    }
    const bool prepared = result.phase == ForwardConfigPhase::Prepared;
    const bool applied = result.phase == ForwardConfigPhase::Applied;
    if (m_sendingBundle && prepared
        && m_bundleAcknowledged.size() != m_sendingBundle->blocks.size()) { close(); return; }
    if (m_sendingBundle) {
        m_bundleDeadline.stop();
        m_sendingBundle.reset();
        m_bundleBeginPayload.clear();m_bundleBeginSent=false;
        m_bundleAcknowledged.clear();
    }
    if ((m_stage == Stage::Preparing && applied)
        || (m_stage == Stage::Activating && prepared)) {
        close();
        return;
    }
    if (result.phase == ForwardConfigPhase::ActualUnknown
        || (m_stage == Stage::Activating
            && result.phase == ForwardConfigPhase::Failed))
        m_stage = Stage::ActualUnknown;
    else if (m_stage == Stage::Preparing && prepared)
        m_stage = Stage::Prepared;
    else
        m_stage = Stage::Ready;
    if(m_stage==Stage::ActualUnknown){m_channelProbeTimer.stop();m_channelProbes.clear();emit channelStatesUnavailable();}
    emit configResultReceived(result);
}

bool ForwardTlsSession::completeAlarmAnchor(QStringView projectId, QStringView anchorId)
{
    const auto pending = m_anchorPending.constFind(projectId.toString());
    if (m_stage != Stage::Ready || pending == m_anchorPending.cend() || pending->anchorId != anchorId
        || !m_anchorReleased.contains(projectId.toString()))
        return false;
    const auto snapshot = pointSnapshot(projectId);
    if (!snapshot || !AlarmRecoveryAnchorCodec::matchesSnapshot(*pending,*snapshot,m_snapshotHashes.value(projectId.toString())))
        return false;
    const auto payload = AlarmRecoveryAnchorCodec::acknowledgement(*pending);
    if (payload.isEmpty() || !m_connection || !sendTrusted(payload)) return false;
    m_anchorProjects.insert(projectId.toString());
    m_anchorPending.remove(projectId.toString());
    m_anchorReleased.remove(projectId.toString());
    releaseObservationBoundary();
    finishPublicationQuiesce();
    return true;
}

void ForwardTlsSession::close()
{
    closeWithReason(ForwardSessionCloseReason::ProtocolRejected);
}

void ForwardTlsSession::closeWithReason(ForwardSessionCloseReason reason)
{
    if (m_stage == Stage::Closed) return;
    qInfo().noquote() << QStringLiteral("Forward TLS 会话结束：节点 %1，代次 %2，阶段 %3，消息 %4，原因 %5")
        .arg(m_hello.nodeId.isEmpty() ? QStringLiteral("unadmitted") : m_hello.nodeId,
             QString::number(m_sessionEpoch),
             m_stage == Stage::Hello ? QStringLiteral("hello") : QStringLiteral("ready"),
             m_lastMessageType, forwardSessionCloseReasonName(reason));
    m_closeReason = reason;
    m_stage = Stage::Closed;
    m_pointAckTimer.stop();
    if (m_pointAckDeferrals)
        qInfo() << "FORWARD_POINT_ACK_DEFERRALS" << m_pointAckDeferrals
                << "pending" << m_deferredPointAcks.size();
    m_deferredPointAcks.clear();
    m_nodeTrustTimer.stop();
    m_channelProbeTimer.stop();m_channelProbes.clear();
    m_helloDeadline.stop();
    m_bundleDeadline.stop();m_sendingBundle.reset();m_bundleAcknowledged.clear();
    m_bundleBeginPayload.clear();m_bundleBeginSent=false;
    m_guard.clear();
    m_anchorPending.clear();m_anchorReleased.clear();
    m_observationBoundaryPending={};m_observationBoundaryReleased=false;m_observationAnchors.clear();m_observationBoundaryProjects.clear();m_observationPending.clear();m_observationPendingBytes=0;m_observationDeferred.clear();m_observationCommitted.clear();
    m_contextQuery={};m_contextElapsed.invalidate();m_controlBindings.clear();
    m_protocolContext={};m_protocolPending={};m_protocolCheck={};m_protocolQuery={};++m_protocolSerial;
    m_journalQuery={};m_releasePending={};m_releaseCheck={};m_recoveryElapsed.invalidate();m_releaseCheckElapsed.invalidate();
    m_protocolContextElapsed.invalidate();m_protocolCheckElapsed.invalidate();
    m_snapshotHashes.clear();
    for (auto timer : std::as_const(m_displayTransfers)) timer->stop();
    m_anchorProjects.clear();
    for (const auto &receiver : m_pointReceivers)
        receiver->disconnect();
    if (m_connection) m_connection->close();
    emit closed();
    deleteLater();
}

} // namespace powercommscada::integration::forward_
