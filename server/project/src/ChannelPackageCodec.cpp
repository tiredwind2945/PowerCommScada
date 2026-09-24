#include "powercommscada/project/ChannelPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString message, QString *error)
{
    if (error) *error = std::move(message);
    return false;
}
}

PackageParticipantDescriptor ChannelPackageCodec::descriptor()
{
    return {QStringLiteral("project.channels"), QStringLiteral("project"),
            SchemaVersion, {QStringLiteral("project.revisions")},
            {PackageCoverage::FullProject, PackageCoverage::FullBackup,
             PackageCoverage::SanitizedTemplate}};
}

QByteArray ChannelPackageCodec::encode(const Channel &channel,
                                       PackageCoverage coverage)
{
    Channel record = channel;
    if (coverage == PackageCoverage::SanitizedTemplate) {
        record.nodeId = QStringLiteral("unassigned");
        record.enabled = false;
        record.iec104Client.reset();
        record.rowVersion = 1;
    }
    if (!validateChannel(record)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("channel")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("projectId"), record.projectId},
        {QStringLiteral("revisionId"), record.revisionId},
        {QStringLiteral("channelId"), record.channelId},
        {QStringLiteral("nodeId"), record.nodeId},
        {QStringLiteral("role"), channelRoleName(record.role)},
        {QStringLiteral("protocolId"), record.protocolId},
        {QStringLiteral("protocolConfig"),
         record.iec104Client
             ? QJsonValue(QJsonDocument::fromJson(
                   encodeIec104ClientSettings(*record.iec104Client)).object())
             : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("enabled"), record.enabled},
        {QStringLiteral("rowVersion"), QString::number(record.rowVersion)},
        {QStringLiteral("createdAt"), record.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"), record.updatedAtUtc.toUTC().toString(Qt::ISODateWithMs)},
    }).toJson(QJsonDocument::Compact);
}

bool ChannelPackageCodec::decode(QByteArrayView payload,
                                 ProjectPackageImportMode mode,
                                 const ReferenceRewriteMap &rewrites,
                                 Channel *channel, QString *error)
{
    if (!channel) return fail(QStringLiteral("通道解码输出不能为空"), error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("通道记录不是有效 JSON 对象"), error);
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"),
        QStringLiteral("channelId"), QStringLiteral("nodeId"),
        QStringLiteral("role"), QStringLiteral("protocolId"),
        QStringLiteral("enabled"), QStringLiteral("rowVersion"),
        QStringLiteral("protocolConfig"),
        QStringLiteral("createdAt"), QStringLiteral("updatedAt")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key())) return fail(QStringLiteral("通道记录含未知字段"), error);
    const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
    if (object.value(QStringLiteral("recordType")).toString() != QStringLiteral("channel")
        || (schemaVersion != 1 && schemaVersion != SchemaVersion)
        || (schemaVersion == 1 && object.contains(QStringLiteral("protocolConfig")))
        || (schemaVersion == SchemaVersion
            && !object.contains(QStringLiteral("protocolConfig")))
        || !object.value(QStringLiteral("enabled")).isBool())
        return fail(QStringLiteral("通道类型、版本或启用状态无效"), error);
    Channel result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.channelId = object.value(QStringLiteral("channelId")).toString();
    result.nodeId = object.value(QStringLiteral("nodeId")).toString();
    result.protocolId = object.value(QStringLiteral("protocolId")).toString();
    if (schemaVersion == SchemaVersion) {
        const QJsonValue config = object.value(QStringLiteral("protocolConfig"));
        if (!config.isNull() && !config.isObject())
            return fail(QStringLiteral("通道协议参数类型无效"), error);
        if (config.isObject()) {
            Iec104ClientSettings settings;
            if (!decodeIec104ClientSettings(
                    QJsonDocument(config.toObject()).toJson(QJsonDocument::Compact),
                    &settings, error))
                return false;
            result.iec104Client = std::move(settings);
        }
    }
    result.enabled = object.value(QStringLiteral("enabled")).toBool();
    bool versionOk = false;
    result.rowVersion = object.value(QStringLiteral("rowVersion"))
        .toString().toULongLong(&versionOk);
    result.createdAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    result.updatedAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    if (!versionOk || !result.createdAtUtc.isValid() || !result.updatedAtUtc.isValid()
        || !parseChannelRole(object.value(QStringLiteral("role")).toString(), &result.role))
        return fail(QStringLiteral("通道版本、时间或角色无效"), error);
    QString validation;
    if (!validateChannel(result, &validation))
        return fail(QStringLiteral("通道来源记录无效：%1").arg(validation), error);
    if (mode == ProjectPackageImportMode::Clone) {
        const QString projectId = rewrites.rewrite(QStringLiteral("project"), result.projectId);
        const QString revisionId = rewrites.rewrite(QStringLiteral("projectRevision"), result.revisionId);
        const QString channelId = rewrites.rewrite(QStringLiteral("channel"), result.channelId);
        if (projectId.isEmpty() || revisionId.isEmpty() || channelId.isEmpty())
            return fail(QStringLiteral("克隆通道缺少工程、修订或通道 ID 重写"), error);
        result.projectId = projectId;
        result.revisionId = revisionId;
        result.channelId = channelId;
    }
    if (mode != ProjectPackageImportMode::BackupRestore) {
        // 物理节点分配必须在导入审核后重新建立。
        result.nodeId = QStringLiteral("unassigned");
        result.enabled = false;
        result.iec104Client.reset();
        result.rowVersion = 1;
    }
    if (!validateChannel(result, &validation))
        return fail(QStringLiteral("通道校验失败：%1").arg(validation), error);
    *channel = std::move(result);
    return true;
}

}  // namespace powercommscada::project
