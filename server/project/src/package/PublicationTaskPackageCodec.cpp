#include "powercommscada/project/PublicationTaskPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <utility>

namespace powercommscada::project {
namespace {
bool fail(QString message, QString *error)
{
    if (error) *error = std::move(message);
    return false;
}
}

PackageParticipantDescriptor PublicationTaskPackageCodec::descriptor()
{
    return {QStringLiteral("project.publicationTasks"),
            QStringLiteral("project"), SchemaVersion,
            {QStringLiteral("project.nodeRuntimeArtifacts")},
            {PackageCoverage::FullBackup}};
}

QByteArray PublicationTaskPackageCodec::encode(const PublicationTask &task)
{
    if (!validatePublicationTask(task)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("publicationTask")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("publicationId"), task.publicationId},
        {QStringLiteral("projectId"), task.projectId},
        {QStringLiteral("revisionId"), task.revisionId},
        {QStringLiteral("nodeId"), task.nodeId},
        {QStringLiteral("initiatedBy"), task.initiatedBy},
        {QStringLiteral("expectedActualRevision"), task.expectedActualRevision},
        {QStringLiteral("sourceRowVersion"), QString::number(task.sourceRowVersion)},
        {QStringLiteral("artifactRowVersion"), QString::number(task.artifactRowVersion)},
        {QStringLiteral("modelSha256"), QString::fromLatin1(task.modelSha256)},
        {QStringLiteral("artifactFormat"), task.artifactFormat},
        {QStringLiteral("activationRequired"), task.activationRequired},
        {QStringLiteral("status"), publicationTaskStatusName(task.status)},
        {QStringLiteral("rowVersion"), QString::number(task.rowVersion)},
        {QStringLiteral("createdAt"), task.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"), task.updatedAtUtc.toUTC().toString(Qt::ISODateWithMs)},
    }).toJson(QJsonDocument::Compact);
}

bool PublicationTaskPackageCodec::decode(
    QByteArrayView payload, ProjectPackageImportMode mode,
    std::optional<PublicationTask> *task, QString *error)
{
    if (!task) return fail(QStringLiteral("发布任务解码输出不能为空"), error);
    if (payload.isEmpty() || payload.size() > 4096)
        return fail(QStringLiteral("发布任务记录超限"), error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("发布任务记录不是有效 JSON 对象"), error);
    const QJsonObject object = document.object();
    QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("publicationId"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("nodeId"),
        QStringLiteral("initiatedBy"), QStringLiteral("expectedActualRevision"),
        QStringLiteral("sourceRowVersion"), QStringLiteral("artifactRowVersion"),
        QStringLiteral("modelSha256"), QStringLiteral("activationRequired"),
        QStringLiteral("status"), QStringLiteral("rowVersion"),
        QStringLiteral("createdAt"), QStringLiteral("updatedAt")};
    const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
    if(schemaVersion>=3)keys.insert(QStringLiteral("artifactFormat"));
    if (object.size() != keys.size()
        || object.value(QStringLiteral("recordType")).toString()
               != QStringLiteral("publicationTask")
        || (schemaVersion != 1 && schemaVersion != 2 && schemaVersion != SchemaVersion)
        || !object.value(QStringLiteral("activationRequired")).isBool())
        return fail(QStringLiteral("发布任务字段或版本无效"), error);
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key()))
            return fail(QStringLiteral("发布任务含未知字段"), error);
    for (const QString &key : {QStringLiteral("publicationId"),
                               QStringLiteral("projectId"),
                               QStringLiteral("revisionId"),
                               QStringLiteral("nodeId"),
                               QStringLiteral("initiatedBy"),
                               QStringLiteral("expectedActualRevision"),
                               QStringLiteral("sourceRowVersion"),
                               QStringLiteral("artifactRowVersion"),
                               QStringLiteral("modelSha256"),
                               QStringLiteral("status"),
                               QStringLiteral("rowVersion"),
                               QStringLiteral("createdAt"),
                               QStringLiteral("updatedAt")})
        if (!object.value(key).isString())
            return fail(QStringLiteral("发布任务字段类型无效"), error);
    PublicationTask result;
    result.publicationId = object.value(QStringLiteral("publicationId")).toString();
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.nodeId = object.value(QStringLiteral("nodeId")).toString();
    result.initiatedBy = object.value(QStringLiteral("initiatedBy")).toString();
    result.expectedActualRevision = object.value(
        QStringLiteral("expectedActualRevision")).toString();
    bool sourceOk = false;
    bool artifactOk = false;
    bool rowOk = false;
    result.sourceRowVersion = object.value(QStringLiteral("sourceRowVersion"))
        .toString().toULongLong(&sourceOk);
    result.artifactRowVersion = object.value(QStringLiteral("artifactRowVersion"))
        .toString().toULongLong(&artifactOk);
    result.rowVersion = object.value(QStringLiteral("rowVersion"))
        .toString().toULongLong(&rowOk);
    result.modelSha256 = object.value(QStringLiteral("modelSha256"))
        .toString().toLatin1();
    if(schemaVersion>=3){
        if(!object.value(QStringLiteral("artifactFormat")).isString())return fail(QStringLiteral("发布工件格式无效"),error);
        result.artifactFormat=object.value(QStringLiteral("artifactFormat")).toString();
    }
    result.activationRequired = object.value(
        QStringLiteral("activationRequired")).toBool();
    result.createdAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    result.updatedAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    if (!sourceOk || !artifactOk || !rowOk
        || !parsePublicationTaskStatus(
            object.value(QStringLiteral("status")).toString(), &result.status)
        || (schemaVersion == 1
            && result.status != PublicationTaskStatus::PendingAuthorization
            && result.status != PublicationTaskStatus::Expired)
        || !validatePublicationTask(result))
        return fail(QStringLiteral("发布任务来源记录无效"), error);
    if (mode == ProjectPackageImportMode::BackupRestore)
        *task = std::move(result);
    else
        task->reset();
    return true;
}

} // namespace powercommscada::project
