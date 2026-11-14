#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/LogicalPoint.h"

#include <QList>
#include <optional>

namespace powercommscada::project {

struct LogicalPointPage
{
    QList<LogicalPoint> points;
    quint64 totalCount = 0;
    int pageNumber = 1;
    int totalPages = 1;
    QString afterPointId;
};

class ILogicalPointRepository
{
public:
    virtual ~ILogicalPointRepository() = default;

    /// 仅在草稿修订中添加点位；不改变运行配置。
    virtual persistence::DbResult<LogicalPoint> createInDraft(
        const LogicalPoint &candidate, quint64 expectedRevisionRowVersion) = 0;
    // Bounded internal draft construction, one revision CAS and transaction.
    // Does not bypass engineering review or expose a separate HTTP import path.
    virtual persistence::DbResult<quint64> createBatchInDraft(
        const QVector<LogicalPoint> &, quint64)
    {
        return persistence::DbResult<quint64>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("点位批量草稿写入不可用"), QStringLiteral("POINT_BATCH_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<std::optional<LogicalPoint>> find(
        QStringView revisionId, QStringView pointId) = 0;
    /// 按稳定 pointId 分页；通道过滤包含禁用绑定，最多 101 行供上层前探。
    virtual persistence::DbResult<QList<LogicalPoint>> list(
        QStringView revisionId, QStringView afterPointId,
        QStringView channelId, int limit) = 0;
    /// 点 ID / 名称字面包含搜索，大小写不敏感；先在仓储筛选再做有界分页。
    /// 旧适配器保持原列表能力，未实现搜索时显式失败，不退回全量扫描。
    virtual persistence::DbResult<QList<LogicalPoint>> search(
        QStringView revisionId, QStringView afterPointId, QStringView text, int limit)
    {
        if (text.isEmpty()) return list(revisionId, afterPointId, {}, limit);
        return persistence::DbResult<QList<LogicalPoint>>::failure(
            {persistence::DbErrorCode::Unavailable, QStringLiteral("点目录搜索暂不可用"),
                QStringLiteral("POINT_SEARCH_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<LogicalPoint> updateInDraft(
        const LogicalPoint &candidate, quint64 expectedRevisionRowVersion,
        quint64 expectedPointRowVersion) = 0;
};

}  // namespace powercommscada::project
