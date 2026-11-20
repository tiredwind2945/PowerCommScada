#pragma once

#include "powercommscada/realtime/PointValue.h"
#include "powercommscada/realtime/EvidenceCommit.h"
#include "powercomm/forwardwire/PointCoverageCatalog.h"

#include <QHash>
#include <QReadWriteLock>
#include <QVector>

#include <memory>
#include <optional>
#include <cstddef>
#include <functional>

namespace powercommscada::realtime {

struct PointPartitionIdentity
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    QString configRevision;
    QString streamId;
};

struct PointState
{
    QString pointId;
    QString bindingId;
    QString channelId;
    quint64 sourceGeneration = 0;
    TypedValue value;
    Quality quality;
    std::optional<SourceInstant> sourceTime;
    UtcInstant receivedTime;
};

enum class PartitionAvailability { Current, Stale };

enum class PointAvailability : quint8 {
    Current, MissingFirstValue, SourceUnavailable, ChannelDisconnected, AwaitingBaseline
};

struct PointCoverageEntry {
    PowerComm::ForwardWire::PointCoverageBinding binding;
    PointAvailability availability = PointAvailability::MissingFirstValue;
    quint64 baselineSequence = 0;
};

struct PointCoverageSnapshot {
    QByteArray catalogDigest;
    QHash<QString, PointCoverageEntry> entries;
};

struct PointEvidence {
    bool streamTrusted = false;
    PointAvailability availability = PointAvailability::MissingFirstValue;
    quint64 baselineSequence = 0;
    // Original observation, including real bad quality. Missing is not a value.
    std::optional<PointState> observation;
    std::optional<PowerComm::ForwardWire::PointCoverageBinding> binding;
    bool available() const { return streamTrusted && availability == PointAvailability::Current
        && observation.has_value(); }
};

struct PointPartitionSnapshot
{
    PointPartitionIdentity identity;
    QString snapshotId;
    quint64 sessionEpoch = 0;
    quint64 nextSequence = 0;
    bool sequenceExhausted = false;
    QHash<QString, PointState> points;
    QHash<QString, quint64> sourceGenerations;
    PartitionAvailability availability = PartitionAvailability::Current;
    std::optional<PointCoverageSnapshot> coverage;
};

struct PointPartitionUpdate
{
    quint64 sequence = 0;
    PointState point;
};

struct PointPartitionBatch
{
    PointPartitionIdentity identity;
    quint64 sessionEpoch = 0;
    QVector<PointPartitionUpdate> updates;
};

enum class PointEvidenceKind { Observation, Baseline, PointUnavailable, ChannelUnavailable };
struct PointEvidenceChange {
    quint64 sequence = 0;
    PointEvidenceKind kind = PointEvidenceKind::Observation;
    // Point ID for point records; channel ID for channel invalidation.
    QString scopeId;
    PointAvailability reason = PointAvailability::Current;
    std::optional<PointState> observation;
};
struct PointEvidenceBatch {
    PointPartitionIdentity identity;
    quint64 sessionEpoch = 0;
    QByteArray catalogDigest;
    QVector<PointEvidenceChange> changes;
};

namespace detail { struct PointPartitionState; struct PointPartitionBudget; }

/// Immutable, cheap-to-copy root. Reads reconstruct only the requested points;
/// no page address or mutable storage escapes this interface.
class PointPartitionView final
{
public:
    PointPartitionView() = default;
    PointPartitionView(std::nullptr_t) {}
    // Compatibility for injected readers and cold snapshot consumers.
    PointPartitionView(std::shared_ptr<const PointPartitionSnapshot> snapshot);
    PointPartitionView(std::shared_ptr<PointPartitionSnapshot> snapshot);
    explicit operator bool() const noexcept;
    const PointPartitionIdentity &identity() const;
    const QString &snapshotId() const;
    quint64 sessionEpoch() const;
    quint64 nextSequence() const;
    bool sequenceExhausted() const;
    PartitionAvailability availability() const;
    // Preserve the same immutable data while refusing to present it as current.
    PointPartitionView asStale() const;
    qsizetype pointCount() const;
    qsizetype coveredPointCount() const;
    // On-demand aggregate over immutable pages, without materializing values.
    qsizetype usablePointCount() const;
    QByteArray catalogDigest() const;
    std::optional<PointEvidence> evidence(QStringView pointId) const;
    // Resolve only the changed scope through the immutable catalog indexes.
    // A new binding generation also retires its other points.
    QVector<QString> affectedPoints(const PointEvidenceChange &) const;
    const QHash<QString, quint64> &sourceGenerations() const;
    std::optional<PointState> point(QStringView pointId) const;
    bool readPoints(const QVector<QString> &ids, QVector<PointState> *points) const;
    std::shared_ptr<const PointPartitionSnapshot> materializeSnapshot() const;

private:
    friend class PointPartitionStore;
    explicit PointPartitionView(std::shared_ptr<const detail::PointPartitionState> state);
    std::shared_ptr<const detail::PointPartitionState> m_state;
    std::shared_ptr<const PointPartitionSnapshot> m_compatibilitySnapshot;
    bool m_forcedStale = false;
};

