#include "powercommscada/project/LogicalPointPackageCodec.h"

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

PackageParticipantDescriptor LogicalPointPackageCodec::descriptor()
{
    return {QStringLiteral("project.logicalPoints"), QStringLiteral("project"),
            SchemaVersion, {QStringLiteral("project.revisions")},
            {PackageCoverage::FullProject, PackageCoverage::FullBackup,
             PackageCoverage::SanitizedTemplate}};
}

QByteArray LogicalPointPackageCodec::encode(const LogicalPoint &point)
{
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("logicalPoint")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("projectId"), point.projectId},
        {QStringLiteral("revisionId"), point.revisionId},
        {QStringLiteral("pointId"), point.pointId},
        {QStringLiteral("type"), logicalPointTypeName(point.type)},
        {QStringLiteral("name"), point.name},
        {QStringLiteral("unit"), point.unit.isNull() ? QStringLiteral("") : point.unit},
        {QStringLiteral("rowVersion"), QString::number(point.rowVersion)},
        {QStringLiteral("createdAt"), point.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"), point.updatedAtUtc.toUTC().toString(Qt::ISODateWithMs)},
    }).toJson(QJsonDocument::Compact);
}

bool LogicalPointPackageCodec::decode(QByteArrayView payload,
                                      ProjectPackageImportMode mode,
                                      const ReferenceRewriteMap &rewrites,
                                      LogicalPoint *point, QString *error)
{
    if (!point) return fail(QStringLiteral("逻辑点解码输出不能为空"), error);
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
        QStringLiteral("rowVersion"), QStringLiteral("createdAt"),
        QStringLiteral("updatedAt")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key())) return fail(QStringLiteral("逻辑点记录含未知字段"), error);
    if (object.value(QStringLiteral("recordType")).toString() != QStringLiteral("logicalPoint")
        || object.value(QStringLiteral("schemaVersion")).toInt() != SchemaVersion)
        return fail(QStringLiteral("逻辑点类型或版本不受支持"), error);
    LogicalPoint result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.pointId = object.value(QStringLiteral("pointId")).toString();
    result.name = object.value(QStringLiteral("name")).toString();
    result.unit = object.value(QStringLiteral("unit")).toString();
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
    if (mode == ProjectPackageImportMode::Clone) {
        const QString projectId = rewrites.rewrite(QStringLiteral("project"), result.projectId);
        const QString revisionId = rewrites.rewrite(QStringLiteral("projectRevision"), result.revisionId);
        const QString pointId = rewrites.rewrite(QStringLiteral("logicalPoint"), result.pointId);
        if (projectId.isEmpty() || revisionId.isEmpty() || pointId.isEmpty())
            return fail(QStringLiteral("克隆逻辑点缺少稳定 ID 引用重写"), error);
        result.projectId = projectId;
        result.revisionId = revisionId;
        result.pointId = pointId;
    }
    if (mode != ProjectPackageImportMode::BackupRestore) result.rowVersion = 1;
    QString validation;
    if (!validateLogicalPoint(result, &validation))
        return fail(QStringLiteral("逻辑点校验失败：%1").arg(validation), error);
    *point = std::move(result);
    return true;
}

}  // namespace powercommscada::project
