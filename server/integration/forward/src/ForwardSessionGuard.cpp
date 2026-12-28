#include "powercommscada/integration/forward/ForwardSessionGuard.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

namespace powercommscada::integration::forward_ {
namespace {

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value.toString()).hasMatch();
}

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool validWelcome(const ForwardWelcome &welcome)
{
    if (!stableId(welcome.nodeId) || !stableId(welcome.instanceId)
        || welcome.sessionEpoch == 0 || welcome.maxBatchBytes < 1
        || welcome.maxBatchBytes > ForwardHelloCodec::MaximumBatchBytes
        || welcome.expectedConfigRevisions.isEmpty()
        || welcome.expectedConfigRevisions.size()
               > ForwardWelcomeCodec::MaximumProjects) {
        return false;
    }
    for (auto it = welcome.expectedConfigRevisions.cbegin();
         it != welcome.expectedConfigRevisions.cend(); ++it) {
        if (!stableId(it.key())
            || (!it.value().isEmpty() && !stableId(it.value()))) {
            return false;
        }
    }
    return true;
}

}  // namespace

const QSet<QString> &knownOptionalForwardCapabilities()
{
    static const QSet<QString> names{QStringLiteral("pointDependencyIsolationV1"),QStringLiteral("largeSingleModelV1"),QStringLiteral("pointSnapshotSubsetV1"),QStringLiteral("pointDisplaySubsetV1"),QStringLiteral("publicationQuiesceV1"),QStringLiteral("pointSnapshotCompactV2"),QStringLiteral("runtimeBundleV1"),QStringLiteral("partitionedPointStreamV1"),QStringLiteral("iec104ControlInventoryV1"),QStringLiteral("recoveryObservationTransportV2"),QStringLiteral("recoveryObservationsV2"),QStringLiteral("derivedPointInputV1"),QStringLiteral("ev8000PointOutputV1"),QStringLiteral("recoveryObservationBoundariesV1"),QStringLiteral("recoveryObservationsV1"),QStringLiteral("iec61850ResourcesV1"),
        QStringLiteral("iec61850BundleV1"),QStringLiteral("iec61850EngineeringV1"),QStringLiteral("iec61850DataV1"), QStringLiteral("alarmRecoveryAnchorV1"),QStringLiteral("networkDiagnosticsV1"),QStringLiteral("protocolEventsV1"),
        QStringLiteral("recoveryPointDisplayV1"), QStringLiteral("recoveryPointPreviewV1"), QStringLiteral("pointAckPreviewV1"),
        QStringLiteral("controlSimulationV1"), QStringLiteral("controlAutomaticSimulationV1"), QStringLiteral("controlContextV1"),QStringLiteral("controlProtocolV1"), QStringLiteral("controlTypedDeviceV2"), QStringLiteral("controlManagedDirectV1"), QStringLiteral("controlProtocolFeedbackV1"),QStringLiteral("controlProtocolSceneV1"),QStringLiteral("controlAutomaticProtocolV1"),QStringLiteral("controlProtocolJournalQueryV1"),QStringLiteral("controlProtocolReleaseV1"), QStringLiteral("channelStateV1"),QStringLiteral("forwardingStateV1"),QStringLiteral("configEmptyStateV1")};
    return names;
}

