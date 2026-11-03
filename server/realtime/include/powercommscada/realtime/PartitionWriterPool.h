#pragma once

#include "powercommscada/realtime/PartitionedPointStore.h"
#include <chrono>
#include <memory>

namespace powercommscada::realtime {
struct PartitionWriterBudget {
    int workers = 4;
    qsizetype partitionTasks = 8;
    qsizetype nodeTasks = 512;
    qsizetype partitionBytes = 8 * 1024 * 1024;
    qsizetype nodeBytes = 64 * 1024 * 1024;
    bool valid() const;
};
struct PartitionWriteResult {
    quint64 ticket = 0;
    RuntimePartitionCursor cursor;
    bool applied = false;
    QString error;
};
struct PartitionWriterStatus {
    qsizetype tasks = 0, bytes = 0, completed = 0;
    quint64 rejected = 0;
    qint64 oldestMilliseconds = 0;
};

// A fixed owner for each partition, bounded admission including completions.
// Results are polled: no callback or unbounded Qt queued connection is created.
// The caller retains responsibility for authentication and full-frame validation.
class PartitionWriterPool final {
public:
    explicit PartitionWriterPool(std::shared_ptr<PartitionedPointStore>, PartitionWriterBudget = {});
    ~PartitionWriterPool();
    PartitionWriterPool(const PartitionWriterPool &) = delete;
    PartitionWriterPool &operator=(const PartitionWriterPool &) = delete;
    bool valid() const;
    std::optional<quint64> submitSnapshot(RuntimePartitionCursor, PointPartitionSnapshot);
    std::optional<quint64> submitBatch(RuntimePartitionCursor, PointPartitionBatch);
    std::optional<quint64> submitSynchronizationProof(RuntimePartitionCursor, PartitionSynchronizationProof);
    QVector<PartitionWriteResult> takeResults(qsizetype maximum = 128);
    PartitionWriterStatus status() const;
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::realtime
