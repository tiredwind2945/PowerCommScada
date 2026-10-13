#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include <QJsonDocument>
#include <QJsonObject>

#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QUuid>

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
    m_helloDeadline.setSingleShot(true);
    m_helloDeadline.setInterval(5000);
    connect(&m_helloDeadline, &QTimer::timeout, this, &ForwardTlsSession::close);
    if (!connection || !m_resolver || sessionEpoch == 0) {
        QTimer::singleShot(0, this, &ForwardTlsSession::close);
        return;
    }
    connect(connection, &transport::QtTlsFrameConnection::frameReceived,
            this, &ForwardTlsSession::receive);
    connect(connection, &transport::QtTlsFrameConnection::disconnected,
            this, &ForwardTlsSession::close);
    m_helloDeadline.start();
}

bool ForwardTlsSession::matchingContext(const ForwardConfigContext &context) const
{
    const ForwardWelcome *active = m_guard.welcome();
    return active && context.nodeId == active->nodeId
        && context.instanceId == active->instanceId
        && context.sessionEpoch == active->sessionEpoch
        && active->expectedConfigRevisions.contains(context.projectId);
}

bool ForwardTlsSession::sendPrepare(const PrepareForwardConfig &request)
{
    if (m_stateQuery || m_stage != Stage::Ready || !matchingContext(request.context)
        || m_guard.welcome()->expectedConfigRevisions.value(request.context.projectId)
               != request.expectedActualRevision
        || m_hello.appliedConfigRevision != request.expectedActualRevision) return false;
    for (const QString &capability : request.requiredCapabilities)
        if (!m_hello.capabilities.contains(capability)) return false;
    if (QJsonDocument::fromJson(request.projectModelJson).object().contains("iec61850Resources")
        && (!m_guard.welcome()->negotiatedCapabilities.contains("iec61850ResourcesV1")
            || !m_guard.welcome()->negotiatedCapabilities.contains("iec61850DataV1")
            || !request.requiredCapabilities.contains("iec61850ResourcesV1")
            || !request.requiredCapabilities.contains("iec61850DataV1"))) return false;
    QByteArray payload;
    if (!ForwardConfigCodec::encodePrepare(request, &payload)
        || !m_connection->send(payload)) return false;
    m_pending = request.context;
    m_stage = Stage::Preparing;
    return true;
}

bool ForwardTlsSession::sendActivate(const ForwardConfigContext &context)
{
    if (m_stage != Stage::Prepared || !matchingContext(context)
        || !sameContext(context, m_pending))
        return false;
    QByteArray payload;
    if (!ForwardConfigCodec::encodeActivate(context, &payload)
        || !m_connection->send(payload)) return false;
    m_stage = Stage::Activating;
    return true;
}

bool ForwardTlsSession::queryConfigState(const ConfigStateQuery &query)
{
    const auto *active = welcome();
    if (m_stage != Stage::Ready || m_stateQuery || !active
        || !m_hello.capabilities.contains(QStringLiteral("configStateQuery"))
        || query.nodeId != active->nodeId || query.instanceId != active->instanceId
        || query.sessionEpoch != active->sessionEpoch
        || !active->expectedConfigRevisions.contains(query.projectId)) return false;
    QByteArray payload;
    if (!ConfigStateCodec::encodeQuery(query, &payload) || !m_connection->send(payload)) return false;
    // Hold the session read-only until reconciliation closes it.
    m_stateQuery = query;
    return true;
}

bool ForwardTlsSession::sendControl(const QJsonObject &request)
{
    const auto *active = welcome();
    const auto id = request.value("commandId").toString();
    const auto project = request.value("projectId").toString();
    if (m_stage != Stage::Ready || m_stateQuery || !active || id.isEmpty()
        || m_controlPending.size() >= 16 || m_controlPending.contains(id)
        || !active->negotiatedCapabilities.contains("controlSimulationV1")
        || request.value("nodeId").toString() != active->nodeId
        || request.value("instanceId").toString() != active->instanceId
        || request.value("sessionEpoch").toString() != QString::number(active->sessionEpoch)
        || !active->expectedConfigRevisions.contains(project)) return false;
    const auto payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
    if (payload.size() > 32 * 1024 || !m_connection->send(payload)) return false;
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
    return m_connection->send(QJsonDocument(result).toJson(QJsonDocument::Compact));
}

std::shared_ptr<const realtime::PointPartitionSnapshot>
ForwardTlsSession::pointSnapshot(QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return nullptr;
    const auto receiver = m_pointReceivers.value(projectId.toString());
    return receiver ? receiver->readSnapshot() : nullptr;
}

