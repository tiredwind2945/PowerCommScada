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

#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>
#include <QRegularExpression>
#include <QSslKey>
#include <QUuid>
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QtEndian>

#include <algorithm>
#include <limits>

namespace PowerCommForwarder::Scada {

ManagedScadaTlsClient::ManagedScadaTlsClient(QObject *parent,
                                             int pointAckTimeoutMs)
    : QObject(parent), m_pointAckTimeoutMs(qMax(1, pointAckTimeoutMs))
{
    m_socket.setReadBufferSize(MaximumFrameBytes + 4);
    m_controlPool.setMaxThreadCount(1);
    m_controlPool.setExpiryTimeout(-1);
    m_welcomeDeadline.setSingleShot(true);
    m_welcomeDeadline.setInterval(5000);
    m_pointPumpTimer.setSingleShot(true);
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
        m_socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
        QByteArray helloPayload;
        if (!ForwardHandshakeCodec::encodeHello(m_hello, &helloPayload)
            || !send(helloPayload)) close();
    });
    connect(&m_socket, &QSslSocket::readyRead,
            this, &ManagedScadaTlsClient::readFrames);
    connect(&m_socket, &QSslSocket::bytesWritten,
            this, [this](qint64) { schedulePointPump(); });
    connect(&m_socket, &QSslSocket::disconnected,
            this, [this]{closeWithReason("TRANSPORT_DISCONNECTED");});
    connect(&m_socket, &QSslSocket::errorOccurred,
            this, [this](QAbstractSocket::SocketError) { closeWithReason("SOCKET_ERROR"); });
}

ManagedScadaTlsClient::~ManagedScadaTlsClient()
{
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
        m_dataSuspendedByActivation = true;
        if(m_configService)m_configService->invalidateDerivedInputs();
        if (m_eventSender) m_eventSender->suspend();
        if (m_observationSender) m_observationSender->suspend();
        QObject::disconnect(m_pointObservedConnection);
        QObject::disconnect(m_pointInvalidatedConnection);
        m_pointPumpTimer.stop();
        m_pointAckDeadline.stop();
        m_anchorDeadline.stop();
        m_observationBoundaryDeadline.stop();QObject::disconnect(m_observationCursorConnection);
        m_observationCursorPending=m_observationBoundaryAwaitingAck=false;
        m_anchorRequestId.clear();
        m_anchorCursorPending = m_anchorAwaitingAck = false;
        m_pointSource.clear();
    });
    m_captureInvalidatedConnection = connect(configService,
        &ManagedConfigService::recoveryCaptureInvalidated, this, [this] {
            // Accepted activation already suspended every data/control path.
            // Its deliberate capture replacement must retain the original
            // configuration reply channel; new data needs a fresh handshake.
            if (m_dataSuspendedByActivation) return;
            const bool monoFailed=m_welcome&&m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")
                &&m_configService&&!m_configService->recoveryCaptureValid();
            if (m_anchorCursorPending || m_anchorAwaitingAck || monoFailed) closeWithReason("CAPTURE_INVALIDATED");
        });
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

bool ManagedScadaTlsClient::send(QByteArrayView payload)
{
    if (!m_active || !m_socket.isEncrypted() || payload.isEmpty()
        || payload.size() > MaximumFrameBytes
        || m_socket.bytesToWrite() + payload.size() + 4 > MaximumFrameBytes + 4)
        return false;
    QByteArray frame(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),
                          reinterpret_cast<uchar *>(frame.data()));
    std::copy(payload.begin(), payload.end(), frame.data() + 4);
    return m_socket.write(frame) == frame.size();
}

