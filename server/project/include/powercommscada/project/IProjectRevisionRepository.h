#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"

#include <optional>

namespace powercommscada::project {

struct DraftRuntimeModelSource
{
    ProjectRevision revision;
    QVector<Channel> channels;
    QVector<LogicalPoint> points;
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
    /// 单个一致性快照；按固定上限读取完整草稿，超限拒绝，不截断。
    virtual persistence::DbResult<DraftRuntimeModelSource> loadDraftRuntimeModelSource(
        QStringView revisionId) = 0;
    virtual persistence::DbResult<ProjectRevision> updateDraftNote(
        QStringView revisionId, quint64 expectedRowVersion,
        QStringView changeNote) = 0;
    /// 保存与当前草稿行版本绑定的派生运行工件；不发布、不修改 activeRevisionId。
    virtual persistence::DbResult<ProjectRevision> saveDraftForwardRuntimeModel(
        QStringView revisionId, quint64 expectedRowVersion,
        QByteArrayView modelJson) = 0;
};

}  // namespace powercommscada::project
