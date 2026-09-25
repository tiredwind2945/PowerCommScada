#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/realtime/PointCheckpoint.h"

#include <optional>

namespace powercommscada::realtime {

class IPointCheckpointRepository
{
public:
    virtual ~IPointCheckpointRepository() = default;

    virtual persistence::DbResult<std::optional<PointCheckpoint>> load(
        QStringView projectId, QStringView nodeId) = 0;
    /// expectedCheckpointId=nullopt 表示仅首次插入；否则按旧 ID 乐观替换。
    /// CommitResultUnknown 时必须先 load 查证，不能盲目重试。
    virtual persistence::DbResult<void> replace(
        const PointCheckpoint &checkpoint,
        const std::optional<QString> &expectedCheckpointId) = 0;
};

}  // namespace powercommscada::realtime
