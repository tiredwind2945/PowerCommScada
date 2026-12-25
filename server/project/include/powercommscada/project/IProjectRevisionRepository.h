#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/CalculationConfiguration.h"

#include <functional>
#include <optional>
#include <QList>
#include <QHash>
#include <QJsonArray>
#include <QStringList>

namespace powercommscada::project {

struct DraftRuntimeModelSource
{
    ProjectRevision revision;
    QVector<Channel> channels;
    QVector<LogicalPoint> points;
    std::optional<ForwardingConfiguration> forwarding;
    std::optional<CalculationConfiguration> calculations;
    // Present only for the numbered forwarding picker, from the same snapshot.
    quint64 sourceTotalCount = 0;
    int sourcePageNumber = 0, sourceTotalPages = 1;
    QHash<QString, QString> sourceChannelNames;
    QVector<int> sourceSelectionIndexes;
    QJsonArray originalOrder;
    QJsonObject mmsEngineeringSetup;
    QJsonObject mmsPointOrigins;
};

// SQL-filtered source picker page. `limit` includes one lookahead row, so the
// forwarding API page size (1..128) is requested from the repository as at most
// MaximumDraftSourcePageRows (129). The HTTP layer must not pass a larger value.
inline constexpr int MaximumDraftSourcePageSize = 128;
inline constexpr int MaximumDraftSourcePageRows = MaximumDraftSourcePageSize + 1;
struct DraftSourcePageRequest
{
    QString afterPointId, search, nodeId;
    int limit = 101;
    int pageNumber = 0, pageSize = 50;
    bool lastPage = false, acquiredOnly = false, selectedOnly = false;
    QString channelId, pointType;
    QStringList selectedPointIds;
    QVector<int> searchSelectionIndexes;
    bool includeOriginalOrder = false;
};

// Read-only discovery metadata; runtime model bytes and database handles are
// deliberately absent from this bounded page.
struct DraftRevisionSummary
{
    QString projectId;
    QString revisionId;
    QString basedOnRevisionId;
    quint64 revisionNumber = 0;
    quint64 rowVersion = 0;
    QString changeNote;
    QDateTime updatedAtUtc;
};

struct DraftRevisionListRequest
{
    QString projectId;
    quint64 beforeRevisionNumber = 0;
    int limit = 50;
};

struct DraftRevisionPage
{
    QString projectId;
    QString activeRevisionId;
    quint64 projectRowVersion = 0;
    QList<DraftRevisionSummary> drafts;
    quint64 nextBeforeRevisionNumber = 0;
};

// Published snapshots and drafts on the current baseline. Entries never
// include derived runtime artifacts.
struct GraphVersionPage
{
    quint64 projectRowVersion = 0;
    QString activeRevisionId;
    QList<ProjectRevision> versions;
    quint64 nextBeforeRevisionNumber = 0;
};

struct GraphRestoreRequest
{
    QString projectId, revisionId, sourceRevisionId, expectedActiveRevisionId, changeNote;
    quint64 expectedSourceRowVersion = 0, expectedProjectRowVersion = 0;
};

class IProjectRevisionRepository
{
public:
    virtual ~IProjectRevisionRepository() = default;

    /// 在工程/基线版本匹配时创建草稿并复制基线内容；不改变 activeRevisionId。
    /// 无基线时 expectedBaseRowVersion 必须为 0。
    virtual persistence::DbResult<ProjectRevision> createDraft(
        const ProjectRevision &candidate,
        quint64 expectedProjectRowVersion,
        quint64 expectedBaseRowVersion) = 0;
    virtual persistence::DbResult<std::optional<ProjectRevision>> findById(
        QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<ProjectRevision>> latestForProject(
        QStringView projectId) = 0;
    /// 同一只读快照中的可编辑工程与其当前生效基线草稿；降序、排他游标，最多 50 条。
    /// 不创建草稿、不修改工程或运行配置，不加载派生运行模型。
    virtual persistence::DbResult<DraftRevisionPage> listCurrentDrafts(
        QStringView projectId, quint64 beforeRevisionNumber = 0,
        int limit = 50) = 0;
    virtual persistence::DbResult<GraphVersionPage> graphVersions(QStringView, quint64 = 0)
    {
        return persistence::DbResult<GraphVersionPage>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("图模版本查询不可用"),
            QStringLiteral("GRAPH_VERSIONS_UNAVAILABLE"), false});
    }
    /// Original screens and catalogue are taken together. Everything else,
    /// including primary point ownership, is inherited from the active base.
    virtual persistence::DbResult<ProjectRevision> restoreGraphVersion(
        const GraphRestoreRequest &, std::function<bool()>)
    {
        return persistence::DbResult<ProjectRevision>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("图模版本恢复不可用"),
            QStringLiteral("GRAPH_RESTORE_UNAVAILABLE"), false});
    }
    /// 单个一致性快照；按固定上限读取完整草稿，超限拒绝，不截断。
    virtual persistence::DbResult<DraftRuntimeModelSource> loadDraftRuntimeModelSource(
        QStringView revisionId) = 0;
    // Explicit realtime-only preparation. Implementations must use a consistent
    // snapshot and point pages <=500, reject unsupported active policies, and
    // retain the legacy method's limits. Never activates or converts a revision.
    virtual persistence::DbResult<DraftRuntimeModelSource> loadDraftRealtimeBundleSource(
        QStringView)
    {
        return persistence::DbResult<DraftRuntimeModelSource>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("实时分块工件来源读取不可用"),
            QStringLiteral("REALTIME_BUNDLE_SOURCE_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<ProjectRevision> updateDraftNote(
        QStringView revisionId, quint64 expectedRowVersion,
        QStringView changeNote) = 0;
    /// 保存与当前草稿行版本绑定的派生运行工件；不发布、不修改 activeRevisionId。
    virtual persistence::DbResult<ProjectRevision> saveDraftForwardRuntimeModel(
        QStringView revisionId, quint64 expectedRowVersion,
        QByteArrayView modelJson) = 0;
};

}  // namespace powercommscada::project
