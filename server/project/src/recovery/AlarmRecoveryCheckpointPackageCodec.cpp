#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include <QJsonDocument>
namespace powercommscada::project {
PackageParticipantDescriptor AlarmRecoveryCheckpointPackageCodec::descriptor() {
    return {QStringLiteral("alarm.recoveryCheckpoints"),QStringLiteral("alarm"),SchemaVersion,
        {QStringLiteral("alarm.recoveryAnchors"),QStringLiteral("alarm.rules"),QStringLiteral("project.logicalPoints")},{PackageCoverage::FullBackup}};
}
QByteArray AlarmRecoveryCheckpointPackageCodec::encode(const alarm::AlarmRecoveryCheckpointRecord &record) {
    const auto bytes=alarm::encodeAlarmRecoveryCheckpointRecord(record);if(bytes.isEmpty())return {};
    return QJsonDocument(QJsonObject{{"recordType","alarmRecoveryCheckpoint"},{"schemaVersion",record.anchor.catalogDigest.isEmpty()?1:2},
        {"record",QJsonDocument::fromJson(bytes).object()}}).toJson(QJsonDocument::Compact);
}
bool AlarmRecoveryCheckpointPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,
    std::optional<alarm::AlarmRecoveryCheckpointRecord> *out,QString *error) {
    const auto fail=[&]{if(error)*error=QStringLiteral("告警恢复检查点备份记录字段、版本或内容无效");return false;};
    if(!out||bytes.isEmpty()||bytes.size()>alarm::MaximumAlarmRecoveryCheckpointBytes+1024)return fail();
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes.toByteArray(),&parse);const auto object=document.object();
    alarm::AlarmRecoveryCheckpointRecord record;
    if(parse.error!=QJsonParseError::NoError||!document.isObject()||object.size()!=3||object["recordType"]!="alarmRecoveryCheckpoint"
        ||object["schemaVersion"]!=QJsonValue(object["record"].toObject()["schemaVersion"])||!object["record"].isObject()
        ||!alarm::decodeAlarmRecoveryCheckpointRecord(QJsonDocument(object["record"].toObject()).toJson(QJsonDocument::Compact),&record))return fail();
    // The wrapper grants only historical evidence qualification. Preserve the
    // exact pending/ACK bytes; no live restore or current-state installation.
    if(mode==ProjectPackageImportMode::BackupRestore)*out=std::move(record);else out->reset();
    if(error)error->clear();return true;
}
} // namespace powercommscada::project
