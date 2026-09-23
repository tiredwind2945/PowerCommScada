#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/LogicalPoint.h"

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
    virtual persistence::DbResult<LogicalPoint> updateInDraft(
        const LogicalPoint &candidate, quint64 expectedRevisionRowVersion,
        quint64 expectedPointRowVersion) = 0;
};

}  // namespace powercommscada::project
