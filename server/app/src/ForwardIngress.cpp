#include "powercommscada/app/ForwardIngress.h"

#include <QFile>
#include <QHostAddress>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QThread>

namespace powercommscada::app {
namespace {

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
    connect(&m_server, &transport::QtTlsFrameServer::peerConnected,
            this, &ForwardIngress::onPeer);
}

bool ForwardIngress::start(const AppConfig::ForwardIngressSettings &settings,
                           QString *error)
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
        peer.registration = {registration.nodeId, registration.machineIdentityId,
                             true, true,
                             QSet<QString>(registration.projectIds.begin(),
                                           registration.projectIds.end())};
        peers.insert(registration.certificateSha256, peer);
        nodes.insert(registration.nodeId);
    }
    if (!m_server.listen(address, settings.port, tls)) {
        if (error) *error = QStringLiteral("Forward TLS 监听失败");
        return false;
    }
    m_trustedPeers = std::move(peers);
    return true;
}

void ForwardIngress::stop()
{
    m_server.close();
    const auto sessions = m_activeNodes.values();
    for (const auto &session : sessions)
        if (session) session->revoke();
    m_activeNodes.clear();
    m_trustedPeers.clear();
}

QPointer<integration::forward_::ForwardTlsSession>
ForwardIngress::activeSession(QStringView nodeId) const
{
    if (QThread::currentThread() != thread()) return {};
    const auto session = m_activeNodes.value(nodeId.toString());
    return session && session->welcome() ? session
                                         : QPointer<integration::forward_::ForwardTlsSession>{};
}

void ForwardIngress::onPeer(transport::QtTlsFrameConnection *connection)
{
    if (m_nextEpoch == 0) {
        connection->close();
        return;
    }
    auto *session = new integration::forward_::ForwardTlsSession(
        connection,
        [this](QByteArrayView fingerprint)
            -> std::optional<integration::forward_::TrustedForwardPeer> {
            const auto it = m_trustedPeers.constFind(fingerprint.toByteArray());
            return it == m_trustedPeers.cend() ? std::nullopt
                                               : std::optional{it.value()};
        }, m_nextEpoch++, this);
    connect(session, &integration::forward_::ForwardTlsSession::admitted,
            this, [this, session] {
        const auto *welcome = session->welcome();
        if (!welcome) return;
        const QString nodeId = welcome->nodeId;
        if (auto previous = m_activeNodes.value(nodeId)) previous->revoke();
        m_activeNodes.insert(nodeId, session);
    });
    connect(session, &integration::forward_::ForwardTlsSession::closed,
            this, [this, session] {
        for (auto it = m_activeNodes.begin(); it != m_activeNodes.end();) {
            if (it.value() == session) it = m_activeNodes.erase(it);
            else ++it;
        }
    });
}

} // namespace powercommscada::app
