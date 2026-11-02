#include "powercommscada/project/LogicalPointPackageCodec.h"

#include <QJsonDocument>
#include <QJsonArray>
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

PackageParticipantDescriptor LogicalPointPackageCodec::descriptor()
{
    return {QStringLiteral("project.logicalPoints"), QStringLiteral("project"),
            SchemaVersion, {QStringLiteral("project.revisions"),
                            QStringLiteral("project.channels")},
            {PackageCoverage::FullProject, PackageCoverage::FullBackup,
             PackageCoverage::SanitizedTemplate}};
}

QByteArray LogicalPointPackageCodec::encode(const LogicalPoint &point,
                                            PackageCoverage coverage)
{
    LogicalPoint record = point;
    if (coverage == PackageCoverage::SanitizedTemplate) {
        record.iec104Inputs.clear();
        record.rowVersion = 1;
    }
    if (!validateLogicalPoint(record)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("logicalPoint")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("projectId"), record.projectId},
        {QStringLiteral("revisionId"), record.revisionId},
        {QStringLiteral("pointId"), record.pointId},
        {QStringLiteral("type"), logicalPointTypeName(record.type)},
        {QStringLiteral("name"), record.name},
        {QStringLiteral("unit"), record.unit.isNull() ? QStringLiteral("") : record.unit},
        {QStringLiteral("iec104Inputs"),
         QJsonDocument::fromJson(encodeIec104InputBindings(record.iec104Inputs)).array()},
        {QStringLiteral("historyPolicy"), record.historyPolicy
            ? QJsonValue(QJsonDocument::fromJson(
                encodeHistoryRecordPolicy(*record.historyPolicy)).object())
            : QJsonValue::Null},
        {QStringLiteral("stateSemantics"), record.stateSemantics
            ? QJsonValue(QJsonDocument::fromJson(
                encodeSinglePointStateSemantics(*record.stateSemantics)).object())
            : QJsonValue::Null},
        {QStringLiteral("rowVersion"), QString::number(record.rowVersion)},
        {QStringLiteral("createdAt"), record.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"), record.updatedAtUtc.toUTC().toString(Qt::ISODateWithMs)},
    }).toJson(QJsonDocument::Compact);
}

