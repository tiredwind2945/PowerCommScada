#include "powercommscada/integration/forward/ForwardTlsSession.h"

namespace powercommscada::integration::forward_ {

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
        && active->expectedConfigRevisions.contains(context.projectId)
        && active->expectedConfigRevisions.value(context.projectId)
               == context.configRevision;
}

bool ForwardTlsSession::sendPrepare(const PrepareForwardConfig &request)
{
    if (m_stage != Stage::Ready || !matchingContext(request.context)) return false;
    for (const QString &capability : request.requiredCapabilities)
        if (!m_hello.capabilities.contains(capability)) return false;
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
        || context.projectId != m_pending.projectId
        || context.publicationId != m_pending.publicationId
        || context.modelSha256 != m_pending.modelSha256)
        return false;
    QByteArray payload;
    if (!ForwardConfigCodec::encodeActivate(context, &payload)
        || !m_connection->send(payload)) return false;
    m_stage = Stage::Activating;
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
        m_helloDeadline.stop();
        m_connection->setReceiveLimit(ForwardConfigCodec::MaximumSmallMessageBytes);
        m_stage = Stage::Ready;
        emit admitted();
        return;
    }
    if (m_stage != Stage::Preparing && m_stage != Stage::Activating) {
        close();
        return;
    }
    ForwardConfigResult result;
    if (!ForwardConfigCodec::decodeResult(payload, &result)
        || !matchingContext(result.context)
        || result.context.projectId != m_pending.projectId
        || result.context.publicationId != m_pending.publicationId) {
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
    if (m_connection) m_connection->close();
    emit closed();
    deleteLater();
}

} // namespace powercommscada::integration::forward_
