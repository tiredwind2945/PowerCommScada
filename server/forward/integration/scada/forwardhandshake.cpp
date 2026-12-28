#include "forwardhandshake.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <utility>

namespace PowerCommForwarder::Scada {
namespace {

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value.toString()).hasMatch();
}

bool validSet(const QSet<QString> &values, qsizetype maximum)
{
    if (values.size() > maximum) return false;
    for (const QString &value : values)
        if (!stableId(value)) return false;
    return true;
}

QJsonArray sortedSet(const QSet<QString> &values)
{
    QStringList sorted = values.values();
    std::sort(sorted.begin(), sorted.end());
    QJsonArray array;
    for (const QString &item : sorted) array.append(item);
    return array;
}

bool decodeId(const QJsonValue &value, QString *output)
{
    if (!value.isString() || !stableId(value.toString())) return false;
    *output = value.toString();
    return true;
}

} // namespace

void ForwardHandshakeCodec::fitManagedCapabilityBudget(ForwardHello &hello)
{
    auto &capabilities = hello.capabilities;
    if (hello.mode != ForwardMode::Managed || capabilities.size() <= MaximumCapabilities) return;
    if (capabilities.contains("recoveryPointDisplayV1")) {
        // An ordinary subset cannot be used on a recovery stream. Prefer
        // dropping that offer over a complete auxiliary recovery display.
        const bool restoredRecovery = !hello.appliedConfigRevision.isEmpty()
            && capabilities.contains("recoveryObservationBoundariesV1")
            && capabilities.contains("recoveryObservationsV1") && capabilities.contains("alarmRecoveryAnchorV1");
        if (restoredRecovery) capabilities.remove("pointSnapshotSubsetV1");
        if (capabilities.size() <= MaximumCapabilities) return;
        if (capabilities.contains("pointAckPreviewV1")) {
            // Already-applied nodes cannot use first activation or empty
            // state proof. Reclaim only the slots needed for online preview.
            if (restoredRecovery && capabilities.contains("recoveryPointPreviewV1")
                && capabilities.contains("recoveryObservationTransportV2")
                && capabilities.contains("capabilityNegotiationV1") && capabilities.contains("configReplace")
                && capabilities.contains("configStateQuery")) {
                const auto extra = capabilities.size() - MaximumCapabilities;
                const int unused = int(capabilities.contains("configEmptyStateV1"))
                    + int(capabilities.contains("configFirstApply"));
                if (extra <= unused) {
                    capabilities.remove("configEmptyStateV1");
                    if (capabilities.size() > MaximumCapabilities) capabilities.remove("configFirstApply");
                    return;
                }
            }
            capabilities.remove("pointAckPreviewV1");
            if (capabilities.size() <= MaximumCapabilities) return;
        }
        capabilities.remove("recoveryPointPreviewV1");
        if (capabilities.size() <= MaximumCapabilities) return;
        capabilities.remove("recoveryPointDisplayV1");
        if (capabilities.size() <= MaximumCapabilities) return;
    }
    // Keep the existing offer for every combination previously accepted.
    for (const auto *name : {"pointDisplaySubsetV1", "largeSingleModelV1", "networkDiagnosticsV1", "protocolEventsV1"}) {
        capabilities.remove(QLatin1StringView(name));
        if (capabilities.size() <= MaximumCapabilities) return;
    }
    if (hello.appliedConfigRevision.isEmpty()) return;
    // This session already has a committed revision. Reconciliation uses
    // configStateQuery and subsequent publications use configReplace.
    for (const auto *name : {"configEmptyStateV1", "configFirstApply"}) {
        capabilities.remove(QLatin1StringView(name));
        if (capabilities.size() <= MaximumCapabilities) return;
    }
    // The ordinary incomplete snapshot is incompatible with recovery input.
    // Never discard a required observation or control capability to make room.
    if (capabilities.contains("recoveryObservationsV2") && capabilities.contains("recoveryObservationsV1")
        && capabilities.contains("recoveryObservationBoundariesV1") && capabilities.contains("alarmRecoveryAnchorV1"))
        capabilities.remove("pointSnapshotSubsetV1");
}

bool ForwardHandshakeCodec::encodeHello(const ForwardHello &hello,
                                        QByteArray *payload, QString *error)
{
    if (!payload || !stableId(hello.nodeId) || !stableId(hello.instanceId)
        || !stableId(hello.machineIdentityId)
        || (!hello.appliedConfigRevision.isEmpty()
            && !stableId(hello.appliedConfigRevision))
        || hello.maxBatchBytes < 1 || hello.maxBatchBytes > MaximumBatchBytes
        || !validSet(hello.capabilities, MaximumCapabilities)
        || !validSet(hello.supportedValueKinds, 32)
        || !validSet(hello.sourceProtocols, 64)) {
        return fail(u"ForwardHello 参数无效", error);
    }
    const QJsonObject object{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("ForwardHello")},
        {QStringLiteral("nodeId"), hello.nodeId},
        {QStringLiteral("instanceId"), hello.instanceId},
        {QStringLiteral("machineIdentityId"), hello.machineIdentityId},
        {QStringLiteral("mode"), hello.mode == ForwardMode::Managed
                                     ? QStringLiteral("managed")
                                     : QStringLiteral("independent")},
        {QStringLiteral("appliedConfigRevision"),
         hello.appliedConfigRevision.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(hello.appliedConfigRevision)},
        {QStringLiteral("capabilities"), sortedSet(hello.capabilities)},
        {QStringLiteral("maxBatchBytes"), hello.maxBatchBytes},
        {QStringLiteral("supportedValueKinds"), sortedSet(hello.supportedValueKinds)},
        {QStringLiteral("sourceProtocols"), sortedSet(hello.sourceProtocols)},
    };
    const QByteArray encoded = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (encoded.size() > MaximumHelloBytes)
        return fail(u"ForwardHello 载荷超限", error);
    *payload = encoded;
    return true;
}