bool LogicalPointPackageCodec::decode(QByteArrayView payload,
                                      ProjectPackageImportMode mode,
                                      const ReferenceRewriteMap &rewrites,
                                      LogicalPoint *point, QString *error)
{
    if (!point) return fail(QStringLiteral("逻辑点解码输出不能为空"), error);
    if (payload.isEmpty() || payload.size() > 32 * 1024)
        return fail(QStringLiteral("逻辑点记录超限"), error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("逻辑点记录不是有效 JSON 对象"), error);
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"),
        QStringLiteral("pointId"), QStringLiteral("type"),
        QStringLiteral("name"), QStringLiteral("unit"),
        QStringLiteral("iec104Inputs"),
        QStringLiteral("historyPolicy"),
        QStringLiteral("stateSemantics"),
        QStringLiteral("rowVersion"), QStringLiteral("createdAt"),
        QStringLiteral("updatedAt")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key())) return fail(QStringLiteral("逻辑点记录含未知字段"), error);
    const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
    const auto historyValue = object.value(QStringLiteral("historyPolicy"));
    const bool invalidHistory = schemaVersion >= 3
        && (!object.contains(QStringLiteral("historyPolicy"))
            || (!historyValue.isNull() && !historyValue.isObject()));
    const auto semanticsValue = object.value(QStringLiteral("stateSemantics"));
    const bool invalidSemantics = schemaVersion == SchemaVersion
        && (!object.contains(QStringLiteral("stateSemantics"))
            || (!semanticsValue.isNull() && !semanticsValue.isObject()));
    if (object.value(QStringLiteral("recordType")).toString() != QStringLiteral("logicalPoint")
        || (schemaVersion != 1 && schemaVersion != 2 && schemaVersion != 3
            && schemaVersion != SchemaVersion)
        || (schemaVersion == 1 && object.contains(QStringLiteral("iec104Inputs")))
        || (schemaVersion < 3
            && object.contains(QStringLiteral("historyPolicy")))
        || (schemaVersion < SchemaVersion && object.contains(QStringLiteral("stateSemantics")))
        || (schemaVersion >= 2
            && !object.value(QStringLiteral("iec104Inputs")).isArray())
        || invalidHistory || invalidSemantics)
        return fail(QStringLiteral("逻辑点类型或版本不受支持"), error);
    LogicalPoint result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.pointId = object.value(QStringLiteral("pointId")).toString();
    result.name = object.value(QStringLiteral("name")).toString();
    result.unit = object.value(QStringLiteral("unit")).toString();
    if (schemaVersion >= 2
        && !decodeIec104InputBindings(
            QJsonDocument(object.value(QStringLiteral("iec104Inputs")).toArray())
                .toJson(QJsonDocument::Compact),
            &result.iec104Inputs, error))
        return false;
    if (schemaVersion >= 3
        && object.value(QStringLiteral("historyPolicy")).isObject()) {
        history::HistoryRecordPolicy policy;
        if (!decodeHistoryRecordPolicy(
                QJsonDocument(object.value(QStringLiteral("historyPolicy")).toObject())
                    .toJson(QJsonDocument::Compact),
                &policy, error)) return false;
        result.historyPolicy = policy;
    }
    if (schemaVersion == SchemaVersion && semanticsValue.isObject()) {
        SinglePointStateSemantics mapping;
        if (!decodeSinglePointStateSemantics(
                QJsonDocument(semanticsValue.toObject()).toJson(QJsonDocument::Compact),
                &mapping, error)) return false;
        result.stateSemantics = mapping;
    }
    bool versionOk = false;
    result.rowVersion = object.value(QStringLiteral("rowVersion"))
        .toString().toULongLong(&versionOk);
    result.createdAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    result.updatedAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    if (!versionOk || !result.createdAtUtc.isValid() || !result.updatedAtUtc.isValid()
        || !parseLogicalPointType(object.value(QStringLiteral("type")).toString(), &result.type))
        return fail(QStringLiteral("逻辑点版本、时间或类型无效"), error);
    QString validation;
    if (!validateLogicalPoint(result, &validation))
        return fail(QStringLiteral("逻辑点来源记录无效：%1").arg(validation), error);
    if (mode == ProjectPackageImportMode::Clone) {
        const QString projectId = rewrites.rewrite(QStringLiteral("project"), result.projectId);
        const QString revisionId = rewrites.rewrite(QStringLiteral("projectRevision"), result.revisionId);
        const QString pointId = rewrites.rewrite(QStringLiteral("logicalPoint"), result.pointId);
        if (projectId.isEmpty() || revisionId.isEmpty() || pointId.isEmpty())
            return fail(QStringLiteral("克隆逻辑点缺少稳定 ID 引用重写"), error);
        result.projectId = projectId;
        result.revisionId = revisionId;
        result.pointId = pointId;
        for (auto &binding : result.iec104Inputs) {
            const QString bindingId = rewrites.rewrite(
                QStringLiteral("sourceBinding"), binding.bindingId);
            const QString channelId = rewrites.rewrite(
                QStringLiteral("channel"), binding.channelId);
            if (bindingId.isEmpty() || channelId.isEmpty())
                return fail(QStringLiteral("克隆来源绑定缺少绑定或通道 ID 重写"), error);
            binding.bindingId = bindingId;
            binding.channelId = channelId;
        }
    }
    if (mode != ProjectPackageImportMode::BackupRestore) {
        result.rowVersion = 1;
        for (auto &binding : result.iec104Inputs) binding.enabled = false;
    }
    if (!validateLogicalPoint(result, &validation))
        return fail(QStringLiteral("逻辑点校验失败：%1").arg(validation), error);
    *point = std::move(result);
    return true;
}

}  // namespace powercommscada::project
