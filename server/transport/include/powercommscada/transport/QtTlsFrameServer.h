#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QObject>
#include <QSet>
#include <QSslConfiguration>
#include <QSslServer>
#include <QSslSocket>
#include <QHostAddress>

namespace powercommscada::transport {

class QtTlsFrameConnection final : public QObject
{
    Q_OBJECT
public:
    static constexpr qsizetype MaximumFrameBytes = 384 * 1024 * 1024;
    enum class SendResult { Sent, Backpressure, Invalid };
    explicit QtTlsFrameConnection(QSslSocket *socket, QObject *parent = nullptr);
    QByteArray peerCertificateSha256() const { return m_peerCertificateSha256; }
    bool send(QByteArrayView payload);
    SendResult trySend(QByteArrayView payload);
    void setReceiveLimit(qsizetype limit);
    void setSendQueueLimit(qsizetype limit);
    void close();

signals:
    void frameReceived(const QByteArray &payload);
    void disconnected();
    void writeCapacityAvailable();

private:
    void scheduleRead();
    bool readFrames();

    QSslSocket *m_socket = nullptr;
    QByteArray m_buffer;
    QByteArray m_peerCertificateSha256;
    qsizetype m_receiveLimit = 16 * 1024;
    qsizetype m_sendQueueLimit = MaximumFrameBytes + 4;
    bool m_readScheduled = false;
    bool m_closed = false;
};

// TLS listener only. Business admission is injected by the integration layer.
class QtTlsFrameServer final : public QObject
{
    Q_OBJECT
public:
    explicit QtTlsFrameServer(QObject *parent = nullptr);
    bool listen(const QHostAddress &address, quint16 port,
                const QSslConfiguration &configuration);
    quint16 serverPort() const { return m_server.serverPort(); }
    void close();

signals:
    void peerConnected(powercommscada::transport::QtTlsFrameConnection *connection);

private:
    QSslServer m_server;
    QSet<QtTlsFrameConnection *> m_connections;
};

} // namespace powercommscada::transport
