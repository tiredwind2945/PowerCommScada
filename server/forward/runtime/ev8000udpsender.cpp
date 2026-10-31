#include "ev8000udpsender.h"

#include <QAbstractSocket>
#include <QHostAddress>

namespace PowerCommForwarder {
namespace {
bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}
}

bool Ev8000UdpSender::open(const QString &localAddress, quint16 localPort,
                           const QString &remoteAddress, quint16 remotePort,
                           QString *error)
{
    if (m_socket.isOpen()) return fail(error, QStringLiteral("UDP 发送器已打开"));
    QHostAddress local;
    QHostAddress remote;
    if (!local.setAddress(localAddress) || local.protocol() != QAbstractSocket::IPv4Protocol
        || !remote.setAddress(remoteAddress) || remote.protocol() != QAbstractSocket::IPv4Protocol
        || remote == QHostAddress::AnyIPv4 || remote == QHostAddress::Broadcast
        || remote.isMulticast() || remotePort == 0)
        return fail(error, QStringLiteral("UDP 地址或端口无效"));
    PowerComm::Udp::SocketOptions options;
    options.localAddress = localAddress;
    options.localPort = localPort;
    options.maximumDatagramBytes = 1400;
    const auto opened = m_socket.open(options);
    if (!opened) return fail(error, opened.error().message);
    m_remoteAddress = remoteAddress;
    m_remotePort = remotePort;
    if (error) error->clear();
    return true;
}

void Ev8000UdpSender::close()
{
    m_socket.close();
    m_remoteAddress.clear();
    m_remotePort = 0;
}

bool Ev8000UdpSender::sendPointValue(const Ev8000PointValue &point, QString *error)
{
    if (!m_socket.isOpen()) return fail(error, QStringLiteral("UDP 发送器未打开"));
    QByteArray payload;
    if (!encodeEv8000PointValue(point, &payload, error)) return false;
    const auto sent = m_socket.sendDatagram(payload, m_remoteAddress, m_remotePort);
    if (!sent) return fail(error, sent.error().message);
    if (error) error->clear();
    return true; // local socket acceptance only; UDP has no remote delivery acknowledgement
}

} // namespace PowerCommForwarder
