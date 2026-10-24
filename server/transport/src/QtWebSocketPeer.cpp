#include "powercommscada/transport/QtWebSocketPeer.h"

namespace powercommscada::transport {

QtWebSocketPeer::QtWebSocketPeer(std::unique_ptr<QWebSocket> socket,
                               QObject *parent)
    : IWebSocketPeer(parent), m_socket(std::move(socket))
{
    m_socket->setMaxAllowedIncomingFrameSize(1024);
    m_socket->setMaxAllowedIncomingMessageSize(1024);
    connect(m_socket.get(), &QWebSocket::disconnected,
            this, &IWebSocketPeer::disconnected);
    connect(m_socket.get(), &QWebSocket::textMessageReceived,
            this, &IWebSocketPeer::textReceived);
    connect(m_socket.get(), &QWebSocket::binaryMessageReceived,
            this, [this](const QByteArray &) { close(); });
}

QtWebSocketPeer::~QtWebSocketPeer() = default;

bool QtWebSocketPeer::sendText(const QByteArray &utf8)
{
    return m_socket && m_socket->state() == QAbstractSocket::ConnectedState
        && m_socket->sendTextMessage(QString::fromUtf8(utf8)) >= 0;
}

qint64 QtWebSocketPeer::queuedBytes() const
{
    return m_socket ? m_socket->bytesToWrite() : 0;
}

void QtWebSocketPeer::close()
{
    if (m_socket) m_socket->close();
}

void QtWebSocketPeer::abort()
{
    if (m_socket) m_socket->abort();
}

}  // namespace powercommscada::transport
