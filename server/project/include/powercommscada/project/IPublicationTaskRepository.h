#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/NodeRuntimeArtifact.h"
#include "powercommscada/project/PublicationTask.h"

#include <optional>

namespace powercommscada::project {

class IPublicationTaskRepository
{
public:
    virtual ~IPublicationTaskRepository() = default;
    // Only an inert task is persisted. Dispatch must later re-read source,
    // reauthorize and check the current node session.
    virtual persistence::DbResult<PublicationTask> createPending(
        QStringView publicationId, const NodeRuntimeArtifact &artifact,
        QStringView initiatedBy, QStringView expectedActualRevision,
        bool activationRequired) = 0;
    virtual persistence::DbResult<std::optional<PublicationTask>> find(
        QStringView publicationId) = 0;
    virtual persistence::DbResult<PublicationTask> expire(
        QStringView publicationId, quint64 expectedTaskRowVersion) = 0;
};

} // namespace powercommscada::project
