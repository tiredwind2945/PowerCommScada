#pragma once
#include "powercommscada/realtime/PartitionCheckpointRecord.h"
#include <chrono>
#include <functional>
#include <memory>

namespace powercommscada::realtime {
struct PartitionCheckpointBudget {
    qsizetype partitions = 128;
    qsizetype bytes = 128 * 1024 * 1024;
    std::chrono::milliseconds interval{5000};
    std::chrono::milliseconds retry{5000};
    bool valid() const;
};
struct PartitionCheckpointQueueStatus {
    qsizetype partitions = 0, bytes = 0;
    quint64 saved = 0, failed = 0, rejected = 0, coalesced = 0, dropped = 0;
    qint64 oldestMilliseconds = 0;
};
// Caller materializes on a partition owner, not on the TLS thread. Persist runs
// on one owned worker and must resolve unknown CAS outcomes before retrying.
class PartitionCheckpointQueue final {
public:
    using Persist = std::function<persistence::DbResult<void>(const PartitionCheckpoint &)>;
    explicit PartitionCheckpointQueue(Persist, PartitionCheckpointBudget = {});
    ~PartitionCheckpointQueue();
    bool valid() const;
    bool submit(PartitionCheckpoint);
    PartitionCheckpointQueueStatus status() const;
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
