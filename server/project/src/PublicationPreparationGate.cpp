#include "powercommscada/project/PublicationPreparationGate.h"
#include <QJsonDocument>
#include <QJsonObject>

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
    PublicationTaskStatus expectedStatus)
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
    const auto loaded = m_tasks.loadCurrentSource(publicationId, expectedStatus);
    if (!loaded) return Result::failure(loaded.error());
    const auto &source = loaded.value();
    const auto &task = source.task;
    const auto &artifact = source.artifact;
    if (!validatePublicationTask(task) || !validateNodeRuntimeArtifact(artifact)
        || task.status != expectedStatus
        || task.projectId != artifact.projectId
        || task.revisionId != artifact.revisionId
        || task.nodeId != artifact.nodeId
        || task.sourceRowVersion != source.revisionRowVersion
        || task.sourceRowVersion != artifact.sourceRowVersion
        || task.artifactRowVersion != artifact.rowVersion
        || task.modelSha256 != artifact.modelSha256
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
    publication.requiredCapabilities.insert(capability);
    if (QJsonDocument::fromJson(source.artifact.modelJson).object().contains("iec61850Resources")) {
        for (const auto &name:{QStringLiteral("iec61850ResourcesV1"),QStringLiteral("iec61850DataV1")}) {
            if (!admittedSession.negotiatedCapabilities.contains(name) || !admittedCapabilities.contains(name))
                return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_CAPABILITY_MISMATCH")));
            publication.requiredCapabilities.insert(name);
        }
    }
    if(QJsonDocument::fromJson(source.artifact.modelJson).object().contains("scadaDerivedInputs")){
        const auto name=QStringLiteral("derivedPointInputV1");
        if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_DERIVED_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(name);
    }
    if(QJsonDocument::fromJson(source.artifact.modelJson).object().contains("ev8000Outputs")){
        const auto name=QStringLiteral("ev8000PointOutputV1");
        if(!admittedSession.negotiatedCapabilities.contains(name)||!admittedCapabilities.contains(name))return Result::failure(conflict(QStringLiteral("PUBLICATION_NODE_EV8000_CAPABILITY_MISMATCH")));
        publication.requiredCapabilities.insert(name);
    }
    publication.activationRequired = task.activationRequired;
    publication.projectRowVersion = source.projectRowVersion;
    publication.revisionRowVersion = source.revisionRowVersion;
    m_tasks.rememberScopeAuthorization(publicationId, currentSession);
    return Result::success({std::move(publication), current.authorization,
                            task.status, task.rowVersion, artifact.rowVersion,
                            currentSession.evaluatedAtUtc});
}

} // namespace powercommscada::project
