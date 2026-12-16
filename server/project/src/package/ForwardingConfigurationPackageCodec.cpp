#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}
bool rewrite(const ReferenceRewriteMap &rewrites, QStringView type, QString *id, QString *error)
{
    const auto replacement = rewrites.rewrite(type, *id);
    if (!isForwardingIdentifier(replacement))
        return fail(u"克隆转发配置缺少有效的稳定身份重写", error);
    *id = replacement;
    return true;
}
}

PackageParticipantDescriptor ForwardingConfigurationPackageCodec::descriptor()
{
    return {QStringLiteral("project.forwardingConfiguration"), QStringLiteral("project"), SchemaVersion,
        {QStringLiteral("project.revisions"), QStringLiteral("project.logicalPoints"), QStringLiteral("project.channels")},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup}};
}

QByteArray ForwardingConfigurationPackageCodec::encode(const ForwardingConfigurationRecord &record,
                                                      PackageCoverage coverage)
{
    if (coverage == PackageCoverage::SanitizedTemplate || record.rowVersion == 0
        || !validateForwardingConfigurationRecord(record)) return {};
    ForwardingConfiguration configuration;
    if (!decodeForwardingConfiguration(record.configurationJson, &configuration)) return {};
    const auto canonical = encodeForwardingConfiguration(configuration);
    if (canonical.isEmpty()) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("forwardingConfiguration")},
        {QStringLiteral("schemaVersion"), int(SchemaVersion)},
        {QStringLiteral("projectId"), record.projectId},
        {QStringLiteral("revisionId"), record.revisionId},
        {QStringLiteral("rowVersion"), QString::number(record.rowVersion)},
        {QStringLiteral("contentSha256"), QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex())},
        {QStringLiteral("configuration"), forwardingConfigurationToJson(configuration)},
    }).toJson(QJsonDocument::Compact);
}

bool ForwardingConfigurationPackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites, ForwardingConfigurationRecord *record, QString *error)
{
    if (!record || payload.isEmpty() || payload.size() > MaximumForwardingConfigurationBytes + 4096)
        return fail(u"转发配置包记录为空或超过大小限制", error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"转发配置包记录不是有效 JSON 对象", error);
    const auto object = document.object();
    const QSet<QString> fields{QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"), QStringLiteral("rowVersion"),
        QStringLiteral("contentSha256"), QStringLiteral("configuration")};
    if (object.size() != fields.size() || object.value("recordType") != QStringLiteral("forwardingConfiguration")
        || object.value("schemaVersion") != int(SchemaVersion) || !object.value("configuration").isObject())
        return fail(u"转发配置包记录的类型、版本或字段无效", error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!fields.contains(it.key())) return fail(u"转发配置包记录含未知字段", error);
    bool numeric = false;
    const auto versionText = object.value("rowVersion").toString();
    const auto version = versionText.toULongLong(&numeric);
    const auto digestText = object.value("contentSha256").toString();
    const auto sourceDigest = QByteArray::fromHex(digestText.toLatin1());
    if (!numeric || version == 0 || versionText != QString::number(version) || sourceDigest.size() != 32
        || QString::fromLatin1(sourceDigest.toHex()) != digestText)
        return fail(u"转发配置包行版本或内容摘要无效", error);
    ForwardingConfiguration configuration;
    if (!decodeForwardingConfiguration(
            QJsonDocument(object.value("configuration").toObject()).toJson(QJsonDocument::Compact),
            &configuration, error)) return false;
    ForwardingConfigurationRecord result{object.value("projectId").toString(),
        object.value("revisionId").toString(), version, encodeForwardingConfiguration(configuration), sourceDigest};
    if (!validateForwardingConfigurationRecord(result, error)) return false;
    if (mode == ProjectPackageImportMode::Clone) {
        if (!rewrite(rewrites, u"project", &result.projectId, error)
            || !rewrite(rewrites, u"projectRevision", &result.revisionId, error)) return false;
        configuration.projectId = result.projectId;
        for (auto &destination : configuration.destinations) {
            if (!rewrite(rewrites, u"forwardingDestination", &destination.destinationId, error)
                || (!destination.nodeId.isEmpty() && !rewrite(rewrites, u"forwardNode", &destination.nodeId, error))) return false;
        }
        for (auto &mapping : configuration.mappings) {
            if (!rewrite(rewrites, u"forwardingMapping", &mapping.mappingId, error)
                || !rewrite(rewrites, u"forwardingDestination", &mapping.destinationId, error)
                || !rewrite(rewrites, u"logicalPoint", &mapping.sourcePointId, error)) return false;
        }
        for (auto &range : configuration.iec104Ranges) {
            if (!rewrite(rewrites, u"forwardingRange", &range.rangeId, error)
                || !rewrite(rewrites, u"forwardingDestination", &range.destinationId, error)
                || !rewrite(rewrites, u"channel", &range.sourceChannelId, error)) return false;
        }
    }
    if (mode != ProjectPackageImportMode::BackupRestore) {
        result.rowVersion = 1;
        // Import cannot carry command addressing into a different node binding.
        configuration.controlMappings.clear();
        configuration.controlPoints.clear();
        configuration.acquisitionControlModes={};
        for (auto &destination : configuration.destinations) {
            destination.enabled = false;
            // Clone also requires an explicit assignment after the rewritten
            // identity has been validated; no physical node is inherited.
            destination.nodeId.clear();
        }
        for (auto &mapping : configuration.mappings) mapping.enabled = false;
        for (auto &range : configuration.iec104Ranges) range.enabled = false;
    }
    result.configurationJson = encodeForwardingConfiguration(configuration);
    if (result.configurationJson.isEmpty()) return fail(u"重写后的转发配置无效", error);
    result.sha256 = QCryptographicHash::hash(result.configurationJson, QCryptographicHash::Sha256);
    if (!validateForwardingConfigurationRecord(result, error)) return false;
    *record = std::move(result);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::project
