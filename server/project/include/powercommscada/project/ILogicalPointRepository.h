#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/LogicalPoint.h"

#include <QList>
#include <optional>

namespace powercommscada::project {

class ILogicalPointRepository
{
public:
    virtual ~ILogicalPointRepository() = default;

    /// 仅在草稿修订中添加点位；不改变运行配置。
    virtual persistence::DbResult<LogicalPoint> createInDraft(
        const LogicalPoint &candidate, quint64 expectedRevisionRowVersion) = 0;
    virtual persistence::DbResult<std::optional<LogicalPoint>> find(
        QStringView revisionId, QStringView pointId) = 0;
    /// 按稳定 pointId 分页；通道过滤包含禁用绑定，最多 101 行供上层前探。
    virtual persistence::DbResult<QList<LogicalPoint>> list(
        QStringView revisionId, QStringView afterPointId,
        QStringView channelId, int limit) = 0;
    virtual persistence::DbResult<LogicalPoint> updateInDraft(
        const LogicalPoint &candidate, quint64 expectedRevisionRowVersion,
        quint64 expectedPointRowVersion) = 0;
};

}  // namespace powercommscada::project