struct PointPartitionMetrics
{
    quint64 residentRoots = 0;
    quint64 residentPages = 0;
    quint64 copiedPages = 0;
    quint64 lastCopiedPages = 0;
    quint64 capacityRejections = 0;
    quint64 materializations = 0;
};

/// 单个点值流分区的进程内状态。读者拿到不可变的版本视图；替换时在写锁内
/// 一次交换整份快照，不会看到半数新点/半数旧点。旧视图仅代表读取时刻。
/// 不持久化，也不负责会话授权和数据订阅。
class PointPartitionStore final
{
public:
    // Match the currently supported whole-project point capacity. Transport,
    // publication and partition planning have separate limits and must be
    // upgraded independently before a larger stream can be used end to end.
    static constexpr qsizetype MaximumPoints = 200000;
    static constexpr qsizetype MaximumSourceBindings = 200000;
    static constexpr qsizetype SlotsPerPage = 64;
    // Retained versions are bounded independently of the current point count.
    // One extra root is reserved for markStale even when readers exhaust roots.
    static constexpr qsizetype MaximumResidentRoots = 256;
    static constexpr qsizetype MaximumResidentPages = 4096;

    PointPartitionStore();
    // Copy only the immutable root. Mutations use the same bounded COW budget;
    // useful for validating a whole ordered batch before consumer side effects.
    std::shared_ptr<PointPartitionStore> fork() const;

    bool installSnapshot(PointPartitionSnapshot candidate,
                         QString *error = nullptr);
    // For a registry-validated new partition incarnation on the same TLS
    // session. Requires an already stale root and a different stream identity;
    // retains the existing root/page budget across resynchronizations.
    bool installResynchronizedSnapshot(PointPartitionSnapshot candidate,
                                       QString *error = nullptr);
    // 仅在空分区装入外部已校验的恢复映像。旧会话代次在新进程无效，
    // 恢复值一律陈旧；必须由新认证会话安装完整快照后才能成为当前值。
    bool restoreStale(PointPartitionSnapshot candidate,
                      QString *error = nullptr);
    bool applyUpdates(PointPartitionBatch batch, QString *error = nullptr);
    bool applyEvidence(PointEvidenceBatch batch, QString *error = nullptr);
    using EvidenceAdmission = std::function<EvidenceAdmissionResult(const PointEvidenceBatch &, const PointPartitionView &before)>;
    // Validate a private COW candidate, call admission outside the store lock,
    // then commit only if the original root has not been revoked/replaced.
    bool admitEvidence(const PointEvidenceBatch &, const EvidenceAdmission &, QString *error = nullptr);
    PointPartitionView readView() const;
    std::shared_ptr<const PointPartitionSnapshot> readSnapshot() const;
    PointPartitionMetrics metrics() const;
    void markStale();
    void clear();

private:
    bool install(PointPartitionSnapshot, bool partitionResync, QString *error);
    mutable QReadWriteLock m_lock;
    std::shared_ptr<detail::PointPartitionBudget> m_budget;
    std::shared_ptr<const detail::PointPartitionState> m_state;
    mutable std::shared_ptr<const PointPartitionSnapshot> m_materialized;
};

}  // namespace powercommscada::realtime