bool ForwardHandshakeCodec::decodeWelcome(QByteArrayView payload,
                                          ForwardWelcome *welcome, QString *error)
{
    if (!welcome || payload.isEmpty() || payload.size() > MaximumWelcomeBytes)
        return fail(u"ForwardWelcome 输出或长度无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"ForwardWelcome 不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    if ((object.size() != 9 && !(object.size() == 10 && object.contains("negotiatedCapabilities")))
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("ForwardWelcome")
        || object.value(QStringLiteral("managementAuthority")) != QStringLiteral("scada")) {
        return fail(u"ForwardWelcome 版本或字段无效", error);
    }
    ForwardWelcome decoded;
    if (!decodeId(object.value(QStringLiteral("nodeId")), &decoded.nodeId)
        || !decodeId(object.value(QStringLiteral("instanceId")), &decoded.instanceId))
        return fail(u"ForwardWelcome 节点实例无效", error);
    const QJsonValue epoch = object.value(QStringLiteral("sessionEpoch"));
    static const QRegularExpression positiveDecimal(QStringLiteral("^[1-9][0-9]*$"));
    bool converted = false;
    if (!epoch.isString() || !positiveDecimal.match(epoch.toString()).hasMatch())
        return fail(u"ForwardWelcome 会话代次无效", error);
    decoded.sessionEpoch = epoch.toString().toULongLong(&converted);
    if (!converted)
        return fail(u"ForwardWelcome 会话代次无效", error);
    const QJsonValue batchBytes = object.value(QStringLiteral("maxBatchBytes"));
    if (!batchBytes.isDouble() || batchBytes.toDouble() < 1
        || batchBytes.toDouble() > MaximumBatchBytes
        || std::floor(batchBytes.toDouble()) != batchBytes.toDouble())
        return fail(u"ForwardWelcome 批次容量无效", error);
    decoded.maxBatchBytes = int(batchBytes.toDouble());

    const QJsonValue projects = object.value(QStringLiteral("projects"));
    if (!projects.isArray() || projects.toArray().isEmpty()
        || projects.toArray().size() > 1024)
        return fail(u"ForwardWelcome 工程范围无效", error);
    QString previousId;
    for (const QJsonValue &entry : projects.toArray()) {
        if (!entry.isObject()) return fail(u"ForwardWelcome 工程项无效", error);
        const QJsonObject item = entry.toObject();
        QString projectId;
        if (item.size() != 2
            || !decodeId(item.value(QStringLiteral("projectId")), &projectId)
            || (!previousId.isEmpty() && projectId <= previousId))
            return fail(u"ForwardWelcome 工程顺序或标识无效", error);
        const QJsonValue revision = item.value(QStringLiteral("expectedConfigRevision"));
        QString revisionId;
        if (!revision.isNull() && !decodeId(revision, &revisionId))
            return fail(u"ForwardWelcome 配置修订无效", error);
        decoded.expectedConfigRevisions.insert(projectId, revisionId);
        previousId = projectId;
    }
    if (object.contains("negotiatedCapabilities")) {
        const auto capabilities = object.value("negotiatedCapabilities");
        if (!capabilities.isArray() || capabilities.toArray().size() > 32)
            return fail(u"ForwardWelcome 协商能力无效", error);
        QString previous;
        for (const auto &value : capabilities.toArray()) {
            QString capability;
            if (!decodeId(value, &capability) || (!previous.isEmpty() && capability <= previous))
                return fail(u"ForwardWelcome 协商能力顺序或标识无效", error);
            decoded.negotiatedCapabilities.insert(capability);
            previous = capability;
        }
    }
    *welcome = std::move(decoded);
    return true;
}

bool ForwardHandshakeCodec::matchesHello(const ForwardHello &hello,
                                         const ForwardWelcome &welcome)
{
    const auto &caps = welcome.negotiatedCapabilities;
    if (caps.contains("pointAckPreviewV1") && !caps.contains("recoveryPointPreviewV1"))
        return false;
    if (caps.contains("recoveryPointPreviewV1") && !caps.contains("recoveryPointDisplayV1"))
        return false;
    if (caps.contains("recoveryPointDisplayV1")
        && (!caps.contains("recoveryObservationBoundariesV1") || !caps.contains("recoveryObservationsV1")
            || !caps.contains("alarmRecoveryAnchorV1")))
        return false;
    if(welcome.negotiatedCapabilities.contains("networkDiagnosticsV1")
        &&(!welcome.negotiatedCapabilities.contains("channelStateV1")||!welcome.negotiatedCapabilities.contains("forwardingStateV1")))return false;
    if ((hello.capabilities.contains("recoveryObservationsV1")
            || welcome.negotiatedCapabilities.contains("recoveryObservationsV1"))
        && !welcome.negotiatedCapabilities.contains("recoveryObservationTransportV2")) return false;
    return (welcome.negotiatedCapabilities.isEmpty()
        || (hello.capabilities.contains("capabilityNegotiationV1")
            && welcome.negotiatedCapabilities.contains("capabilityNegotiationV1")
            && (welcome.negotiatedCapabilities - hello.capabilities).isEmpty()))
        && hello.mode == ForwardMode::Managed
        && welcome.nodeId == hello.nodeId
        && welcome.instanceId == hello.instanceId
        && welcome.sessionEpoch > 0
        && !welcome.expectedConfigRevisions.isEmpty()
        && welcome.maxBatchBytes > 0
        && welcome.maxBatchBytes <= hello.maxBatchBytes;
}

} // namespace PowerCommForwarder::Scada
