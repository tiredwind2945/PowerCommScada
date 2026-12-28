#include "powercommscada/transport/QtTlsFrameServer.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QSslKey>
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
            &QtTlsFrameConnection::scheduleRead);
    connect(socket, &QSslSocket::disconnected, this, &QtTlsFrameConnection::close);
    connect(socket, &QSslSocket::bytesWritten, this, [this](qint64) {
        if (!m_closed) emit writeCapacityAvailable();
    });
    scheduleRead(); // TLS may have delivered data before peerConnected.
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
    if (m_buffer.size() >= 4) scheduleRead();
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

void QtTlsFrameConnection::scheduleRead()
{
    if (m_closed || m_readScheduled) return;
    m_readScheduled = true;
    QMetaObject::invokeMethod(this, [this] {
        // Keep the flag set through synchronous frame handlers. Neither a
        // readyRead nor a negotiated limit change can start a second drain.
        const bool more = readFrames();
        m_readScheduled = false;
        if (more) scheduleRead();
    }, Qt::QueuedConnection);
}

bool QtTlsFrameConnection::readFrames()
{
    constexpr int frameBudget = 16;
    constexpr qsizetype byteBudget = 256 * 1024;
    constexpr int timeBudgetMs = 2;
    QElapsedTimer timer;
    timer.start();
    int frames = 0;
    qsizetype readBytes = 0, deliveredBytes = 0;
    while (!m_closed) {
        qsizetype frameBytes = 0;
        if (m_buffer.size() >= 4) {
            const auto length = qFromBigEndian<quint32>(m_buffer.constData());
            if (!length || length > quint32(m_receiveLimit)) {
                close();
                return false;
            }
            frameBytes = qsizetype(length) + 4;
        }
        const bool complete = frameBytes && m_buffer.size() >= frameBytes;
        // A partial header or payload needs another readyRead, even at the
        // budget boundary. Never spin an idle connection on buffered bytes.
        if (!complete && m_socket->bytesAvailable() <= 0) return false;
        if (frames >= frameBudget || deliveredBytes >= byteBudget
            || ((frames || readBytes) && timer.elapsed() >= timeBudgetMs)) return true;

        if (complete) {
            // A legal frame larger than the turn budget must make progress.
            if (frames && frameBytes > byteBudget - deliveredBytes) return true;
            const auto frame = m_buffer.mid(4, frameBytes - 4);
            m_buffer.remove(0, frameBytes);
            ++frames;
            deliveredBytes += frameBytes;
            emit frameReceived(frame);
            continue; // The handler may close or negotiate a new receive limit.
        }
        if (readBytes >= byteBudget) return true;
        const auto room = m_receiveLimit + 4 - m_buffer.size();
        const auto chunk = m_socket->read(qMin(room, byteBudget - readBytes));
        if (chunk.isEmpty()) return false;
        readBytes += chunk.size();
        m_buffer += chunk;
    }
    return false;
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
