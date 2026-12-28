#include "managedscadatlsclient.h"
#include <powercomm/forwardwire/ChannelState.h>
#include <powercomm/forwardwire/DerivedPoint.h>
#include "controlsimulationguard.h"
#include <powercomm/controlwire/ProtocolContext.h>
#include "infrastructure/repositories/controlsimulationrepository.h"
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QPromise>
#include <QFuture>
#include <QThread>
#include <QDir>
#include <QFileInfo>
#include <QRunnable>

#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>
#include <QRegularExpression>
#include <QSslKey>
#include <QUuid>
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <powercomm/app/runtime/channelmanager.h>
#include <QtEndian>

#include <algorithm>
#include <limits>

namespace PowerCommForwarder::Scada {

struct ManagedScadaTlsClient::BundleWorkState {
    QString root;
    QString publicationId;
    PowerComm::ForwardWire::RuntimeBundleStaging staging;
    std::optional<PowerComm::ForwardWire::RuntimeBundle> completed;
    std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> decoded;
    std::atomic_bool cancelled{false};
};

ManagedScadaTlsClient::ManagedScadaTlsClient(QObject *parent,
                                             int pointAckTimeoutMs)
    : QObject(parent), m_pointAckTimeoutMs(qMax(1, pointAckTimeoutMs))
{
    m_socket.setReadBufferSize(ForwardHandshakeCodec::MaximumWelcomeBytes + 4);
    m_controlPool.setMaxThreadCount(1);
    m_controlPool.setExpiryTimeout(-1);
    m_bundlePool.setMaxThreadCount(1);
    m_bundlePool.setExpiryTimeout(-1);
    m_welcomeDeadline.setSingleShot(true);
    m_welcomeDeadline.setInterval(5000);
    m_bundleDeadline.setSingleShot(true);
    m_bundleDeadline.setInterval(30000);
    connect(&m_bundleDeadline, &QTimer::timeout, this,
            [this]{closeWithReason("BUNDLE_TIMEOUT");});
    m_pointPumpTimer.setSingleShot(true);
    m_previewTimer.setInterval(75);
    connect(&m_previewTimer, &QTimer::timeout, this, &ManagedScadaTlsClient::pumpHandoffPreview);
    m_partitionDeadlineTimer.setInterval(100);
    connect(&m_partitionDeadlineTimer, &QTimer::timeout, this,
            [this] { if (m_partitionSender) schedulePointPump(); });
    m_pointAckDeadline.setSingleShot(true);
    m_anchorDeadline.setSingleShot(true);
    m_anchorDeadline.setInterval(m_pointAckTimeoutMs);
    m_observationBoundaryDeadline.setSingleShot(true);m_observationBoundaryDeadline.setInterval(m_pointAckTimeoutMs);
    connect(&m_observationBoundaryDeadline,&QTimer::timeout,this,[this]{closeWithReason("OBSERVATION_BOUNDARY_TIMEOUT");});
    connect(&m_pointPumpTimer, &QTimer::timeout,
            this, &ManagedScadaTlsClient::pumpPointStream);
    connect(&m_welcomeDeadline, &QTimer::timeout,
            this, [this]{closeWithReason("WELCOME_TIMEOUT");});
    connect(&m_pointAckDeadline, &QTimer::timeout,
            this, [this]{closeWithReason("POINT_ACK_TIMEOUT");});
    connect(&m_anchorDeadline, &QTimer::timeout,
            this, [this]{closeWithReason("ANCHOR_TIMEOUT");});
    connect(&m_socket, &QSslSocket::encrypted, this, [this] {
        if (!m_active || m_socket.peerCertificate().isNull()) {
            close();
            return;
        }
        if(m_configService)m_configService->protocolEvents().transport("encrypted");
        m_socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
        QByteArray helloPayload;
        if (!ForwardHandshakeCodec::encodeHello(m_hello, &helloPayload)
            || !send(helloPayload)) close();
    });
    connect(&m_socket, &QSslSocket::readyRead,
            this, &ManagedScadaTlsClient::readFrames);
    connect(&m_socket, &QSslSocket::bytesWritten,
            this, [this](qint64 bytes) { partitionBytesWritten(bytes); schedulePointPump(); });
    connect(&m_socket, &QSslSocket::disconnected,
            this, [this]{closeWithReason("TRANSPORT_DISCONNECTED");});
    connect(&m_socket, &QSslSocket::errorOccurred,
            this, [this](QAbstractSocket::SocketError) { closeWithReason("SOCKET_ERROR"); });
}

ManagedScadaTlsClient::~ManagedScadaTlsClient()
{
    resetBundleWork();
    m_bundlePool.waitForDone();
    m_controlStopping = true;
    m_controlPool.waitForDone();
    close();
}

bool ManagedScadaTlsClient::connectToScada(
    const QString &host, quint16 port, const QString &expectedPeerName,
    const QSslConfiguration &tls, const ForwardHello &hello,
    ManagedConfigService *configService,
    std::shared_ptr<PowerComm::App::EndpointFactory> factory)
{
    QByteArray encodedHello;
    if (m_used || m_active
        || m_socket.state() != QAbstractSocket::UnconnectedState
        || host.isEmpty() || port == 0 || expectedPeerName.isEmpty()
        || !configService || hello.mode != ForwardMode::Managed
        || hello.appliedConfigRevision != configService->actualRevision()
        || tls.localCertificate().isNull() || tls.privateKey().isNull()
        || tls.caCertificates().isEmpty()
        || tls.peerVerifyMode() != QSslSocket::VerifyPeer
        || !ForwardHandshakeCodec::encodeHello(hello, &encodedHello))
        return false;
    m_hello = hello;
    m_configService = configService;
    m_factory = std::move(factory);
    m_buffer.clear();
    m_welcome.reset();
    m_socket.setReadBufferSize(ForwardHandshakeCodec::MaximumWelcomeBytes + 4);
    m_used = true;
    m_active = true;
    QSslConfiguration secure = tls;
    secure.setProtocol(QSsl::TlsV1_3OrLater);
    m_socket.setSslConfiguration(secure);
    m_resultConnection = connect(configService, &ManagedConfigService::resultReady,
            this, [this](const QByteArray &payload) {
        if (m_welcome && !send(payload)) { close(); return; }
        const auto phase = QJsonDocument::fromJson(payload).object().value(QStringLiteral("phase")).toString();
        if (phase == QStringLiteral("failed") || phase == QStringLiteral("actualUnknown"))
            m_socket.disconnectFromHost();
    });
    m_activationConnection = connect(configService, &ManagedConfigService::activationStarting, this, [this] {
        stopDataSession(DataPhase::SuspendedByActivation);
        if(m_configService)m_configService->invalidateDerivedInputs();
    });
    m_captureInvalidatedConnection = connect(configService,
        &ManagedConfigService::recoveryCaptureInvalidated, this, [this] {
            // Accepted activation already suspended every data/control path.
            // Its deliberate capture replacement must retain the original
            // configuration reply channel; new data needs a fresh handshake.
            if (dataSuspendedByActivation()) return;
            const bool monoFailed=m_welcome&&m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")
                &&m_configService&&!m_configService->recoveryCaptureValid();
            if (m_recoveryDisplay || m_handoff.preview || m_recoveryFence.anchor.pending() || monoFailed)
                closeWithReason("CAPTURE_INVALIDATED");
        });
    m_configService->protocolEvents().transport("connecting");
    m_welcomeDeadline.start();
    m_socket.connectToHostEncrypted(host, port, expectedPeerName);
    return true;
}

void ManagedScadaTlsClient::disconnectFromScada()
{
    close();
}

const ForwardWelcome *ManagedScadaTlsClient::welcome() const
{
    return m_welcome ? &*m_welcome : nullptr;
}

bool ManagedScadaTlsClient::send(QByteArrayView payload, quint64 partitionTicket)
{
    if (!m_active || !m_socket.isEncrypted() || payload.isEmpty()
        || payload.size() > MaximumFrameBytes
        || m_socket.bytesToWrite() + payload.size() + 4 > MaximumFrameBytes + 4
        || quint64(payload.size() + 4) > std::numeric_limits<quint64>::max() - m_socketQueuedBytes
        || (partitionTicket && (!m_partitionSender || !pointContextCurrent(m_dataGeneration))))
        return false;
    QByteArray frame(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),
                          reinterpret_cast<uchar *>(frame.data()));
    std::copy(payload.begin(), payload.end(), frame.data() + 4);
    m_socketQueuedBytes += quint64(frame.size());
    if (partitionTicket) m_partitionWrites.enqueue({partitionTicket, m_dataGeneration, m_socketQueuedBytes});
    return m_socket.write(frame) == frame.size();
}

void ManagedScadaTlsClient::partitionBytesWritten(qint64 bytes)
{
    if (!m_active || bytes <= 0) return;
    if (quint64(bytes) > m_socketQueuedBytes - m_socketWrittenBytes) {
        closeWithReason("PARTITION_TRANSPORT_ACCOUNTING"); return;
    }
    m_socketWrittenBytes += quint64(bytes);
    while (!m_partitionWrites.isEmpty() && m_partitionWrites.head().through <= m_socketWrittenBytes) {
        const auto write = m_partitionWrites.dequeue();
        if (!pointContextCurrent(write.generation) || !m_partitionSender) continue;
        if (!m_partitionSender->completed(write.ticket, true, m_partitionClock.elapsed())) {
            closeWithReason("PARTITION_TRANSPORT_COMPLETION"); return;
        }
    }
}

void ManagedScadaTlsClient::readFrames()
{
    if (!m_active) return;
    const qint64 limit = !m_welcome ? ForwardHandshakeCodec::MaximumWelcomeBytes
        : m_welcome->negotiatedCapabilities.contains(QStringLiteral("largeSingleModelV1"))
            ? MaximumFrameBytes : 64 * 1024 * 1024;
    const qint64 remaining = limit + 4 - m_buffer.size();
    if (remaining < 1) {
        close();
        return;
    }
    m_buffer += m_socket.read(remaining);
    parseFrames();
    if (m_active && m_socket.bytesAvailable() > 0)
        QTimer::singleShot(0, this, &ManagedScadaTlsClient::readFrames);
}

void ManagedScadaTlsClient::parseFrames()
{
    int processed = 0;
    while (m_active && m_buffer.size() >= 4 && processed++ < 16) {
        const quint32 length = qFromBigEndian<quint32>(
            reinterpret_cast<const uchar *>(m_buffer.constData()));
        const quint32 limit = m_welcome
            ? (m_welcome->negotiatedCapabilities.contains(QStringLiteral("largeSingleModelV1"))
                ? MaximumFrameBytes : 64 * 1024 * 1024)
            : ForwardHandshakeCodec::MaximumWelcomeBytes;
        if (length == 0 || length > limit) {
            close();
            return;
        }
        if (m_buffer.size() < qsizetype(length) + 4) return;
        const QByteArray payload = m_buffer.mid(4, length);
        m_buffer.remove(0, length + 4);
        receive(payload);
    }
    if (m_active && m_buffer.size() >= 4)
        QTimer::singleShot(0, this, &ManagedScadaTlsClient::parseFrames);
}

