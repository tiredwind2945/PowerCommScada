#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/NodeRuntimeArtifact.h"
#include "powercommscada/project/PublicationTask.h"

#include <optional>

namespace powercommscada::project {

struct CurrentPublicationSource
{
    PublicationTask task;
    NodeRuntimeArtifact artifact;
    quint64 projectRowVersion = 0;
    quint64 revisionRowVersion = 0;
};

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
    // One consistent database read. Conflict means the task or its source has
    // changed; this result must be reloaded immediately before each dispatch.
    virtual persistence::DbResult<CurrentPublicationSource> loadCurrentSource(
        QStringView publicationId,
        PublicationTaskStatus expectedStatus =
            PublicationTaskStatus::PendingAuthorization) = 0;
    virtual persistence::DbResult<PublicationTask> expire(
        QStringView publicationId, quint64 expectedTaskRowVersion) = 0;
    // CAS transition; the caller owns authorization and must supply the
    // previously observed status and row version. Never infers node success.
    virtual persistence::DbResult<PublicationTask> transition(
        QStringView publicationId, PublicationTaskStatus expectedStatus,
        PublicationTaskStatus nextStatus, quint64 expectedTaskRowVersion) = 0;
    // Only after a matching Applied receipt was verified by the workflow.
    // Atomically promotes a one-node draft and completes its task. Multi-node
    // revisions require a separate aggregate publication protocol.
    virtual persistence::DbResult<PublicationTask> commitAppliedSingleNode(
        QStringView publicationId, quint64 expectedTaskRowVersion,
        quint64 expectedProjectRowVersion, QStringView actualRevisionId) = 0;
};

} // namespace powercommscada::project
