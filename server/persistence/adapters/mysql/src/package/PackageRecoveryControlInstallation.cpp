#include "../infrastructure/DeviceControlReferences.h"
#include "../infrastructure/ControlConfigurationStorage.h"
#include "PackageRecoveryControlInstallationPrivate.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSqlError>
#include <QSqlQuery>

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
using namespace project;
struct Failure { DbError error; };
void need(bool value,const char *code,DbErrorCode kind=DbErrorCode::InvalidData){
    if(!value)throw Failure{{kind,QStringLiteral("恢复控制配置写入验证未完成"),QString::fromLatin1(code),false}};
}
QSqlQuery query(QSqlDatabase &db,const char *sql,const QVariantList &args,const char *code){
    QSqlQuery q(db);const bool ready=q.prepare(QString::fromLatin1(sql));for(const auto &arg:args)q.addBindValue(arg);
    if(ready&&q.exec())return q;
    const auto n=q.lastError().nativeErrorCode();
    const auto kind=n==u"1062"?DbErrorCode::Conflict:n==u"1142"||n==u"1143"||n==u"1044"?DbErrorCode::PermissionDenied:
        n==u"1205"||n==u"1213"?DbErrorCode::Timeout:DbErrorCode::Unavailable;
    need(false,code,kind);return q;
}
QString identity(QStringView project,QStringView revision,QStringView local={}){
    return QString::fromUtf8(QJsonDocument(QJsonArray{project.toString(),revision.toString(),local.toString()}).toJson(QJsonDocument::Compact));
}
struct Readback { bool exists=false;quint64 version=0;QByteArray envelope; };
Readback read(QSqlDatabase &db,const control::ControlTargetSet &source){
    auto q=query(db,"SELECT project_control_targets_t.row_version,project_control_targets_t.targets_json,project_revisions_r.project_id,project_revisions_r.row_version FROM project_control_targets project_control_targets_t JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_control_targets_t.revision_id WHERE project_control_targets_t.revision_id=?",
        {source.revisionId},"RECOVERY_CONTROL_READ_FAILED");Readback result;
    if(q.next()){
        control::ControlTargetSet value;
        need(decodeStoredControlTargets(db,q.value(1).toByteArray(),&value)&&value.projectId==source.projectId
            &&value.projectId==q.value(2).toString()&&value.revisionId==source.revisionId&&value.rowVersion==q.value(0).toULongLong(),"RECOVERY_CONTROL_ROW_INVALID");
        // Existing save receipts may cache an older parent version in JSON.
        // The repository/capture contract derives this field from the parent.
        value.revisionRowVersion=q.value(3).toULongLong();
        result={true,value.rowVersion,ControlTargetPackageCodec::encode(value,PackageCoverage::FullBackup)};
        need(!result.envelope.isEmpty()&&!q.next(),"RECOVERY_CONTROL_ROW_INVALID");
    }
    need(!q.lastError().isValid(),"RECOVERY_CONTROL_READ_FAILED",DbErrorCode::Unavailable);return result;
}
QByteArray contentSha(QByteArrayView envelope){
    return packageRecoveryEntityContentSha256(u"control_target_set",QJsonDocument::fromJson(envelope.toByteArray()).object()["record"].toObject());
}
bool configurationDecision(const PackageRecoveryDecision &d){
    return (d.classification==PackageRecoveryDecisionClass::NewEntity&&d.action==PackageRecoveryDecisionAction::StagePendingActivation)
        ||(d.classification==PackageRecoveryDecisionClass::IdenticalEntity&&d.action==PackageRecoveryDecisionAction::KeepExisting);
}
struct Source { const LogicalPoint *point;const Channel *channel;const Iec104InputBinding *binding; };
}
DbResult<ControlInstallation> prepareControlInstallation(QSqlDatabase &db,const PackageRecoveryProjectRecords &records,
    const PackageRecoveryPlan &plan,const QSet<QString> &newRevisions,ProjectInstallationRehearsal &report,const std::function<void()> &gate){
    using R=DbResult<ControlInstallation>;
    try{
        QMap<QString,const PackageRecoveryDecision*> decisions;
        QMap<QString,QVector<const PackageRecoveryDecision*>> groups;
        for(const auto &d:plan.decisions){decisions.insert(packageRecoveryEntityKeyString(d.key),&d);
            if(d.participantId==u"control.targets")groups[identity(d.key.projectId,d.key.revisionId)].append(&d);}
        QMap<QString,const ProjectRevision*> revisions;for(const auto &r:records.revisions)revisions.insert(r.value.revisionId,&r.value);
        QMap<QString,const LogicalPoint*> points;for(const auto &p:records.points)points.insert(identity(p.value.projectId,p.value.revisionId,p.value.pointId),&p.value);
        QMap<QString,const Channel*> channels;for(const auto &c:records.channels)channels.insert(identity(c.value.projectId,c.value.revisionId,c.value.channelId),&c.value);
        QMap<QString,equipment::EquipmentDirectory> directories;
        for(const auto &r:records.equipment){equipment::EquipmentDirectory d;need(equipment::decodeEquipmentDirectory(r.value.directoryJson,&d),"RECOVERY_CONTROL_EQUIPMENT_INVALID");directories.insert(identity(r.value.projectId,r.value.revisionId),std::move(d));}
        QMap<QString,const PackageRecoverySystemSubjectEvidence*> subjects;for(const auto &s:records.systemSubjectEvidence)subjects.insert(s.value.systemId,&s);
        QMap<QString,const alarm::AlarmRuleRecord*> rules;for(const auto &r:records.alarmRules)rules.insert(identity(r.value.rule.projectId,r.value.rule.configRevision,r.value.rule.ruleId),&r.value);
        ControlInstallation prepared;
        for(const auto &record:records.controlTargets){
            gate();const auto &set=record.value;const auto revision=revisions.value(set.revisionId,nullptr);
            need(revision&&revision->projectId==set.projectId,"RECOVERY_CONTROL_REVISION_MISSING");
            need(set.revisionRowVersion==revision->rowVersion,"RECOVERY_CONTROL_REVISION_VERSION_MISMATCH");
            const auto key=PackageRecoveryEntityKey{"control_target_set",set.projectId,set.revisionId,"targets",{}};
            const auto d=decisions.value(packageRecoveryEntityKeyString(key),nullptr);
            need(d&&d->participantId==u"control.targets"&&d->sourceSha256==record.sourceSha256,"RECOVERY_CONTROL_DECISION_MISMATCH");
            need(configurationDecision(*d),"RECOVERY_CONTROL_CONFLICT",DbErrorCode::Conflict);
            for(const auto *child:groups.value(identity(set.projectId,set.revisionId)))
                need(child->classification==d->classification&&child->action==d->action,"RECOVERY_CONTROL_EMBEDDED_ACTION_MISMATCH",DbErrorCode::Conflict);
            const auto source=[&](QStringView pointId,QStringView bindingId,QStringView nodeId,bool enabled){
                const auto p=points.value(identity(set.projectId,set.revisionId,pointId),nullptr);
                need(p,"RECOVERY_CONTROL_SOURCE_INVALID");const Iec104InputBinding *binding=nullptr;int active=0;
                for(const auto &input:p->iec104Inputs){if(input.enabled)++active;if(input.bindingId==bindingId)binding=&input;}
                need(binding&&(!enabled||(active==1&&binding->enabled)),"RECOVERY_CONTROL_SOURCE_INVALID");
                const auto c=channels.value(identity(set.projectId,set.revisionId,binding->channelId),nullptr);
                need(c&&c->protocolId==u"iec104"&&c->role!=ChannelRole::Forward
                    &&(c->nodeId==nodeId||(!enabled&&(nodeId.isEmpty()||nodeId==u"unassigned")))
                    &&(!enabled||(c->enabled&&c->iec104Client.has_value()&&nodeId!=u"unassigned")),"RECOVERY_CONTROL_SOURCE_INVALID");
                return Source{p,c,binding};
            };
            const auto equipmentPoint=[&](QStringView equipmentId,QStringView pointId){
                if(equipmentId.isEmpty())return;
                const auto directory=directories.constFind(identity(set.projectId,set.revisionId));bool found=false;
                if(directory!=directories.cend())for(const auto &item:directory->equipment)if(item.equipmentId==equipmentId)
                    for(const auto &binding:item.pointBindings)if(binding.pointId==pointId)found=true;
                need(found,"RECOVERY_CONTROL_EQUIPMENT_POINT_MISMATCH");
            };
            for(const auto &target:set.targets){
                gate();Source origin{};
                if(target.operation&&!target.enabled&&target.pointId.isEmpty()){
                    need(target.targetBindingId.isEmpty(),"RECOVERY_CONTROL_SOURCE_INVALID");
                    const auto directory=directories.constFind(identity(set.projectId,set.revisionId));bool found=false;
                    if(directory!=directories.cend())for(const auto &item:directory->equipment)if(item.equipmentId==target.equipmentId)found=true;
                    need(found,"RECOVERY_CONTROL_EQUIPMENT_MISSING");
                }else{origin=source(target.pointId,target.targetBindingId,target.nodeId,target.enabled);equipmentPoint(target.equipmentId,target.pointId);}
                for(const auto &p:target.permissives){
                    const auto input=source(p.pointId,p.bindingId,target.operation?p.nodeId:target.nodeId,target.enabled);
                    need(p.predicate?controlPredicateAcceptsPointType(*p.predicate,logicalPointTypeName(input.point->type)):input.point->type==LogicalPointType::SinglePoint,"RECOVERY_CONTROL_PERMISSIVE_TYPE_INVALID");if(!target.operation)equipmentPoint(target.equipmentId,p.pointId);
                }
                if(target.feedback){const auto &f=*target.feedback;const auto input=source(f.pointId,f.bindingId,target.nodeId,target.enabled);
                    need(f.predicate?controlPredicateAcceptsPointType(*f.predicate,logicalPointTypeName(input.point->type)):input.point->type==LogicalPointType::SinglePoint,"RECOVERY_CONTROL_FEEDBACK_TYPE_INVALID");equipmentPoint(target.equipmentId,f.pointId);}
                if(target.executionMode==u"protocol"&&!(target.operation&&!target.enabled&&!target.protocolControl)){
                    need(target.protocolControl.has_value(),"RECOVERY_CONTROL_PROTOCOL_INVALID");const auto &p=*target.protocolControl;
                    if(target.operation){const auto command=channels.value(identity(set.projectId,set.revisionId,p.channelId),nullptr);
                        need(command&&command->protocolId==u"iec104"&&command->role!=ChannelRole::Forward&&command->iec104Client.has_value()
                            &&(!target.enabled||(command->enabled&&command->nodeId==target.nodeId))
                            &&p.commonAddress==command->iec104Client->commonAddress,"RECOVERY_CONTROL_PROTOCOL_INVALID");
                    }else need(p.channelId==origin.binding->channelId&&origin.channel->iec104Client.has_value()
                        &&p.commonAddress==origin.channel->iec104Client->commonAddress,"RECOVERY_CONTROL_PROTOCOL_INVALID");
                }
                if(target.action==control::ControlAction::Setpoint&&!target.operation){
                    const auto type=target.parameterType;const int asdu=origin.binding->typeId;
                    const bool integer=asdu==11||asdu==12||asdu==35;
                    const bool real=asdu==9||asdu==10||asdu==13||asdu==14||asdu==21||asdu==34||asdu==36;
                    need((type==control::ControlParameterType::Boolean&&origin.point->type==LogicalPointType::SinglePoint)
                        ||(origin.point->type==LogicalPointType::Analog&&((type==control::ControlParameterType::Int64&&integer)
                            ||(type==control::ControlParameterType::Decimal&&real))),"RECOVERY_CONTROL_PARAMETER_SOURCE_INVALID");
                }
            }
            for(const auto &scene:set.scenes)if(scene.trigger){
                gate();const auto &t=*scene.trigger;const auto origin=source(t.pointId,t.bindingId,t.nodeId,scene.enabled);
                if(t.kind==u"alarmActivated"){
                    const auto r=rules.value(identity(set.projectId,set.revisionId,t.ruleId),nullptr);
                    need(r&&r->rule.kind!=alarm::AlarmConditionKind::CrossPoint&&!alarm::connectionAlarm(r->rule)&&(!scene.enabled||r->enabled)&&r->rule.pointId==t.pointId&&r->rule.bindingId==t.bindingId
                        &&r->rule.channelId==origin.binding->channelId&&(t.nodeId.isEmpty()||r->rule.nodeId==t.nodeId),"RECOVERY_CONTROL_TRIGGER_ALARM_INVALID");
                }else need(t.kind==u"pointBoolean"?origin.point->type==LogicalPointType::SinglePoint:
                    origin.point->type==LogicalPointType::Analog||origin.point->type==LogicalPointType::Counter,"RECOVERY_CONTROL_TRIGGER_TYPE_INVALID");
                const auto evidence=subjects.value(t.systemId,nullptr);
                need(evidence&&evidence->value.projectId==set.projectId,"RECOVERY_CONTROL_TRIGGER_SUBJECT_INVALID");
                const auto &s=evidence->value;
                need(!scene.enabled||(s.enabled&&s.trustMode==u"internal_rules"&&s.peerIdentity==u"scada.rules"
                    &&s.nodeId.isEmpty()&&s.channelId.isEmpty()),"RECOVERY_CONTROL_TRIGGER_SUBJECT_INVALID");
                const auto subjectDecision=decisions.value(packageRecoveryEntityKeyString({"system_subject",{},{},s.systemId,{}}),nullptr);
                need(subjectDecision&&subjectDecision->participantId==u"identity.systemSubjects"&&subjectDecision->sourceSha256==evidence->sourceSha256
                    &&((subjectDecision->classification==PackageRecoveryDecisionClass::NewEntity&&subjectDecision->action==PackageRecoveryDecisionAction::DisableAndReviewTrust)
                        ||(subjectDecision->classification==PackageRecoveryDecisionClass::IdenticalEntity&&subjectDecision->action==PackageRecoveryDecisionAction::KeepExisting)),"RECOVERY_CONTROL_TRIGGER_SUBJECT_CONFLICT",DbErrorCode::Conflict);
            }
            const auto encoded=ControlTargetPackageCodec::encode(set,PackageCoverage::FullBackup);
            need(!encoded.isEmpty(),"RECOVERY_CONTROL_PROJECTION_INVALID");
            const auto actual=read(db,set);gate();const bool insert=d->action==PackageRecoveryDecisionAction::StagePendingActivation;
            if(insert){need(newRevisions.contains(set.revisionId),"RECOVERY_CONTROL_EXISTING_REVISION_WRITE_FORBIDDEN",DbErrorCode::Conflict);need(!actual.exists,"RECOVERY_CONTROL_TARGET_CHANGED",DbErrorCode::Conflict);}
            else{
                need(actual.exists&&d->hasTargetRowVersion&&actual.version==d->targetRowVersion&&contentSha(actual.envelope)==record.sourceSha256,"RECOVERY_CONTROL_TARGET_CHANGED",DbErrorCode::Conflict);
                ++report.keptControlTargets;++report.verifiedRows;
            }
            prepared.rows.append({set,encoded,insert});
        }
        gate();return R::success(std::move(prepared));
    }catch(const Failure &f){return R::failure(f.error);}
}
DbResult<void> writeControlInstallation(QSqlDatabase &db,const ControlInstallation &prepared,ProjectInstallationRehearsal &report,
    const std::function<void()> &gate,const std::function<void()> &progress){
    try{
        for(const auto &row:prepared.rows)if(row.insert){
            gate();const auto &v=row.value;auto q=query(db,"INSERT INTO project_control_targets(revision_id,row_version,targets_json) VALUES(?,?,?)",
                {v.revisionId,QVariant::fromValue(v.rowVersion),controlConfigurationHeader(v)},"RECOVERY_CONTROL_WRITE_FAILED");
            need(q.numRowsAffected()==1,"RECOVERY_CONTROL_WRITE_COUNT");q.finish();need(writeControlConfigurationItems(db,v),"RECOVERY_CONTROL_ITEMS_WRITE_FAILED");gate();
            const auto actual=read(db,v);need(actual.exists&&actual.version==v.rowVersion&&actual.envelope==row.envelope,"RECOVERY_CONTROL_READBACK_MISMATCH");
            ++report.insertedControlTargets;++report.verifiedRows;progress();gate();
        }
        return DbResult<void>::success();
    }catch(const Failure &f){return DbResult<void>::failure(f.error);}
}
}
