#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/project/NodeRuntimeArtifact.h"

#include <optional>

namespace powercommscada::project {

class INodeRuntimeArtifactRepository
{
public:
    virtual ~INodeRuntimeArtifactRepository() = default;

    // expectedArtifactRowVersion=0 means create only; positive means CAS update.
    // The draft source version must still match before writing.
    virtual persistence::DbResult<NodeRuntimeArtifact> saveFromDraft(
        const NodeDraftRuntimeModel &model,
        quint64 expectedArtifactRowVersion) = 0;
    virtual persistence::DbResult<std::optional<NodeRuntimeArtifact>> find(
        QStringView revisionId, QStringView nodeId) = 0;
};

} // namespace powercommscada::project
