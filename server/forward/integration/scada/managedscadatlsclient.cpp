#include "managedscadatlsclient.h"

#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>
#include <QSslKey>
#include <QUuid>
#include <QtEndian>

#include <algorithm>
#include <limits>

namespace PowerCommForwarder::Scada {

ManagedScadaTlsClient::ManagedScadaTlsClient(QObject *parent,
                                             int pointAckTimeoutMs)
    : QObject(parent), m_pointAckTimeoutMs(qMax(1, pointAckTimeoutMs))
{
    m_socket.setReadBufferSize(MaximumFrameBytes + 4);
    m_welcomeDeadline.setSingleShot(true);
    m_welcomeDeadline.setInterval(5000);
    m_pointPumpTimer.setSingleShot(true);
    m_pointAckDeadline.setSingleShot(true);
    connect(&m_pointPumpTimer, &QTimer::timeout,
            this, &ManagedScadaTlsClient::pumpPointStream);
    connect(&m_welcomeDeadline, &QTimer::timeout,
            this, &ManagedScadaTlsClient::close);
    connect(&m_pointAckDeadline, &QTimer::timeout,
            this, &ManagedScadaTlsClient::close);
    connect(&m_socket, &QSslSocket::encrypted, this, [this] {
        if (!m_active || m_socket.peerCertificate().isNull()) {
            close();
            return;
        }
        QByteArray helloPayload;
        if (!ForwardHandshakeCodec::encodeHello(m_hello, &helloPayload)
            || !send(helloPayload)) close();
    });
    connect(&m_socket, &QSslSocket::readyRead,
            this, &ManagedScadaTlsClient::readFrames);
    connect(&m_socket, &QSslSocket::bytesWritten,
            this, [this](qint64) { schedulePointPump(); });
    connect(&m_socket, &QSslSocket::disconnected,
            this, &ManagedScadaTlsClient::close);
    connect(&m_socket, &QSslSocket::errorOccurred,
            this, [this](QAbstractSocket::SocketError) { close(); });
}

ManagedScadaTlsClient::~ManagedScadaTlsClient()
{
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
        if (m_eventSender) m_eventSender->suspend();
        QObject::disconnect(m_pointObservedConnection);
        QObject::disconnect(m_pointInvalidatedConnection);
        m_pointPumpTimer.stop();
        m_pointAckDeadline.stop();
        m_pointSource.clear();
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
        if (!ForwardHandshakeCodec::decodeWelcome(payload, &candidate)
            || !ForwardHandshakeCodec::matchesHello(m_hello, candidate)) {
            close();
            return;
        }
        m_welcome = std::move(candidate);
        m_welcomeDeadline.stop();
        startPointStream();
        if (!m_active) return;
        if (m_hello.capabilities.contains(QStringLiteral("eventBatch"))
            && m_configService && m_configService->eventQueue()
            && !m_configService->actualRevision().isEmpty()) {
            if (m_welcome->expectedConfigRevisions.value(m_configService->activeProjectId())
                != m_configService->actualRevision()) { emit admitted(); return; }
            m_eventSender = new ManagedEventSender(m_configService->eventQueue(), *m_welcome,
                m_configService->activeProjectId(), [this](QByteArrayView bytes) { return send(bytes); }, this);
            connect(m_eventSender, &ManagedEventSender::failed, this, &ManagedScadaTlsClient::close);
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
    if (messageType == QStringLiteral("DataAck") && m_dataSuspendedByActivation)
        return;
    const QString activeProject = m_configService->activeProjectId();
    const bool readOnlyRecovery = !activeProject.isEmpty()
        && m_welcome->expectedConfigRevisions.value(activeProject) != m_configService->actualRevision();
    if (readOnlyRecovery && messageType != QStringLiteral("QueryConfigState")) {
        close();
        return;
    }
    if (messageType == QStringLiteral("DataAck")) {
        const auto object = document.object();
        if (object.value(QStringLiteral("streamKind")) == QStringLiteral("event")) {
            if (!m_eventSender || !m_eventSender->acknowledge(object)) close();
        } else if (!acceptPointAck(object)) close();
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
    m_pointObservedConnection = connect(source, &ManagedPointSource::observed,
        this, [this](const PowerComm::App::PointStoreEvent &event) {
            QString error;
            if (!m_pointJournal.observe(event, &error)) {
                failPointStream(error);
                return;
            }
            schedulePointPump();
        });
    m_pointInvalidatedConnection = connect(source, &ManagedPointSource::invalidated,
        this, &ManagedScadaTlsClient::close);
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
            }
            continue;
        }
        // One bounded batch may be in flight. A new batch waits for the
        // receiver's continuous in-memory watermark, including snapshot 1.
        if (m_receivedAckNextSequence < m_highestQueuedNextSequence) return;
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

void ManagedScadaTlsClient::close()
{
    if (!m_active) return;
    m_active = false;
    m_welcomeDeadline.stop();
    m_pointPumpTimer.stop();
    m_pointAckDeadline.stop();
    QObject::disconnect(m_pointObservedConnection);
    QObject::disconnect(m_pointInvalidatedConnection);
    m_pointObservedConnection = {};
    m_pointInvalidatedConnection = {};
    m_pointSource.clear();
    m_snapshotFrames.clear();
    if (m_eventSender) { m_eventSender->disconnect(this); m_eventSender->deleteLater(); m_eventSender.clear(); }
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
