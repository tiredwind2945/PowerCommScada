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
        {QStringLiteral("forwardRuntimeModelBase64"),
         revision.forwardRuntimeModelJson.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(QString::fromLatin1(revision.forwardRuntimeModelJson.toBase64()))},
        {QStringLiteral("forwardRuntimeModelSha256"),
         revision.forwardRuntimeModelSha256.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(QString::fromLatin1(revision.forwardRuntimeModelSha256))},
        {QStringLiteral("forwardRuntimeSourceRowVersion"),
         QString::number(revision.forwardRuntimeSourceRowVersion)},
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
    if (payload.isEmpty() || payload.size() > MaximumForwardRuntimeModelRecordBytes)
        return fail(QStringLiteral("工程修订包记录超限"), error);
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
        QStringLiteral("updatedAt"),
        QStringLiteral("forwardRuntimeModelBase64"),
        QStringLiteral("forwardRuntimeModelSha256"),
        QStringLiteral("forwardRuntimeSourceRowVersion")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (!keys.contains(it.key()))
            return fail(QStringLiteral("工程修订记录含未知字段"), error);
    }
    const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
    if (object.value(QStringLiteral("recordType")).toString()
            != QStringLiteral("projectRevision")
        || (schemaVersion != 1 && schemaVersion != SchemaVersion)) {
        return fail(QStringLiteral("工程修订类型或版本不受支持"), error);
    }
    if (schemaVersion == 1
        && (object.contains(QStringLiteral("forwardRuntimeModelBase64"))
            || object.contains(QStringLiteral("forwardRuntimeModelSha256"))
            || object.contains(QStringLiteral("forwardRuntimeSourceRowVersion"))))
        return fail(QStringLiteral("旧版工程修订记录含新版字段"), error);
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
    if (schemaVersion == SchemaVersion) {
        const QJsonValue model = object.value(QStringLiteral("forwardRuntimeModelBase64"));
        const QJsonValue digest = object.value(QStringLiteral("forwardRuntimeModelSha256"));
        bool sourceOk = false;
        result.forwardRuntimeSourceRowVersion = object.value(
            QStringLiteral("forwardRuntimeSourceRowVersion"))
            .toString().toULongLong(&sourceOk);
        if (!sourceOk || (!model.isNull() && !model.isString())
            || (!digest.isNull() && !digest.isString()))
            return fail(QStringLiteral("工程修订运行工件字段无效"), error);
        if (model.isString()) {
            const QByteArray encoded = model.toString().toLatin1();
            result.forwardRuntimeModelJson = QByteArray::fromBase64(encoded);
            result.forwardRuntimeModelSha256 = digest.toString().toLatin1();
            if (result.forwardRuntimeModelJson.toBase64() != encoded)
                return fail(QStringLiteral("工程修订运行工件 Base64 无效"), error);
        }
    }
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
    QString sourceValidation;
    if (!validateProjectRevision(result, &sourceValidation))
        return fail(QStringLiteral("工程修订来源记录无效：%1").arg(sourceValidation), error);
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
        result.forwardRuntimeModelJson.clear();
        result.forwardRuntimeModelSha256.clear();
        result.forwardRuntimeSourceRowVersion = 0;
    }
    QString validation;
    if (!validateProjectRevision(result, &validation))
        return fail(QStringLiteral("工程修订校验失败：%1").arg(validation), error);
    *revision = std::move(result);
    return true;
}

}  // namespace powercommscada::project
