#pragma once

#include <QByteArray>
#include <QObject>

namespace powercommscada::transport {

/// 传输无关的 WebSocket 发送端；业务层只发送有版本的 UTF-8 JSON。
class IWebSocketPeer : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    ~IWebSocketPeer() override = default;

    virtual bool sendText(const QByteArray &utf8) = 0;
    virtual qint64 queuedBytes() const = 0;
    virtual void close() = 0;
    // Drop unstarted writes and send one non-sensitive terminal notice within
    // the endpoint's existing queue budget and a one-second close deadline.
    virtual void closeWithText(const QByteArray &notice, qint64 maxQueuedBytes) = 0;
    // Security invalidation discards queued application frames. Production
    // adapters override this with an abort, without flushing a graceful close.
    virtual void abort() { close(); }

signals:
    // Count the decision even when a full queue cannot admit the notice.
    void resyncRequired();
    void disconnected();
    void textReceived(const QString &message);
};

}  // namespace powercommscada::transport
