#pragma once

#include "powercommscada/realtime/PointValue.h"

#include <QHash>
#include <QReadWriteLock>
#include <QVector>

#include <memory>
#include <optional>
#include <cstddef>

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