void ManagedScadaTlsClient::readFrames()
{
    if (!m_active) return;
    const qint64 remaining = MaximumFrameBytes + 4 - m_buffer.size();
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
            ? MaximumFrameBytes : ForwardHandshakeCodec::MaximumWelcomeBytes;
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
        m_welcome = std::move(candidate);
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
        emit admitted();
        return;
    }
    if (!m_configService) {
        close();
        return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(payload);
    if (!document.isObject()) {
        close();
        return;
    }
    const QString messageType = document.object()
        .value(QStringLiteral("messageType")).toString();
    if (m_dataSuspendedByActivation
        && (messageType == QStringLiteral("RecoveryObservationAck")
            || messageType == QStringLiteral("RecoveryObservationBoundaryAck")))
        return;
    if(messageType=="RecoveryObservationAck"){
        if(!m_observationSender||!m_observationSender->acknowledge(document.object()))closeWithReason("OBSERVATION_ACK_REJECTED");return;
    }
    if(messageType=="RecoveryObservationBoundaryAck"){
        const auto ack=document.object();
        if(!m_observationBoundaryAwaitingAck||!anchorContextCurrent()||ack.size()!=11||ack["protocolVersion"]!=QJsonValue("1")||ack["schemaVersion"]!=QJsonValue(1)
            ||ack["boundaryId"]!=QJsonValue(m_observationBoundaryId)||ack["anchorId"]!=QJsonValue(m_anchorId)||ack["projectId"]!=QJsonValue(m_streamIdentity.projectId)
            ||ack["nodeId"]!=QJsonValue(m_streamIdentity.nodeId)||ack["instanceId"]!=QJsonValue(m_streamIdentity.instanceId)||ack["configRevision"]!=QJsonValue(m_streamIdentity.configRevision)
            ||ack["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch))||ack["status"]!=QJsonValue("locallyPersisted")){closeWithReason("OBSERVATION_BOUNDARY_ACK_REJECTED");return;}
        m_observationBoundaryAwaitingAck=false;m_observationBoundaryDeadline.stop();schedulePointPump();return;
    }
    if(messageType=="ChannelStateRequest"){
        const auto query=document.object();
        if(!m_welcome->negotiatedCapabilities.contains("channelStateV1")||!PowerComm::ForwardWire::validChannelStateRequest(query)
            ||query["nodeId"]!=QJsonValue(m_welcome->nodeId)||query["instanceId"]!=QJsonValue(m_welcome->instanceId)
            ||query["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch))){close();return;}
        pumpChannelStates(query);return;
    }
    if (messageType == QStringLiteral("DataAck") && m_dataSuspendedByActivation)
        return;
    if (messageType == QStringLiteral("AlarmRecoveryAnchorAck") && m_dataSuspendedByActivation)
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
    if(messageType=="DerivedPointInput"){
        const auto input=document.object();
        if(!PowerComm::ForwardWire::validDerivedPointInput(input)||!m_welcome->negotiatedCapabilities.contains("derivedPointInputV1")||!m_configService->derivedInputsAvailable()
            ||m_dataSuspendedByActivation||m_configService->isApplying()||input["projectId"]!=QJsonValue(m_configService->activeProjectId())||input["configRevision"]!=QJsonValue(m_configService->actualRevision())
            ||input["nodeId"]!=QJsonValue(m_welcome->nodeId)||input["instanceId"]!=QJsonValue(m_welcome->instanceId)||input["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch))){close();return;}
        const auto result=m_configService->acceptDerivedInput(input);
        if(!PowerComm::ForwardWire::validDerivedPointInputResult(result)||!send(QJsonDocument(result).toJson(QJsonDocument::Compact)))close();return;
    }
    if(messageType=="ProtocolControlRequest"){receiveProtocolControl(document.object());return;}
    if(messageType=="ProtocolControlAuthorizationResult"){receiveProtocolAuthorization(document.object());return;}
    if((!m_protocolRequest.isEmpty()||!m_protocolReleaseRequest.isEmpty())&&(messageType=="ControlRequest"||messageType=="PrepareConfig"||messageType=="ActivateConfig"||messageType=="QueryConfigState")){close();return;}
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
        QByteArray result;
        if (!m_configService->prepare(payload, *m_welcome, &result,
                                      m_factory, m_hello.capabilities)
            || !send(result)) close();
    } else if (messageType == QStringLiteral("ActivateConfig")) {

        if (!m_configService->activate(payload, *m_welcome)) close();
    } else {
        close();
    }
}

quint64 ManagedScadaTlsClient::protocolContextGeneration(const QJsonObject &q) const {
    if(!m_active||!m_socket.isEncrypted()||!m_welcome||!m_configService||m_dataSuspendedByActivation||!m_pointSource||!m_pointSource->canStream()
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
        || !m_welcome || !m_configService || m_dataSuspendedByActivation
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

void ManagedScadaTlsClient::startPointStream()
{
    if (m_hello.appliedConfigRevision.isEmpty()
        || !m_hello.capabilities.contains(QStringLiteral("pointUpdateBatch"))) return;
    if (!m_configService || !m_welcome) { close(); return; }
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
    for (const auto &binding : source->bindings()) {
        if (std::holds_alternative<PowerComm::App::Iec61850Address>(binding.address)
            && !m_welcome->negotiatedCapabilities.contains("iec61850DataV1")) {
            qWarning() << "IEC61850 point stream retained: peer did not negotiate iec61850DataV1";
            return;
        }
    }
    if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")&&!m_configService->enableObservationMono()){closeWithReason("MONO_ENABLE_FAILED");return;}
    if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2"))m_observationBoundaryDeadline.start();
    m_streamIdentity = {projectId, m_hello.nodeId, m_hello.instanceId,
                        revision,
                        QUuid::createUuid().toString(QUuid::WithoutBraces),
                        QUuid::createUuid().toString(QUuid::WithoutBraces)};
    QString error;
    if (!m_pointJournal.begin(m_streamIdentity, source->bindings(),
                              source->lastStoreSequence(), &error)
        || !m_pointJournal.seed(source->latest(), &error)) {
        failPointStream(error);
        return;
    }
    m_pointSource = source;
    m_pointObservedConnection = connect(source, &ManagedPointSource::projectedObserved,
        this, [this](const ProjectedPointObservation &observation) {
            const auto &event = observation.event();
            const auto source=m_pointSource->bindings().constFind(event.current.pointId.value);
            if ((m_anchorCursorPending || m_anchorAwaitingAck)&&source!=m_pointSource->bindings().cend()
                &&(event.propagation.originBindingId!=source->id||event.propagation.originChannelId!=source->channelId
                    ||m_anchorSourceGenerations.value(source->id.value)!=event.propagation.originGeneration)) {
                closeWithReason("ANCHOR_INPUT_SOURCE_CHANGED");return;
            }
            QString error;
            if (!m_pointJournal.observe(observation, &error)) {
                failPointStream(error);
                return;
            }
            schedulePointPump();
        });
    m_pointInvalidatedConnection = connect(source, &ManagedPointSource::invalidated,
        this, [this]{closeWithReason("POINT_SOURCE_INVALIDATED");});
    schedulePointPump();
}

void ManagedScadaTlsClient::schedulePointPump()
{
    if (m_active && m_welcome && m_pointSource
        && !m_pointPumpTimer.isActive()) m_pointPumpTimer.start(0);
}

void ManagedScadaTlsClient::pumpPointStream()
{
    if (!m_active || !m_welcome || !m_pointSource) return;
    if (m_anchorCursorPending||m_observationCursorPending) return;
    if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")&&m_configService&&!m_configService->observationMonoAvailable()){if(!m_configService->recoveryCaptureValid()||m_configService->observationQueue()->status()["recordSchemaVersion"]==QJsonValue(2)){closeWithReason("MONO_CAPTURE_NOT_READY_INVALID");return;}QTimer::singleShot(10,this,&ManagedScadaTlsClient::schedulePointPump);return;}
    if (m_pointJournal.state() == PointStreamJournal::State::ResyncRequired) {
        close();
        return;
    }
    const int limit = std::min(m_welcome->maxBatchBytes,
                               PointSnapshotEncoder::MaximumMessageBytes);
    if (m_pointJournal.state() == PointStreamJournal::State::Collecting) {
        if (m_pointSource->latest().size() != m_pointSource->bindings().size())
            return;
        EncodedPointSnapshot snapshot;
        QString error;
        if (!m_pointJournal.freezeSnapshot(limit, &snapshot, &error)) {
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
        if (m_welcome->negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))) {
            if (!m_configService || !m_configService->canRecoveryAnchor()
                || !m_configService->eventQueue()) { close(); return; }
            m_anchorId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            m_anchorRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            m_anchorCaptureId = m_configService->captureId();
            m_anchorCaptureFailureGeneration = m_configService->captureFailureGeneration();
            m_anchorStoreSequence = m_pointSource->lastStoreSequence();
            m_anchorSourceGenerations.clear();
            const auto cursor = QJsonDocument::fromJson(m_snapshotFrames.at(m_snapshotFrames.size() - 2)).object();
            for (const auto &value : cursor.value(QStringLiteral("sourceGenerations")).toArray()) {
                const auto item = value.toObject();
                m_anchorSourceGenerations.insert(item.value(QStringLiteral("bindingId")).toString(),
                    item.value(QStringLiteral("generation")).toString().toULongLong());
            }
            m_snapshotChunksSha256 = QJsonDocument::fromJson(m_snapshotFrames.last()).object()
                .value(QStringLiteral("chunksSha256")).toString();
            m_anchorCursorPending = m_anchorAwaitingAck = true;
            if(m_welcome->negotiatedCapabilities.contains("recoveryObservationBoundariesV1")){
                if(!m_configService->observationQueue()){closeWithReason("OBSERVATION_QUEUE_UNAVAILABLE");return;}
                m_observationFrozenCursor={};m_eventFrozenCursor={};m_observationCursorPending=m_observationBoundaryAwaitingAck=true;if(!m_observationBoundaryDeadline.isActive())m_observationBoundaryDeadline.start();
                m_observationCursorRequest=QUuid::createUuid().toString(QUuid::WithoutBraces);m_observationBoundaryId=QUuid::createUuid().toString(QUuid::WithoutBraces);
                m_observationCursorConnection=connect(m_configService->observationQueue(),&DurableObservationQueue::cursorReady,this,&ManagedScadaTlsClient::observationCursor);
                if(!m_configService->flushObservations()){closeWithReason("OBSERVATION_ENQUEUE_FAILED");return;}
                if(!m_configService->observationQueue()->requestCursor(m_observationCursorRequest,m_anchorStoreSequence,m_configService->observationMonotonicNanos(),m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")?m_configService->observationFence():QJsonObject{})){closeWithReason("OBSERVATION_CURSOR_ENQUEUE_FAILED");return;}
            }
            m_anchorDeadline.start();
            m_recoveryCursorConnection = connect(m_configService->eventQueue(),
                &DurableEventQueue::recoveryCursorReady, this,
                &ManagedScadaTlsClient::recoveryCursor);
            // This owner turn cannot interleave another Store callback between
            // the frozen journal and the writer fence enqueue.
            if (!m_configService->eventQueue()->requestRecoveryCursor(m_anchorRequestId,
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
                if (m_anchorAwaitingAck) m_anchorSent = true;
            }
            continue;
        }
        // One bounded batch may be in flight. A new batch waits for the
        // receiver's continuous in-memory watermark, including snapshot 1.
        if (m_anchorAwaitingAck || m_observationBoundaryAwaitingAck || m_receivedAckNextSequence < m_highestQueuedNextSequence) return;
        if (m_pointJournal.pendingCount() == 0) return;
        QByteArray payload;
        QString error;
        if (!m_pointJournal.previewBatch(limit, &payload, &error)) {
            failPointStream(error);
            return;
        }
        const QJsonArray updates = QJsonDocument::fromJson(payload).object()
            .value(QStringLiteral("updates")).toArray();
        bool valid = false;
        const quint64 last = updates.last().toObject()
            .value(QStringLiteral("sequence")).toString().toULongLong(&valid);
        if (!valid || last == std::numeric_limits<quint64>::max()
            || !send(payload) || !m_pointJournal.confirmBatch()) {
            close();
            return;
        }
        m_highestQueuedNextSequence = last + 1;
        m_pointAckDeadline.start(m_pointAckTimeoutMs);
    }
    if (m_active && m_socket.bytesToWrite() <= 64 * 1024)
        schedulePointPump();
}

bool ManagedScadaTlsClient::anchorContextCurrent() const
{
    if (!m_active || !m_welcome || !m_pointSource || !m_configService
        || !m_configService->canRecoveryAnchor()
        || m_configService->isApplying()
        || m_configService->activeProjectId() != m_streamIdentity.projectId
        || m_configService->actualRevision() != m_streamIdentity.configRevision
        || m_configService->captureId() != m_anchorCaptureId
        || m_configService->captureFailureGeneration() != m_anchorCaptureFailureGeneration
        || m_pointSource->lastStoreSequence() < m_anchorStoreSequence)
        return false;
    for (const auto &event : m_pointSource->latest())
        if (m_anchorSourceGenerations.value(event.propagation.originBindingId.value)
            != event.propagation.originGeneration) return false;
    return true;
}

void ManagedScadaTlsClient::recoveryCursor(const QString &requestId,
    const QJsonObject &cursor)
{
    if (!m_anchorCursorPending || requestId != m_anchorRequestId) return;
    QObject::disconnect(m_recoveryCursorConnection);
    m_anchorRequestId.clear();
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
    if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")&&m_observationCursorPending){m_eventFrozenCursor=cursor;return;}
    QJsonObject anchor{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("AlarmRecoveryAnchor")},
        {QStringLiteral("anchorId"), m_anchorId},
        {QStringLiteral("projectId"), m_streamIdentity.projectId},
        {QStringLiteral("nodeId"), m_streamIdentity.nodeId},
        {QStringLiteral("instanceId"), m_streamIdentity.instanceId},
        {QStringLiteral("configRevision"), m_streamIdentity.configRevision},
        {QStringLiteral("sessionEpoch"), QString::number(m_welcome->sessionEpoch)},
        {QStringLiteral("pointStreamId"), m_streamIdentity.streamId},
        {QStringLiteral("snapshotId"), m_streamIdentity.snapshotId},
        {QStringLiteral("pointNextSequence"), QStringLiteral("1")},
        {QStringLiteral("snapshotChunksSha256"), m_snapshotChunksSha256},
        {QStringLiteral("eventStreamId"), stream},
        {QStringLiteral("eventReplayFrom"), QString::number(from)},
        {QStringLiteral("eventNextSequence"), QString::number(next)},
        {QStringLiteral("captureId"), m_anchorCaptureId},
        {QStringLiteral("coverage"), QStringLiteral("soeOnly")}};
    if(m_welcome->negotiatedCapabilities.contains("recoveryObservationsV2")){if(!PowerComm::ForwardWire::Recovery::cursor(m_observationFrozenCursor)){closeWithReason("ANCHOR_OBSERVATION_CURSOR_INVALID");return;}anchor["schemaVersion"]=2;anchor["observationCursor"]=m_observationFrozenCursor;anchor["observationBoundaryId"]=m_observationBoundaryId;}
    const QByteArray bytes = QJsonDocument(anchor).toJson(QJsonDocument::Compact);
    if (bytes.size() > 16 * 1024 || bytes.size() > m_welcome->maxBatchBytes) { closeWithReason("ANCHOR_PAYLOAD_BUDGET"); return; }
    m_snapshotFrames.push_back(bytes);
    if(!m_observationBoundaryBytes.isEmpty()){m_snapshotFrames.push_back(m_observationBoundaryBytes);m_observationBoundaryBytes.clear();}
    m_anchorCursorPending = false;
    schedulePointPump();
}

void ManagedScadaTlsClient::observationCursor(const QString &id,const QJsonObject &cursor){
    if(!m_observationCursorPending||id!=m_observationCursorRequest)return;
    QObject::disconnect(m_observationCursorConnection);m_observationCursorRequest.clear();
    if(!anchorContextCurrent()){closeWithReason("OBSERVATION_CURSOR_ANCHOR_CONTEXT");return;}
    if(cursor.contains("errorCode")){closeWithReason("OBSERVATION_CURSOR_ERROR");return;}
    if(cursor["context"].toObject()["captureId"]!=QJsonValue(m_anchorCaptureId)
        ||cursor["storeThroughSequence"]!=QJsonValue(QString::number(m_anchorStoreSequence))){closeWithReason("OBSERVATION_CURSOR_IDENTITY_OR_STORE");return;}
    QJsonObject b{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","RecoveryObservationBoundary"},{"boundaryId",m_observationBoundaryId},{"anchorId",m_anchorId},
        {"projectId",m_streamIdentity.projectId},{"nodeId",m_streamIdentity.nodeId},{"instanceId",m_streamIdentity.instanceId},{"configRevision",m_streamIdentity.configRevision},
        {"sessionEpoch",QString::number(m_welcome->sessionEpoch)},{"pointStreamId",m_streamIdentity.streamId},{"snapshotId",m_streamIdentity.snapshotId},{"snapshotChunksSha256",m_snapshotChunksSha256},{"cursor",cursor}};
    if(!PowerComm::ForwardWire::Recovery::boundary(b)){closeWithReason("OBSERVATION_BOUNDARY_INVALID");return;}m_observationFrozenCursor=cursor;m_observationBoundaryBytes=PowerComm::ForwardWire::Recovery::encode(b);m_observationCursorPending=false;
    if(!m_eventFrozenCursor.isEmpty()){const auto pending=m_eventFrozenCursor;m_eventFrozenCursor={};m_anchorRequestId=QStringLiteral("frozen-event-cursor");recoveryCursor(m_anchorRequestId,pending);return;}
    if(!m_anchorCursorPending){m_snapshotFrames.push_back(m_observationBoundaryBytes);m_observationBoundaryBytes.clear();}schedulePointPump();
}

bool ManagedScadaTlsClient::acceptAnchorAck(const QJsonObject &object)
{
    if (!m_anchorAwaitingAck || !m_anchorSent || !anchorContextCurrent()
        || !m_welcome->negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))
        || object.size() != 10
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("AlarmRecoveryAnchorAck")
        || object.value(QStringLiteral("anchorId")) != m_anchorId
        || object.value(QStringLiteral("projectId")) != m_streamIdentity.projectId
        || object.value(QStringLiteral("nodeId")) != m_streamIdentity.nodeId
        || object.value(QStringLiteral("instanceId")) != m_streamIdentity.instanceId
        || object.value(QStringLiteral("configRevision")) != m_streamIdentity.configRevision
        || object.value(QStringLiteral("sessionEpoch")) != QString::number(m_welcome->sessionEpoch)
        || object.value(QStringLiteral("status")) != QStringLiteral("locallyPersisted")) return false;
    m_anchorAwaitingAck = false;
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
        schedulePointPump();
    }
    return true;
}

QJsonObject ManagedScadaTlsClient::observationTransportStats()const{
    return m_observationSender?m_observationSender->stats():QJsonObject{};
}

void ManagedScadaTlsClient::closeWithReason(const char *reason)
{
    if(!m_active)return;
    qWarning().noquote()<<"FORWARD_SCADA_CLOSE_REASON"<<reason;
    close();
}

void ManagedScadaTlsClient::close()
{
    if (!m_active) return;
    qWarning().noquote()<<"FORWARD_SCADA_SESSION_CLOSED"
        <<"capture_valid="<<(m_configService&&m_configService->recoveryCaptureValid())
        <<"mono_available="<<(m_configService&&m_configService->observationMonoAvailable())
        <<"anchor_context="<<anchorContextCurrent()
        <<"snapshot_missing_first_value="<<(m_pointSource&&m_pointSource->latest().size()!=m_pointSource->bindings().size())
        <<"anchor_pending="<<(m_anchorCursorPending||m_anchorAwaitingAck)
        <<"observation_cursor_pending="<<m_observationCursorPending;
    qInfo().noquote()<<"FORWARD_OBSERVATION_TRANSPORT_STATS"<<QJsonDocument(observationTransportStats()).toJson(QJsonDocument::Compact);
    m_active = false;
    stopProtocolControl();
    m_welcomeDeadline.stop();
    m_pointPumpTimer.stop();
    m_pointAckDeadline.stop();
    m_anchorDeadline.stop();
    m_observationBoundaryDeadline.stop();QObject::disconnect(m_observationCursorConnection);
    m_observationCursorPending=m_observationBoundaryAwaitingAck=false;m_observationBoundaryBytes.clear();m_observationFrozenCursor={};m_eventFrozenCursor={};
    QObject::disconnect(m_pointObservedConnection);
    QObject::disconnect(m_pointInvalidatedConnection);
    QObject::disconnect(m_recoveryCursorConnection);
    QObject::disconnect(m_captureInvalidatedConnection);
    m_pointObservedConnection = {};
    m_pointInvalidatedConnection = {};
    m_pointSource.clear();
    m_anchorRequestId.clear();
    m_anchorCursorPending = m_anchorAwaitingAck = false;
    m_snapshotFrames.clear();
    if (m_eventSender) { m_eventSender->disconnect(this); m_eventSender->deleteLater(); m_eventSender.clear(); }
    if (m_observationSender) { m_observationSender->suspend();m_observationSender->disconnect(this);m_observationSender->deleteLater();m_observationSender.clear(); }
    m_welcome.reset();
    m_buffer.clear();
    m_socket.abort();
    QObject::disconnect(m_activationConnection);
    QObject::disconnect(m_resultConnection);
    m_resultConnection = {};
    if (m_configService) m_configService->revokeSession();
    emit disconnected();
}

} // namespace PowerCommForwarder::Scada
