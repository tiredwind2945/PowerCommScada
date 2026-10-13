#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include <QJsonDocument>
namespace powercommscada::project {
PackageParticipantDescriptor AlarmRecoveryAnchorPackageCodec::descriptor() {
    return {QStringLiteral("alarm.recoveryAnchors"),QStringLiteral("alarm"),SchemaVersion,
        {QStringLiteral("alarm.rules"),QStringLiteral("project.logicalPoints"),QStringLiteral("event.inputs")},{PackageCoverage::FullBackup}};
}
QByteArray AlarmRecoveryAnchorPackageCodec::encode(const alarm::AlarmRecoveryAnchorRecord &record) {
    const auto bytes=alarm::encodeAlarmRecoveryAnchorRecord(record); if(bytes.isEmpty() || !record.ordinal) return {};
    return QJsonDocument(QJsonObject{{"recordType","alarmRecoveryAnchor"},{"schemaVersion",1},
        {"record",QJsonDocument::fromJson(bytes).object()}}).toJson(QJsonDocument::Compact);
}
bool AlarmRecoveryAnchorPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,
    std::optional<alarm::AlarmRecoveryAnchorRecord> *out,QString *error) {
    const auto fail=[&]{if(error)*error=QStringLiteral("告警恢复边界备份记录字段、版本或内容无效");return false;};
    if(!out || bytes.isEmpty() || bytes.size()>alarm::MaximumAlarmAnchorRecordBytes+1024) return fail();
    QJsonParseError parse; const auto d=QJsonDocument::fromJson(bytes.toByteArray(),&parse); const auto o=d.object(); alarm::AlarmRecoveryAnchorRecord record;
    if(parse.error!=QJsonParseError::NoError || !d.isObject() || o.size()!=3 || o["recordType"]!="alarmRecoveryAnchor"
        || o["schemaVersion"]!=1 || !o["record"].isObject()
        || !alarm::decodeAlarmRecoveryAnchorRecord(QJsonDocument(o["record"].toObject()).toJson(QJsonDocument::Compact),&record)
        || !record.ordinal) return fail();
    if(mode==ProjectPackageImportMode::BackupRestore) *out=std::move(record); else out->reset();
    if(error)error->clear(); return true;
}
} // namespace powercommscada::project
