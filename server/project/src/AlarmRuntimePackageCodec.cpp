#include "powercommscada/project/AlarmRuntimePackageCodec.h"

#include <QJsonDocument>

namespace powercommscada::project {
namespace {
QByteArray wrap(QStringView type, const QByteArray &record)
{
    if (record.isEmpty()) return {};
    return QJsonDocument(QJsonObject{{"recordType", type.toString()}, {"schemaVersion", 1},
        {"record", QJsonDocument::fromJson(record).object()}}).toJson(QJsonDocument::Compact);
}
bool unwrap(QByteArrayView bytes, QStringView type, QByteArray *record)
{
    if (bytes.isEmpty() || bytes.size() > alarm::MaximumAlarmTransitionBytes + 1024) return false;
    QJsonParseError parse; const auto document = QJsonDocument::fromJson(bytes.toByteArray(), &parse);
    const auto object = document.object();
    if (parse.error != QJsonParseError::NoError || !document.isObject() || object.size() != 3
        || object["recordType"] != type.toString() || object["schemaVersion"] != 1 || !object["record"].isObject()) return false;
    *record = QJsonDocument(object["record"].toObject()).toJson(QJsonDocument::Compact); return true;
}
bool fail(QString *error)
{
    if (error) *error = QStringLiteral("告警运行备份记录字段、版本或内容无效"); return false;
}
}
PackageParticipantDescriptor AlarmRuntimePackageCodec::stateDescriptor()
{
    return {QStringLiteral("alarm.runtimeStates"), QStringLiteral("alarm"), SchemaVersion,
        {QStringLiteral("alarm.rules")}, {PackageCoverage::FullBackup}};
}
PackageParticipantDescriptor AlarmRuntimePackageCodec::transitionDescriptor()
{
    return {QStringLiteral("alarm.transitions"), QStringLiteral("alarm"), SchemaVersion,
        {QStringLiteral("alarm.rules")}, {PackageCoverage::FullBackup}};
}
QByteArray AlarmRuntimePackageCodec::encodeState(const alarm::AlarmRuntimeRecord &record)
{
    return wrap(u"alarmRuntimeState", alarm::encodeAlarmRuntimeRecord(record));
}
bool AlarmRuntimePackageCodec::decodeState(QByteArrayView bytes, ProjectPackageImportMode mode,
    std::optional<alarm::AlarmRuntimeRecord> *out, QString *error)
{
    QByteArray payload; alarm::AlarmRuntimeRecord record;
    if (!out || !unwrap(bytes, u"alarmRuntimeState", &payload) || !alarm::decodeAlarmRuntimeRecord(payload, &record)) return fail(error);
    if (mode == ProjectPackageImportMode::BackupRestore) *out = std::move(record); else out->reset();
    if (error) error->clear(); return true;
}
QByteArray AlarmRuntimePackageCodec::encodeTransition(const alarm::AlarmTransitionRecord &record)
{
    if (!record.ordinal) return {};
    return wrap(u"alarmTransition", alarm::encodeAlarmTransitionRecord(record));
}
bool AlarmRuntimePackageCodec::decodeTransition(QByteArrayView bytes, ProjectPackageImportMode mode,
    std::optional<alarm::AlarmTransitionRecord> *out, QString *error)
{
    QByteArray payload; alarm::AlarmTransitionRecord record;
    if (!out || !unwrap(bytes, u"alarmTransition", &payload) || !alarm::decodeAlarmTransitionRecord(payload, &record)
        || !record.ordinal) return fail(error);
    if (mode == ProjectPackageImportMode::BackupRestore) *out = std::move(record); else out->reset();
    if (error) error->clear(); return true;
}
} // namespace powercommscada::project
