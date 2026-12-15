#include "powercommscada/transport/QtTlsFrameServer.h"

#include <QCryptographicHash>
#include <QSslKey>
#include <QTimer>
#include <QtEndian>

#include <algorithm>

namespace powercommscada::transport {

QtTlsFrameConnection::QtTlsFrameConnection(QSslSocket *socket, QObject *parent)
    : QObject(parent), m_socket(socket)
{
    Q_ASSERT(socket && socket->isEncrypted()
             && !socket->peerCertificate().isNull());
    socket->setParent(this);
    // Small durable receipts must not wait behind Nagle/delayed ACK traffic
    // on the same connection as the point stream.
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    socket->setReadBufferSize(m_receiveLimit + 4);
    m_peerCertificateSha256 = QCryptographicHash::hash(
        socket->peerCertificate().toDer(), QCryptographicHash::Sha256).toHex();
    connect(socket, &QSslSocket::readyRead, this,
            &QtTlsFrameConnection::readFrames);
    connect(socket, &QSslSocket::disconnected, this, &QtTlsFrameConnection::close);
    connect(socket, &QSslSocket::bytesWritten, this, [this](qint64) {
        if (!m_closed) emit writeCapacityAvailable();
    });
    QTimer::singleShot(0, this, &QtTlsFrameConnection::readFrames);
}

bool QtTlsFrameConnection::send(QByteArrayView payload)
{
    return trySend(payload) == SendResult::Sent;
}

QtTlsFrameConnection::SendResult QtTlsFrameConnection::trySend(QByteArrayView payload)
{
    if (m_closed || payload.isEmpty() || payload.size() > MaximumFrameBytes)
        return SendResult::Invalid;
    if (m_socket->bytesToWrite() + payload.size() + 4 > m_sendQueueLimit)
        return SendResult::Backpressure;
    QByteArray frame(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),
                          reinterpret_cast<uchar *>(frame.data()));
    std::copy(payload.begin(), payload.end(), frame.data() + 4);
    if (m_socket->write(frame) != frame.size()) {
        close();
        return SendResult::Invalid;
    }
    return SendResult::Sent;
}

void QtTlsFrameConnection::setReceiveLimit(qsizetype limit)
{
    if (limit < 1 || limit > MaximumFrameBytes) {
        close();
        return;
    }
    m_receiveLimit = limit;
    m_socket->setReadBufferSize(limit + 4);
}

void QtTlsFrameConnection::setSendQueueLimit(qsizetype limit)
{
    if (limit < 5 || limit > MaximumFrameBytes + 4 || m_socket->bytesToWrite() > limit) {
        close();
        return;
    }
    m_sendQueueLimit = limit;
}

void QtTlsFrameConnection::close()
{
    if (m_closed) return;
    m_closed = true;
    m_buffer.clear();
    m_socket->abort();
    emit disconnected();
    deleteLater();
}

void QtTlsFrameConnection::readFrames()
{
    if (m_closed) return;
    const qint64 remaining = m_receiveLimit + 4 - m_buffer.size();
    if (remaining < 1) {
        close();
        return;
    }
    m_buffer += m_socket->read(remaining);
    parseFrames();
    if (!m_closed && m_socket->bytesAvailable() > 0)
        QTimer::singleShot(0, this, &QtTlsFrameConnection::readFrames);
}

void QtTlsFrameConnection::parseFrames()
{
    int processed = 0;
    while (!m_closed && m_buffer.size() >= 4 && processed++ < 16) {
        const quint32 length = qFromBigEndian<quint32>(
            reinterpret_cast<const uchar *>(m_buffer.constData()));
        if (length == 0 || length > quint32(m_receiveLimit)) {
            close();
            return;
        }
        if (m_buffer.size() < qsizetype(length) + 4) return;
        const QByteArray frame = m_buffer.mid(4, length);
        m_buffer.remove(0, length + 4);
        emit frameReceived(frame);
    }
    if (!m_closed && m_buffer.size() >= 4)
        QTimer::singleShot(0, this, &QtTlsFrameConnection::parseFrames);
}

QtTlsFrameServer::QtTlsFrameServer(QObject *parent)
    : QObject(parent)
{
    m_server.setMaxPendingConnections(16);
    m_server.setHandshakeTimeout(5000);
    // QTcpServer::newConnection can precede TLS; pendingConnectionAvailable
    // fires when QSslServer has queued the encrypted socket.
    connect(&m_server, &QTcpServer::pendingConnectionAvailable, this, [this] {
        while (m_server.hasPendingConnections()) {
            auto *socket = qobject_cast<QSslSocket *>(m_server.nextPendingConnection());
            if (!socket) continue;
            if (!socket->isEncrypted() || socket->peerCertificate().isNull()
                || m_connections.size() >= 16) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            auto *connection = new QtTlsFrameConnection(socket, this);
            m_connections.insert(connection);
            connect(connection, &QtTlsFrameConnection::disconnected,
                    this, [this, connection] { m_connections.remove(connection); });
            emit peerConnected(connection);
        }
    });
}

bool QtTlsFrameServer::listen(const QHostAddress &address, quint16 port,
                              const QSslConfiguration &configuration)
{
    if (m_server.isListening() || configuration.localCertificate().isNull()
        || configuration.privateKey().isNull()
        || configuration.caCertificates().isEmpty()
        || configuration.peerVerifyMode() != QSslSocket::VerifyPeer)
        return false;
    QSslConfiguration secure = configuration;
    secure.setProtocol(QSsl::TlsV1_3OrLater);
    m_server.setSslConfiguration(secure);
    return m_server.listen(address, port);
}

void QtTlsFrameServer::close()
{
    m_server.close();
    const auto connections = m_connections.values();
    for (auto *connection : connections) connection->close();
    m_connections.clear();
}

} // namespace powercommscada::transport
