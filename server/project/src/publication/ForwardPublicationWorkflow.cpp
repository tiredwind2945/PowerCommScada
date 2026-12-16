#include "powercommscada/project/ForwardPublicationWorkflow.h"
#include "powercommscada/identity/Authorization.h"
#include <powercomm/forwardwire/RuntimeBundleTransfer.h>

#include <QCryptographicHash>

namespace powercommscada::project {
namespace {

using namespace integration::forward_;

QByteArray sourceDigest(const TrustedForwardPublication &source)
{
    if (!source.runtimeBundle)
        return QCryptographicHash::hash(source.projectModelJson,
                                       QCryptographicHash::Sha256).toHex();
    const auto manifest = PowerComm::ForwardWire::encodeRuntimeBundleManifest(
        source.runtimeBundle->bundle.manifest);
    if (manifest.isEmpty()) return {};
    return QCryptographicHash::hash(manifest, QCryptographicHash::Sha256).toHex();
}

bool sameSource(const TrustedForwardPublication &left,
                const TrustedForwardPublication &right)
{
    return left.publicationId == right.publicationId
        && left.projectId == right.projectId
        && left.nodeId == right.nodeId
        && left.revisionId == right.revisionId
        && left.initiatedBy == right.initiatedBy
        && left.expectedActualRevision == right.expectedActualRevision
        && left.projectModelJson == right.projectModelJson
        && left.runtimeBundle.has_value() == right.runtimeBundle.has_value()
        && sourceDigest(left) == sourceDigest(right)
        && (!left.runtimeBundle
            || left.runtimeBundle->rowVersion == right.runtimeBundle->rowVersion)
        && left.requiredCapabilities == right.requiredCapabilities
        && left.activationRequired == right.activationRequired
        && left.projectRowVersion == right.projectRowVersion
        && left.revisionRowVersion == right.revisionRowVersion;
}

bool authorized(const TrustedForwardPublication &source,
                const identity::AuthorizationSnapshot &snapshot)
{
    identity::ResourceContext resource;
    resource.projectId = source.projectId;
    const identity::AuthorizationEvaluator evaluator;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    return evaluator.allows(source.initiatedBy, snapshot.bindings,
                            QStringLiteral("project.publish"), resource, now)
        && (!source.activationRequired
            || evaluator.allows(source.initiatedBy, snapshot.bindings,
                                QStringLiteral("project.activate"), resource, now));
}

bool sameContext(const ForwardConfigContext &left,
                 const ForwardConfigContext &right)
{
    return left.projectId == right.projectId && left.nodeId == right.nodeId
        && left.instanceId == right.instanceId
        && left.sessionEpoch == right.sessionEpoch
        && left.publicationId == right.publicationId
        && left.configRevision == right.configRevision;
}

} // namespace

bool ForwardPublicationWorkflow::begin(
    const TrustedForwardPublication &source, const ForwardWelcome &session,
    const identity::AuthorizationSnapshot &authorization,
    PrepareForwardConfig *prepare)
{
    if (m_state != ForwardPublicationState::Idle || !prepare
        || source.projectRowVersion == 0 || source.revisionRowVersion == 0
        || authorization.authzVersion == 0
        || source.nodeId != session.nodeId
        || !authorized(source, authorization)
        || (source.runtimeBundle
            ? (!source.projectModelJson.isEmpty()
                || source.runtimeBundle->bundle.manifest.projectId != source.projectId
                || source.runtimeBundle->bundle.manifest.nodeId != source.nodeId
                || source.runtimeBundle->bundle.manifest.revisionId != source.revisionId
                || source.runtimeBundle->bundle.manifest.sourceRowVersion != source.revisionRowVersion
                || !source.requiredCapabilities.contains(QStringLiteral("runtimeBundleV1"))
                || !source.requiredCapabilities.contains(QStringLiteral("partitionedPointStreamV1"))
                || (!source.runtimeBundle->bundle.manifest.iec104ControlInventory.isEmpty()
                    && (!source.requiredCapabilities.contains(QStringLiteral("iec104ControlInventoryV1"))
                        || !session.negotiatedCapabilities.contains(QStringLiteral("iec104ControlInventoryV1"))))
                || (source.runtimeBundle->bundle.manifest.schemaVersion == 2
                    && (!source.requiredCapabilities.contains(QStringLiteral("pointSnapshotCompactV2"))
                        || !session.negotiatedCapabilities.contains(QStringLiteral("pointSnapshotCompactV2"))))
                || sourceDigest(source).isEmpty())
            : !m_validator.validate(source.projectModelJson).valid)
        || session.expectedConfigRevisions.value(source.projectId)
               != source.expectedActualRevision
        || !session.expectedConfigRevisions.contains(source.projectId))
        return false;
    if (!source.runtimeBundle && source.projectModelJson.size() > 16 * 1024 * 1024
        && !session.negotiatedCapabilities.contains(QStringLiteral("largeSingleModelV1"))) return false;
    PrepareForwardConfig candidate;
    candidate.context = {
        source.projectId, source.nodeId, session.instanceId,
        session.sessionEpoch, source.publicationId, source.revisionId,
        sourceDigest(source)};
    candidate.expectedActualRevision = source.expectedActualRevision;
    candidate.initiatedBy = source.initiatedBy;
    candidate.projectModelJson = source.projectModelJson;
    candidate.requiredCapabilities = source.requiredCapabilities;
    QByteArray encoded;
    // The legacy codec embeds one model. Bundles use the bounded transfer
    // codec, so they must never be encoded as a legacy Prepare frame.
    if (source.runtimeBundle) {
        using namespace PowerComm::ForwardWire;
        RuntimeBundleMessage begin;
        begin.identity = {candidate.context.projectId, candidate.context.nodeId,
                          candidate.context.instanceId, candidate.context.publicationId,
                          candidate.context.configRevision, candidate.context.sessionEpoch,
                          candidate.context.modelSha256};
        begin.manifest = source.runtimeBundle->bundle.manifest;
        begin.expectedActualRevision = candidate.expectedActualRevision;
        begin.initiatedBy = candidate.initiatedBy;
        begin.requiredCapabilities = candidate.requiredCapabilities;
        if (encodeRuntimeBundleMessage(begin).isEmpty()) return false;
    } else if (!ForwardConfigCodec::encodePrepare(candidate, &encoded)) {
        return false;
    }
    m_source = source;
    m_context = candidate.context;
    m_authzVersion = authorization.authzVersion;
    m_state = ForwardPublicationState::Preparing;
    *prepare = std::move(candidate);
    return true;
}

bool ForwardPublicationWorkflow::receive(const ForwardConfigResult &result)
{
    if ((m_state != ForwardPublicationState::Preparing
         && m_state != ForwardPublicationState::Activating)
        || !sameContext(result.context, m_context)) return false;
    if (result.phase == ForwardConfigPhase::ActualUnknown) {
        m_state = ForwardPublicationState::ActualUnknown;
        return true;
    }
    if (m_state == ForwardPublicationState::Preparing) {
        if (result.phase == ForwardConfigPhase::Prepared
            && result.actualRevision == m_source.expectedActualRevision)
            m_state = ForwardPublicationState::AwaitingReauthorization;
        else if (result.phase == ForwardConfigPhase::Rejected)
            m_state = ForwardPublicationState::Rejected;
        else
            m_state = ForwardPublicationState::Failed;
        return true;
    }
    if (result.phase == ForwardConfigPhase::Applied
        && result.actualRevision == m_context.configRevision) {
        m_actualRevision = result.actualRevision;
        m_state = ForwardPublicationState::NodeAppliedPendingCommit;
    } else if (result.phase == ForwardConfigPhase::Failed
               && result.errorCode == QStringLiteral("ACTIVATION_FAILED")
               && !m_source.expectedActualRevision.isEmpty()
               && result.actualRevision == m_source.expectedActualRevision) {
        // Only an explicit, matching rollback result proves the old runtime.
        // Lost replies and failed first activation remain unknown.
        m_state = ForwardPublicationState::Failed;
    } else
        m_state = ForwardPublicationState::ActualUnknown;
    return true;
}

bool ForwardPublicationWorkflow::reauthorizeAndActivate(
    const TrustedForwardPublication &freshSource,
    const ForwardWelcome &currentSession,
    const identity::AuthorizationSnapshot &freshAuthorization,
    ForwardConfigContext *activate)
{
    if (m_state != ForwardPublicationState::AwaitingReauthorization
        || !activate || !sameSource(m_source, freshSource)
        || freshAuthorization.authzVersion < m_authzVersion
        || !authorized(freshSource, freshAuthorization)
        || currentSession.nodeId != m_context.nodeId
        || currentSession.instanceId != m_context.instanceId
        || currentSession.sessionEpoch != m_context.sessionEpoch
        || !currentSession.expectedConfigRevisions.contains(m_context.projectId)
        || currentSession.expectedConfigRevisions.value(m_context.projectId)
               != m_source.expectedActualRevision)
        return false;
    QByteArray encoded;
    if (!ForwardConfigCodec::encodeActivate(m_context, &encoded)) return false;
    *activate = m_context;
    m_state = ForwardPublicationState::Activating;
    return true;
}

bool ForwardPublicationWorkflow::recordCommitOutcome(bool committed)
{
    if (m_state != ForwardPublicationState::NodeAppliedPendingCommit
        && !(m_state == ForwardPublicationState::ActualUnknown
             && !m_actualRevision.isEmpty())) return false;
    m_state = committed ? ForwardPublicationState::Completed
                        : ForwardPublicationState::ActualUnknown;
    return true;
}

void ForwardPublicationWorkflow::sessionClosed()
{
    if (m_state == ForwardPublicationState::Activating
        || m_state == ForwardPublicationState::NodeAppliedPendingCommit)
        m_state = ForwardPublicationState::ActualUnknown;
    else if (m_state == ForwardPublicationState::Preparing
             || m_state == ForwardPublicationState::AwaitingReauthorization)
        m_state = ForwardPublicationState::Failed;
}

void ForwardPublicationWorkflow::timedOut()
{
    sessionClosed();
}

} // namespace powercommscada::project
