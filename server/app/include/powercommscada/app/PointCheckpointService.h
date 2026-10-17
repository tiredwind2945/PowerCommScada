#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/realtime/PointCheckpoint.h"

#include <QHash>
#include <QMutex>
#include <QThreadPool>
#include <QTimer>
#include <QWaitCondition>

#include <functional>
#include <chrono>
#include <memory>

namespace powercommscada::app {

/// 把已接收的完整内存视图交给单个数据库执行线程；同流待写视图可合并。
/// 不发送 DataAck。运行中数据库失败时保留最新待写视图并退避重试。
/// 停止时尝试排空；遇到失败即丢弃剩余待写视图并报告数量。
class PointCheckpointService final : public QObject
{
    Q_OBJECT
public:
    static constexpr qsizetype MaximumPendingStreams = 64;
    using Persist = std::function<persistence::DbResult<void>(
        const realtime::PointCheckpoint &)>;

    explicit PointCheckpointService(
        Persist persist, QObject *parent = nullptr,
        std::chrono::milliseconds stopDrainBudget = std::chrono::seconds(10),
        std::chrono::milliseconds minimumWriteInterval = std::chrono::milliseconds(0));
    ~PointCheckpointService() override;
    bool submit(std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot);
    void stop();
    qsizetype pendingStreams() const;
    quint64 savedCount() const;
    quint64 failureCount() const;
    quint64 rejectedCount() const;
    quint64 coalescedCount() const;
    quint64 droppedOnStopCount() const;

private:
    void startWorkerLocked();
    void drain();

    Persist m_persist;
    mutable QMutex m_mutex;
    QHash<QString, std::shared_ptr<const realtime::PointPartitionSnapshot>> m_pending;
    QString m_inFlightKey;
    QThreadPool m_pool;
    QWaitCondition m_available;
    QTimer m_retry;
    bool m_running = false;
    bool m_waitingRetry = false;
    bool m_stopping = false;
    std::chrono::milliseconds m_stopDrainBudget;
    std::chrono::milliseconds m_minimumWriteInterval;
    std::chrono::steady_clock::time_point m_stopDeadline;
    quint64 m_saved = 0;
    quint64 m_failures = 0;
    quint64 m_rejected = 0;
    quint64 m_coalesced = 0;
    quint64 m_droppedOnStop = 0;
};

}  // namespace powercommscada::app
