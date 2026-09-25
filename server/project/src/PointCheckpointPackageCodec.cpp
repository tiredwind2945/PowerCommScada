#include "powercommscada/project/PointCheckpointPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <utility>

namespace powercommscada::project {
namespace {
bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}
}

PackageParticipantDescriptor PointCheckpointPackageCodec::descriptor()
{
    return {QStringLiteral("realtime.pointCheckpoints"),
            QStringLiteral("realtime"), SchemaVersion,
            {QStringLiteral("project.metadata")},
            {PackageCoverage::FullBackup}};
}

QByteArray PointCheckpointPackageCodec::encode(
    const realtime::PointCheckpoint &checkpoint)
{
    if (!realtime::validatePointCheckpoint(checkpoint)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("pointCheckpoint")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("projectId"), checkpoint.projectId},
        {QStringLiteral("nodeId"), checkpoint.nodeId},
        {QStringLiteral("configRevision"), checkpoint.configRevision},
        {QStringLiteral("checkpointId"), checkpoint.checkpointId},
        {QStringLiteral("nextSequence"), QString::number(checkpoint.nextSequence)},
        {QStringLiteral("snapshotBase64"), QString::fromLatin1(
            checkpoint.encodedSnapshot.toBase64())},
    }).toJson(QJsonDocument::Compact);
}

bool PointCheckpointPackageCodec::decode(
    QByteArrayView payload, ProjectPackageImportMode mode,
    std::optional<realtime::PointCheckpoint> *checkpoint, QString *error)
{
    if (!checkpoint || payload.isEmpty() || payload.size() > 90 * 1024 * 1024)
        return fail(u"检查点包记录大小或输出无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"检查点包记录不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("nodeId"),
        QStringLiteral("configRevision"), QStringLiteral("checkpointId"),
        QStringLiteral("nextSequence"), QStringLiteral("snapshotBase64")};
    if (object.size() != keys.size()
        || object.value(QStringLiteral("recordType")) != QStringLiteral("pointCheckpoint")
        || object.value(QStringLiteral("schemaVersion")).toInt(-1)
               != static_cast<int>(SchemaVersion))
        return fail(u"检查点包记录字段或版本无效", error);
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key()) || (it.key() != QStringLiteral("schemaVersion")
            && !it.value().isString()))
            return fail(u"检查点包记录字段类型无效", error);
    realtime::PointCheckpoint result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.nodeId = object.value(QStringLiteral("nodeId")).toString();
    result.configRevision = object.value(QStringLiteral("configRevision")).toString();
    result.checkpointId = object.value(QStringLiteral("checkpointId")).toString();
    bool numeric = false;
    result.nextSequence = object.value(QStringLiteral("nextSequence"))
        .toString().toULongLong(&numeric);
    const QByteArray encoded = object.value(QStringLiteral("snapshotBase64"))
        .toString().toLatin1();
    result.encodedSnapshot = QByteArray::fromBase64(encoded,
        QByteArray::AbortOnBase64DecodingErrors);
    if (!numeric || result.encodedSnapshot.toBase64() != encoded
        || !realtime::validatePointCheckpoint(result))
        return fail(u"检查点包记录内容无效", error);
    if (mode == ProjectPackageImportMode::BackupRestore)
        *checkpoint = std::move(result);
    else checkpoint->reset();
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::project