bool ForwardTlsSession::sendReceivedPointAck(QStringView projectId)
{
    const auto snapshot = pointSnapshot(projectId);
    const ForwardWelcome *active = m_guard.welcome();
    if (!snapshot || !active
        || snapshot->availability != realtime::PartitionAvailability::Current
        || snapshot->sessionEpoch != active->sessionEpoch)
        return false;
    DataAck ack;
    ack.identity = {snapshot->identity.projectId, snapshot->identity.nodeId,
                    snapshot->identity.instanceId,
                    snapshot->identity.configRevision,
                    snapshot->identity.streamId};
    ack.streamKind = AckStreamKind::Point;
    ack.sessionEpoch = active->sessionEpoch;
    ack.nextSequence = snapshot->nextSequence;
    ack.level = DataAckLevel::Received;
    QByteArray encoded;
    return DataAckCodec::encode(ack, &encoded)
        && m_connection->send(encoded);
}

bool ForwardTlsSession::completeEventInput(QString checkpointId, quint64 nextSequence)
{
    if (!m_eventPending || !m_guard.welcome() || m_stage == Stage::Closed
        || nextSequence != m_eventPending->nextSequence) return false;
    auto ack = *m_eventPending;
    ack.checkpointId = std::move(checkpointId);
    ack.level = DataAckLevel::LocallyPersisted;
    QByteArray encoded;
    if (!DataAckCodec::encode(ack, &encoded) || !m_connection->send(encoded)) return false;
    m_eventPending.reset();
    return true;
}

void ForwardTlsSession::receive(const QByteArray &payload)
{
    if (m_stage == Stage::Hello) {
        ForwardHello hello;
        if (!ForwardHelloCodec::decode(payload, &hello)) {
            close();
            return;
        }
        const auto peer = m_resolver(m_connection->peerCertificateSha256());
        if (!peer || !m_guard.open(
                hello, peer->registration.machineIdentityId, peer->registration,
                peer->requiredCapabilities, peer->requiredValueKinds,
                peer->requiredSourceProtocols, peer->trustedConfigRevisions,
                m_sessionEpoch)) {
            close();
            return;
        }
        QByteArray welcomePayload;
        if (!ForwardWelcomeCodec::encode(*m_guard.welcome(), &welcomePayload)
            || !m_connection->send(welcomePayload)) {
            close();
            return;
        }
        m_hello = std::move(hello);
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
        emit admitted();
        return;
    }
    if (payload.size() > PointUpdateBatchCodec::MaximumPayloadBytes) {
        close();
        return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(payload);
    const QJsonObject object = document.object();
    const QString type = object.value(QStringLiteral("messageType")).toString();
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
    if (type == QStringLiteral("ConfigState")) {
        ConfigState state;
        if (m_stage != Stage::Ready || !m_stateQuery || m_stateReplyReceived
            || !ConfigStateCodec::decodeState(payload, &state)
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
        || type == QStringLiteral("PointUpdateBatch")) {
        if (m_stage == Stage::ActualUnknown || m_stage == Stage::Closed) {
            close();
            return;
        }
        const QString projectId = object.value(QStringLiteral("projectId")).toString();
        const auto receiver = m_pointReceivers.value(projectId);
        if (!receiver) {
            close();
            return;
        }
        realtime::PointPartitionBatch applied;
        const auto outcome = receiver->receive(payload, m_guard, nullptr, &applied);
        if (outcome == PointStreamReceiver::Outcome::Rejected
            || outcome == PointStreamReceiver::Outcome::ResyncRequired
            || (type == QStringLiteral("PointUpdateBatch")
                && outcome == PointStreamReceiver::Outcome::AwaitingSnapshot)) {
            close();
            return;
        }
        if (outcome == PointStreamReceiver::Outcome::BatchApplied)
            emit pointBatchApplied(applied);
        if (m_stage == Stage::Closed) return;
        if ((outcome == PointStreamReceiver::Outcome::SnapshotInstalled
             || outcome == PointStreamReceiver::Outcome::BatchApplied
             || outcome == PointStreamReceiver::Outcome::Duplicate)
            && !sendReceivedPointAck(projectId)) {
            close();
            return;
        }
        if (outcome == PointStreamReceiver::Outcome::SnapshotInstalled
            || outcome == PointStreamReceiver::Outcome::BatchApplied)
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
    emit configResultReceived(result);
}

void ForwardTlsSession::close()
{
    if (m_stage == Stage::Closed) return;
    m_stage = Stage::Closed;
    m_helloDeadline.stop();
    m_guard.clear();
    for (const auto &receiver : m_pointReceivers)
        receiver->disconnect();
    if (m_connection) m_connection->close();
    emit closed();
    deleteLater();
}

} // namespace powercommscada::integration::forward_
