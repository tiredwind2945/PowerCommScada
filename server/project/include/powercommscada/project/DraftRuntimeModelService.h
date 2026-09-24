#pragma once

#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/project/IProjectRevisionRepository.h"

namespace powercommscada::project {

// Generates and stores a draft artifact only. It never changes the active
// revision or sends a publication message to a Forward node.
class DraftRuntimeModelService final
{
public:
    DraftRuntimeModelService(
        IProjectRevisionRepository &revisions,
        const integration::forward_::FrameworkAppRuntimeModelBuilder &builder)
        : m_revisions(revisions), m_builder(builder) {}

    persistence::DbResult<ProjectRevision> generate(
        QStringView revisionId, quint64 expectedRevisionRowVersion);

private:
    IProjectRevisionRepository &m_revisions;
    const integration::forward_::FrameworkAppRuntimeModelBuilder &m_builder;
};

} // namespace powercommscada::project
