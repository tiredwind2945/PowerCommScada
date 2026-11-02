#include "powercommscada/project/EquipmentOperationPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString *error)
{
    if (error) *error = QStringLiteral("设备操作备份记录的类型、版本或内容无效");
    return false;
}
bool unsignedVersion(const QJsonValue &value, quint64 *result)
{
    bool ok = false;
    const auto text = value.toString();
    *result = text.toULongLong(&ok);
    return ok && *result > 0 && text == QString::number(*result);
}
bool digest(const QJsonValue &value, QByteArray *result)
{
    const auto text = value.toString();
    *result = QByteArray::fromHex(text.toLatin1());
    return result->size() == 32 && QString::fromLatin1(result->toHex()) == text;
}
}

PackageParticipantDescriptor EquipmentOperationPackageCodec::descriptor()
{
    return {QStringLiteral("equipment.operations"), QStringLiteral("equipment"), SchemaVersion,
        {QStringLiteral("equipment.directory"), QStringLiteral("identity.accounts")},
        {PackageCoverage::FullBackup}};
}

QByteArray EquipmentOperationPackageCodec::encode(const equipment::EquipmentOperationRecord &record)
{
    if (!equipment::validateEquipmentOperationRecord(record)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("equipmentOperation")},
        {QStringLiteral("schemaVersion"), int(SchemaVersion)},
        {QStringLiteral("projectId"), record.projectId},
        {QStringLiteral("revisionId"), record.revisionId},
        {QStringLiteral("operationId"), record.operationId},
        {QStringLiteral("actorUserId"), record.actorUserId},
        {QStringLiteral("requestSha256"), QString::fromLatin1(record.requestSha256.toHex())},
        {QStringLiteral("contentSha256"), QString::fromLatin1(record.contentSha256.toHex())},
        {QStringLiteral("directoryRowVersion"), QString::number(record.directoryRowVersion)},
        {QStringLiteral("revisionRowVersion"), QString::number(record.revisionRowVersion)},
        {QStringLiteral("createdAt"), record.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)},
    }).toJson(QJsonDocument::Compact);
}

bool EquipmentOperationPackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,
    std::optional<equipment::EquipmentOperationRecord> *record, QString *error)
{
    if (!record || payload.isEmpty() || payload.size() > 4096) return fail(error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return fail(error);
    const auto object = document.object();
    const QSet<QString> fields{QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"), QStringLiteral("operationId"),
        QStringLiteral("actorUserId"), QStringLiteral("requestSha256"), QStringLiteral("contentSha256"),
        QStringLiteral("directoryRowVersion"), QStringLiteral("revisionRowVersion"), QStringLiteral("createdAt")};
    if (object.size() != fields.size() || object.value("recordType") != QStringLiteral("equipmentOperation")
        || object.value("schemaVersion") != int(SchemaVersion)) return fail(error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!fields.contains(it.key())) return fail(error);
    equipment::EquipmentOperationRecord result;
    result.projectId = object.value("projectId").toString();
    result.revisionId = object.value("revisionId").toString();
    result.operationId = object.value("operationId").toString();
    result.actorUserId = object.value("actorUserId").toString();
    result.createdAtUtc = QDateTime::fromString(object.value("createdAt").toString(), Qt::ISODateWithMs);
    if (!unsignedVersion(object.value("directoryRowVersion"), &result.directoryRowVersion)
        || !unsignedVersion(object.value("revisionRowVersion"), &result.revisionRowVersion)
        || !digest(object.value("requestSha256"), &result.requestSha256)
        || !digest(object.value("contentSha256"), &result.contentSha256)
        || !result.createdAtUtc.isValid()
        || result.createdAtUtc.toUTC().toString(Qt::ISODateWithMs) != object.value("createdAt").toString()
        || !equipment::validateEquipmentOperationRecord(result, error)) return fail(error);
    if (mode == ProjectPackageImportMode::BackupRestore) *record = std::move(result);
    else record->reset();
    if (error) error->clear();
    return true;
}
}  // namespace powercommscada::project
