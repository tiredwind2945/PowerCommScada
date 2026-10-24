#pragma once

#include "powercommscada/history/HistorySample.h"
#include "powercommscada/persistence/DbContracts.h"

#include <QVector>

#include <optional>

namespace powercommscada::history {

/// 与历史查询的完整排序键一致。相同接收时标的多个样本仍可精确续读。
struct HistorySampleCursor
{
    realtime::UtcInstant receivedTime;
    QString nodeId;
    QString instanceId;
    QString streamId;
    quint64 sessionEpoch = 0;
    quint64 sequence = 0;
    QString sourceKind; // empty/acquired for legacy cursors; calculated has no node identity
    QString executionId;
};

class IHistorySampleRepository
{
public:
    virtual ~IHistorySampleRepository() = default;
    // 同一已验证批次的选中样本原子写入；同键同内容重试幂等，异内容冲突。
    virtual persistence::DbResult<void> appendBatch(
        const QVector<HistorySample> &samples) = 0;
    // 按接收时间 [from, through) 和完整排序键查询；after 为排他下界。
    // 结果保留独立源时标、质量和类型。
    virtual persistence::DbResult<QVector<HistorySample>> query(
        QStringView projectId, QStringView pointId,
        realtime::UtcInstant from, realtime::UtcInstant through,
        qsizetype limit,
        std::optional<HistorySampleCursor> after = std::nullopt) = 0;
};

}  // namespace powercommscada::history
