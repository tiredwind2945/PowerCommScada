#pragma once

#include "powercommscada/history/HistoryRecordSelector.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/realtime/PointEvidencePlan.h"

#include <QMutex>
#include <QObject>
#include <QThreadPool>
#include <QTimer>

#include <chrono>
#include <deque>
#include <functional>

namespace powercommscada::history {

/// 原始增量逐条保留；同流连续的小批次可拼接为最多 1024 条的事务。
/// 调用方在接收线程只入队，最多 32 个待处理事务及 8192 条观测；
/// 单工作线程串行执行策略选择和历史事务，失败时保持队首并限速重试。
class HistoryBatchQueue final : public QObject
{
    Q_OBJECT
public:
    static constexpr qsizetype MaximumPendingBatches = 32;
    static constexpr qsizetype MaximumPendingUpdates = 8192;
    using Process = std::function<persistence::DbResult<qsizetype>(
        const realtime::PointPartitionBatch &,
        const QHash<QString, HistoryRecordPolicy> &)>;
    using CoverageProcess = std::function<persistence::DbResult<qsizetype>(
        const realtime::PointEvidencePlan &,const QHash<QString,HistoryRecordPolicy> &)>;

    explicit HistoryBatchQueue(
        Process process, QObject *parent = nullptr,
        std::chrono::milliseconds retryInterval = std::chrono::seconds(5),
        std::chrono::milliseconds stopDrainBudget = std::chrono::seconds(10),CoverageProcess coverage = {});
    ~HistoryBatchQueue() override;
    bool submit(realtime::PointPartitionBatch batch,
                QHash<QString, HistoryRecordPolicy> policies,std::shared_ptr<realtime::EvidenceCommit> commit = {});
    bool submitEvidence(std::shared_ptr<const realtime::PointEvidencePlan>,QHash<QString,HistoryRecordPolicy>,std::shared_ptr<realtime::EvidenceCommit>);
    void stop();
    bool pointAckPressure(bool held) const;
    qsizetype pendingBatches() const;
    qsizetype pendingUpdates() const;
    quint64 committedBatches() const;
    quint64 committedSamples() const;
    quint64 failureCount() const;
    quint64 rejectedCount() const;
    quint64 droppedOnStopCount() const;

private:
    struct Work {
        realtime::PointPartitionBatch batch;
        QHash<QString, HistoryRecordPolicy> policies;
        quint64 sourceBatches = 1;
        std::shared_ptr<realtime::EvidenceCommit> commit;
        std::shared_ptr<const realtime::PointEvidencePlan> evidence;
        qsizetype count()const{return evidence?evidence->evidence.changes.size():batch.updates.size();}
    };
    void startWorkerLocked();
    void drain();

    Process m_process;
    CoverageProcess m_coverage;
    mutable QMutex m_mutex;
    std::deque<Work> m_pending;
    qsizetype m_pendingUpdates = 0;
    qsizetype m_inFlightUpdates = 0;
    QThreadPool m_pool;
    QTimer m_retry;
    bool m_running = false;
    bool m_waitingRetry = false;
    bool m_stopping = false;
    std::chrono::milliseconds m_stopDrainBudget;
    std::chrono::steady_clock::time_point m_stopDeadline;
    quint64 m_committedBatches = 0;
    quint64 m_committedSamples = 0;
    quint64 m_failures = 0;
    quint64 m_rejected = 0;
    quint64 m_droppedOnStop = 0;
};

}  // namespace powercommscada::history
