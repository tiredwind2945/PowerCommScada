#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include "powercommscada/project/ProjectRevision.h"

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

PackageParticipantDescriptor NodeRuntimeArtifactPackageCodec::descriptor()
{
    return {QStringLiteral("project.nodeRuntimeArtifacts"),
            QStringLiteral("project"), SchemaVersion,
            {QStringLiteral("project.revisions"),
             QStringLiteral("project.channels"),
             QStringLiteral("project.logicalPoints")},
            {PackageCoverage::FullBackup}};
}

QByteArray NodeRuntimeArtifactPackageCodec::encode(
    const NodeRuntimeArtifact &artifact)
{
    if (!validateNodeRuntimeArtifact(artifact)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("nodeRuntimeArtifact")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("projectId"), artifact.projectId},
        {QStringLiteral("revisionId"), artifact.revisionId},
        {QStringLiteral("nodeId"), artifact.nodeId},
        {QStringLiteral("sourceRowVersion"), QString::number(artifact.sourceRowVersion)},
        {QStringLiteral("modelBase64"), QString::fromLatin1(artifact.modelJson.toBase64())},
        {QStringLiteral("modelSha256"), QString::fromLatin1(artifact.modelSha256)},
        {QStringLiteral("rowVersion"), QString::number(artifact.rowVersion)},
        {QStringLiteral("createdAt"), artifact.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"), artifact.updatedAtUtc.toUTC().toString(Qt::ISODateWithMs)},
    }).toJson(QJsonDocument::Compact);
}

bool NodeRuntimeArtifactPackageCodec::decode(
    QByteArrayView payload, ProjectPackageImportMode mode,
    std::optional<NodeRuntimeArtifact> *artifact, QString *error)
{
    if (!artifact) return fail(QStringLiteral("节点模型工件解码输出不能为空"), error);
    if (payload.isEmpty() || payload.size() > MaximumForwardRuntimeModelRecordBytes)
        return fail(QStringLiteral("节点模型工件记录超限"), error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("节点模型工件记录不是有效 JSON 对象"), error);
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"),
        QStringLiteral("nodeId"), QStringLiteral("sourceRowVersion"),
        QStringLiteral("modelBase64"), QStringLiteral("modelSha256"),
        QStringLiteral("rowVersion"), QStringLiteral("createdAt"),
        QStringLiteral("updatedAt")};
    if (object.size() != keys.size()
        || object.value(QStringLiteral("recordType")).toString()
               != QStringLiteral("nodeRuntimeArtifact")
        || object.value(QStringLiteral("schemaVersion")).toInt() != SchemaVersion)
        return fail(QStringLiteral("节点模型工件字段或版本无效"), error);
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key()))
            return fail(QStringLiteral("节点模型工件含未知字段"), error);
    NodeRuntimeArtifact result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.nodeId = object.value(QStringLiteral("nodeId")).toString();
    bool sourceOk = false;
    bool rowOk = false;
    result.sourceRowVersion = object.value(QStringLiteral("sourceRowVersion"))
        .toString().toULongLong(&sourceOk);
    result.rowVersion = object.value(QStringLiteral("rowVersion"))
        .toString().toULongLong(&rowOk);
    if (!object.value(QStringLiteral("modelBase64")).isString()
        || !object.value(QStringLiteral("modelSha256")).isString()
        || !sourceOk || !rowOk)
        return fail(QStringLiteral("节点模型工件数值或载荷类型无效"), error);
    const QByteArray encoded = object.value(QStringLiteral("modelBase64"))
        .toString().toLatin1();
    result.modelJson = QByteArray::fromBase64(encoded);
    result.modelSha256 = object.value(QStringLiteral("modelSha256"))
        .toString().toLatin1();
    result.createdAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
    result.updatedAtUtc = QDateTime::fromString(
        object.value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs);
    if (result.modelJson.toBase64() != encoded
        || !result.createdAtUtc.isValid() || !result.updatedAtUtc.isValid()
        || !validateNodeRuntimeArtifact(result))
        return fail(QStringLiteral("节点模型工件来源记录无效"), error);
    if (mode == ProjectPackageImportMode::BackupRestore)
        *artifact = std::move(result);
    else
        artifact->reset();
    return true;
}

} // namespace powercommscada::project
