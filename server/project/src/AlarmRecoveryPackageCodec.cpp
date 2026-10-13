#include "powercommscada/project/AlarmRecoveryPackageCodec.h"
#include <QJsonDocument>

namespace powercommscada::project {
PackageParticipantDescriptor AlarmRecoveryPackageCodec::descriptor() {
    return {QStringLiteral("alarm.recoveryRecords"),QStringLiteral("alarm"),SchemaVersion,
        {QStringLiteral("alarm.rules"),QStringLiteral("event.inputs")},{PackageCoverage::FullBackup}};
}
QByteArray AlarmRecoveryPackageCodec::encode(const alarm::AlarmRecoveryStoredRecord &record) {
    const auto encoded = alarm::encodeAlarmRecoveryRecord(record.record);
    if (!record.ordinal || encoded.isEmpty()) return {};
    return QJsonDocument(QJsonObject{{"recordType","alarmRecoveryRecord"},{"schemaVersion",1},
        {"ordinal",QString::number(record.ordinal)},{"record",QJsonDocument::fromJson(encoded).object()}}).toJson(QJsonDocument::Compact);
}
bool AlarmRecoveryPackageCodec::decode(QByteArrayView bytes, ProjectPackageImportMode mode,
    std::optional<alarm::AlarmRecoveryStoredRecord> *out, QString *error) {
    auto fail = [&] { if (error) *error = QStringLiteral("告警隔离恢复备份记录字段或证据无效"); return false; };
    if (!out || bytes.isEmpty() || bytes.size() > alarm::AlarmEventRecovery::MaximumRecordBytes + 1024) return fail();
    QJsonParseError parse; const auto document = QJsonDocument::fromJson(bytes.toByteArray(),&parse);
    const auto object = document.object();
    if (parse.error != QJsonParseError::NoError || !document.isObject() || object.size() != 4
        || object["recordType"] != "alarmRecoveryRecord" || object["schemaVersion"] != 1
        || !object["ordinal"].isString() || !object["record"].isObject()) return fail();
    alarm::AlarmRecoveryStoredRecord stored; bool numeric = false;
    const auto ordinal = object["ordinal"].toString(); stored.ordinal = ordinal.toULongLong(&numeric);
    if (!numeric || !stored.ordinal || QString::number(stored.ordinal) != ordinal
        || !alarm::decodeAlarmRecoveryRecord(QJsonDocument(object["record"].toObject()).toJson(QJsonDocument::Compact),&stored.record)) return fail();
    if (mode == ProjectPackageImportMode::BackupRestore) *out = std::move(stored); else out->reset();
    if (error) error->clear(); return true;
}
} // namespace powercommscada::project
