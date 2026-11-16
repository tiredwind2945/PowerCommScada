#include "powercommscada/project/PublicationPreparationGate.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCryptographicHash>

#include "powercommscada/identity/Authorization.h"

#include <utility>

namespace powercommscada::project {
namespace {
persistence::DbError denied(QString diagnostic)
{
    return {persistence::DbErrorCode::PermissionDenied,
            QStringLiteral("发布任务未通过当前会话授权"), std::move(diagnostic), false};
}

persistence::DbError conflict(QString diagnostic)
{
    return {persistence::DbErrorCode::Conflict,
            QStringLiteral("发布任务与当前节点会话不一致"), std::move(diagnostic), false};
}
} // namespace

persistence::DbResult<AuthorizedPublicationSource>
PublicationPreparationGate::authorize(
    QStringView publicationId,
    const identity::CurrentSessionResult &currentSession,
    const integration::forward_::ForwardWelcome &admittedSession,
    const QSet<QString> &admittedCapabilities,
    const QDateTime &nowUtc,
    PublicationTaskStatus expectedStatus,
    const AuthorizedPublicationSource *retained)
{
    using Result = persistence::DbResult<AuthorizedPublicationSource>;
    if (!currentSession.succeeded() || !nowUtc.isValid()
        || nowUtc.timeSpec() != Qt::UTC
        || !currentSession.evaluatedAtUtc.isValid()
        || currentSession.evaluatedAtUtc.timeSpec() != Qt::UTC
        || currentSession.evaluatedAtUtc > nowUtc
        || currentSession.evaluatedAtUtc.msecsTo(nowUtc) > 2000)
        return Result::failure(denied(QStringLiteral("PUBLICATION_SESSION_INVALID")));
    const auto &current = *currentSession.success;
    if (identity::SessionTokenService{}.evaluate(
            current.session, current.user, nowUtc) != identity::SessionState::Active
        || current.authorization.authzVersion == 0
        || current.authorization.authzVersion != current.user.authzVersion)
        return Result::failure(denied(QStringLiteral("PUBLICATION_SESSION_STALE")));
    if (expectedStatus != PublicationTaskStatus::PendingAuthorization
        && expectedStatus != PublicationTaskStatus::Preparing
        && expectedStatus != PublicationTaskStatus::Prepared
        && expectedStatus != PublicationTaskStatus::Activating
        && expectedStatus != PublicationTaskStatus::ActualUnknown)
        return Result::failure(conflict(QStringLiteral("PUBLICATION_STATE_INVALID")));
    if (m_allowBundleDispatch && (!m_bundleBudget || !m_bundleBudget->valid()))
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("分块发布工作内存预算不可用"),
            QStringLiteral("PUBLICATION_BUNDLE_BUDGET_UNAVAILABLE"), false});
    const auto loaded = [&]() -> persistence::DbResult<CurrentPublicationSource> {
        using SourceResult = persistence::DbResult<CurrentPublicationSource>;
        if (!retained)
            return m_allowBundleDispatch
                ? m_tasks.loadCurrentSourceBounded(publicationId, expectedStatus, *m_bundleBudget)
                : expectedStatus == PublicationTaskStatus::ActualUnknown
                    ? (m_bundleBudget
                        ? m_tasks.loadReconciliationSourceBounded(publicationId, *m_bundleBudget)
                        : m_tasks.loadCurrentLegacyDispatchSource(publicationId, expectedStatus))
                    : m_tasks.loadCurrentLegacyDispatchSource(publicationId, expectedStatus);
        // Reuse is valid only for a previously budgeted bundle. The task row is
        // reread and its current versions checked atomically against the SQL
        // source; neither the retained authorization nor the old task status
        // grants permission for this send.
        const auto &previous = retained->publication;
        if (!m_allowBundleDispatch || expectedStatus == PublicationTaskStatus::ActualUnknown
            || previous.publicationId != publicationId || !previous.runtimeBundle
            || !m_bundleBudget->owns(previous.runtimeBundle->publicationLease))
            return SourceResult::failure(conflict(QStringLiteral("PUBLICATION_BUNDLE_REUSE_INVALID")));
        const auto found = m_tasks.find(publicationId);
        if (!found) return SourceResult::failure(found.error());
        if (!found.value())
            return SourceResult::failure(conflict(QStringLiteral("PUBLICATION_SOURCE_STALE")));
        const auto &task = *found.value();
        PublicationBundleStamp stamp;
        stamp.publicationId = task.publicationId;
        stamp.taskStatus = expectedStatus;
        stamp.taskRowVersion = task.rowVersion;
        stamp.projectRowVersion = previous.projectRowVersion;
        stamp.sourceRowVersion = previous.revisionRowVersion;
        stamp.artifactRowVersion = previous.runtimeBundle->rowVersion;
        stamp.manifestSha256 = task.modelSha256;
        stamp.planSha256 = previous.runtimeBundle->bundle.manifest.planSha256;
        const auto checked = m_tasks.verifyBundleStamp(stamp);
        if (!checked) return SourceResult::failure(checked.error());
        CurrentPublicationSource source;
        source.task = task;
        source.projectRowVersion = previous.projectRowVersion;
        source.revisionRowVersion = previous.revisionRowVersion;
        source.runtimeBundle = previous.runtimeBundle;
        return SourceResult::success(std::move(source));
    }();
    if (!loaded) return Result::failure(loaded.error());
    const auto &source = loaded.value();
    if (source.runtimeBundle && (!m_bundleBudget || (!m_allowBundleDispatch
        && expectedStatus != PublicationTaskStatus::ActualUnknown)))
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("分块实时发布尚未开放"),QStringLiteral("PUBLICATION_BUNDLE_NOT_READY"),false});
    const auto &task = source.task;
    const auto &artifact = source.artifact;
    bool validArtifact = false;
    quint64 artifactVersion = 0;
    if (source.runtimeBundle) {
        using namespace PowerComm::ForwardWire;
        const auto &bundle = *source.runtimeBundle;
        const auto &manifest = bundle.bundle.manifest;
        const auto manifestBytes = encodeRuntimeBundleManifest(manifest);
        const auto planBytes = encodeRuntimePartitionPlan(bundle.plan);
        validArtifact = (m_bundleBudget && m_bundleBudget->owns(bundle.publicationLease))
            && artifact.modelJson.isEmpty()
            && validateRuntimeBundle(bundle.bundle)
            && !planBytes.isEmpty() && !manifestBytes.isEmpty()
            && runtimePartitionPlanDigest(bundle.plan) == manifest.planSha256
            && bundle.plan.projectId == manifest.projectId
            && bundle.plan.revisionId == manifest.revisionId
            && bundle.plan.nodeId == manifest.nodeId
            && bundle.plan.sourceRowVersion == manifest.sourceRowVersion
            && manifest.projectId == task.projectId
            && manifest.revisionId == task.revisionId
            && manifest.nodeId == task.nodeId
            && manifest.sourceRowVersion == task.sourceRowVersion
            && bundle.rowVersion == task.artifactRowVersion
            && QCryptographicHash::hash(manifestBytes, QCryptographicHash::Sha256).toHex()
                == task.modelSha256;
        artifactVersion = bundle.rowVersion;
    } else {
        validArtifact = validateNodeRuntimeArtifact(artifact)
            && task.projectId == artifact.projectId
            && task.revisionId == artifact.revisionId
            && task.nodeId == artifact.nodeId
            && task.sourceRowVersion == artifact.sourceRowVersion
            && task.artifactRowVersion == artifact.rowVersion
            && task.modelSha256 == artifact.modelSha256;
        artifactVersion = artifact.rowVersion;
    }
    if (!validatePublicationTask(task) || !validArtifact
        || task.status != expectedStatus
        || task.sourceRowVersion != source.revisionRowVersion
        || source.projectRowVersion == 0)
        return Result::failure(conflict(QStringLiteral("PUBLICATION_SOURCE_STALE")));
    if (current.user.userId != task.initiatedBy)
        return Result::failure(denied(QStringLiteral("PUBLICATION_INITIATOR_MISMATCH")));
    identity::ResourceContext resource;
    resource.projectId = task.projectId;
    const identity::AuthorizationEvaluator evaluator;
    if (!evaluator.allows(task.initiatedBy, current.authorization.bindings,
                          QStringLiteral("project.publish"), resource, nowUtc)
        || (task.activationRequired
            && !evaluator.allows(task.initiatedBy, current.authorization.bindings,
                                 QStringLiteral("project.activate"), resource, nowUtc)))
        return Result::failure(denied(QStringLiteral("PUBLICATION_PERMISSION_DENIED")));
    const QString capability = expectedStatus == PublicationTaskStatus::ActualUnknown
        ? QStringLiteral("configStateQuery") : task.expectedActualRevision.isEmpty()
        ? QStringLiteral("configFirstApply") : QStringLiteral("configReplace");
    if (admittedSession.nodeId != task.nodeId
        || admittedSession.instanceId.isEmpty()
        || admittedSession.sessionEpoch == 0
        || !admittedSession.expectedConfigRevisions.contains(task.projectId)
        || admittedSession.expectedConfigRevisions.value(task.projectId)
               != task.expectedActualRevision
        || !admittedCapabilities.contains(capability))
        return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_SESSION_MISMATCH")));
    TrustedForwardPublication publication;
    publication.publicationId = task.publicationId;
    publication.projectId = task.projectId;
    publication.nodeId = task.nodeId;
    publication.revisionId = task.revisionId;
    publication.initiatedBy = task.initiatedBy;
    publication.expectedActualRevision = task.expectedActualRevision;
    publication.projectModelJson = source.artifact.modelJson;
    publication.runtimeBundle = source.runtimeBundle;
    publication.requiredCapabilities.insert(capability);
    if (!source.runtimeBundle && expectedStatus != PublicationTaskStatus::ActualUnknown) {
        // Every new activation uses the same snapshot protocol, regardless of size.
        const auto name = QStringLiteral("pointSnapshotCompactV2");
        if (!admittedSession.negotiatedCapabilities.contains(name) || !admittedCapabilities.contains(name))
            return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_COMPACT_SNAPSHOT_REQUIRED")));
        publication.requiredCapabilities.insert(name);
    }
    if (source.runtimeBundle) {
        for (const auto &name : {QStringLiteral("runtimeBundleV1"),
                                 QStringLiteral("partitionedPointStreamV1")}) {
            if (!admittedSession.negotiatedCapabilities.contains(name)
                || !admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_BUNDLE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
        if (source.runtimeBundle->bundle.manifest.schemaVersion == 2) {
            const auto name = QStringLiteral("pointSnapshotCompactV2");
            if (!admittedSession.negotiatedCapabilities.contains(name) || !admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_BUNDLE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
    }
    // All capability checks inspect the same immutable artifact. Parse it once
    // per authorization phase; the task, source and permissions are still
    // freshly checked for each phase above.
    const auto artifactObject = QJsonDocument::fromJson(source.artifact.modelJson).object();
    if (artifactObject.contains("iec61850Resources")) {
        for (const auto &name:{QStringLiteral("iec61850ResourcesV1"),QStringLiteral("iec61850DataV1")}) {
            if (!admittedSession.negotiatedCapabilities.contains(name) || !admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
    }
    if(artifactObject.contains("scadaDerivedInputs")){
        const auto name=QStringLiteral("derivedPointInputV1");
        if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_DERIVED_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(name);
    }
    if(artifactObject.contains("ev8000Outputs")){
        const auto name=QStringLiteral("ev8000PointOutputV1");
        if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_EV8000_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(name);
    }
    publication.activationRequired = task.activationRequired;
    publication.projectRowVersion = source.projectRowVersion;
    publication.revisionRowVersion = source.revisionRowVersion;
    m_tasks.rememberScopeAuthorization(publicationId, currentSession);
    return Result::success({std::move(publication), current.authorization,
                            task.status, task.rowVersion, artifactVersion,
                            currentSession.evaluatedAtUtc});
}

} // namespace powercommscada::project