void ManagedScadaTlsClient::receive(const QByteArray &payload)
{
    if (!m_welcome) {
        ForwardWelcome candidate;
        if (!ForwardHandshakeCodec::decodeWelcome(payload, &candidate)) {close();return;}
        if((m_hello.capabilities.contains("recoveryObservationsV1")||candidate.negotiatedCapabilities.contains("recoveryObservationsV1"))
            &&!candidate.negotiatedCapabilities.contains("recoveryObservationTransportV2")){
            closeWithReason("RECOVERY_OBSERVATION_TRANSPORT_V2_REQUIRED");return;
        }
        if (!ForwardHandshakeCodec::matchesHello(m_hello, candidate)) {
            close();
            return;
        }
        if(m_configService&&!m_configService->setObservationCaptureEnabled(
            candidate.negotiatedCapabilities.contains("recoveryObservationsV1"))){
            closeWithReason("OBSERVATION_CAPTURE_CONFIGURATION_FAILED");return;
        }
        m_welcome = std::move(candidate);
        m_socket.setReadBufferSize((m_welcome->negotiatedCapabilities.contains(QStringLiteral("largeSingleModelV1"))
            ? MaximumFrameBytes : 64 * 1024 * 1024) + 4);
        m_welcomeDeadline.stop();
        startPointStream();
        if (!m_active) return;
        if (!startProtocolControl()) { close(); return; }
        if (m_hello.capabilities.contains(QStringLiteral("eventBatch"))
            && m_configService && m_configService->eventQueue()
            && !m_configService->actualRevision().isEmpty()) {
            if (m_welcome->expectedConfigRevisions.value(m_configService->activeProjectId())
                != m_configService->actualRevision()) { emit admitted(); return; }
            m_eventSender = new ManagedEventSender(m_configService->eventQueue(), *m_welcome,
                m_configService->activeProjectId(), [this](QByteArrayView bytes) { return send(bytes); }, this);
            connect(m_eventSender, &ManagedEventSender::failed, this, [this]{closeWithReason("EVENT_SENDER_FAILED");});
        }
        if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV1")&&m_configService
            &&m_configService->observationQueue()&&!m_configService->actualRevision().isEmpty()
            &&m_welcome->expectedConfigRevisions.value(m_configService->activeProjectId())==m_configService->actualRevision()){
            m_observationSender=new ManagedObservationSender(m_configService->observationQueue(),*m_welcome,
                m_configService->activeProjectId(),[this](QByteArrayView bytes){return send(bytes);},this);
            connect(m_observationSender,&ManagedObservationSender::failed,this,[this]{closeWithReason("OBSERVATION_SENDER_FAILED");});
        }
        m_configService->protocolEvents().transport("admitted");
        startProtocolEvents();
        emit admitted();
        return;
    }
    if (!m_configService) {
        close();
        return;
    }
    if (payload.startsWith("PDP1")) {
        if (dataSuspendedByActivation()) return;
        const auto frame = PowerComm::ForwardWire::decodePartitionDataFrame(payload);
        if (!frame || !m_partitionSender || !pointContextCurrent(m_dataGeneration)
            || !m_partitionSender->receive(*frame, m_partitionClock.elapsed(), m_pointSource->latest())) {
            closeWithReason("PARTITION_ACK_REJECTED"); return;
        }
        schedulePointPump(); return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(payload);
    if (!document.isObject()) {
        close();
        return;
    }
    const QString messageType = document.object()
        .value(QStringLiteral("messageType")).toString();
    if(messageType=="ProtocolEventAck"){if(!acceptProtocolEventAck(document.object()))closeWithReason("PROTOCOL_EVENT_ACK_REJECTED");return;}
    if (messageType == QStringLiteral("PublicationQuiesce")) {
        const auto request = document.object();
        if (!m_welcome->negotiatedCapabilities.contains("publicationQuiesceV1")
            || request.size() != 9 || request["protocolVersion"] != QJsonValue("1")
            || request["schemaVersion"] != QJsonValue(1)
            || request["nodeId"] != QJsonValue(m_welcome->nodeId)
            || request["instanceId"] != QJsonValue(m_welcome->instanceId)
            || request["sessionEpoch"] != QJsonValue(QString::number(m_welcome->sessionEpoch))
            || request["projectId"] != QJsonValue(m_configService->activeProjectId())
            || request["configRevision"] != QJsonValue(m_configService->actualRevision())
            || m_welcome->expectedConfigRevisions.value(m_configService->activeProjectId()) != m_configService->actualRevision()
            || !PowerComm::ForwardWire::identifier(request["publicationId"].toString())
            || !m_publicationQuiesce.isEmpty() || m_configService->isApplying()
            || !m_protocolRequest.isEmpty() || !m_protocolReleaseRequest.isEmpty()
            || m_pendingControls || !m_controlChecks.isEmpty() || m_protocolJournalQueries
            || (m_protocolExecutor && m_protocolExecutor->busy())) { close(); return; }
        m_publicationQuiesce = request;
        stopDataSession(DataPhase::SuspendedByActivation);
        m_configService->invalidateDerivedInputs();
        auto ack = request; ack["messageType"] = "PublicationQuiesceAck";
        if (!send(QJsonDocument(ack).toJson(QJsonDocument::Compact))) close();
        return;
    }
    if (dataSuspendedByActivation()
        && (messageType == QStringLiteral("RecoveryObservationAck")
            || messageType == QStringLiteral("RecoveryObservationBoundaryAck")))
        return;
    if(messageType=="RecoveryObservationAck"){
        if(!m_observationSender||!m_observationSender->acknowledge(document.object()))closeWithReason("OBSERVATION_ACK_REJECTED");
        else schedulePointPump();
        return;
    }
    if(messageType=="RecoveryObservationBoundaryAck"){
        const auto ack=document.object();
        if(!m_recoveryFence.observation.awaitingAck()||!anchorContextCurrent()||ack.size()!=11||ack["protocolVersion"]!=QJsonValue("1")||ack["schemaVersion"]!=QJsonValue(1)
            ||ack["boundaryId"]!=QJsonValue(m_recoveryFence.observationBoundaryId)||ack["anchorId"]!=QJsonValue(m_recoveryFence.anchorId)||ack["projectId"]!=QJsonValue(m_streamIdentity.projectId)
            ||ack["nodeId"]!=QJsonValue(m_streamIdentity.nodeId)||ack["instanceId"]!=QJsonValue(m_streamIdentity.instanceId)||ack["configRevision"]!=QJsonValue(m_streamIdentity.configRevision)
            ||ack["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch))||ack["status"]!=QJsonValue("locallyPersisted")){closeWithReason("OBSERVATION_BOUNDARY_ACK_REJECTED");return;}
        if (m_handoff.elapsed.isValid()) m_handoff.boundaryMs = m_handoff.elapsed.elapsed();
        m_recoveryFence.observation.phase=RecoveryBoundary::Phase::Persisted;m_observationBoundaryDeadline.stop();schedulePointPump();return;
    }
    if(messageType=="ChannelStateRequest"){
        const auto query=document.object();
        if(!m_welcome->negotiatedCapabilities.contains("channelStateV1")||!PowerComm::ForwardWire::validChannelStateRequest(query)
            ||query["nodeId"]!=QJsonValue(m_welcome->nodeId)||query["instanceId"]!=QJsonValue(m_welcome->instanceId)
            ||query["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch))){close();return;}
        pumpChannelStates(query);return;
    }
    if (dataSuspendedByActivation() && (messageType == QStringLiteral("DataAck")
        || messageType == QStringLiteral("AlarmRecoveryAnchorAck")
        || (messageType == QStringLiteral("PointAckDeferred")
            && m_welcome->negotiatedCapabilities.contains("pointAckPreviewV1"))))
        return;
    if(messageType=="ProtocolControlJournalQuery"){receiveProtocolJournalQuery(document.object());return;}
    if(messageType=="ProtocolControlReleaseRequest"){receiveProtocolRelease(document.object());return;}
    if(messageType=="ProtocolControlReleaseAuthorizationResult"){receiveProtocolReleaseAuthorization(document.object());return;}
    const QString activeProject = m_configService->activeProjectId();
    const bool readOnlyRecovery = !activeProject.isEmpty()
        && m_welcome->expectedConfigRevisions.value(activeProject) != m_configService->actualRevision();
    if (readOnlyRecovery && messageType != QStringLiteral("QueryConfigState")) {
        close();
        return;
    }
    if(messageType=="RecoveryObservationDeferred"){
        if(!m_observationSender||!m_observationSender->defer(document.object()))closeWithReason("OBSERVATION_DEFERRAL_REJECTED");
        return;
    }
    if (m_recoveryDisplay && (messageType == "DerivedPointInput" || messageType == "ControlRequest"
        || messageType == "ProtocolControlRequest" || messageType == "ProtocolControlContextQuery")) {
        closeWithReason("RECOVERY_DISPLAY_BUSINESS_INPUT");
        return;
    }
    if(messageType=="DerivedPointInput"){
        const auto input=document.object();
        if(!PowerComm::ForwardWire::validDerivedPointInput(input)||!m_welcome->negotiatedCapabilities.contains("derivedPointInputV1")||!m_configService->derivedInputsAvailable()
            ||dataSuspendedByActivation()||m_configService->isApplying()||input["projectId"]!=QJsonValue(m_configService->activeProjectId())||input["configRevision"]!=QJsonValue(m_configService->actualRevision())
            ||input["nodeId"]!=QJsonValue(m_welcome->nodeId)||input["instanceId"]!=QJsonValue(m_welcome->instanceId)||input["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch))){close();return;}
        const auto result=m_configService->acceptDerivedInput(input);
        if(!PowerComm::ForwardWire::validDerivedPointInputResult(result)||!send(QJsonDocument(result).toJson(QJsonDocument::Compact)))close();return;
    }
    if(messageType=="ProtocolControlRequest"){receiveProtocolControl(document.object());return;}
    if(messageType=="ProtocolControlAuthorizationResult"){receiveProtocolAuthorization(document.object());return;}
    if((!m_protocolRequest.isEmpty()||!m_protocolReleaseRequest.isEmpty())&&(messageType=="ControlRequest"||messageType=="PrepareConfig"||messageType=="ActivateConfig"||messageType=="QueryConfigState")){close();return;}
    if (messageType == QStringLiteral("PrepareRuntimeBundle")
        || messageType == QStringLiteral("RuntimeBundleBlock")) {
        if (!m_protocolRequest.isEmpty() || !m_protocolReleaseRequest.isEmpty()
            || !receiveBundle(payload)) close();
        return;
    }
    if (m_bundleMetadata && m_bundleResult.isEmpty()
        && (messageType == QStringLiteral("PrepareConfig")
            || messageType == QStringLiteral("ActivateConfig")
            || messageType == QStringLiteral("QueryConfigState"))) { close(); return; }
    if(messageType=="ProtocolControlContextQuery"){
        const auto query=document.object();
        if(!m_welcome||!m_welcome->negotiatedCapabilities.contains("controlContextV1")||!PowerComm::ControlWire::validContextQuery(query)
            ||query["nodeId"]!=QJsonValue(m_welcome->nodeId)||query["instanceId"]!=QJsonValue(m_welcome->instanceId)
            ||query["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch))){close();return;}
        send(QJsonDocument(PowerComm::ControlWire::contextResult(query,protocolContextGeneration(query))).toJson(QJsonDocument::Compact));return;
    }
    if (messageType == QStringLiteral("ControlAuthorizationResult")) {
        const auto result=document.object();const auto id=result.value("requestId").toString();
        if(!m_controlChecks.contains(id))return;
        auto promise=m_controlChecks.take(id);const auto request=m_controlCheckRequests.take(id);
        const bool allowed=result.size()==10&&result.value("protocolVersion")==QJsonValue(1)
            &&result.value("commandId")==request.value("commandId")&&result.value("projectId")==request.value("projectId")
            &&result.value("nodeId")==request.value("nodeId")&&result.value("instanceId")==request.value("instanceId")
            &&result.value("sessionEpoch")==request.value("sessionEpoch")
            &&result.value("requestSha256")==request.value("command").toObject().value("requestSha256")
            &&result.value("authorized")==QJsonValue(true)&&controlAllowed(request);
        promise->addResult(allowed);promise->finish();
    } else if (messageType == QStringLiteral("ControlRequest")) {
        receiveControl(document.object());
    } else if (messageType == QStringLiteral("PointAckDeferred")) {
        if (!acceptPointDeferral(document.object())) closeWithReason("POINT_ACK_DEFERRAL_REJECTED");
    } else if (messageType == QStringLiteral("DataAck")) {
        const auto object = document.object();
        if (object.value(QStringLiteral("streamKind")) == QStringLiteral("event")) {
            if (!m_eventSender || !m_eventSender->acknowledge(object)) closeWithReason("EVENT_ACK_REJECTED");
        } else if (!acceptPointAck(object)) closeWithReason("POINT_ACK_REJECTED");
    } else if (messageType == QStringLiteral("AlarmRecoveryAnchorAck")) {
        if (!acceptAnchorAck(document.object())) closeWithReason("ANCHOR_ACK_REJECTED");
    } else if (messageType == QStringLiteral("QueryConfigState")) {
        QByteArray response;
        if (!m_hello.capabilities.contains(QStringLiteral("configStateQuery"))
            || !m_configService->configStateResponse(payload, *m_welcome, &response)
            || !send(response)) close();
    } else if (messageType == QStringLiteral("PrepareConfig")) {
        if (!m_publicationQuiesce.isEmpty()
            && (document.object()["publicationId"] != m_publicationQuiesce["publicationId"]
                || document.object()["projectId"] != m_publicationQuiesce["projectId"])) { close(); return; }
        QByteArray result;
        if (!m_configService->prepare(payload, *m_welcome, &result,
                                      m_factory, m_hello.capabilities)
            || !send(result)) close();
    } else if (messageType == QStringLiteral("ActivateConfig")) {
        if (!m_configService->activate(payload, *m_welcome)) close();
        else { m_bundleDeadline.stop();m_bundleMetadata.reset();resetBundleWork();m_bundleResult.clear(); }
    } else {
        close();
    }
}

bool ManagedScadaTlsClient::receiveBundle(QByteArrayView payload)
{
    using namespace PowerComm::ForwardWire;
    const auto message = decodeRuntimeBundleMessage(payload);
    if (!message || !m_welcome || !m_configService || m_configService->isApplying()
        || !m_welcome->negotiatedCapabilities.contains("runtimeBundleV1")
        || !m_welcome->negotiatedCapabilities.contains("partitionedPointStreamV1")) return false;
    const auto &id = message->identity;
    if (id.nodeId != m_welcome->nodeId || id.instanceId != m_welcome->instanceId
        || id.sessionEpoch != m_welcome->sessionEpoch
        || !m_welcome->expectedConfigRevisions.contains(id.projectId)) return false;
    RuntimeBundleMessage ack;
    ack.kind = RuntimeBundleMessageKind::Ack;
    ack.identity = id;
    if (message->kind == RuntimeBundleMessageKind::Begin) {
        if (message->expectedActualRevision != m_configService->actualRevision()
            || message->expectedActualRevision != m_welcome->expectedConfigRevisions.value(id.projectId)) return false;
        if (message->manifest.schemaVersion == 2
            && (!message->requiredCapabilities.contains("pointSnapshotCompactV2")
                || !m_welcome->negotiatedCapabilities.contains("pointSnapshotCompactV2"))) return false;
        if (!message->manifest.iec104ControlInventory.isEmpty()
            && (!message->requiredCapabilities.contains("iec104ControlInventoryV1")
                || !m_welcome->negotiatedCapabilities.contains("iec104ControlInventoryV1"))) return false;
        for (const auto &cap : message->requiredCapabilities)
            if (!m_hello.capabilities.contains(cap)) return false;
        if (m_bundleMetadata) {
            if (encodeRuntimeBundleMessage(*m_bundleMetadata) != payload) return false;
        } else {
            if (!m_bundleBudget.valid()) return false;
            qsizetype artifactBytes = 0;
            for (const auto &block : message->manifest.blocks) artifactBytes += block.byteCount;
            if (artifactBytes > m_bundleBudget.maximumArtifactBytes) return false;
            ConfigContext context{id.projectId, id.nodeId, id.instanceId, id.sessionEpoch,
                                  id.publicationId, id.revisionId, id.manifestSha256};
            const auto root = m_configService->bundleStagingPath(context, message->manifest, *m_welcome);
            if (!root) return false;
            m_bundleWork = std::make_shared<BundleWorkState>();
            m_bundleWork->root = *root;
            m_bundleWork->publicationId = id.publicationId;
            if (!m_bundleWork->staging.begin(message->manifest)) { m_bundleWork.reset(); return false; }
            m_bundleMetadata = *message;
            m_bundleResult.clear();
        }
        ack.blockIndex = -1;
        ack.ackSha256 = id.manifestSha256;
    } else if (message->kind == RuntimeBundleMessageKind::Block) {
        if (!m_bundleMetadata || !(m_bundleMetadata->identity == id)
            || message->blockIndex < 0 || message->blockIndex >= m_bundleMetadata->manifest.blocks.size()) return false;
        if (!m_bundleWork || m_bundlePendingBlocks >= m_bundleBudget.maximumPendingBlocks
            || message->block.size() > m_bundleBudget.maximumPendingBytes - m_bundlePendingBytes) return false;
        ++m_bundlePendingBlocks;
        m_bundlePendingBytes += message->block.size();
        m_bundleQueue.enqueue({message->blockIndex, message->block});
        if (m_bundleResult.isEmpty() && !m_bundleFinalizing) m_bundleDeadline.start(30000);
        pumpBundleWork();
        return true;
    } else return false;
    const auto encodedAck = encodeRuntimeBundleMessage(ack);
    if (encodedAck.isEmpty() || !send(encodedAck)) return false;
    if (m_bundleResult.isEmpty()) m_bundleDeadline.start(30000);
    return true;
}

void ManagedScadaTlsClient::resetBundleWork()
{
    ++m_bundleWorkGeneration;
    if (m_bundleWork) m_bundleWork->cancelled = true;
    m_bundleWork.reset();
    m_bundleQueue.clear();
    m_bundlePendingBlocks = m_bundlePendingBytes = 0;
    m_bundleBusy = m_bundleFinalizeRequested = m_bundleFinalizing = false;
}

void ManagedScadaTlsClient::pumpBundleWork()
{
    using namespace PowerComm::ForwardWire;
    if (m_bundleBusy || !m_bundleWork || !m_bundleMetadata) return;
    const auto state = m_bundleWork;
    const auto generation = m_bundleWorkGeneration;
    const auto metadata = *m_bundleMetadata;
    if (!m_bundleQueue.isEmpty()) {
        auto item = m_bundleQueue.dequeue();
        const auto bytes = item.bytes.size();
        const auto index = item.index;
        m_bundleBusy = true;
        m_bundlePool.start(QRunnable::create([this, state, generation, metadata, item = std::move(item), bytes, index]() mutable {
            bool okay = false, complete = false;
            try {
                if (!state->cancelled && !QFileInfo(state->root).isSymLink() && QDir().mkpath(state->root)
                    && RuntimeBundleStore(state->root).stageBlock(state->publicationId, metadata.manifest, index, item.bytes)) {
                    okay = state->completed.has_value() || state->staging.accept(index, std::move(item.bytes));
                    complete = okay && !state->completed && state->staging.complete();
                }
            } catch (...) { okay = false; }
            QMetaObject::invokeMethod(this, [this, state, generation, metadata, index, bytes, okay, complete] {
                if (generation != m_bundleWorkGeneration || state != m_bundleWork) return;
                m_bundleBusy = false;
                --m_bundlePendingBlocks;
                m_bundlePendingBytes -= bytes;
                if (!okay || !m_active || !m_welcome || !m_configService || !m_bundleMetadata
                    || !(metadata.identity == m_bundleMetadata->identity)
                    || metadata.identity.sessionEpoch != m_welcome->sessionEpoch
                    || m_configService->isApplying()) { closeWithReason("BUNDLE_BLOCK_FAILED"); return; }
                RuntimeBundleMessage ack;
                ack.kind = RuntimeBundleMessageKind::Ack;
                ack.identity = metadata.identity;
                ack.blockIndex = index;
                ack.ackSha256 = metadata.manifest.blocks.at(index).sha256;
                const auto encoded = encodeRuntimeBundleMessage(ack);
                if (encoded.isEmpty() || !send(encoded)) { closeWithReason("BUNDLE_ACK_FAILED"); return; }
                if (complete && m_bundleResult.isEmpty()) m_bundleFinalizeRequested = true;
                if (m_bundleResult.isEmpty() && !m_bundleFinalizing) m_bundleDeadline.start(30000);
                pumpBundleWork();
            }, Qt::QueuedConnection);
        }));
        return;
    }
    if (!m_bundleFinalizeRequested || !m_bundleResult.isEmpty()) return;
    m_bundleFinalizeRequested = false;
    m_bundleBusy = true;
    m_bundleFinalizing = true;
    // Validation can be much longer than a block write for a 100k-point model.
    m_bundleDeadline.start(120000);
    m_bundlePool.start(QRunnable::create([this, state, generation, metadata] {
        bool okay = false;
        try {
            if (!state->cancelled) {
                auto bundle = state->staging.take();
                if (bundle && RuntimeBundleStore(state->root).stage(state->publicationId, *bundle, nullptr, &state->decoded)) {
                    state->completed = std::move(*bundle);
                    okay = true;
                }
            }
        } catch (...) { okay = false; }
        QMetaObject::invokeMethod(this, [this, state, generation, metadata, okay] {
            if (generation != m_bundleWorkGeneration || state != m_bundleWork) return;
            m_bundleBusy = false;
            m_bundleFinalizing = false;
            if (!okay || !m_active || !m_welcome || !m_configService || !m_bundleMetadata
                || !(metadata.identity == m_bundleMetadata->identity)
                || metadata.identity.sessionEpoch != m_welcome->sessionEpoch || !state->completed || !state->decoded) {
                closeWithReason("BUNDLE_VALIDATION_FAILED"); return;
            }
            const auto &id = metadata.identity;
            PrepareConfig request;
            request.context = {id.projectId, id.nodeId, id.instanceId, id.sessionEpoch,
                               id.publicationId, id.revisionId, id.manifestSha256};
            request.expectedActualRevision = metadata.expectedActualRevision;
            request.initiatedBy = metadata.initiatedBy;
            request.requiredCapabilities = metadata.requiredCapabilities;
            if (!m_configService->prepareStagedBundle(std::move(request), std::move(*state->completed), std::move(*state->decoded), *m_welcome,
                                                       &m_bundleResult, m_factory, m_hello.capabilities)
                || !send(m_bundleResult)) { closeWithReason("BUNDLE_PREPARE_FAILED"); return; }
            m_bundleDeadline.stop();
            pumpBundleWork();
        }, Qt::QueuedConnection);
    }));
}

quint64 ManagedScadaTlsClient::protocolContextGeneration(const QJsonObject &q) const {
    if(!m_active||!m_socket.isEncrypted()||!m_welcome||!m_configService||dataSuspendedByActivation()||!m_pointSource||!m_pointSource->canStream()
        ||q["projectId"].toString()!=m_configService->activeProjectId()||q["configRevision"].toString()!=m_configService->actualRevision()
        ||m_welcome->expectedConfigRevisions.value(m_configService->activeProjectId())!=m_configService->actualRevision())return 0;
    const auto binding=m_pointSource->bindings().constFind(q["pointId"].toString());const auto observation=m_pointSource->latest().constFind(q["pointId"].toString());
    if(binding==m_pointSource->bindings().cend()||observation==m_pointSource->latest().cend()||binding->id.value!=q["bindingId"].toString()
        ||binding->channelId.value!=q["channelId"].toString()||QString::number(observation->propagation.originGeneration)!=q["sourceGeneration"].toString())return 0;
    const auto &quality=observation->current.quality;
    if(quality.validity!=PowerComm::App::Validity::Good||quality.oldData||quality.blocked||quality.substituted||quality.failure||quality.inconsistent||quality.test)return 0;
    auto &runtime=m_configService->runtime();
    for(const auto &channel:runtime.project().channels){
        if(channel.id.value!=q["channelId"].toString())continue;
        if(!channel.enabled||channel.protocol!=PowerComm::App::ProtocolKind::Iec104||channel.role!=PowerComm::App::ChannelRole::Client
            ||int(std::get<PowerComm::App::Iec104ClientConfig>(channel.config).commonAddress)!=q["commonAddress"].toInt())return 0;
        const auto stats=runtime.channelManager()->statistics(channel.id);
        return stats&&stats.value().state==PowerComm::App::ChannelState::Running?stats.value().generation:0;
    }
    return 0;
}

bool ManagedScadaTlsClient::controlAllowed(const QJsonObject &r) const
{
    const auto now=QDateTime::currentDateTimeUtc();
    const auto grant=QDateTime::fromString(r.value("grantUntil").toString(),Qt::ISODateWithMs);
    const auto c=r.value("command").toObject(),t=c.value("target").toObject();
    const auto deadline=QDateTime::fromString(c.value("deadline").toString(),Qt::ISODateWithMs);
    if(!validSimulationControlCommand(c) || m_controlStopping || !m_protocolReleaseRequest.isEmpty() || m_controlJournal.isEmpty() || !m_active || !m_socket.isEncrypted()
        || !m_welcome || !m_configService || dataSuspendedByActivation()
        || !m_welcome->negotiatedCapabilities.contains("controlSimulationV1")
        || r.value("protocolVersion")!=QJsonValue(1) || r.value("messageType")!=QJsonValue("ControlRequest")
        || r.value("nodeId").toString()!=m_welcome->nodeId || r.value("instanceId").toString()!=m_welcome->instanceId
        || r.value("sessionEpoch").toString()!=QString::number(m_welcome->sessionEpoch)
        || c.value("executionGeneration").toString()!=QString::number(m_welcome->sessionEpoch)
        || r.value("commandId")!=c.value("commandId") || r.value("projectId")!=c.value("projectId")
        || r.value("projectId").toString()!=m_configService->activeProjectId()
        || t.value("nodeId").toString()!=m_welcome->nodeId || t.value("executionMode")!=QJsonValue("simulation")
        || t.value("enabled")!=QJsonValue(true) || c.value("status")!=QJsonValue("dispatching")
        || c.value("archived")!=QJsonValue(false) || !grant.isValid() || grant<=now || grant>now.addSecs(2)
        || !deadline.isValid() || deadline<=now || grant>deadline
        || t.value("configRevision").toString()!=m_configService->actualRevision()
        || m_welcome->expectedConfigRevisions.value(m_configService->activeProjectId())!=m_configService->actualRevision()
        || !m_pointSource || !m_pointSource->canStream())return false;
    QJsonObject immutable;for(const auto&key:{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","deadline"})immutable.insert(key,c.value(key));
    if(QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(immutable).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex())!=c.value("requestSha256").toString())return false;
    const auto actor=c.value("actor").toObject(),approver=c.value("approver").toObject();
    if(actor.value("actorId").toString().isEmpty() || (actor.value("subjectType")==QJsonValue("system") ? !m_welcome->negotiatedCapabilities.contains("controlAutomaticSimulationV1") : actor.value("sessionId").toString().isEmpty()) || actor.value("authzVersion").toString().toULongLong()==0
        || (t.value("approvalRequired").toBool() && (approver.value("actorId").toString().isEmpty()
            || approver.value("actorId")==actor.value("actorId") || approver.value("authzVersion").toString().toULongLong()==0)))return false;
    const auto point=t.value("pointId").toString();const auto binding=m_pointSource->bindings().constFind(point);
    const auto observation=m_pointSource->latest().constFind(point);
    if(binding==m_pointSource->bindings().cend() || observation==m_pointSource->latest().cend()
        || binding->id.value!=t.value("targetBindingId").toString()
        || QString::number(observation->propagation.originGeneration)!=t.value("sourceGeneration").toString())return false;
    const auto &q=observation->current.quality;
    return q.validity==PowerComm::App::Validity::Good && !q.oldData && !q.blocked && !q.substituted && !q.failure && !q.inconsistent && !q.test;
}

void ManagedScadaTlsClient::checkControlAuthorization(const QJsonObject &request,std::shared_ptr<QPromise<bool>> promise)
{
    if(m_controlChecks.size()>=16||!controlAllowed(request)){promise->addResult(false);promise->finish();return;}
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject challenge{{"protocolVersion",1},{"messageType","ControlAuthorizationCheck"},{"requestId",id},
        {"commandId",request.value("commandId")},{"projectId",request.value("projectId")},{"nodeId",request.value("nodeId")},
        {"instanceId",request.value("instanceId")},{"sessionEpoch",request.value("sessionEpoch")},
        {"requestSha256",request.value("command").toObject().value("requestSha256")}};
    if(!send(QJsonDocument(challenge).toJson(QJsonDocument::Compact))){promise->addResult(false);promise->finish();return;}
    m_controlChecks.insert(id,promise);m_controlCheckRequests.insert(id,request);
    QTimer::singleShot(1500,this,[this,id]{if(!m_controlChecks.contains(id))return;auto p=m_controlChecks.take(id);m_controlCheckRequests.remove(id);p->addResult(false);p->finish();});
}

void ManagedScadaTlsClient::receiveControl(const QJsonObject &request)
{
    auto rejected=[&] {QJsonObject result{{"protocolVersion",1},{"messageType","ControlResult"},{"commandId",request.value("commandId")},
        {"projectId",request.value("projectId")},{"nodeId",request.value("nodeId")},{"instanceId",request.value("instanceId")},
        {"sessionEpoch",request.value("sessionEpoch")},{"requestSha256",request.value("command").toObject().value("requestSha256")},{"state","rejected"},{"reasonCode","CONTROL_FINAL_GUARD_REJECTED"},{"simulation",true}};
        send(QJsonDocument(result).toJson(QJsonDocument::Compact));};
    if(m_pendingControls>=16 || !controlAllowed(request)){rejected();return;}
    ++m_pendingControls;
    const QPointer<ManagedScadaTlsClient> self(this);const auto path=m_controlJournal;
    m_controlPool.start([self,path,request]{
        auto authorize=[self,request] {
            auto p=std::make_shared<QPromise<bool>>();p->start();auto f=p->future();
            if(!self)return false;
            QMetaObject::invokeMethod(self,[self,request,p]{if(self)self->checkControlAuthorization(request,p);else{p->addResult(false);p->finish();}},Qt::QueuedConnection);
            QDeadlineTimer deadline(1800);while(!f.isFinished()&&!deadline.hasExpired())QThread::msleep(2);
            return f.isFinished()&&f.result();
        };
        auto result=PowerCommForwarder::Infrastructure::ControlSimulationRepository::execute(path,request,authorize);
        if(self)QMetaObject::invokeMethod(self,[self,result,request]{if(!self)return;--self->m_pendingControls;
            if(self->m_welcome&&request.value("sessionEpoch").toString()==QString::number(self->m_welcome->sessionEpoch))
                self->send(QJsonDocument(result).toJson(QJsonDocument::Compact));},Qt::QueuedConnection);
    });
}

bool ManagedScadaTlsClient::beginPointJournal(ManagedPointSource *source)
{
    m_streamIdentity.streamId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_streamIdentity.snapshotId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_receivedAckNextSequence = m_highestQueuedNextSequence = 0;
    QString error;
    if (!m_pointJournal.begin(m_streamIdentity, source->bindings(), source->lastStoreSequence(), &error)
        || !m_pointJournal.seed(source->latest(), &error)) {
        failPointStream(error);
        return false;
    }
    return true;
}

void ManagedScadaTlsClient::startPointStream()
{
    if (m_hello.appliedConfigRevision.isEmpty()) return;
    if (!m_configService || !m_welcome) { close(); return; }
    if (!m_configService->realtimeOnly()
        && !m_hello.capabilities.contains(QStringLiteral("pointUpdateBatch"))) return;
    ManagedPointSource *source = m_configService->pointSource();
    const QString projectId = m_configService->activeProjectId();
    const QString revision = m_configService->actualRevision();
    // A version mismatch permits authenticated read-only recovery queries;
    // neither point data nor event delivery is enabled on that session.
    if (!projectId.isEmpty() && m_welcome->expectedConfigRevisions.contains(projectId)
        && m_welcome->expectedConfigRevisions.value(projectId) != revision
        && m_hello.capabilities.contains(QStringLiteral("configStateQuery"))) return;
    if (!source || !source->canStream() || projectId.isEmpty()
        || revision.isEmpty() || revision != m_hello.appliedConfigRevision
        || m_welcome->expectedConfigRevisions.value(projectId) != revision) {
        close();
        return;
    }
    if (m_configService->realtimeOnly()) {
        const auto *plan = m_configService->partitionPlan();
        const auto &caps = m_welcome->negotiatedCapabilities;
        if (!plan || plan->projectId != projectId || plan->revisionId != revision
            || plan->nodeId != m_welcome->nodeId
            || source->thread() != thread() || m_configService->thread() != thread()
            || !caps.contains("runtimeBundleV1") || !caps.contains("partitionedPointStreamV1")
            || (plan->schemaVersion == 2 && !caps.contains("pointSnapshotCompactV2"))) {
            failPointStream(QStringLiteral("PARTITIONED_STREAM_CONTEXT")); return;
        }
        auto sender = std::make_unique<PartitionedPointSender>();
        PartitionSenderBudget budget;
        budget.maxFrameBytes = qMin(m_welcome->maxBatchBytes,
            int(PowerComm::ForwardWire::PartitionDataFrameLimits::CompleteFrameBytes));
        budget.timeoutMs = qBound(1000, m_pointAckTimeoutMs, 300000);
        PartitionedJournalBudget journalBudget;
        if (plan->schemaVersion == 2) {
            journalBudget.partitionUpdates = 100000; journalBudget.nodeUpdates = 100000;
            journalBudget.partitionBytes = 64 * 1024 * 1024; journalBudget.nodeBytes = 128 * 1024 * 1024;
            journalBudget.maxSnapshotBytes = 128 * 1024 * 1024; journalBudget.inFlightBytes = 256 * 1024 * 1024;
        }
        QString error;
        if (!sender->begin(*plan, m_welcome->instanceId, m_welcome->sessionEpoch,
                source->bindings(), source->lastStoreSequence(), source->latest(), journalBudget, budget, &error,
                plan->schemaVersion == 2)) {
            failPointStream(error); return;
        }
        m_partitionSender = std::move(sender); m_partitionClock.start(); m_pointSource = source;
        m_lastPartitionDiagnosticMs = 0;
        m_partitionFirstValuesComplete = false;
        m_dataPhase = DataPhase::Streaming;
        const quint64 generation = ++m_dataGeneration;
        m_pointObservedConnection = connect(source, &ManagedPointSource::projectedObserved,
            this, [this, generation](const ProjectedPointObservation &observation) {
                if (!pointContextCurrent(generation) || !m_partitionSender) return;
                QString error;
                if (!m_partitionSender->observe(observation, &error)) { failPointStream(error); return; }
                schedulePointPump();
            }, Qt::DirectConnection);
        m_pointInvalidatedConnection = connect(source, &ManagedPointSource::invalidated,
            this, [this, generation] { if (pointContextCurrent(generation)) closeWithReason("POINT_SOURCE_INVALIDATED"); },
            Qt::DirectConnection);
        m_partitionDeadlineTimer.start(); schedulePointPump(); return;
    }
    for (const auto &binding : source->bindings()) {
        if (std::holds_alternative<PowerComm::App::Iec61850Address>(binding.address)
            && !m_welcome->negotiatedCapabilities.contains("iec61850DataV1")) {
            qWarning() << "IEC61850 point stream retained: peer did not negotiate iec61850DataV1";
            return;
        }
    }
    if (m_welcome->negotiatedCapabilities.contains("pointDependencyIsolationV1")) {
        m_pointSource = source;
        if (source->thread() != thread() || !source->setDependencyIsolation(true)) {
            failPointStream(QStringLiteral("COVERAGE_SOURCE_CONTEXT")); return;
        }
        m_coverageCatalog = source->coverageCatalog();
        if (m_coverageCatalog.size() != source->bindings().size()) {
            source->setDependencyIsolation(false);
            failPointStream(QStringLiteral("COVERAGE_CATALOG_INVALID")); return;
        }
        m_coverageDigest = PowerComm::ForwardWire::pointCoverageCatalogDigest(projectId, revision,
            m_hello.nodeId, m_coverageCatalog);
        if (m_coverageDigest.isEmpty()) { source->setDependencyIsolation(false); close(); return; }
    }
    if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")&&!m_configService->enableObservationMono()){closeWithReason("MONO_ENABLE_FAILED");return;}
    // Raw backlog may need many individually acknowledged windows before a
    // snapshot can freeze. Its sender owns those deadlines; the new boundary
    // deadline begins below only when its exact cursor is requested.
    m_streamIdentity = {projectId, m_hello.nodeId, m_hello.instanceId, revision, {}, {}};
    if (!beginPointJournal(source)) return;
    m_pointSource = source;
    m_dataPhase = DataPhase::Streaming;
    const quint64 generation = ++m_dataGeneration;
    m_firstValuesClock.start();
    m_pointObservedConnection = connect(source, &ManagedPointSource::projectedObserved,
        this, [this, generation](const ProjectedPointObservation &observation) {
            if (!pointContextCurrent(generation)) return;
            const auto &event = observation.event();
            const auto source=m_pointSource->bindings().constFind(event.current.pointId.value);
            if (m_coverageDigest.isEmpty()&&(m_recoveryDisplay||m_handoff.preview||m_recoveryFence.anchor.pending())&&source!=m_pointSource->bindings().cend()
                &&(event.propagation.originBindingId!=source->id||event.propagation.originChannelId!=source->channelId
                    ||m_recoveryFence.sourceGenerations.value(source->id.value)!=event.propagation.originGeneration)) {
                closeWithReason(m_recoveryDisplay ? "DISPLAY_INPUT_SOURCE_CHANGED" : "ANCHOR_INPUT_SOURCE_CHANGED");return;
            }
            QString error;
            if (!m_pointJournal.observe(observation, &error)) {
                failPointStream(error);
                return;
            }
            schedulePointPump();
        });
    m_pointInvalidatedConnection = connect(source, &ManagedPointSource::invalidated,
        this, [this, generation]{if(pointContextCurrent(generation))closeWithReason("POINT_SOURCE_INVALIDATED");});
    if (!m_coverageDigest.isEmpty()) {
        m_channelUnavailableConnection = connect(source, &ManagedPointSource::channelUnavailable,
            this, [this, generation](const QString &channel) {
                if (!pointContextCurrent(generation)) return;
                QString error;
                if (!m_pointJournal.invalidateScope(channel, true, &error)) { failPointStream(error); return; }
                schedulePointPump();
            }, Qt::DirectConnection);
        m_localInvalidationConnection = connect(source, &ManagedPointSource::localInvalidationAdvanced,
            this, [this, generation](quint64 sequence) {
                if (!pointContextCurrent(generation)) return;
                QString error;
                if (!m_pointJournal.advanceLocalInvalidation(sequence, &error)) failPointStream(error);
            }, Qt::DirectConnection);
    }
    schedulePointPump();
}

bool ManagedScadaTlsClient::pointContextCurrent(quint64 generation) const
{
    return m_active && m_welcome && m_pointSource
        && m_dataPhase == DataPhase::Streaming && generation == m_dataGeneration;
}

void ManagedScadaTlsClient::stopDataSession(DataPhase phase)
{
    // Invalidate queued owner callbacks before disconnecting their producers.
    // Activation keeps the authenticated configuration reply channel alive.
    m_dataPhase = phase;
    ++m_dataGeneration;
    if(m_typedProtocolCurrent)m_typedProtocolCurrent->store(false,std::memory_order_release);
    if (m_eventSender) m_eventSender->suspend();
    if (m_observationSender) m_observationSender->suspend();
    m_pointPumpTimer.stop();
    m_previewTimer.stop();
    m_handoff = {};
    m_firstValuesClock.invalidate();
    m_partitionDeadlineTimer.stop();
    m_partitionWrites.clear();
    if (m_partitionSender) { m_partitionSender->clear(); m_partitionSender.reset(); }
    m_pointAckDeadline.stop();
    m_anchorDeadline.stop();
    m_observationBoundaryDeadline.stop();
    for (auto *connection : {&m_pointObservedConnection, &m_pointInvalidatedConnection,
                            &m_recoveryCursorConnection, &m_observationCursorConnection,
                            &m_channelUnavailableConnection, &m_localInvalidationConnection, &m_recoveryChannelConnection}) {
        QObject::disconnect(*connection);
        *connection = {};
    }
    if (m_pointSource) m_pointSource->setDependencyIsolation(false);
    m_pointSource.clear();
    m_coverageCatalog.clear(); m_coverageDigest.clear();
    m_recoveryFence = {};
    m_recoveryDisplay = false;
    m_snapshotFrames.clear();
    m_nextSnapshotFrame = 0;
    m_highestQueuedNextSequence = m_receivedAckNextSequence = 0;
}

void ManagedScadaTlsClient::schedulePointPump()
{
    if (pointContextCurrent(m_dataGeneration)
        && !m_pointPumpTimer.isActive()) m_pointPumpTimer.start(0);
}

void ManagedScadaTlsClient::watchPreviewChannels()
{
    const quint64 generation = m_dataGeneration;
    m_recoveryChannelConnection = connect(m_configService->runtime().channelManager(),
        &PowerComm::App::ChannelManager::channelStateChanged, this, [this, generation] {
            if (generation == m_dataGeneration && (m_recoveryDisplay || m_handoff.preview)
                && (!m_pointSource || !m_pointSource->hasCurrentInputGenerations()))
                closeWithReason("DISPLAY_CHANNEL_INVALIDATED");
        });
}

bool ManagedScadaTlsClient::acceptPointDeferral(const QJsonObject &notice)
{
    if (!pointContextCurrent(m_dataGeneration) || m_partitionSender || !m_coverageDigest.isEmpty()
        || !m_welcome->negotiatedCapabilities.contains("pointAckPreviewV1")
        || !m_publicationQuiesce.isEmpty() || m_recoveryDisplay || m_handoff.elapsed.isValid()
        || m_recoveryFence.anchor.phase != RecoveryBoundary::Phase::Persisted
        || m_recoveryFence.observation.phase != RecoveryBoundary::Phase::Persisted
        || !m_receivedAckNextSequence || m_receivedAckNextSequence >= m_highestQueuedNextSequence
        || m_pointAckDeadline.remainingTime() <= 0 || m_pointJournal.previewedUpdates())
        return false;
    const QJsonObject expected{{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "PointAckDeferred"}, {"projectId", m_streamIdentity.projectId},
        {"nodeId", m_streamIdentity.nodeId}, {"instanceId", m_streamIdentity.instanceId},
        {"configRevision", m_streamIdentity.configRevision}, {"streamId", m_streamIdentity.streamId},
        {"sessionEpoch", QString::number(m_welcome->sessionEpoch)},
        {"nextSequence", QString::number(m_highestQueuedNextSequence)}};
    if (notice != expected || !anchorContextCurrent() || !m_pointSource->hasCurrentInputGenerations())
        return false;

    // The in-flight batch has already left the send journal. Its successor
    // is the first previewable update. Keep the real ACK and deadline intact.
    m_handoff.deferredNext = m_highestQueuedNextSequence;
    m_handoff.preview = true;
    m_handoff.elapsed.start();
    watchPreviewChannels();
    m_previewTimer.start();
    return true;
}

void ManagedScadaTlsClient::pumpHandoffPreview()
{
    // Read and timer callbacks can arrive ahead of a queued timeout.
    if (m_handoff.deferredNext && m_receivedAckNextSequence < m_handoff.deferredNext
        && m_pointAckDeadline.remainingTime() <= 0) {
        closeWithReason("POINT_ACK_TIMEOUT");
        return;
    }
    if (!m_handoff.preview || !pointContextCurrent(m_dataGeneration)
        || !m_receivedAckNextSequence || m_socket.bytesToWrite() > 64 * 1024
        || m_pointJournal.pendingCount() == m_pointJournal.previewedUpdates()) return;
    if (m_handoff.batches >= PointStreamJournal::MaximumHandoffBatches
        || m_handoff.updates > PointStreamJournal::MaximumPendingUpdates - PointStreamJournal::MaximumBatchUpdates) {
        m_previewTimer.stop();
        return;
    }
    // TLS preserves ordering. A preview never consumes the journal, moves
    // either ACK or restarts a deadline. Normal traffic gets first use of
    // the socket, with at most one extra bounded frame per timer tick.
    const int before = m_pointJournal.previewedUpdates();
    const int limit = std::min(m_welcome->maxBatchBytes, PointSnapshotEncoder::MaximumMessageBytes);
    QByteArray payload;
    QString error;
    if (!m_pointJournal.prepareHandoffPreview(limit, &payload, &error)) {
        // An update may fit the ordinary frame but not the longer preview
        // type. Fall back to the original delivery for the remaining suffix.
        m_previewTimer.stop();
        qWarning() << "HANDOFF_PREVIEW_STOPPED" << error;
        return;
    }
    if (!send(payload)) { close(); return; }
    ++m_handoff.batches;
    m_handoff.updates += m_pointJournal.previewedUpdates() - before;
}

void ManagedScadaTlsClient::finishHandoff()
{
    m_previewTimer.stop();
    QObject::disconnect(m_recoveryChannelConnection);
    m_recoveryChannelConnection = {};
    if (m_handoff.deferredNext) {
        qInfo() << "POINT_ACK_PREVIEW_TIMING" << "next=" << m_handoff.deferredNext
                << "issued_ms=" << m_handoff.elapsed.elapsed()
                << "preview_batches=" << m_handoff.batches << "preview_updates=" << m_handoff.updates
                << "pending=" << m_pointJournal.pendingCount();
    } else {
        qInfo() << "RECOVERY_HANDOFF_TIMING" << "preview=" << m_handoff.preview
                << "sent_ms=" << m_handoff.sentMs << "anchor_ms=" << m_handoff.anchorMs
                << "boundary_ms=" << m_handoff.boundaryMs << "issued_ms=" << m_handoff.elapsed.elapsed()
                << "preview_batches=" << m_handoff.batches << "preview_updates=" << m_handoff.updates
                << "pending=" << m_pointJournal.pendingCount();
    }
    m_handoff = {};
}

void ManagedScadaTlsClient::pumpPointStream()
{
    if (!pointContextCurrent(m_dataGeneration)) return;
    if (m_partitionSender) { pumpPartitionStream(); return; }
    if (m_recoveryFence.anchor.awaitingCursor() || m_recoveryFence.observation.awaitingCursor()) return;
    const auto &caps = m_welcome->negotiatedCapabilities;
    const bool partialDisplay = m_coverageDigest.isEmpty() && caps.contains("pointDisplaySubsetV1")
        && m_pointSource->latest().size() != m_pointSource->bindings().size();
    if(!partialDisplay&&caps.contains("recoveryObservationsV2")&&m_configService&&!m_configService->observationMonoAvailable()){if(!m_configService->recoveryCaptureValid()||m_configService->observationQueue()->status()["recordSchemaVersion"]==QJsonValue(2)){closeWithReason("MONO_CAPTURE_NOT_READY_INVALID");return;}QTimer::singleShot(10,this,&ManagedScadaTlsClient::schedulePointPump);return;}
    if (m_pointJournal.state() == PointStreamJournal::State::ResyncRequired) {
        close();
        return;
    }
    const int limit = std::min(m_welcome->maxBatchBytes,
                               PointSnapshotEncoder::MaximumMessageBytes);
    const bool collecting = m_pointJournal.state() == PointStreamJournal::State::Collecting;
    const bool subset = m_coverageDigest.isEmpty() && (caps.contains(QStringLiteral("pointDisplaySubsetV1")) || (caps.contains(QStringLiteral("pointSnapshotSubsetV1"))
        && !caps.contains(QStringLiteral("alarmRecoveryAnchorV1"))
        && !caps.contains(QStringLiteral("recoveryObservationsV1"))
        && !caps.contains(QStringLiteral("recoveryObservationsV2"))));
    if (collecting && m_coverageDigest.isEmpty() && m_pointSource->latest().size() != m_pointSource->bindings().size()) {
        if (!subset || m_pointSource->latest().isEmpty()) return;
        const auto elapsed = m_firstValuesClock.elapsed();
        if (elapsed < 1000) {
            m_pointPumpTimer.start(int(1000 - elapsed));
            return;
        }
    }

    // The display and business streams share one bounded point journal. Do
    // not replace its identity while any delivered display bytes lack an ACK.
    const bool displayAcknowledged = m_recoveryDisplay && m_snapshotFrames.isEmpty()
        && m_highestQueuedNextSequence && m_receivedAckNextSequence == m_highestQueuedNextSequence;
    if ((collecting || displayAcknowledged) && !partialDisplay && caps.contains("recoveryObservationBoundariesV1")) {
        if (!m_configService || !m_configService->observationQueue() || !m_observationSender) return;
        const auto status = m_configService->observationQueue()->status();
        const bool nearTail = m_observationSender->snapshotTailWithinBudget(status,
            m_configService->captureId(), m_configService->lastObservedInputStoreSequence());
        if (collecting && !nearTail) {
            if (!caps.contains("recoveryPointDisplayV1") || !m_coverageDigest.isEmpty()
                || !status["ready"].toBool() || !status["captureActive"].toBool()
                || !m_configService->observationCaptureEnabled() || !m_configService->canRecoveryAnchor()
                || m_configService->isApplying() || m_configService->actualRevision() != m_streamIdentity.configRevision
                || m_configService->activeProjectId() != m_streamIdentity.projectId
                || !m_pointSource->hasCurrentInputGenerations()) return;
            m_recoveryDisplay = true;
            m_recoveryFence.captureId = m_configService->captureId();
            m_recoveryFence.captureFailureGeneration = m_configService->captureFailureGeneration();
            m_recoveryFence.storeSequence = m_pointSource->lastStoreSequence();
            watchPreviewChannels();
            qInfo() << "RECOVERY_POINT_DISPLAY" << "points=" << m_pointSource->latest().size()
                    << "retained=" << status["retainedCount"].toInteger();
        } else if (displayAcknowledged && nearTail) {
            if (!anchorContextCurrent() || !m_pointSource->hasCurrentInputGenerations()) {
                closeWithReason("DISPLAY_HANDOFF_INVALIDATED");
                return;
            }
            // Re-freeze from the live source on this owner turn. Any unsent
            // visual changes are covered by the fresh image. Neither raw
            // observations nor SOE use this journal or its received ACKs.
            m_handoff.elapsed.start();
            m_handoff.preview = caps.contains(QStringLiteral("recoveryPointPreviewV1"));
            m_recoveryDisplay = false;
            m_recoveryFence = {};
            if (!beginPointJournal(m_pointSource)) return;
            qInfo() << "RECOVERY_POINT_DISPLAY_HANDOFF" << "retained=" << status["retainedCount"].toInteger();
        }
    }
    if (m_pointJournal.state() == PointStreamJournal::State::Collecting) {
        const bool displayOnly = partialDisplay || m_recoveryDisplay;
        if (!displayOnly && m_observationSender) m_observationSender->pauseTransport(true);
        EncodedPointSnapshot snapshot;
        QString error;
        QHash<QString, quint64> frozenGenerations;
        const bool compactSnapshot = m_welcome->negotiatedCapabilities.contains(
            QStringLiteral("pointSnapshotCompactV2"));
        if (!m_pointJournal.freezeSnapshot(limit, &snapshot, &error, compactSnapshot,
                !partialDisplay && caps.contains(QStringLiteral("alarmRecoveryAnchorV1"))
                    ? &frozenGenerations : nullptr, subset && !m_recoveryDisplay,
                m_coverageDigest.isEmpty() ? nullptr : &m_coverageCatalog, m_recoveryDisplay)) {
            // A peer's smaller message budget does not invalidate the source.
            // Keep its subscription and provenance available for the next session.
            failPointStream(error);
            return;
        }
        m_snapshotFrames.reserve(snapshot.chunks.size() + 3);
        m_snapshotFrames.push_back(std::move(snapshot.begin));
        for (QByteArray &chunk : snapshot.chunks)
            m_snapshotFrames.push_back(std::move(chunk));
        m_snapshotFrames.push_back(std::move(snapshot.cursor));
        m_snapshotFrames.push_back(std::move(snapshot.end));
        if (m_recoveryDisplay) m_recoveryFence.sourceGenerations = std::move(frozenGenerations);
        if (!displayOnly && m_welcome->negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))) {
            if (!m_configService || !m_configService->canRecoveryAnchor(!m_coverageDigest.isEmpty())
                || !m_configService->eventQueue()) { close(); return; }
            m_recoveryFence.anchorId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            m_recoveryFence.anchor.begin(QUuid::createUuid().toString(QUuid::WithoutBraces));
            m_recoveryFence.captureId = m_configService->captureId();
            m_recoveryFence.captureFailureGeneration = m_configService->captureFailureGeneration();
            m_recoveryFence.storeSequence = m_pointSource->lastStoreSequence();
            m_recoveryFence.sourceGenerations = std::move(frozenGenerations);
            m_recoveryFence.snapshotChunksSha256 = QJsonDocument::fromJson(m_snapshotFrames.last()).object()
                .value(QStringLiteral("chunksSha256")).toString();
            if(m_welcome->negotiatedCapabilities.contains("recoveryObservationBoundariesV1")){
                if(!m_configService->observationQueue()){closeWithReason("OBSERVATION_QUEUE_UNAVAILABLE");return;}
                if(!m_observationBoundaryDeadline.isActive())m_observationBoundaryDeadline.start();
                m_recoveryFence.observation.begin(QUuid::createUuid().toString(QUuid::WithoutBraces));
                m_recoveryFence.observationBoundaryId=QUuid::createUuid().toString(QUuid::WithoutBraces);
                const quint64 generation = m_dataGeneration;
                m_observationCursorConnection=connect(m_configService->observationQueue(),&DurableObservationQueue::cursorReady,this,
                    [this,generation](const QString &id,const QJsonObject &cursor){if(pointContextCurrent(generation))observationCursor(id,cursor);});
                if(!m_configService->flushObservations()){closeWithReason("OBSERVATION_ENQUEUE_FAILED");return;}
                if(!m_configService->observationQueue()->requestCursor(m_recoveryFence.observation.requestId,m_recoveryFence.storeSequence,m_configService->observationMonotonicNanos(),m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")?m_configService->observationFence():QJsonObject{})){closeWithReason("OBSERVATION_CURSOR_ENQUEUE_FAILED");return;}
            }
            m_anchorDeadline.start();
            const quint64 generation = m_dataGeneration;
            m_recoveryCursorConnection = connect(m_configService->eventQueue(),
                &DurableEventQueue::recoveryCursorReady, this,
                [this,generation](const QString &id,const QJsonObject &cursor){if(pointContextCurrent(generation))recoveryCursor(id,cursor);});
            // This owner turn cannot interleave another Store callback between
            // the frozen journal and the writer fence enqueue.
            if (!m_configService->eventQueue()->requestRecoveryCursor(m_recoveryFence.anchor.requestId,
                m_streamIdentity.projectId, m_streamIdentity.nodeId)) { close(); return; }
            return;
        }
    }
    int sent = 0;
    while (m_active && m_socket.bytesToWrite() <= 64 * 1024 && sent++ < 16) {
        if (m_nextSnapshotFrame < m_snapshotFrames.size()) {
            if (!send(m_snapshotFrames[m_nextSnapshotFrame])) { close(); return; }
            ++m_nextSnapshotFrame;
            if (m_nextSnapshotFrame == m_snapshotFrames.size()) {
                m_snapshotFrames.clear();
                m_nextSnapshotFrame = 0;
                m_highestQueuedNextSequence = 1;
                m_pointAckDeadline.start(m_pointAckTimeoutMs);
                m_recoveryFence.anchor.sent();
                m_recoveryFence.observation.sent();
                if (m_handoff.elapsed.isValid()) {
                    m_handoff.sentMs = m_handoff.elapsed.elapsed();
                    if (m_handoff.preview) m_previewTimer.start();
                }
                // Snapshot/anchor/boundary bytes now precede raw bytes on the
                // socket. Raw must resume here, not after boundary ACK: that
                // ACK itself requires the remaining raw prefix to be durable.
                if (m_observationSender) m_observationSender->pauseTransport(false);
            }
            continue;
        }
        // One bounded batch may be in flight. A new batch waits for the
        // receiver's continuous in-memory watermark, including snapshot 1.
        if (m_recoveryFence.anchor.pending() || m_recoveryFence.observation.pending()
            || m_receivedAckNextSequence < m_highestQueuedNextSequence) return;
        if (m_handoff.elapsed.isValid() && !m_pointJournal.previewedUpdates()) finishHandoff();
        if (m_pointJournal.pendingCount() == 0) return;
        QByteArray payload;
        QString error;
        quint64 last = 0;
        if (!m_pointJournal.previewBatch(limit, &payload, &error, &last)) {
            failPointStream(error);
            return;
        }
        if (!send(payload) || !m_pointJournal.confirmBatch()) {
            close();
            return;
        }
        m_highestQueuedNextSequence = last + 1;
        if (m_handoff.elapsed.isValid() && !m_pointJournal.previewedUpdates()) finishHandoff();
        m_pointAckDeadline.start(m_pointAckTimeoutMs);
    }
    if (m_active && m_socket.bytesToWrite() <= 64 * 1024)
        schedulePointPump();
}

void ManagedScadaTlsClient::pumpPartitionStream()
{
    if (!pointContextCurrent(m_dataGeneration) || !m_partitionSender || !m_partitionClock.isValid()) return;
    if (m_pointSource && !m_partitionFirstValuesComplete
        && m_pointSource->latest().size() == m_pointSource->bindings().size()) {
        m_partitionFirstValuesComplete = true;
        qInfo().noquote() << "FORWARD_PARTITION_INPUT_READY"
            << QJsonDocument(m_pointSource->deliveryStatus()).toJson(QJsonDocument::Compact);
    }
    if (m_pointSource && m_pointSource->latest().size() < m_pointSource->bindings().size()
        && m_partitionClock.elapsed() - m_lastPartitionDiagnosticMs >= 10000) {
        m_lastPartitionDiagnosticMs = m_partitionClock.elapsed();
        qInfo().noquote() << "FORWARD_PARTITION_FIRST_VALUES_PENDING"
            << QJsonDocument(m_pointSource->deliveryStatus()).toJson(QJsonDocument::Compact);
    }
    if(m_pointSource&&m_partitionFirstValuesComplete
        &&m_partitionClock.elapsed()-m_lastPartitionDiagnosticMs>=30000) {
        m_lastPartitionDiagnosticMs=m_partitionClock.elapsed();
        qInfo().noquote()<<"FORWARD_PARTITION_DELIVERY"<<QJsonDocument(m_pointSource->deliveryStatus()).toJson(QJsonDocument::Compact);
        qInfo().noquote()<<"FORWARD_PARTITION_TRANSPORT"<<QJsonDocument(partitionTransportStats()).toJson(QJsonDocument::Compact);
    }
    int sent = 0;
    while (m_active && m_socket.bytesToWrite() <= 64 * 1024 && sent++ < 16) {
        QString error;
        const auto offer = m_partitionSender->next(m_partitionClock.elapsed(), &error);
        if (!offer) return;
        if (!send(offer->encoded, offer->ticket)) { closeWithReason("PARTITION_SEND_FAILED"); return; }
    }
    if (m_active && m_socket.bytesToWrite() <= 64 * 1024) schedulePointPump();
}

bool ManagedScadaTlsClient::anchorContextCurrent() const
{
    if (!pointContextCurrent(m_dataGeneration) || !m_configService
        || !m_configService->canRecoveryAnchor(!m_coverageDigest.isEmpty())
        || m_configService->isApplying()
        || m_configService->activeProjectId() != m_streamIdentity.projectId
        || m_configService->actualRevision() != m_streamIdentity.configRevision
        || m_configService->captureId() != m_recoveryFence.captureId
        || m_configService->captureFailureGeneration() != m_recoveryFence.captureFailureGeneration
        || m_pointSource->lastStoreSequence() < m_recoveryFence.storeSequence)
        return false;
    if (m_coverageDigest.isEmpty()) for (const auto &event : m_pointSource->latest())
        if (m_recoveryFence.sourceGenerations.value(event.propagation.originBindingId.value)
            != event.propagation.originGeneration) return false;
    return true;
}

void ManagedScadaTlsClient::recoveryCursor(const QString &requestId,
    const QJsonObject &cursor)
{
    if (!m_recoveryFence.anchor.matches(requestId)) return;
    QObject::disconnect(m_recoveryCursorConnection);
    m_recoveryCursorConnection = {};
    if(!anchorContextCurrent()){closeWithReason("EVENT_CURSOR_ANCHOR_CONTEXT");return;}
    if(cursor.contains(QStringLiteral("errorCode"))){closeWithReason("EVENT_CURSOR_ERROR");return;}
    const auto canonical = [](const QJsonValue &value, quint64 *out) {
        if (!value.isString()) return false;
        bool ok = false;
        *out = value.toString().toULongLong(&ok);
        return ok && *out > 0 && QString::number(*out) == value.toString();
    };
    quint64 from = 0, next = 0;
    const QString stream = cursor.value(QStringLiteral("streamId")).toString();
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (cursor.size() != 4 || !id.match(stream).hasMatch()
        || !canonical(cursor.value(QStringLiteral("replayFrom")), &from)
        || !canonical(cursor.value(QStringLiteral("nextSequence")), &next)
        || next < from || next - from > 10000
        || cursor.value(QStringLiteral("failureGeneration")).toString()
            != QString::number(m_configService->eventQueue()->status()
                .value(QStringLiteral("failedOperations")).toInteger())) { close(); return; }
    m_recoveryFence.anchor.freeze(cursor);
    queueRecoveryFrames();
}

void ManagedScadaTlsClient::observationCursor(const QString &id,const QJsonObject &cursor)
{
    if (!m_recoveryFence.observation.matches(id)) return;
    QObject::disconnect(m_observationCursorConnection);
    m_observationCursorConnection = {};
    if (!anchorContextCurrent()) { closeWithReason("OBSERVATION_CURSOR_ANCHOR_CONTEXT"); return; }
    if (cursor.contains("errorCode")) { closeWithReason("OBSERVATION_CURSOR_ERROR"); return; }
    if (cursor["context"].toObject()["captureId"] != QJsonValue(m_recoveryFence.captureId)
        || cursor["storeThroughSequence"] != QJsonValue(QString::number(m_recoveryFence.storeSequence))) {
        closeWithReason("OBSERVATION_CURSOR_IDENTITY_OR_STORE"); return;
    }
    m_recoveryFence.observation.freeze(cursor);
    queueRecoveryFrames();
}

void ManagedScadaTlsClient::queueRecoveryFrames()
{
    using Phase = RecoveryBoundary::Phase;
    if (m_recoveryFence.anchor.phase != Phase::Frozen
        || (m_recoveryFence.observation.phase != Phase::Disabled
            && m_recoveryFence.observation.phase != Phase::Frozen)) return;
    if (!anchorContextCurrent()) { closeWithReason("CURSOR_ANCHOR_CONTEXT"); return; }
    const auto &cursor = m_recoveryFence.anchor.cursor;
    QJsonObject anchor{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("AlarmRecoveryAnchor")},
        {QStringLiteral("anchorId"), m_recoveryFence.anchorId},
        {QStringLiteral("projectId"), m_streamIdentity.projectId},
        {QStringLiteral("nodeId"), m_streamIdentity.nodeId},
        {QStringLiteral("instanceId"), m_streamIdentity.instanceId},
        {QStringLiteral("configRevision"), m_streamIdentity.configRevision},
        {QStringLiteral("sessionEpoch"), QString::number(m_welcome->sessionEpoch)},
        {QStringLiteral("pointStreamId"), m_streamIdentity.streamId},
        {QStringLiteral("snapshotId"), m_streamIdentity.snapshotId},
        {QStringLiteral("pointNextSequence"), QStringLiteral("1")},
        {QStringLiteral("snapshotChunksSha256"), m_recoveryFence.snapshotChunksSha256},
        {QStringLiteral("eventStreamId"), cursor.value(QStringLiteral("streamId"))},
        {QStringLiteral("eventReplayFrom"), cursor.value(QStringLiteral("replayFrom"))},
        {QStringLiteral("eventNextSequence"), cursor.value(QStringLiteral("nextSequence"))},
        {QStringLiteral("captureId"), m_recoveryFence.captureId},
        {QStringLiteral("coverage"), QStringLiteral("soeOnly")}};
    if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")){if(!PowerComm::ForwardWire::Recovery::cursor(m_recoveryFence.observation.cursor)){closeWithReason("ANCHOR_OBSERVATION_CURSOR_INVALID");return;}anchor["schemaVersion"]=2;anchor["observationCursor"]=m_recoveryFence.observation.cursor;anchor["observationBoundaryId"]=m_recoveryFence.observationBoundaryId;}
    if (!m_coverageDigest.isEmpty()) {
        anchor["schemaVersion"] = 3; anchor["catalogSha256"] = QString::fromLatin1(m_coverageDigest.toHex());
    }
    const QByteArray bytes = QJsonDocument(anchor).toJson(QJsonDocument::Compact);
    if (bytes.size() > 16 * 1024 || bytes.size() > m_welcome->maxBatchBytes) { closeWithReason("ANCHOR_PAYLOAD_BUDGET"); return; }
    QByteArray boundaryBytes;
    if (m_recoveryFence.observation.phase == Phase::Frozen) {
        const QJsonObject boundary{
            {"protocolVersion","1"},{"schemaVersion",1},{"messageType","RecoveryObservationBoundary"},
            {"boundaryId",m_recoveryFence.observationBoundaryId},{"anchorId",m_recoveryFence.anchorId},
            {"projectId",m_streamIdentity.projectId},{"nodeId",m_streamIdentity.nodeId},
            {"instanceId",m_streamIdentity.instanceId},{"configRevision",m_streamIdentity.configRevision},
            {"sessionEpoch",QString::number(m_welcome->sessionEpoch)},{"pointStreamId",m_streamIdentity.streamId},
            {"snapshotId",m_streamIdentity.snapshotId},{"snapshotChunksSha256",m_recoveryFence.snapshotChunksSha256},
            {"cursor",m_recoveryFence.observation.cursor}};
        if (!PowerComm::ForwardWire::Recovery::boundary(boundary)) { closeWithReason("OBSERVATION_BOUNDARY_INVALID"); return; }
        boundaryBytes = PowerComm::ForwardWire::Recovery::encode(boundary);
    }
    // Both writer fences are complete before any snapshot frame is released.
    // Callback arrival order cannot alter the anchor/boundary wire order.
    m_snapshotFrames.push_back(bytes);
    m_recoveryFence.anchor.phase = Phase::Queued;
    if (!boundaryBytes.isEmpty()) {
        m_snapshotFrames.push_back(std::move(boundaryBytes));
        m_recoveryFence.observation.phase = Phase::Queued;
    }
    schedulePointPump();
}

bool ManagedScadaTlsClient::acceptAnchorAck(const QJsonObject &object)
{
    if (!m_recoveryFence.anchor.awaitingAck() || !anchorContextCurrent()
        || !m_welcome->negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))
        || object.size() != (m_coverageDigest.isEmpty() ? 10 : 11)
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != (m_coverageDigest.isEmpty() ? 1 : 2)
        || (!m_coverageDigest.isEmpty() && object["catalogSha256"] != QString::fromLatin1(m_coverageDigest.toHex()))
        || object.value(QStringLiteral("messageType")) != QStringLiteral("AlarmRecoveryAnchorAck")
        || object.value(QStringLiteral("anchorId")) != m_recoveryFence.anchorId
        || object.value(QStringLiteral("projectId")) != m_streamIdentity.projectId
        || object.value(QStringLiteral("nodeId")) != m_streamIdentity.nodeId
        || object.value(QStringLiteral("instanceId")) != m_streamIdentity.instanceId
        || object.value(QStringLiteral("configRevision")) != m_streamIdentity.configRevision
        || object.value(QStringLiteral("sessionEpoch")) != QString::number(m_welcome->sessionEpoch)
        || object.value(QStringLiteral("status")) != QStringLiteral("locallyPersisted")) return false;
    m_recoveryFence.anchor.phase = RecoveryBoundary::Phase::Persisted;
    if (m_handoff.elapsed.isValid()) m_handoff.anchorMs = m_handoff.elapsed.elapsed();
    m_anchorDeadline.stop();
    schedulePointPump();
    return true;
}

void ManagedScadaTlsClient::failPointStream(const QString &code)
{
    qWarning().noquote() << "Managed point stream failed:" << code
                        << "negotiatedMaxBatchBytes="
                        << (m_welcome ? m_welcome->maxBatchBytes : 0);
    emit pointStreamFailed(code);
    close();
}

bool ManagedScadaTlsClient::acceptPointAck(const QJsonObject &object)
{
    if (m_handoff.deferredNext && m_receivedAckNextSequence < m_handoff.deferredNext
        && m_pointAckDeadline.remainingTime() <= 0) return false;
    if (!m_pointSource || !m_welcome || object.size() != 14
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("DataAck")
        || object.value(QStringLiteral("projectId")) != m_streamIdentity.projectId
        || object.value(QStringLiteral("nodeId")) != m_streamIdentity.nodeId
        || object.value(QStringLiteral("instanceId")) != m_streamIdentity.instanceId
        || object.value(QStringLiteral("configRevision")) != m_streamIdentity.configRevision
        || object.value(QStringLiteral("streamId")) != m_streamIdentity.streamId
        || object.value(QStringLiteral("streamKind")) != QStringLiteral("point")
        || object.value(QStringLiteral("level")) != QStringLiteral("received")
        || !object.value(QStringLiteral("checkpointId")).isNull()
        || !object.value(QStringLiteral("committedConsumers")).isArray()
        || !object.value(QStringLiteral("committedConsumers")).toArray().isEmpty()
        || object.value(QStringLiteral("sessionEpoch")).toString()
               != QString::number(m_welcome->sessionEpoch)) return false;
    const QString watermark = object.value(QStringLiteral("nextSequence")).toString();
    bool valid = false;
    const quint64 next = watermark.toULongLong(&valid);
    if (!valid || QString::number(next) != watermark || next < 1
        || next < m_receivedAckNextSequence
        || next > m_highestQueuedNextSequence) return false;
    m_receivedAckNextSequence = next;
    if (next == m_highestQueuedNextSequence) {
        m_pointAckDeadline.stop();
        // An empty window must not race a timer tick after the real ACK.
        if (m_handoff.deferredNext && !m_pointJournal.previewedUpdates()) finishHandoff();
        schedulePointPump();
    }
    return true;
}

QJsonObject ManagedScadaTlsClient::observationTransportStats()const{
    return m_observationSender?m_observationSender->stats():QJsonObject{};
}

QJsonObject ManagedScadaTlsClient::partitionTransportStats() const
{
    if (!m_partitionSender) return {};
    const auto status = m_partitionSender->status();
    return {{"wireBytes",qint64(status.wireBytes)},{"journalBytes",qint64(status.journalBytes)},
            {"pendingBytes",qint64(status.pendingBytes)},{"pendingUpdates",qint64(status.pendingUpdates)},
            {"inFlightFrames",status.inFlightFrames},{"resynchronizing",status.resynchronizing},
            {"resynchronizations",QString::number(status.resynchronizations)},
            {"unsettledPartitions",m_partitionSender->unsettledPartitions()}};
}

void ManagedScadaTlsClient::closeWithReason(const char *reason)
{
    if(!m_active)return;
    m_protocolTransportReason=QByteArrayView(reason).endsWith("TIMEOUT")?"timeout":"protocol_failure";
    qWarning().noquote()<<"FORWARD_SCADA_CLOSE_REASON"<<reason;
    close();
}

void ManagedScadaTlsClient::close()
{
    m_protocolTimer.stop();
    if(m_active&&m_configService)m_configService->protocolEvents().transport("disconnected",m_protocolTransportReason);
    if(m_configService&&m_configService->protocolQueue())QObject::disconnect(m_configService->protocolQueue(),nullptr,this,nullptr);
    m_protocolBatch={};m_protocolPagePending=false;m_protocolAckPending=false;
    if (!m_active) return;
    qWarning().noquote()<<"FORWARD_SCADA_SESSION_CLOSED"
        <<"capture_valid="<<(m_configService&&m_configService->recoveryCaptureValid())
        <<"mono_available="<<(m_configService&&m_configService->observationMonoAvailable())
        <<"anchor_context="<<anchorContextCurrent()
        <<"snapshot_missing_first_value="<<(m_pointSource&&m_pointSource->latest().size()!=m_pointSource->bindings().size())
        <<"anchor_pending="<<m_recoveryFence.anchor.pending()
        <<"observation_cursor_pending="<<m_recoveryFence.observation.awaitingCursor();
    qInfo().noquote()<<"FORWARD_OBSERVATION_TRANSPORT_STATS"<<QJsonDocument(observationTransportStats()).toJson(QJsonDocument::Compact);
    m_active = false;
    stopProtocolControl();
    m_welcomeDeadline.stop();
    m_bundleDeadline.stop();m_bundleMetadata.reset();resetBundleWork();m_bundleResult.clear();
    stopDataSession(DataPhase::Inactive);
    QObject::disconnect(m_captureInvalidatedConnection);
    if (m_eventSender) { m_eventSender->disconnect(this); m_eventSender->deleteLater(); m_eventSender.clear(); }
    if (m_observationSender) { m_observationSender->suspend();m_observationSender->disconnect(this);m_observationSender->deleteLater();m_observationSender.clear(); }
    m_welcome.reset();
    m_socket.setReadBufferSize(ForwardHandshakeCodec::MaximumWelcomeBytes + 4);
    m_buffer.clear();
    m_socket.abort();
    QObject::disconnect(m_activationConnection);
    QObject::disconnect(m_resultConnection);
    m_resultConnection = {};
    if (m_configService) m_configService->revokeSession();
    emit disconnected();
}

} // namespace PowerCommForwarder::Scada
