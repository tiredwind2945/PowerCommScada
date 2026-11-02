#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/NodeRuntimeArtifact.h"
#include "powercommscada/project/PublicationTask.h"
#include "powercommscada/identity/audit/AuditContext.h"
#include "powercommscada/identity/SessionService.h"

#include <QHash>
#include <QSet>
#include <optional>

namespace powercommscada::project {

struct CurrentPublicationSource
{
    PublicationTask task;
    NodeRuntimeArtifact artifact;
    quint64 projectRowVersion = 0;
    quint64 revisionRowVersion = 0;
};

struct PublicationRecoverySummary
{
    quint64 failedBeforeActivation = 0;
    quint64 actualUnknownAfterActivation = 0;
};

struct PublicationTaskCreationRequest
{
    QString publicationId;
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 sourceRowVersion = 0;
    quint64 artifactRowVersion = 0;
    QString expectedActualRevision;
    bool activationRequired = false;
    identity::audit::AuditContext auditContext;
};

struct PublicationSourceSummary
{
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 sourceRowVersion = 0;
    quint64 artifactRowVersion = 0;
    QString expectedActualRevision;
    bool activationRequired = false;
};

class IPublicationTaskRepository
{
public:
    virtual ~IPublicationTaskRepository() = default;
    virtual void rememberScopeAuthorization(QStringView publicationId, const identity::CurrentSessionResult &session)
    { Q_UNUSED(publicationId); Q_UNUSED(session); }
    // Called before a single-instance worker accepts new requests. An old
    // Prepare cannot activate after its TLS session is gone; an Activate may
    // already have reached the node and must be treated as actual unknown.
    virtual persistence::DbResult<PublicationRecoverySummary>
    reconcileInterrupted() = 0;
    // Startup snapshot of SCADA-authoritative active revisions for deployment-
    // registered projects. Missing or disabled projects have no trusted revision.
    virtual persistence::DbResult<QHash<QString, QString>> activeRevisions(
        const QSet<QString> &projectIds) = 0;
    // Only an inert task is persisted. Dispatch must later re-read source,
    // reauthorize and check the current node session.
    virtual persistence::DbResult<PublicationTask> createPending(
        QStringView publicationId, const NodeRuntimeArtifact &artifact,
        QStringView initiatedBy, QStringView expectedActualRevision,
        bool activationRequired) = 0;
    // Loads the server-owned artifact by reference. createPending rechecks the
    // artifact, draft and active baseline under locks before inserting.
    virtual persistence::DbResult<PublicationTask> createPendingFromStored(
        const PublicationTaskCreationRequest &request,
        QStringView initiatedBy) = 0;
    // Read-only hint for the editor; createPendingFromStored still checks every
    // version and the project baseline under locks before persisting a task.
    virtual persistence::DbResult<PublicationSourceSummary> publicationSource(
        QStringView projectId, QStringView revisionId, QStringView nodeId)
    {
        Q_UNUSED(projectId);
        Q_UNUSED(revisionId);
        Q_UNUSED(nodeId);
        return persistence::DbResult<PublicationSourceSummary>::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("发布来源查询不可用"),
            QStringLiteral("PUBLICATION_SOURCE_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<std::optional<PublicationTask>> find(
        QStringView publicationId) = 0;
    // Unsettled execution first, otherwise the newest task. Read-only recovery
    // discovery; it never authorizes or replays a dispatch.
    virtual persistence::DbResult<std::optional<PublicationTask>> findCurrent(QStringView projectId)
    {
        Q_UNUSED(projectId);
        return persistence::DbResult<std::optional<PublicationTask>>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("发布任务承接查询不可用"),
            QStringLiteral("PUBLICATION_LOOKUP_UNAVAILABLE"), false});
    }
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
    // Only a fresh authenticated ConfigState observation can resolve Unknown.
    // This separate entry point keeps generic state transitions unable to do so.
    virtual persistence::DbResult<PublicationTask> reconcileObservedEmptyNode(QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion) {
        Q_UNUSED(publicationId); Q_UNUSED(taskRowVersion); Q_UNUSED(projectRowVersion);
        return persistence::DbResult<PublicationTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("空配置核查不可用"),QStringLiteral("PUBLICATION_RECONCILE_UNAVAILABLE"),false});
    }
    virtual persistence::DbResult<PublicationTask> reconcileObservedSingleNode(
        QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion,
        QStringView observedRevision, QStringView observedPublication,
        QByteArrayView observedModelSha256)
    {
        Q_UNUSED(publicationId); Q_UNUSED(taskRowVersion); Q_UNUSED(projectRowVersion);
        Q_UNUSED(observedRevision); Q_UNUSED(observedPublication); Q_UNUSED(observedModelSha256);
        return persistence::DbResult<PublicationTask>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("发布核查不可用"),
            QStringLiteral("PUBLICATION_RECONCILE_UNAVAILABLE"), false});
    }
    // Only after a matching Applied receipt was verified by the workflow.
    // Atomically promotes a one-node draft and completes its task. Multi-node
    // revisions require a separate aggregate publication protocol.
    virtual persistence::DbResult<PublicationTask> commitAppliedSingleNode(
        QStringView publicationId, quint64 expectedTaskRowVersion,
        quint64 expectedProjectRowVersion, QStringView actualRevisionId) = 0;
};

} // namespace powercommscada::project
