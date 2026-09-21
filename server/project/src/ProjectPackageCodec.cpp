#include "powercommscada/project/ProjectPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace powercommscada::project {
namespace {

QString utcText(const QDateTime &value)
{
    return value.isValid() ? value.toUTC().toString(Qt::ISODateWithMs) : QString();
}

bool fail(QString message, QString *error)
{
    if (error)
        *error = std::move(message);
    return false;
}

}  // namespace

PackageParticipantDescriptor ProjectPackageCodec::descriptor()
{
    return PackageParticipantDescriptor{
        QStringLiteral("project.metadata"),
        QStringLiteral("project"),
        SchemaVersion,
        {},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup,
         PackageCoverage::SanitizedTemplate},
    };
}

QByteArray ProjectPackageCodec::encode(const Project &project)
{
    QJsonObject object{
        {QStringLiteral("recordType"), QStringLiteral("project")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("projectId"), project.projectId},
        {QStringLiteral("name"), project.name},
        {QStringLiteral("status"), projectStatusName(project.status)},
        {QStringLiteral("activeRevisionId"), project.activeRevisionId},
        {QStringLiteral("rowVersion"), QString::number(project.rowVersion)},
        {QStringLiteral("createdAt"), utcText(project.createdAtUtc)},
        {QStringLiteral("updatedAt"), utcText(project.updatedAtUtc)},
    };
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool ProjectPackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,
                                 const ReferenceRewriteMap &rewrites, Project *project,
                                 QString *error)
{
    if (!project)
        return fail(QStringLiteral("工程包解码输出不能为空"), error);

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("工程记录不是有效 JSON 对象"), error);

    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("recordType")).toString() != QStringLiteral("project")
        || object.value(QStringLiteral("schemaVersion")).toInt() != SchemaVersion) {
        return fail(QStringLiteral("工程记录类型或 schemaVersion 不受支持"), error);
    }

    bool versionOk = false;
    const quint64 rowVersion =
        object.value(QStringLiteral("rowVersion")).toString().toULongLong(&versionOk);
    ProjectStatus status;
    if (!versionOk
        || !parseProjectStatus(object.value(QStringLiteral("status")).toString(), &status)) {
        return fail(QStringLiteral("工程记录版本或状态无效"), error);
    }

    Project decoded;
    decoded.projectId = object.value(QStringLiteral("projectId")).toString();
    decoded.name = object.value(QStringLiteral("name")).toString();
    decoded.status = status;
    decoded.activeRevisionId =
        object.value(QStringLiteral("activeRevisionId")).toString();
    decoded.rowVersion = rowVersion;
    decoded.createdAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    decoded.updatedAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    if (!decoded.createdAtUtc.isValid() || !decoded.updatedAtUtc.isValid()
        || decoded.updatedAtUtc < decoded.createdAtUtc) {
        return fail(QStringLiteral("工程记录时间无效或顺序错误"), error);
    }

    if (mode == ProjectPackageImportMode::Clone) {
        const QString targetProjectId =
            rewrites.rewrite(QStringLiteral("project"), decoded.projectId);
        if (targetProjectId.isEmpty())
            return fail(QStringLiteral("克隆工程缺少 projectId 引用重写"), error);
        decoded.projectId = targetProjectId;
        if (!decoded.activeRevisionId.isEmpty()) {
            const QString targetRevisionId = rewrites.rewrite(
                QStringLiteral("projectRevision"), decoded.activeRevisionId);
            if (targetRevisionId.isEmpty())
                return fail(QStringLiteral("克隆工程缺少活动修订引用重写"), error);
            decoded.activeRevisionId = targetRevisionId;
        }
    }

    if (mode != ProjectPackageImportMode::BackupRestore) {
        // 工程导入和克隆只产生待确认对象，不能恢复运行态或自动激活。
        decoded.status = ProjectStatus::PendingActivation;
        decoded.activeRevisionId.clear();
        decoded.rowVersion = 1;
    }

    QString validationError;
    if (!validateProject(decoded, &validationError))
        return fail(QStringLiteral("工程记录校验失败：%1").arg(validationError), error);

    *project = std::move(decoded);
    return true;
}

}  // namespace powercommscada::project
