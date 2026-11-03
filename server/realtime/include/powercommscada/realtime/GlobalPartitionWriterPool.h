#pragma once

#include "powercommscada/realtime/PartitionWriterPool.h"

namespace powercommscada::realtime {

struct PartitionWriterRoute {
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 version = 0;
};

struct GlobalPartitionWriterBudget {
    PartitionWriterBudget perNode;
    qsizetype globalTasks = 4096;
    qsizetype globalBytes = 256 * 1024 * 1024;
    qsizetype routeSlots = 1024;
    bool valid() const;
};

struct GlobalPartitionWriteResult {
    PartitionWriterRoute route;
    PartitionWriteResult write;
};

// Shared by all registered nodes. A route is installed only from trusted
// publication state, not from a data frame. Route versions must increase even
// after removal; callers must check the version and session again before ACK.
// Queued, executing and uncollected results all retain their admission credit.
class GlobalPartitionWriterPool final {
public:
    explicit GlobalPartitionWriterPool(GlobalPartitionWriterBudget = {});
    ~GlobalPartitionWriterPool();
    GlobalPartitionWriterPool(const GlobalPartitionWriterPool &) = delete;
    GlobalPartitionWriterPool &operator=(const GlobalPartitionWriterPool &) = delete;

    bool valid() const;
    bool installRoute(PartitionWriterRoute, std::shared_ptr<PartitionedPointStore>);
    bool removeRoute(const PartitionWriterRoute &);
    std::optional<quint64> submitSnapshot(const PartitionWriterRoute &, RuntimePartitionCursor,
                                          PointPartitionSnapshot);
    std::optional<quint64> submitBatch(const PartitionWriterRoute &, RuntimePartitionCursor,
                                       PointPartitionBatch);
    std::optional<quint64> submitSynchronizationProof(const PartitionWriterRoute &, RuntimePartitionCursor,
                                                      PartitionSynchronizationProof);
    QVector<GlobalPartitionWriteResult> takeResults(qsizetype maximum = 128);
    PartitionWriterStatus status() const;
    PartitionWriterStatus nodeStatus(QStringView nodeId) const;
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::realtime
