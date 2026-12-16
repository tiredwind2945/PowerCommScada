#include "powercommscada/project/ControlPackageCodec.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSet>
#include <powercomm/controlwire/ProtocolRecovery.h>

namespace powercommscada::project {
namespace {
bool fail(QString *error) { if (error) *error = QStringLiteral("控制工程包记录无效或身份重写缺失"); return false; }
QByteArray canonical(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QByteArray digest(const QJsonObject &object) { return QCryptographicHash::hash(canonical(object),QCryptographicHash::Sha256).toHex(); }
bool fields(const QJsonObject &object, const QSet<QString> &allowed) {
    if (object.size() != allowed.size()) return false;
    for (auto it = object.begin(); it != object.end(); ++it) if (!allowed.contains(it.key())) return false;
    return true;
}
bool envelope(QByteArrayView payload, QStringView type, qsizetype limit, QJsonObject *out) {
    if (payload.isEmpty() || payload.size() > limit) return false;
    QJsonParseError error; const auto document = QJsonDocument::fromJson(payload.toByteArray(),&error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return false;
    const auto object = document.object();
    if (!fields(object,{"recordType","schemaVersion","contentSha256","record"})
        || object["recordType"].toString() != type || object["schemaVersion"] != QJsonValue(1)
        || !object["record"].isObject() || !object["contentSha256"].isString()
        || object["contentSha256"].toString().toLatin1() != digest(object["record"].toObject())) return false;
    *out = object["record"].toObject(); return true;
}
QByteArray encodeEnvelope(QStringView type,const QJsonObject &record) {
    return canonical({{"recordType",type.toString()},{"schemaVersion",1},
        {"contentSha256",QString::fromLatin1(digest(record))},{"record",record}});
}
bool rewrite(const ReferenceRewriteMap &rewrites, QStringView type, QString *value) {
    const auto replaced = rewrites.rewrite(type,*value);
    if (!control::isControlIdentifier(replaced)) return false;
    *value = replaced; return true;
}
bool validOperation(const ControlTargetOperationRecord &record) {
    return control::isControlIdentifier(record.projectId) && control::isControlIdentifier(record.operationId)
        && control::isControlIdentifier(record.actorId) && record.requestSha256.size() == 64
        && QByteArray::fromHex(record.requestSha256).toHex() == record.requestSha256
        && (record.patchResult ? (record.patchResult->projectId==record.projectId&&record.patchResult->operationId==record.operationId
            &&control::validateControlConfigurationReceipt(*record.patchResult)&&record.result.projectId.isEmpty())
            : (record.result.projectId==record.projectId&&record.result.rowVersion&&record.result.revisionRowVersion&&control::validateControlTargetSet(record.result))) && record.createdAtUtc.isValid() && record.createdAtUtc.timeSpec() == Qt::UTC;
}
bool validRecovery(const control::ControlRecoveryRecord &record){
    if(!control::validateControlRecoveryRecord(record))return false;
    if(record.kind!="execution")return true;
    if(record.payload["legacyCorrelated"]==QJsonValue(true)){
        const auto journal=record.payload["journal"].toObject();const auto old=PowerComm::ControlWire::journalRecordExecution(journal);
        control::ControlCommand command;
        return PowerComm::ControlWire::validJournalRecord(journal)&&old&&old->projectId==record.projectId&&old->commandId==record.commandId
            &&record.payload["executionSha256"]==QString::fromLatin1(old->digest().toHex())
            &&control::decodeControlCommand(canonical(old->command),&command);
    }
    const auto request=record.payload["request"].toObject();
    control::ControlCommand command;
    return PowerComm::ControlWire::requestExecution(request,false,true).has_value()
        &&request["executionSha256"]==record.payload["executionSha256"]
        &&control::decodeControlCommand(canonical(request["command"].toObject()),&command);
}
} // namespace
QString ControlTargetOperationRecord::revisionId() const { return patchResult?patchResult->revisionId:result.revisionId; }
QJsonObject ControlTargetOperationRecord::resultJson() const {
    return patchResult?control::controlConfigurationReceiptToJson(*patchResult):control::controlTargetSetToJson(result);
}
bool ControlTargetOperationRecord::decodeResult(QByteArrayView bytes) {
    if(bytes.size()>control::MaximumDeviceOperationBytes)return false;
    const auto object=QJsonDocument::fromJson(bytes.toByteArray()).object();
    if(object.contains("recordType")){
        control::ControlConfigurationReceipt receipt;
        if(!control::decodeControlConfigurationReceipt(object,&receipt)||receipt.projectId!=projectId||receipt.operationId!=operationId)return false;
        result={};patchResult=std::move(receipt);return true;
    }
    control::ControlTargetSet set;if(!control::decodeControlTargetSet(bytes,&set)||set.projectId!=projectId)return false;
    patchResult.reset();result=std::move(set);return true;
}
PackageParticipantDescriptor ControlTargetPackageCodec::descriptor() {
    return {QStringLiteral("control.targets"),QStringLiteral("control"),SchemaVersion,
        {QStringLiteral("project.revisions"),QStringLiteral("project.logicalPoints"),QStringLiteral("project.channels"),QStringLiteral("equipment.directory"),QStringLiteral("identity.systemSubjects"),QStringLiteral("alarm.rules")},
        {PackageCoverage::FullProject,PackageCoverage::FullBackup}};
}
QByteArray ControlTargetPackageCodec::encode(const control::ControlTargetSet &set,PackageCoverage coverage) {
    if (coverage == PackageCoverage::SanitizedTemplate || !set.rowVersion || !set.revisionRowVersion
        || !control::validateControlTargetSet(set)) return {};
    return encodeEnvelope(u"controlTargets",control::controlTargetSetToJson(set));
}
bool ControlTargetPackageCodec::decode(QByteArrayView payload,ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites,control::ControlTargetSet *set,QString *error) {
    QJsonObject record; control::ControlTargetSet result;
    if (!set || !envelope(payload,u"controlTargets",control::MaximumDeviceOperationBytes+1024,&record)
        || !control::decodeControlTargetSet(canonical(record),&result) || !result.rowVersion || !result.revisionRowVersion) return fail(error);
    if (mode == ProjectPackageImportMode::Clone) {
        if (!rewrite(rewrites,u"project",&result.projectId) || !rewrite(rewrites,u"projectRevision",&result.revisionId)) return fail(error);
        for (auto &target : result.targets) {
            if (!rewrite(rewrites,u"controlTarget",&target.targetId) || (!target.pointId.isEmpty()&&!rewrite(rewrites,u"logicalPoint",&target.pointId))
                || (!target.targetBindingId.isEmpty()&&!rewrite(rewrites,u"sourceBinding",&target.targetBindingId))
                || (!target.equipmentId.isEmpty() && !rewrite(rewrites,u"equipment",&target.equipmentId))) return fail(error);
            for(auto &condition:target.permissives)
                if(!rewrite(rewrites,u"logicalPoint",&condition.pointId)||!rewrite(rewrites,u"sourceBinding",&condition.bindingId))return fail(error);
            if(target.feedback&&(!rewrite(rewrites,u"logicalPoint",&target.feedback->pointId)||!rewrite(rewrites,u"sourceBinding",&target.feedback->bindingId)))return fail(error);
            if(target.protocolControl&&!rewrite(rewrites,u"channel",&target.protocolControl->channelId))return fail(error);
            target.configRevision = result.revisionId;
        }
        for(auto &scene:result.scenes){
            for(auto &step:scene.steps)if(!rewrite(rewrites,u"controlTarget",&step.targetId))return fail(error);
            if(scene.trigger){auto &t=*scene.trigger;
                if(!rewrite(rewrites,u"systemSubject",&t.systemId)||!rewrite(rewrites,u"logicalPoint",&t.pointId)||!rewrite(rewrites,u"sourceBinding",&t.bindingId)
                   ||(!t.ruleId.isEmpty()&&!rewrite(rewrites,u"alarmRule",&t.ruleId)))return fail(error);}
        }
    }
    if (mode != ProjectPackageImportMode::BackupRestore) {
        result.rowVersion = result.revisionRowVersion = 1;
        for (auto &target : result.targets) { target.enabled = false; target.nodeId.clear();
            if(target.operation)for(auto &permit:target.permissives)permit.nodeId.clear(); }
        for (auto &scene : result.scenes) {scene.enabled = false;if(scene.trigger)scene.trigger->nodeId.clear();}
    }
    if (!control::validateControlTargetSet(result)) return fail(error);
    *set = std::move(result); if (error) error->clear(); return true;
}
PackageParticipantDescriptor ControlCommandPackageCodec::descriptor() {
    return {QStringLiteral("control.commands"),QStringLiteral("control"),SchemaVersion,
        {QStringLiteral("control.targets"),QStringLiteral("identity.accounts")},{PackageCoverage::FullBackup}};
}
QByteArray ControlCommandPackageCodec::encode(const control::ControlCommand &command) {
    if (!control::validateControlCommand(command)) return {};
    return encodeEnvelope(u"controlCommand",control::controlCommandToJson(command));
}
bool ControlCommandPackageCodec::decode(QByteArrayView payload,ProjectPackageImportMode mode,
    std::optional<control::ControlCommand> *command,QString *error) {
    QJsonObject record; control::ControlCommand result;
    if (!command || !envelope(payload,u"controlCommand",control::MaximumControlCommandBytes+1024,&record)
        || !control::decodeControlCommand(canonical(record),&result)) return fail(error);
    // Preserve original status, identity, parameters and approval evidence. An
    // archived row is excluded from dispatch, reconciliation and pending capacity.
    if (mode == ProjectPackageImportMode::BackupRestore) { result.archived = true; *command = std::move(result); }
    else command->reset();
    if (error) error->clear(); return true;
}
PackageParticipantDescriptor ControlTargetOperationPackageCodec::descriptor() {
    return {QStringLiteral("control.targetOperations"),QStringLiteral("control"),SchemaVersion,
        {QStringLiteral("control.targets"),QStringLiteral("identity.accounts")},{PackageCoverage::FullBackup}};
}
PackageParticipantDescriptor ControlRecoveryPackageCodec::descriptor(){
    return {QStringLiteral("control.recovery"),QStringLiteral("control"),SchemaVersion,
        {QStringLiteral("control.commands"),QStringLiteral("identity.accounts")},{PackageCoverage::FullBackup},36};
}
QByteArray ControlRecoveryPackageCodec::encode(const control::ControlRecoveryRecord &record){
    if(!validRecovery(record))return {};
    return encodeEnvelope(u"controlRecovery",control::controlRecoveryRecordToJson(record));
}
bool ControlRecoveryPackageCodec::decode(QByteArrayView payload,ProjectPackageImportMode mode,
    std::optional<control::ControlRecoveryRecord> *record,QString *error){
    QJsonObject value;control::ControlRecoveryRecord result;
    if(!record||!envelope(payload,u"controlRecovery",control::MaximumControlRecoveryBytes+4096,&value)
        ||!control::decodeControlRecoveryRecord(value,&result)||!validRecovery(result))return fail(error);
    if(mode==ProjectPackageImportMode::BackupRestore){result.archived=true;result.occupied=false;*record=std::move(result);}
    else record->reset();
    if(error)error->clear();return true;
}
QByteArray ControlTargetOperationPackageCodec::encode(const ControlTargetOperationRecord &operation) {
    if (!validOperation(operation)) return {};
    return encodeEnvelope(u"controlTargetOperation",{{"projectId",operation.projectId},{"operationId",operation.operationId},
        {"actorId",operation.actorId},{"requestSha256",QString::fromLatin1(operation.requestSha256)},
        {"createdAt",operation.createdAtUtc.toString(Qt::ISODateWithMs)},{"result",operation.resultJson()}});
}
bool ControlTargetOperationPackageCodec::decode(QByteArrayView payload,ProjectPackageImportMode mode,
    std::optional<ControlTargetOperationRecord> *operation,QString *error) {
    QJsonObject record; ControlTargetOperationRecord result;
    if (!operation || !envelope(payload,u"controlTargetOperation",control::MaximumDeviceOperationBytes+2048,&record)
        || !fields(record,{"projectId","operationId","actorId","requestSha256","createdAt","result"})
        || !record["result"].isObject()) return fail(error);
    result.projectId=record["projectId"].toString(); result.operationId=record["operationId"].toString();
    result.actorId=record["actorId"].toString();result.requestSha256=record["requestSha256"].toString().toLatin1();
    result.createdAtUtc=QDateTime::fromString(record["createdAt"].toString(),Qt::ISODateWithMs);
    if (!result.decodeResult(canonical(record["result"].toObject()))
        || !validOperation(result) || result.createdAtUtc.toString(Qt::ISODateWithMs)!=record["createdAt"].toString()) return fail(error);
    if (mode == ProjectPackageImportMode::BackupRestore) *operation=std::move(result); else operation->reset();
    if (error) error->clear(); return true;
}
} // namespace powercommscada::project
