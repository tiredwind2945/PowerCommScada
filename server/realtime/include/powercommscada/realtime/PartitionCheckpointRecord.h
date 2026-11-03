#pragma once

#include "powercommscada/realtime/PartitionedPointStore.h"
#include "powercommscada/persistence/DbContracts.h"

namespace powercommscada::realtime {
struct PartitionCheckpointRecord {
    PartitionCheckpoint value;
    quint64 rowVersion = 0;
};
// Canonical versioned envelope binds the snapshot to its partition and plan.
QByteArray encodePartitionCheckpointRecord(const PartitionCheckpointRecord &);
bool decodePartitionCheckpointRecord(QByteArrayView, PartitionCheckpointRecord *);
constexpr qsizetype MaximumPartitionCheckpointRecordBytes = 8 * 1024 * 1024;

class IPartitionCheckpointRepository {
public:
    virtual ~IPartitionCheckpointRepository() = default;
    virtual persistence::DbResult<std::optional<PartitionCheckpointRecord>> loadPartition(
        QStringView project, QStringView revision, QStringView node, QStringView partition) = 0;
    // Zero inserts; otherwise CAS. Unknown commit is resolved by loadPartition.
    virtual persistence::DbResult<void> replacePartition(
        const PartitionCheckpointRecord &, quint64 expectedRowVersion) = 0;
};

enum class PartitionCheckpointCommitResolution { Committed, NotCommitted, Conflict, Unknown };
// Called with a fresh repository against the same authoritative primary after
// an unknown write result. Full canonical bytes and CAS version prove success.
PartitionCheckpointCommitResolution resolvePartitionCheckpointCommit(
    IPartitionCheckpointRepository &, const PartitionCheckpointRecord &, quint64 expectedRowVersion);

struct PartitionCheckpointRestoreSummary {
    qsizetype expected = 0;
    qsizetype restored = 0;
    qsizetype missing = 0;
    qsizetype rejected = 0;
    qsizetype unavailable = 0;
};
// Startup worker only. The caller supplies the trusted, published plan; the
// store must still be unopened. Every record is independently checked and
// restored as stale, and a corrupt shard cannot block another shard.
std::optional<PartitionCheckpointRestoreSummary> restorePartitionCheckpoints(
    IPartitionCheckpointRepository &, const PowerComm::ForwardWire::RuntimePartitionPlan &,
    PartitionedPointStore &);
}
