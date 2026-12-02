#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/NodeRuntimeArtifact.h"
#include "powercommscada/project/RuntimeBundleArtifact.h"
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
    // Mutually exclusive with the legacy artifact. Populated only by a
    // repository that has atomically bound the task to the bundle format.
    std::optional<RuntimeBundleArtifact> runtimeBundle;
    // Read-only metadata for reconciliation, never a dispatchable artifact.
    bool reconciliationMetadataOnly = false;
    bool requiresPumpObservationV2 = false;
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

// Small immutable proof extracted only from a previously validated bundle.
// This check does not authorize publication; a fresh session and the normal
// dispatch fence are still required immediately before sending.
struct PublicationBundleStamp
{
    QString publicationId;
    PublicationTaskStatus taskStatus = PublicationTaskStatus::PendingAuthorization;
    quint64 taskRowVersion = 0, projectRowVersion = 0;
    quint64 sourceRowVersion = 0, artifactRowVersion = 0;
    QByteArray manifestSha256, planSha256;
};
struct PublicationLegacyStamp
{
    QString publicationId;
    PublicationTaskStatus taskStatus = PublicationTaskStatus::PendingAuthorization;
    quint64 taskRowVersion = 0, projectRowVersion = 0;
    quint64 sourceRowVersion = 0, artifactRowVersion = 0;
    QByteArray modelSha256;
};
struct PublicationCommittedBundleStamp
{
    QString publicationId;
    quint64 taskRowVersion = 0, projectRowVersion = 0, revisionRowVersion = 0;
    quint64 sourceRowVersion = 0, artifactRowVersion = 0;
    QByteArray manifestSha256, planSha256;
};

