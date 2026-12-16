#include "powercommscada/project/PublicationPreparationGate.h"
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
                        : m_tasks.loadLegacyReconciliationSource(publicationId))
                    : m_tasks.loadCurrentLegacyDispatchSource(publicationId, expectedStatus);
        // Retain only immutable, previously validated bytes. Every phase still
        // rereads the task, verifies its SQL source stamp and reauthorizes.
        const auto &previous = retained->publication;
        if (expectedStatus == PublicationTaskStatus::ActualUnknown
            || previous.publicationId != publicationId)
            return SourceResult::failure(conflict(QStringLiteral("PUBLICATION_BUNDLE_REUSE_INVALID")));
        const auto found = m_tasks.find(publicationId);
        if (!found) return SourceResult::failure(found.error());
        if (!found.value())
            return SourceResult::failure(conflict(QStringLiteral("PUBLICATION_SOURCE_STALE")));
        const auto &task = *found.value();
        if (!previous.runtimeBundle) {
            if (task.artifactFormat != QStringLiteral("legacy")
                || task.publicationId != previous.publicationId || task.projectId != previous.projectId
                || task.revisionId != previous.revisionId || task.nodeId != previous.nodeId
                || task.initiatedBy != previous.initiatedBy || task.expectedActualRevision != previous.expectedActualRevision
                || task.activationRequired != previous.activationRequired || task.sourceRowVersion != previous.revisionRowVersion
                || task.artifactRowVersion != retained->artifactRowVersion
                || QCryptographicHash::hash(previous.projectModelJson,QCryptographicHash::Sha256).toHex()!=task.modelSha256)
                return SourceResult::failure(conflict(QStringLiteral("PUBLICATION_LEGACY_REUSE_INVALID")));
            PublicationLegacyStamp stamp{task.publicationId,expectedStatus,task.rowVersion,
                previous.projectRowVersion,previous.revisionRowVersion,retained->artifactRowVersion,task.modelSha256};
            const auto checked=m_tasks.verifyLegacyStamp(stamp);
            if(!checked)return SourceResult::failure(checked.error());
            CurrentPublicationSource source;source.task=task;source.projectRowVersion=previous.projectRowVersion;
            source.revisionRowVersion=previous.revisionRowVersion;
            source.artifact.projectId=task.projectId;source.artifact.revisionId=task.revisionId;source.artifact.nodeId=task.nodeId;
            source.artifact.sourceRowVersion=task.sourceRowVersion;source.artifact.rowVersion=task.artifactRowVersion;
            source.artifact.modelSha256=task.modelSha256;source.artifact.modelJson=previous.projectModelJson;
            return SourceResult::success(std::move(source));
        }
        if (!m_allowBundleDispatch || !m_bundleBudget
            || !m_bundleBudget->owns(previous.runtimeBundle->publicationLease))
            return SourceResult::failure(conflict(QStringLiteral("PUBLICATION_BUNDLE_REUSE_INVALID")));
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
    if (source.reconciliationMetadataOnly
        && (expectedStatus != PublicationTaskStatus::ActualUnknown || source.runtimeBundle
            || !source.artifact.modelJson.isEmpty()))
        return Result::failure(conflict(QStringLiteral("PUBLICATION_RECONCILE_SOURCE_INVALID")));
    if (source.runtimeBundle && (!m_bundleBudget || (!m_allowBundleDispatch
        && expectedStatus != PublicationTaskStatus::ActualUnknown)))
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("分块实时发布尚未开放"),QStringLiteral("PUBLICATION_BUNDLE_NOT_READY"),false});
    const auto &task = source.task;
    const auto &artifact = source.artifact;
    QJsonObject validatedModel;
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
            // The canonical plan has already been encoded and validated above.
            // Hash those exact bytes instead of encoding the full plan again.
            && QCryptographicHash::hash(planBytes, QCryptographicHash::Sha256).toHex()
                == manifest.planSha256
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
        validArtifact = (retained || source.reconciliationMetadataOnly ? true : validateNodeRuntimeArtifact(artifact, nullptr, &validatedModel))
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
    const auto pumpCapability = QStringLiteral("recoveryObservationsV2");
    if (source.requiresPumpObservationV2) {
        if (source.runtimeBundle || !admittedSession.negotiatedCapabilities.contains(pumpCapability)
            || !admittedCapabilities.contains(pumpCapability))
            return Result::failure(conflict(QStringLiteral("PUMP_STATISTICS_NODE_OBSERVATION_V2_REQUIRED")));
        publication.requiredCapabilities.insert(pumpCapability);
    }
    if(!source.runtimeBundle&&admittedSession.negotiatedCapabilities.contains("pointDependencyIsolationV1")){
        if(!admittedCapabilities.contains("pointDependencyIsolationV1"))
            return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_DEPENDENCY_ISOLATION_REQUIRED")));
        publication.requiredCapabilities.insert("pointDependencyIsolationV1");
    }
    if (!source.runtimeBundle && expectedStatus != PublicationTaskStatus::ActualUnknown) {
        // Every new activation uses the same snapshot protocol, regardless of size.
        const auto name = QStringLiteral("pointSnapshotCompactV2");
        if (!admittedSession.negotiatedCapabilities.contains(name) || !admittedCapabilities.contains(name))
            return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_COMPACT_SNAPSHOT_REQUIRED")));
        publication.requiredCapabilities.insert(name);
    }
    if (retained && !source.runtimeBundle) {
        for (const auto &name : retained->publication.requiredCapabilities) {
            if (!admittedCapabilities.contains(name)
                || (name != capability && !admittedSession.negotiatedCapabilities.contains(name)))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
    }
    if (source.runtimeBundle) {
        for (const auto &name : {QStringLiteral("runtimeBundleV1"),
                                 QStringLiteral("partitionedPointStreamV1")}) {
            if (!admittedSession.negotiatedCapabilities.contains(name)
                || !admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_BUNDLE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
        if(!source.runtimeBundle->bundle.manifest.iec104ControlInventory.isEmpty()){
            const auto name=QStringLiteral("iec104ControlInventoryV1");
            if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_IEC104_CONTROL_INVENTORY_REQUIRED")));
            publication.requiredCapabilities.insert(name);
        }
        if (source.runtimeBundle->bundle.manifest.schemaVersion == 2) {
            const auto name = QStringLiteral("pointSnapshotCompactV2");
            if (!admittedSession.negotiatedCapabilities.contains(name) || !admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_BUNDLE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
    }
    // The legacy model was decoded while validating these exact bytes above;
    // reuse that object only within this authorization phase. Bundle artifacts
    // have no model JSON and leave this object empty.
    const bool mmsBundle=source.runtimeBundle && PowerComm::ForwardWire::runtimeBundleHasMms(source.runtimeBundle->bundle);
    if(validatedModel["scadaMmsAcquisitionV1"]==QJsonValue(true)){
        const auto cap=QStringLiteral("iec61850EngineeringV1");
        if(!admittedSession.negotiatedCapabilities.contains(cap)||!admittedCapabilities.contains(cap))
            return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(cap);
    }
    if(mmsBundle) {
        const auto name=QStringLiteral("iec61850BundleV1");
        if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))
            return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(name);
    }
    if (validatedModel.contains("iec61850Resources") || mmsBundle) {
        for (const auto &name:{QStringLiteral("iec61850ResourcesV1"),QStringLiteral("iec61850DataV1")}) {
            if (!admittedSession.negotiatedCapabilities.contains(name) || !admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
    }
    if(validatedModel.contains("scadaDerivedInputs")){
        const auto name=QStringLiteral("derivedPointInputV1");
        if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_DERIVED_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(name);
    }
    if(validatedModel.contains("ev8000Outputs")){
        const auto name=QStringLiteral("ev8000PointOutputV1");
        if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_EV8000_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(name);
    }
    publication.activationRequired = task.activationRequired;
    publication.projectRowVersion = source.projectRowVersion;
    publication.revisionRowVersion = source.revisionRowVersion;
    m_tasks.rememberScopeAuthorization(publicationId, currentSession);
    if (publication.requiredCapabilities.contains(pumpCapability))
        m_tasks.rememberPumpObservationCapability(publicationId, task.modelSha256);
    return Result::success({std::move(publication), current.authorization,
                            task.status, task.rowVersion, artifactVersion,
                            currentSession.evaluatedAtUtc});
}

} // namespace powercommscada::project
