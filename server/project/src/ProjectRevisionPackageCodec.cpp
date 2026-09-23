#include "powercommscada/project/ProjectRevisionPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {

bool fail(QString text, QString *error)
{
    if (error)
        *error = std::move(text);
    return false;
}

QString utcText(const QDateTime &value)
{
    return value.isValid() ? value.toUTC().toString(Qt::ISODateWithMs) : QString();
}

}  // namespace

PackageParticipantDescriptor ProjectRevisionPackageCodec::descriptor()
{
    return PackageParticipantDescriptor{
        QStringLiteral("project.revisions"), QStringLiteral("project"),
        SchemaVersion, {QStringLiteral("project.metadata")},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup,
         PackageCoverage::SanitizedTemplate}};
}

QByteArray ProjectRevisionPackageCodec::encode(const ProjectRevision &revision)
{
    const QJsonObject object{
        {QStringLiteral("recordType"), QStringLiteral("projectRevision")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("revisionId"), revision.revisionId},
        {QStringLiteral("projectId"), revision.projectId},
        {QStringLiteral("basedOnRevisionId"), revision.basedOnRevisionId},
        {QStringLiteral("revisionNumber"), QString::number(revision.revisionNumber)},
        {QStringLiteral("status"), projectRevisionStatusName(revision.status)},
        {QStringLiteral("changeNote"), revision.changeNote},
        {QStringLiteral("rowVersion"), QString::number(revision.rowVersion)},
        {QStringLiteral("createdAt"), utcText(revision.createdAtUtc)},
        {QStringLiteral("updatedAt"), utcText(revision.updatedAtUtc)},
    };
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool ProjectRevisionPackageCodec::decode(
    QByteArrayView payload, ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites, ProjectRevision *revision,
    QString *error)
{
    if (!revision)
        return fail(QStringLiteral("工程修订解码输出不能为空"), error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("工程修订记录不是有效 JSON 对象"), error);
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("revisionId"), QStringLiteral("projectId"),
        QStringLiteral("basedOnRevisionId"), QStringLiteral("revisionNumber"),
        QStringLiteral("status"), QStringLiteral("changeNote"),
        QStringLiteral("rowVersion"), QStringLiteral("createdAt"),
        QStringLiteral("updatedAt")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (!keys.contains(it.key()))
            return fail(QStringLiteral("工程修订记录含未知字段"), error);
    }
    if (object.value(QStringLiteral("recordType")).toString()
            != QStringLiteral("projectRevision")
        || object.value(QStringLiteral("schemaVersion")).toInt()
               != SchemaVersion) {
        return fail(QStringLiteral("工程修订类型或版本不受支持"), error);
    }
    bool numberOk = false;
    bool rowOk = false;
    ProjectRevision result;
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.basedOnRevisionId = object.value(
        QStringLiteral("basedOnRevisionId")).toString();
    result.revisionNumber = object.value(QStringLiteral("revisionNumber"))
        .toString().toULongLong(&numberOk);
    result.rowVersion = object.value(QStringLiteral("rowVersion"))
        .toString().toULongLong(&rowOk);
    result.changeNote = object.value(QStringLiteral("changeNote")).toString();
    result.createdAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    result.updatedAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    if (!numberOk || !rowOk
        || !parseProjectRevisionStatus(
            object.value(QStringLiteral("status")).toString(), &result.status)
        || !result.createdAtUtc.isValid() || !result.updatedAtUtc.isValid()) {
        return fail(QStringLiteral("工程修订版本、状态或时间无效"), error);
    }
    if (mode == ProjectPackageImportMode::Clone) {
        const QString projectId = rewrites.rewrite(
            QStringLiteral("project"), result.projectId);
        const QString revisionId = rewrites.rewrite(
            QStringLiteral("projectRevision"), result.revisionId);
        if (projectId.isEmpty() || revisionId.isEmpty())
            return fail(QStringLiteral("克隆工程修订缺少稳定 ID 引用重写"), error);
        result.projectId = projectId;
        result.revisionId = revisionId;
        if (!result.basedOnRevisionId.isEmpty()) {
            const QString baseId = rewrites.rewrite(
                QStringLiteral("projectRevision"), result.basedOnRevisionId);
            if (baseId.isEmpty())
                return fail(QStringLiteral("克隆工程修订缺少基线引用重写"), error);
            result.basedOnRevisionId = baseId;
        }
    }
    if (mode != ProjectPackageImportMode::BackupRestore) {
        result.status = ProjectRevisionStatus::Draft;
        result.rowVersion = 1;
    }
    QString validation;
    if (!validateProjectRevision(result, &validation))
        return fail(QStringLiteral("工程修订校验失败：%1").arg(validation), error);
    *revision = std::move(result);
    return true;
}

}  // namespace powercommscada::project
