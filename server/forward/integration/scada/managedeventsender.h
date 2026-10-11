#pragma once
#include "forwardhandshake.h"
#include "../../infrastructure/durableeventqueue.h"
#include <QPointer>
#include <QTimer>
#include <functional>

namespace PowerCommForwarder::Scada {
// One durable batch in flight. Deletion follows an authenticated, exact watermark
// and a successful local checkpoint transaction, never a socket write or received ACK.
class ManagedEventSender final : public QObject {
    Q_OBJECT
public:
    ManagedEventSender(DurableEventQueue *queue, ForwardWelcome welcome,
                       QString project, std::function<bool(QByteArrayView)> send,
                       QObject *parent = nullptr, int timeoutMs = 10000);
    bool acknowledge(const QJsonObject &ack);
    void suspend();
signals:
    void failed();
private:
    void pump();
    void page(const QString &id, const QJsonObject &page);
    QPointer<DurableEventQueue> m_queue;
    ForwardWelcome m_welcome;
    QString m_project, m_request, m_stream;
    quint64 m_next = 0;
    bool m_busy = false, m_deleting = false;
    std::function<bool(QByteArrayView)> m_send;
    QTimer m_deadline;
    bool m_unsupportedNotified = false;
    bool m_suspended = false;
};
}
