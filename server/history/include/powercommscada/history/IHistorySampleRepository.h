#pragma once

#include "powercommscada/history/HistorySample.h"
#include "powercommscada/persistence/DbContracts.h"

#include <QVector>

namespace powercommscada::history {

class IHistorySampleRepository
{
public:
    virtual ~IHistorySampleRepository() = default;
    // 同一已验证批次的选中样本原子写入；同键同内容重试幂等，异内容冲突。
    virtual persistence::DbResult<void> appendBatch(
        const QVector<HistorySample> &samples) = 0;
    // 按接收时间 [from, through) 查询；结果保留独立源时标、质量和类型。
    virtual persistence::DbResult<QVector<HistorySample>> query(
        QStringView projectId, QStringView pointId,
        realtime::UtcInstant from, realtime::UtcInstant through,
        qsizetype limit) = 0;
};

}  // namespace powercommscada::history