bool ForwardWelcomeCodec::encode(const ForwardWelcome &welcome,
                                 QByteArray *payload, QString *error)
{
    if (!payload || !validWelcome(welcome))
        return fail(u"Forward 会话授权参数无效", error);
    QStringList projectIds = welcome.expectedConfigRevisions.keys();
    std::sort(projectIds.begin(), projectIds.end());
    QJsonArray projects;
    for (const QString &projectId : projectIds) {
        const QString revision = welcome.expectedConfigRevisions.value(projectId);
        projects.append(QJsonObject{
            {QStringLiteral("projectId"), projectId},
            {QStringLiteral("expectedConfigRevision"),
             revision.isEmpty() ? QJsonValue(QJsonValue::Null)
                                : QJsonValue(revision)},
        });
    }
    QJsonObject object{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("ForwardWelcome")},
        {QStringLiteral("nodeId"), welcome.nodeId},
        {QStringLiteral("instanceId"), welcome.instanceId},
        {QStringLiteral("managementAuthority"), QStringLiteral("scada")},
        {QStringLiteral("sessionEpoch"), QString::number(welcome.sessionEpoch)},
        {QStringLiteral("maxBatchBytes"), welcome.maxBatchBytes},
        {QStringLiteral("projects"), projects},
    };
    if (!welcome.negotiatedCapabilities.isEmpty()) {
        QStringList names = welcome.negotiatedCapabilities.values();
        std::sort(names.begin(), names.end());
        QJsonArray capabilities;
        for (const auto &name : names) capabilities.append(name);
        object.insert("negotiatedCapabilities", capabilities);
    }
    const QByteArray encoded = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (encoded.size() > MaximumPayloadBytes)
        return fail(u"Forward 会话授权载荷超限", error);
    *payload = encoded;
    return true;
}

