#pragma once

#include "powercommscada/realtime/PointValue.h"

#include <QHash>
#include <QReadWriteLock>
#include <QVector>

#include <memory>
#include <optional>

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

/// 单个点值流分区的进程内状态。读者拿到不可变的版本视图；替换时在写锁内
/// 一次交换整份快照，不会看到半数新点/半数旧点。旧视图仅代表读取时刻。
/// 不持久化，也不负责会话授权和数据订阅。
class PointPartitionStore final
{
public:
    static constexpr qsizetype MaximumPoints = 4096;
    static constexpr qsizetype MaximumSourceBindings = 4096;

    bool installSnapshot(PointPartitionSnapshot candidate,
                         QString *error = nullptr);
    // 仅在空分区装入外部已校验的恢复映像。旧会话代次在新进程无效，
    // 恢复值一律陈旧；必须由新认证会话安装完整快照后才能成为当前值。
    bool restoreStale(PointPartitionSnapshot candidate,
                      QString *error = nullptr);
    bool applyUpdates(PointPartitionBatch batch, QString *error = nullptr);
    std::shared_ptr<const PointPartitionSnapshot> readSnapshot() const;
    void markStale();
    void clear();

private:
    mutable QReadWriteLock m_lock;
    std::shared_ptr<const PointPartitionSnapshot> m_snapshot;
};

}  // namespace powercommscada::realtime
