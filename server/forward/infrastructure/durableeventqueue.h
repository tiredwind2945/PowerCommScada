#pragma once

#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QStringList>

#include <atomic>
#include <memory>
#include <functional>

namespace PowerCommForwarder {

// Owns one SQLite writer thread. Enqueue acceptance is not a durability receipt;
// Adjacent writes share transactions of at most 32 events. Reads, ACKs, recovery
// cursors and shutdown flush preceding writes as FIFO fences. eventStored is
// emitted only after the events and their sequences commit together.
class DurableEventQueue final : public QObject
{
    Q_OBJECT
public:
    struct Limits {
        int maximumEvents = 10000;
        qint64 maximumBytes = 64 * 1024 * 1024;
        int maximumPendingWrites = 256;
    };

    explicit DurableEventQueue(QObject *parent = nullptr);
    explicit DurableEventQueue(Limits limits, QObject *parent = nullptr);
    ~DurableEventQueue() override;

    bool open(const QString &path);
    bool enqueue(const QString &projectId, const QString &nodeId,
                 const QJsonObject &eventWithoutIdentity);
    void requestPage(const QString &requestId, quint64 afterQueueId = 0, int limit = 100);
    // FIFO fence on the SQLite writer. Captures the exact durable cursor after
    // preceding accepted writes; creates an empty stream in the same transaction.
    bool requestRecoveryCursor(const QString &requestId, const QString &projectId,
                               const QString &nodeId);
    // Only an authenticated event transport may invoke this after validating
    // the session and checkpoint. HTTP maintenance must not synthesize receipts.
    void acknowledge(const QString &streamId, quint64 nextSequence,
                     const QString &level, const QString &checkpointId,
                     const QStringList &committedConsumers = {});
    QJsonObject status() const;
    // Completes on the owner event loop after the writer has serviced its queue.
    void probe(std::function<void()> completion);

    // Caller has stopped and detached every producer. FIFO drain, then close.
    bool closeForMaintenance();

signals:
    void ready(bool success);
    void changed();
    void eventStored(const QString &eventId, const QString &streamId, quint64 sequence);
    void operationFailed(const QString &code, const QString &message);
    void pageReady(const QString &requestId, const QJsonObject &page);
    void recoveryCursorReady(const QString &requestId, const QJsonObject &cursor);
    void acknowledged(const QString &streamId, quint64 nextSequence);

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
    Limits m_limits;
    mutable QMutex m_statusMutex;
    QJsonObject m_status;
    std::atomic_int m_pendingWrites{0};
    std::atomic_int m_pendingRequests{0};
    static constexpr int MaximumPendingRequests = 64;
    std::atomic_bool m_openRequested{false};
    void fail(const QString &code, const QString &message);
};

} // namespace PowerCommForwarder
