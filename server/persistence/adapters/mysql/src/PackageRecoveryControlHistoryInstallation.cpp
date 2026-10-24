#include "PackageRecoveryControlHistoryInstallationPrivate.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
using namespace project;
struct Failure { DbError error; };
void need(bool ok,const char *code,DbErrorCode kind=DbErrorCode::InvalidData){
    if(!ok)throw Failure{{kind,QStringLiteral("恢复控制历史写入验证未完成"),QString::fromLatin1(code),false}};
}
QSqlQuery query(QSqlDatabase &db,const char *sql,const QVariantList &args,const char *code){
    QSqlQuery q(db);const bool ready=q.prepare(QString::fromLatin1(sql));for(const auto &arg:args)q.addBindValue(arg);
    if(ready&&q.exec())return q;
    const auto n=q.lastError().nativeErrorCode();
    need(false,code,n==u"1062"?DbErrorCode::Conflict:n==u"1142"||n==u"1143"||n==u"1044"?DbErrorCode::PermissionDenied:
        n==u"1205"||n==u"1213"?DbErrorCode::Timeout:DbErrorCode::Unavailable);return q;
}
QString key(const QJsonArray &parts){return QString::fromUtf8(QJsonDocument(parts).toJson(QJsonDocument::Compact));}
QDateTime utc(QVariant value){auto t=value.toDateTime();t.setTimeZone(QTimeZone::UTC);return t;}
template<class Records> void checkDataset(const Records &records,QStringView participant,const PackageRecoveryPlan &plan){
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for(const auto &r:records){hash.addData(r.authenticatedEnvelope);hash.addData(QByteArrayView("\n",1));}
    const PackageRecoveryDecision *decision=nullptr;
    for(const auto &d:plan.decisions)if(d.participantId==participant){need(!decision,"RECOVERY_CONTROL_HISTORY_DECISION_MISMATCH");decision=&d;}
    if(!decision&&records.isEmpty())return;
    need(!records.isEmpty()&&decision&&decision->key==PackageRecoveryEntityKey{"archive_dataset",{},{},"archive",participant.toString()}
        &&decision->classification==PackageRecoveryDecisionClass::ArchiveOnly
        &&decision->action==PackageRecoveryDecisionAction::ArchiveInSourceNamespace
        &&decision->sourceSha256==hash.result().toHex(),"RECOVERY_CONTROL_HISTORY_DECISION_MISMATCH");
}
std::optional<control::ControlCommand> readCommand(QSqlDatabase &db,const control::ControlCommand &source){
    auto q=query(db,"SELECT project_id,command_id,actor_id,node_id,target_binding_id,idempotency_key,request_sha256,row_version,command_status,deadline_at,updated_at,archived,command_json FROM control_commands WHERE project_id=? AND (command_id=? OR (actor_id=? AND idempotency_key=?))",
        {source.projectId,source.commandId,source.actor.actorId,source.idempotencyKey},"RECOVERY_CONTROL_COMMAND_READ_FAILED");
    std::optional<control::ControlCommand> result;
    while(q.next()){
        control::ControlCommand value;
        need(control::decodeControlCommand(q.value(12).toByteArray(),&value)&&value.projectId==q.value(0).toString()
            &&value.commandId==q.value(1).toString()&&value.actor.actorId==q.value(2).toString()&&value.target.nodeId==q.value(3).toString()
            &&value.target.targetBindingId==q.value(4).toString()&&value.idempotencyKey==q.value(5).toString()
            &&value.requestSha256==q.value(6).toByteArray()&&value.rowVersion==q.value(7).toULongLong()
            &&control::controlStatusName(value.status)==q.value(8).toString()&&value.deadlineUtc==utc(q.value(9))
            &&value.updatedAtUtc==utc(q.value(10))&&(q.value(11).toInt()==0||q.value(11).toInt()==1)
            &&value.archived==q.value(11).toBool(),"RECOVERY_CONTROL_COMMAND_ROW_INVALID");
        need(!result&&value.commandId==source.commandId&&value.actor.actorId==source.actor.actorId
            &&value.idempotencyKey==source.idempotencyKey,"RECOVERY_CONTROL_COMMAND_KEY_CONFLICT",DbErrorCode::Conflict);
        result=std::move(value);
    }
    need(!q.lastError().isValid(),"RECOVERY_CONTROL_COMMAND_READ_FAILED",DbErrorCode::Unavailable);return result;
}
QByteArray readOperation(QSqlDatabase &db,const ControlTargetOperationRecord &source){
    auto q=query(db,"SELECT project_id,operation_id,revision_id,actor_id,request_sha256,result_json,created_at FROM project_control_operations WHERE project_id=? AND operation_id=?",
        {source.projectId,source.operationId},"RECOVERY_CONTROL_OPERATION_READ_FAILED");QByteArray result;
    if(q.next()){
        ControlTargetOperationRecord value;value.projectId=q.value(0).toString();value.operationId=q.value(1).toString();
        value.actorId=q.value(3).toString();value.requestSha256=q.value(4).toByteArray();value.createdAtUtc=utc(q.value(6));
        need(control::decodeControlTargetSet(q.value(5).toByteArray(),&value.result)&&value.result.projectId==value.projectId
            &&value.result.revisionId==q.value(2).toString(),"RECOVERY_CONTROL_OPERATION_ROW_INVALID");
        result=ControlTargetOperationPackageCodec::encode(value);
        need(!result.isEmpty()&&!q.next(),"RECOVERY_CONTROL_OPERATION_ROW_INVALID");
    }
    need(!q.lastError().isValid(),"RECOVERY_CONTROL_OPERATION_READ_FAILED",DbErrorCode::Unavailable);return result;
}
std::optional<control::ControlRecoveryRecord> readRecoveryArchive(QSqlDatabase &db,const control::ControlRecoveryRecord &source){
    auto q=query(db,"SELECT project_id,record_kind,record_id,command_id,row_version,archived,occupied,resource_key,record_json FROM control_recovery_records WHERE project_id=? AND record_kind=? AND record_id=?",
        {source.projectId,source.kind,source.recordId},"RECOVERY_CONTROL_RECOVERY_READ_FAILED");std::optional<control::ControlRecoveryRecord> result;
    if(q.next()){
        control::ControlRecoveryRecord value;
        need(control::decodeControlRecoveryRecord(QJsonDocument::fromJson(q.value(8).toByteArray()).object(),&value)
            &&value.projectId==q.value(0).toString()&&value.kind==q.value(1).toString()&&value.recordId==q.value(2).toString()
            &&value.commandId==q.value(3).toString()&&value.rowVersion==q.value(4).toULongLong()
            &&(q.value(5).toInt()==0||q.value(5).toInt()==1)&&(q.value(6).toInt()==0||q.value(6).toInt()==1)
            &&value.archived==q.value(5).toBool()&&value.occupied==q.value(6).toBool()&&value.resourceKey==q.value(7).toString()
            &&!ControlRecoveryPackageCodec::encode(value).isEmpty()&&!q.next(),"RECOVERY_CONTROL_RECOVERY_ROW_INVALID");
        result=std::move(value);
    }
    need(!q.lastError().isValid(),"RECOVERY_CONTROL_RECOVERY_READ_FAILED",DbErrorCode::Unavailable);return result;
}
}
DbResult<ControlHistoryInstallation> prepareControlHistoryInstallation(QSqlDatabase &db,const PackageRecoveryProjectRecords &records,
    const PackageRecoveryPlan &plan,const QSet<QString> &newProjects,ProjectInstallationRehearsal &report,const std::function<void()> &gate){
    using R=DbResult<ControlHistoryInstallation>;
    try{
        checkDataset(records.controlCommands,u"control.commands",plan);checkDataset(records.controlOperations,u"control.targetOperations",plan);checkDataset(records.controlRecovery,u"control.recovery",plan);
        QSet<QString> projects;for(const auto &r:records.projects)projects.insert(r.value.projectId);
        QMap<QString,QString> revisions;for(const auto &r:records.revisions)revisions.insert(r.value.revisionId,r.value.projectId);
        QSet<QString> commandIds,idempotencies,operationIds,recoveryIds;
        QMap<QString,const control::ControlCommand *> sourceCommands;
        // Check both source natural keys before any target read or INSERT.
        for(const auto &r:records.controlCommands){
            gate();std::optional<control::ControlCommand> decoded;
            need(ControlCommandPackageCodec::decode(r.authenticatedEnvelope,ProjectPackageImportMode::BackupRestore,&decoded)
                &&decoded&&r.value.archived&&control::encodeControlCommand(*decoded)==control::encodeControlCommand(r.value)
                &&projects.contains(r.value.projectId),"RECOVERY_CONTROL_COMMAND_SOURCE_INVALID");
            const auto id=key({r.value.projectId,r.value.commandId}),idem=key({r.value.projectId,r.value.actor.actorId,r.value.idempotencyKey});
            need(!commandIds.contains(id)&&!idempotencies.contains(idem),"RECOVERY_CONTROL_COMMAND_SOURCE_DUPLICATE");commandIds.insert(id);idempotencies.insert(idem);sourceCommands.insert(id,&r.value);
        }
        for(const auto &r:records.controlOperations){
            gate();std::optional<ControlTargetOperationRecord> decoded;
            need(ControlTargetOperationPackageCodec::decode(r.authenticatedEnvelope,ProjectPackageImportMode::BackupRestore,&decoded)
                &&decoded&&!ControlTargetOperationPackageCodec::encode(r.value).isEmpty()
                &&ControlTargetOperationPackageCodec::encode(*decoded)==ControlTargetOperationPackageCodec::encode(r.value)
                &&projects.contains(r.value.projectId)&&revisions.value(r.value.result.revisionId)==r.value.projectId,"RECOVERY_CONTROL_OPERATION_SOURCE_INVALID");
            const auto id=key({r.value.projectId,r.value.operationId});
            need(!operationIds.contains(id),"RECOVERY_CONTROL_OPERATION_SOURCE_DUPLICATE");operationIds.insert(id);
        }
        for(const auto &r:records.controlRecovery){
            gate();std::optional<control::ControlRecoveryRecord> decoded;
            const auto command=sourceCommands.value(key({r.value.projectId,r.value.commandId}),nullptr);
            need(ControlRecoveryPackageCodec::decode(r.authenticatedEnvelope,ProjectPackageImportMode::BackupRestore,&decoded)
                &&decoded&&r.value.archived&&!r.value.occupied&&command
                &&ControlRecoveryPackageCodec::encode(*decoded)==ControlRecoveryPackageCodec::encode(r.value)
                &&projects.contains(r.value.projectId),"RECOVERY_CONTROL_RECOVERY_SOURCE_INVALID");
            if(r.value.kind=="execution"){
                control::ControlCommand original;
                const auto payload=r.value.payload;const auto commandJson=payload["legacyCorrelated"].toBool()?payload["journal"].toObject()["command"].toObject()["command"].toObject():payload["request"].toObject()["command"].toObject();
                need(control::decodeControlCommand(QJsonDocument(commandJson).toJson(QJsonDocument::Compact),&original)
                    &&control::sameControlCommandIdentity(original,*command)&&original.executionGeneration==command->executionGeneration,
                    "RECOVERY_CONTROL_RECOVERY_COMMAND_MISMATCH");
            }
            const auto id=key({r.value.projectId,r.value.kind,r.value.recordId});
            need(!recoveryIds.contains(id),"RECOVERY_CONTROL_RECOVERY_SOURCE_DUPLICATE");recoveryIds.insert(id);
        }
        ControlHistoryInstallation prepared;
        for(const auto &r:records.controlOperations){
            gate();const auto existing=readOperation(db,r.value);gate();
            if(existing.isEmpty()){
                need(newProjects.contains(r.value.projectId),"RECOVERY_CONTROL_HISTORY_EXISTING_PROJECT_WRITE_FORBIDDEN",DbErrorCode::Conflict);prepared.operations.append(r.value);
            }else{
                need(existing==ControlTargetOperationPackageCodec::encode(r.value),"RECOVERY_CONTROL_OPERATION_CONFLICT",DbErrorCode::Conflict);
                ++report.keptControlOperations;++report.verifiedRows;
            }
        }
        for(const auto &r:records.controlCommands){
            gate();const auto existing=readCommand(db,r.value);gate();
            if(!existing){
                need(newProjects.contains(r.value.projectId),"RECOVERY_CONTROL_HISTORY_EXISTING_PROJECT_WRITE_FORBIDDEN",DbErrorCode::Conflict);prepared.commands.append(r.value);
            }else{
                need(existing->archived&&control::encodeControlCommand(*existing)==control::encodeControlCommand(r.value),"RECOVERY_CONTROL_COMMAND_CONFLICT",DbErrorCode::Conflict);
                ++report.keptControlCommands;++report.verifiedRows;
            }
        }
        for(const auto &r:records.controlRecovery){
            gate();const auto existing=readRecoveryArchive(db,r.value);gate();
            if(!existing){need(newProjects.contains(r.value.projectId),"RECOVERY_CONTROL_HISTORY_EXISTING_PROJECT_WRITE_FORBIDDEN",DbErrorCode::Conflict);prepared.recovery.append(r.value);}
            else{
                need(existing->archived&&!existing->occupied&&ControlRecoveryPackageCodec::encode(*existing)==ControlRecoveryPackageCodec::encode(r.value),"RECOVERY_CONTROL_RECOVERY_CONFLICT",DbErrorCode::Conflict);
                ++report.keptControlRecovery;++report.verifiedRows;
            }
        }
        return R::success(std::move(prepared));
    }catch(const Failure &f){return R::failure(f.error);}
}
DbResult<void> writeControlHistoryInstallation(QSqlDatabase &db,const ControlHistoryInstallation &prepared,
    ProjectInstallationRehearsal &report,const std::function<void()> &gate,const std::function<void()> &progress){
    using R=DbResult<void>;
    try{
        for(const auto &v:prepared.operations){
            gate();auto q=query(db,"INSERT INTO project_control_operations(project_id,operation_id,revision_id,actor_id,request_sha256,result_json,created_at) VALUES(?,?,?,?,?,?,?)",
                {v.projectId,v.operationId,v.result.revisionId,v.actorId,v.requestSha256,QString::fromUtf8(control::encodeControlTargetSet(v.result)),v.createdAtUtc},"RECOVERY_CONTROL_OPERATION_WRITE_FAILED");
            need(q.numRowsAffected()==1,"RECOVERY_CONTROL_OPERATION_WRITE_COUNT");q.finish();gate();
            need(readOperation(db,v)==ControlTargetOperationPackageCodec::encode(v),"RECOVERY_CONTROL_OPERATION_READBACK_MISMATCH");
            ++report.insertedControlOperations;++report.verifiedRows;progress();
        }
        for(const auto &v:prepared.commands){
            gate();need(v.archived,"RECOVERY_CONTROL_COMMAND_NOT_ARCHIVED");
            auto q=query(db,"INSERT INTO control_commands(project_id,command_id,actor_id,node_id,target_binding_id,idempotency_key,request_sha256,row_version,command_status,deadline_at,updated_at,archived,command_json) VALUES(?,?,?,?,?,?,?,?,?,?,?,TRUE,?)",
                {v.projectId,v.commandId,v.actor.actorId,v.target.nodeId,v.target.targetBindingId,v.idempotencyKey,v.requestSha256,QVariant::fromValue(v.rowVersion),
                    control::controlStatusName(v.status),v.deadlineUtc,v.updatedAtUtc,QString::fromUtf8(control::encodeControlCommand(v))},"RECOVERY_CONTROL_COMMAND_WRITE_FAILED");
            need(q.numRowsAffected()==1,"RECOVERY_CONTROL_COMMAND_WRITE_COUNT");q.finish();gate();
            const auto actual=readCommand(db,v);need(actual&&actual->archived&&control::encodeControlCommand(*actual)==control::encodeControlCommand(v),"RECOVERY_CONTROL_COMMAND_READBACK_MISMATCH");
            ++report.insertedControlCommands;++report.verifiedRows;progress();
        }
        for(const auto &v:prepared.recovery){
            gate();need(v.archived&&!v.occupied,"RECOVERY_CONTROL_RECOVERY_NOT_ARCHIVED");
            auto q=query(db,"INSERT INTO control_recovery_records(project_id,record_kind,record_id,command_id,row_version,archived,occupied,resource_key,record_json) VALUES(?,?,?,?,?,TRUE,FALSE,?,?)",
                {v.projectId,v.kind,v.recordId,v.commandId,QVariant::fromValue(v.rowVersion),v.resourceKey.isEmpty()?QStringLiteral(""):v.resourceKey,control::recoveryCanonical(control::controlRecoveryRecordToJson(v))},"RECOVERY_CONTROL_RECOVERY_WRITE_FAILED");
            need(q.numRowsAffected()==1,"RECOVERY_CONTROL_RECOVERY_WRITE_COUNT");q.finish();gate();
            const auto actual=readRecoveryArchive(db,v);need(actual&&actual->archived&&!actual->occupied
                &&ControlRecoveryPackageCodec::encode(*actual)==ControlRecoveryPackageCodec::encode(v),"RECOVERY_CONTROL_RECOVERY_READBACK_MISMATCH");
            ++report.insertedControlRecovery;++report.verifiedRows;progress();
        }
        return R::success();
    }catch(const Failure &f){return R::failure(f.error);}
}
}
