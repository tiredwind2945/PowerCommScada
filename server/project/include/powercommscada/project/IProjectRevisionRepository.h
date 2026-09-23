#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/ProjectRevision.h"

#include <optional>

namespace powercommscada::project {

class IProjectRevisionRepository
{
public:
    virtual ~IProjectRevisionRepository() = default;

    /// 在工程版本匹配时创建草稿并分配工程内单调递增版本号；不改变 activeRevisionId。
    virtual persistence::DbResult<ProjectRevision> createDraft(
        const ProjectRevision &candidate,
        quint64 expectedProjectRowVersion) = 0;
    virtual persistence::DbResult<std::optional<ProjectRevision>> findById(
        QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<ProjectRevision>> latestForProject(
        QStringView projectId) = 0;
    virtual persistence::DbResult<ProjectRevision> updateDraftNote(
        QStringView revisionId, quint64 expectedRowVersion,
        QStringView changeNote) = 0;
};

}  // namespace powercommscada::project