bool ForwardSessionGuard::open(
    const ForwardHello &hello, QStringView authenticatedMachineIdentityId,
    const std::optional<RegisteredForwardNode> &registration,
    const QSet<QString> &requiredCapabilities,
    const QSet<QString> &requiredValueKinds,
    const QSet<QString> &requiredSourceProtocols,
    const QHash<QString, QString> &trustedConfigRevisions,
    quint64 sessionEpoch, const QSet<QString> &supportedOptionalCapabilities)
{
    clear();
    if (!(supportedOptionalCapabilities - knownOptionalForwardCapabilities()).isEmpty())
        return false;
    const ForwardHelloAdmissionResult admission = ForwardHelloAdmission::evaluate(
        hello, authenticatedMachineIdentityId, registration,
        requiredCapabilities, requiredValueKinds, requiredSourceProtocols);
    if (admission.outcome != ForwardHelloAdmissionOutcome::EligibleForSession
        || sessionEpoch == 0
        || admission.authorizedProjectIds.size() > ForwardWelcomeCodec::MaximumProjects) {
        return false;
    }
    ForwardWelcome candidate;
    candidate.nodeId = hello.nodeId;
    candidate.instanceId = hello.instanceId;
    candidate.sessionEpoch = sessionEpoch;
    candidate.maxBatchBytes = admission.negotiatedMaxBatchBytes;
    if (hello.capabilities.contains("capabilityNegotiationV1")) {
        candidate.negotiatedCapabilities.insert("capabilityNegotiationV1");
        for (const auto &name : supportedOptionalCapabilities)
            if (hello.capabilities.contains(name)) candidate.negotiatedCapabilities.insert(name);
    }
    if(candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryObservationBoundariesV1"))
        &&(!candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryObservationsV1"))||!candidate.negotiatedCapabilities.contains(QStringLiteral("alarmRecoveryAnchorV1"))))
        candidate.negotiatedCapabilities.remove(QStringLiteral("recoveryObservationBoundariesV1"));
    // The boundary capability already requires both the raw and anchor paths.
    if (!candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryObservationBoundariesV1")))
        candidate.negotiatedCapabilities.remove(QStringLiteral("recoveryPointDisplayV1"));
    if (!candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryPointDisplayV1")))
        candidate.negotiatedCapabilities.remove(QStringLiteral("recoveryPointPreviewV1"));
    if (!candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryPointPreviewV1")))
        candidate.negotiatedCapabilities.remove(QStringLiteral("pointAckPreviewV1"));
    if(candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryObservationsV2"))&&(!candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryObservationsV1"))||!candidate.negotiatedCapabilities.contains(QStringLiteral("recoveryObservationBoundariesV1"))||!candidate.negotiatedCapabilities.contains(QStringLiteral("channelStateV1"))))candidate.negotiatedCapabilities.remove(QStringLiteral("recoveryObservationsV2"));
    if(!candidate.negotiatedCapabilities.contains("channelStateV1")||!candidate.negotiatedCapabilities.contains("forwardingStateV1"))candidate.negotiatedCapabilities.remove("networkDiagnosticsV1");
    if(!candidate.negotiatedCapabilities.contains("controlContextV1")
        ||!candidate.negotiatedCapabilities.contains("controlProtocolV1")
        ||!candidate.negotiatedCapabilities.contains("controlProtocolFeedbackV1")){
        candidate.negotiatedCapabilities.remove("controlTypedDeviceV2");
        candidate.negotiatedCapabilities.remove("controlManagedDirectV1");
    }
    if (candidate.negotiatedCapabilities.contains("recoveryObservationsV1")
        && !candidate.negotiatedCapabilities.contains("recoveryObservationTransportV2")) return false;
    for (const auto &name : requiredCapabilities)
        if (knownOptionalForwardCapabilities().contains(name)
            && !candidate.negotiatedCapabilities.contains(name)) return false;
    for (const QString &projectId : admission.authorizedProjectIds)
        candidate.expectedConfigRevisions.insert(projectId, {});
    for (auto it = trustedConfigRevisions.cbegin();
         it != trustedConfigRevisions.cend(); ++it) {
        if (!candidate.expectedConfigRevisions.contains(it.key())) return false;
        candidate.expectedConfigRevisions.insert(it.key(), it.value());
    }
    if (!validWelcome(candidate)) return false;
    m_welcome = std::move(candidate);
    m_reportedActualRevision = hello.appliedConfigRevision;
    m_capabilities = hello.capabilities;
    m_open = true;
    return true;
}

const ForwardWelcome *ForwardSessionGuard::welcome() const
{
    return m_open ? &m_welcome : nullptr;
}

bool ForwardSessionGuard::matchesContext(
    const PointStreamIdentity &identity) const
{
    if (!m_open || identity.nodeId != m_welcome.nodeId
        || identity.instanceId != m_welcome.instanceId
        || !stableId(identity.streamId)) {
        return false;
    }
    const auto revision = m_welcome.expectedConfigRevisions.constFind(
        identity.projectId);
    return revision != m_welcome.expectedConfigRevisions.cend()
        && !revision->isEmpty() && *revision == identity.configRevision
        && m_reportedActualRevision == *revision;
}

bool ForwardSessionGuard::allowsPointStream(const PointStreamIdentity &identity) const
{
    return matchesContext(identity);
}

bool ForwardSessionGuard::allowsSnapshotCursor(
    const PointSnapshotCursor &cursor) const
{
    return m_capabilities.contains(QStringLiteral("pointSnapshotCursor"))
        && (!cursor.generationsFromSnapshot || m_welcome.negotiatedCapabilities.contains(QStringLiteral("pointSnapshotCompactV2"))
            || m_welcome.negotiatedCapabilities.contains(QStringLiteral("pointDependencyIsolationV1")))
        && matchesContext(cursor.identity) && stableId(cursor.snapshotId);
}

bool ForwardSessionGuard::allowsPointBatch(
    const PointUpdateBatch &batch, qsizetype encodedPayloadBytes) const
{
    if (encodedPayloadBytes < 1
        || encodedPayloadBytes > m_welcome.maxBatchBytes) {
        return false;
    }
    return m_capabilities.contains(QStringLiteral("pointUpdateBatch"))
        && matchesContext({batch.projectId, batch.nodeId, batch.instanceId,
                           batch.configRevision, batch.streamId});
}

bool ForwardSessionGuard::allowsEventBatch(
    const EventBatch &batch, qsizetype encodedPayloadBytes) const
{
    if (encodedPayloadBytes < 1
        || encodedPayloadBytes > m_welcome.maxBatchBytes) {
        return false;
    }
    for (const auto &event:batch.events)
        if (event.quality.raw && event.quality.raw->protocol=="iec61850"
            && !m_welcome.negotiatedCapabilities.contains("iec61850DataV1")) return false;
    return m_capabilities.contains(QStringLiteral("eventBatch"))
        && matchesContext({batch.projectId, batch.nodeId, batch.instanceId,
                           batch.configRevision, batch.streamId});
}

void ForwardSessionGuard::clear()
{
    m_welcome = {};
    m_reportedActualRevision.clear();
    m_capabilities.clear();
    m_open = false;
}

}  // namespace powercommscada::integration::forward_
