#pragma once

#include "powercommscada/realtime/PointCheckpoint.h"
#include <powercomm/forwardwire/RuntimePartitionPlan.h>
#include <QMutex>
#include <QReadWriteLock>
#include <QSet>
#include <memory>

namespace powercommscada::realtime {

struct RuntimePartitionCursor {
    QString partitionId;
    QByteArray planSha256;
    quint64 sessionEpoch = 0;
    quint64 incarnation = 0;
};
struct PartitionSynchronizationProof {
    QString streamId;
    QString snapshotId;
    quint64 nextSequence = 0;
};
struct PartitionCheckpoint {
    QString partitionId;
    QByteArray planSha256;
    PointCheckpoint checkpoint;
};
struct PartitionPointRead {
    QString pointId;
    RuntimePartitionCursor cursor;
    PointPartitionView view;
    std::optional<PointState> value;
};
struct PartitionedPointRead {
    QString revisionId;
    QByteArray planSha256;
    QVector<PartitionPointRead> points;
};
struct PartitionedPointStatus {
    qsizetype partitions = 0;
    qsizetype current = 0;
    qsizetype stale = 0;
    qsizetype missing = 0;
    qsizetype points = 0;
    quint64 applied = 0;
    quint64 rejected = 0;
    quint64 resynchronizations = 0;
};
enum class RuntimePartitionAvailability { Missing, Stale, Current };
struct RuntimePartitionVersion {
    RuntimePartitionCursor cursor;
    RuntimePartitionAvailability availability = RuntimePartitionAvailability::Missing;
    QString streamId;
    QString snapshotId;
    quint64 nextSequence = 0;
    qsizetype expectedPoints = 0;
};
// Ephemeral evidence for one authenticated node session and frozen plan.
// It is not an authorization grant or a durable publication receipt.
struct PartitionReadinessProof {
    QString projectId, revisionId, nodeId, instanceId;
    QByteArray planSha256;
    quint64 sessionEpoch = 0;
    bool sessionOpen = false;
    qsizetype current = 0, stale = 0, missing = 0;
    QVector<RuntimePartitionVersion> partitions;
    bool allReady() const {
        return sessionOpen && sessionEpoch && !partitions.isEmpty()
            && current == partitions.size() && stale == 0 && missing == 0;
    }
};

// Registry and routing over the existing immutable-page stores. Admission and
// protocol/type validation are the caller's responsibility. A plan is installed
// only by the published-artifact owner, never from a data frame. The registry
// read lock allows independent partition owner threads to write concurrently;
// session changes take the write lock and fence every in-flight mutation.
class PartitionedPointStore final {
public:
    explicit PartitionedPointStore(PowerComm::ForwardWire::RuntimePartitionPlan);
    bool valid() const { return !m_digest.isEmpty(); }
    bool openSession(QString instanceId, quint64 epoch);
    void closeSession();
    // Old worker callbacks must not close a replacement authenticated session.
    bool closeSessionIf(QStringView instanceId, quint64 epoch);
    std::optional<RuntimePartitionCursor> cursor(QStringView partitionId) const;
    bool installSnapshot(const RuntimePartitionCursor &, PointPartitionSnapshot, QString *error = nullptr);
    bool apply(const RuntimePartitionCursor &, PointPartitionBatch, QString *error = nullptr);
    // Submit an authenticated source barrier in the same owner queue after all
    // preceding deltas. It may promote only the matching session/incarnation.
    bool completeSynchronization(const RuntimePartitionCursor &, const PartitionSynchronizationProof &, QString *error = nullptr);
    bool resynchronize(const RuntimePartitionCursor &);
    bool restore(const PartitionCheckpoint &, QString *error = nullptr);
    std::optional<PartitionCheckpoint> checkpoint(QStringView partitionId) const;
    // Caller authorizes the entire request before calling. Duplicate IDs and
    // excess count are always rejected; allowUnknown represents unknown points
    // explicitly without discarding healthy points in an authorized request.
    std::optional<PartitionedPointRead> read(const QVector<QString> &pointIds, qsizetype maximum = 288,
        bool allowUnknown = false) const;
    PartitionedPointStatus status() const;
    QVector<RuntimePartitionVersion> versionVector() const;
    // Captures all planned non-empty partitions under one ordered lock set.
    // Callers must revalidate at the use boundary and separately check scope,
    // node identity and authority; this does not assert a common sample time.
    PartitionReadinessProof captureReadiness() const;
    bool validateReadiness(const PartitionReadinessProof &) const;
    // A published session may regain readiness after a newer partition incarnation
    // has completed its authenticated snapshot and synchronization barrier. This
    // never accepts another session, plan, or an unready/stale partition.
    bool validateSessionReadiness(const PartitionReadinessProof &) const;
    QByteArray planDigest() const { return m_digest; }
    QString projectId() const { return m_plan.projectId; }
    QString nodeId() const { return m_plan.nodeId; }
    QString revisionId() const { return m_plan.revisionId; }
    // The immutable, validated published plan is the authority for partitioned
    // input channels. Empty retained partitions do not have active bindings.
    QSet<QString> inputChannelIds() const {
        QSet<QString> result;
        for (const auto &partition : m_plan.partitions)
            if (!partition.points.isEmpty()) result.insert(partition.channelId);
        return result;
    }
private:
    bool validateReadiness(const PartitionReadinessProof &, bool allowResynchronized) const;
    struct Entry {
        mutable QMutex mutex;
        PowerComm::ForwardWire::RuntimePartition definition;
        QHash<QString, QString> bindings;
        std::shared_ptr<PointPartitionStore> store = std::make_shared<PointPartitionStore>();
        quint64 incarnation = 1;
        quint64 applied = 0, rejected = 0, resyncs = 0;
        bool needsSynchronizationProof = true;
    };
    bool matches(const RuntimePartitionCursor &, const Entry &) const;
    bool owns(const PointPartitionIdentity &) const;
    bool snapshotMatches(const Entry &, const PointPartitionSnapshot &) const;
    void invalidate(Entry &);
    PowerComm::ForwardWire::RuntimePartitionPlan m_plan;
    QByteArray m_digest;
    QHash<QString, std::shared_ptr<Entry>> m_entries;
    QHash<QString, std::shared_ptr<Entry>> m_points;
    mutable QReadWriteLock m_lock;
    QString m_instance;
    quint64 m_epoch = 0;
    bool m_open = false;
};
} // namespace powercommscada::realtime