class IPublicationTaskRepository
{
public:
    virtual ~IPublicationTaskRepository() = default;
    virtual void rememberPumpObservationCapability(QStringView, QByteArrayView) {}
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
    virtual persistence::DbResult<QHash<QString,QString>> activeRevisionsForPartitionRuntime(const QSet<QString> &ids)
    { return activeRevisions(ids); }
    virtual persistence::DbResult<QVector<PublicationTask>> committedPartitionTasks(const QSet<QString> &ids)
    { Q_UNUSED(ids);return persistence::DbResult<QVector<PublicationTask>>::failure({persistence::DbErrorCode::Unavailable,{},QStringLiteral("PARTITION_STARTUP_UNAVAILABLE"),false}); }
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
    // Entry used by the externally authorized publication worker. Backends may
    // fail closed for formats that are not yet safe to expose through it.
    virtual persistence::DbResult<PublicationTask> createPendingFromStoredForDispatch(
        const PublicationTaskCreationRequest &request, QStringView initiatedBy)
    { return createPendingFromStored(request, initiatedBy); }
    // Inert task creation only. Acquire the shared budget before bundle reads
    // and recheck current SQL session/same-binding authority at commit. Other
    // adapters must implement this boundary explicitly rather than falling back.
    virtual persistence::DbResult<PublicationTask> createPendingAuthorizedBounded(
        const PublicationTaskCreationRequest &request,
        const identity::CurrentSessionResult &session,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
    {
        Q_UNUSED(request); Q_UNUSED(session); Q_UNUSED(budget);
        return persistence::DbResult<PublicationTask>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("有界发布任务创建不可用"),
            QStringLiteral("PUBLICATION_BOUNDED_CREATE_UNAVAILABLE"), false});
    }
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
    // Production legacy dispatch may reject a bundle from its small task row
    // before fetching its (potentially very large) block records.
    virtual persistence::DbResult<CurrentPublicationSource> loadCurrentLegacyDispatchSource(
        QStringView publicationId, PublicationTaskStatus expectedStatus)
    {
        const auto task = find(publicationId);
        if (!task) return persistence::DbResult<CurrentPublicationSource>::failure(task.error());
        if (task.value() && task.value()->artifactFormat != QStringLiteral("legacy"))
            return persistence::DbResult<CurrentPublicationSource>::failure({persistence::DbErrorCode::Unavailable,
                QStringLiteral("分块实时发布尚未开放"),QStringLiteral("PUBLICATION_BUNDLE_NOT_READY"),false});
        return loadCurrentSource(publicationId, expectedStatus);
    }
    // An implementation must acquire its shared budget before reading any
    // bundle bytes and retain the lease in the returned artifact. The default
    // is deliberately closed, including for alternative database adapters.
    virtual persistence::DbResult<CurrentPublicationSource> loadCurrentSourceBounded(
        QStringView publicationId, PublicationTaskStatus expectedStatus,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
    {
        Q_UNUSED(publicationId); Q_UNUSED(expectedStatus); Q_UNUSED(budget);
        return persistence::DbResult<CurrentPublicationSource>::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("有界分块发布来源不可用"),
            QStringLiteral("PUBLICATION_BOUNDED_SOURCE_UNAVAILABLE"), false});
    }
    // Read a committed active bundle as one consistent snapshot. Callers must
    // still fence route installation against later version or scope changes.
    virtual persistence::DbResult<CurrentPublicationSource> loadCommittedBundleBounded(
        QStringView publicationId,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
    {
        Q_UNUSED(publicationId); Q_UNUSED(budget);
        return persistence::DbResult<CurrentPublicationSource>::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("已提交分块工件读取不可用"),
            QStringLiteral("PUBLICATION_COMMITTED_BUNDLE_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<CurrentPublicationSource> loadReconciliationSourceBounded(
        QStringView publicationId, const PowerComm::ForwardWire::RuntimeBundleBudget &budget)
    {
        Q_UNUSED(budget);
        return loadCurrentLegacyDispatchSource(publicationId, PublicationTaskStatus::ActualUnknown);
    }
    virtual persistence::DbResult<CurrentPublicationSource> loadLegacyReconciliationSource(QStringView publicationId)
    {
        return loadCurrentLegacyDispatchSource(publicationId, PublicationTaskStatus::ActualUnknown);
    }
    virtual persistence::DbResult<void> verifyBundleStamp(const PublicationBundleStamp &stamp)
    {
        Q_UNUSED(stamp);
        return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("分块发布版本核查不可用"),QStringLiteral("PUBLICATION_BUNDLE_STAMP_UNAVAILABLE"),false});
    }
    virtual persistence::DbResult<void> verifyLegacyStamp(const PublicationLegacyStamp &stamp)
    {
        Q_UNUSED(stamp);
        return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("单体发布版本核查不可用"),QStringLiteral("PUBLICATION_LEGACY_STAMP_UNAVAILABLE"),false});
    }
    virtual persistence::DbResult<void> verifyCommittedBundleStamp(const PublicationCommittedBundleStamp &stamp)
    {
        Q_UNUSED(stamp);
        return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("已发布工件版本核查不可用"),QStringLiteral("PUBLICATION_COMMITTED_STAMP_UNAVAILABLE"),false});
    }
    virtual persistence::DbResult<PublicationTask> cancelPendingAuthorized(
        const PublicationTaskCreationRequest &, const identity::CurrentSessionResult &)
    {
        return persistence::DbResult<PublicationTask>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("取消任务不可用"), QStringLiteral("PUBLICATION_CANCEL_UNAVAILABLE"), false});
    }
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
    // Bundle reconciliation uses the already validated, leased source and a
    // fresh SQL version check, never another unaccounted full bundle load.
    virtual persistence::DbResult<PublicationTask> reconcileObservedBundle(
        const PublicationBundleStamp &stamp,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget,
        const std::shared_ptr<const PowerComm::ForwardWire::RuntimeBundleLease> &lease,
        bool empty, QStringView observedRevision, QStringView observedPublication,
        QByteArrayView observedModelSha256)
    {
        Q_UNUSED(stamp); Q_UNUSED(budget); Q_UNUSED(lease); Q_UNUSED(empty);
        Q_UNUSED(observedRevision); Q_UNUSED(observedPublication); Q_UNUSED(observedModelSha256);
        return persistence::DbResult<PublicationTask>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("分块发布核查不可用"),QStringLiteral("PUBLICATION_BUNDLE_RECONCILE_UNAVAILABLE"),false});
    }
    // Only after a matching Applied receipt was verified by the workflow.
    // Atomically promotes a one-node draft and completes its task. Multi-node
    // revisions require a separate aggregate publication protocol.
    virtual persistence::DbResult<PublicationTask> commitAppliedSingleNode(
        QStringView publicationId, quint64 expectedTaskRowVersion,
        quint64 expectedProjectRowVersion, QStringView actualRevisionId) = 0;
};

} // namespace powercommscada::project
