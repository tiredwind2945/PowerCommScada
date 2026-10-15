#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include "powercommscada/project/PublicationTaskPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentOperationPackageCodec.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include "powercommscada/project/ForwardingOperationPackageCodec.h"
#include "powercommscada/project/ControlPackageCodec.h"

namespace powercommscada::persistence::mysql::package_snapshot {
using namespace project;
void captureEngineering(Context &c) {
    c.scan(QStringLiteral("SELECT project_id,name,project_status,active_revision_id,row_version,created_at,updated_at FROM projects ORDER BY project_id"), [&](QSqlQuery &q) {
        Project p; p.projectId=q.value(0).toString(); p.name=q.value(1).toString(); require(parseProjectStatus(q.value(2).toString(),&p.status));
        p.activeRevisionId=q.value(3).toString(); p.rowVersion=number(q.value(4)); p.createdAtUtc=utc(q.value(5)); p.updatedAtUtc=utc(q.value(6));
        if(c.result.projects.size()>=4096) fail(QStringLiteral("PACKAGE_SNAPSHOT_PROJECT_LIMIT"),DbErrorCode::CapacityExceeded);
        PackageProjectSnapshot summary; summary.projectId=p.projectId; summary.activeRevisionId=p.activeRevisionId; summary.projectRowVersion=p.rowVersion;
        c.projectIndex.insert(p.projectId,c.result.projects.size()); c.result.projects.append(summary);
        c.write(ProjectPackageCodec::descriptor().participantId,ProjectPackageCodec::encode(p),p.projectId,true);
    });
    quint64 revisions=0;
    c.scan(QStringLiteral("SELECT revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at,forward_runtime_model,forward_runtime_sha256,forward_runtime_source_row_version FROM project_revisions ORDER BY project_id,revision_id"), [&](QSqlQuery &q) {
        ProjectRevision r; r.revisionId=q.value(0).toString(); r.projectId=q.value(1).toString(); r.basedOnRevisionId=q.value(2).toString(); r.revisionNumber=number(q.value(3));
        require(parseProjectRevisionStatus(q.value(4).toString(),&r.status)); r.changeNote=q.value(5).toString(); r.rowVersion=number(q.value(6)); r.createdAtUtc=utc(q.value(7));r.updatedAtUtc=utc(q.value(8));
        require(q.value(9).isNull()==q.value(10).isNull() && q.value(9).isNull()==q.value(11).isNull());
        if(!q.value(9).isNull()){r.forwardRuntimeModelJson=q.value(9).toByteArray();r.forwardRuntimeModelSha256=q.value(10).toByteArray();r.forwardRuntimeSourceRowVersion=number(q.value(11));}
        const auto bytes=ProjectRevisionPackageCodec::encode(r); c.write(ProjectRevisionPackageCodec::descriptor().participantId,bytes,r.projectId,true);
        if(++revisions>10000)fail(QStringLiteral("PACKAGE_SNAPSHOT_REVISION_LIMIT"),DbErrorCode::CapacityExceeded);
        c.result.projects[c.projectIndex.value(r.projectId)].revisions.append({r.revisionId,r.rowVersion,digest(bytes)});
    });
    c.scan(QStringLiteral("SELECT r.project_id,c.revision_id,c.channel_id,c.node_id,c.channel_role,c.protocol_id,c.enabled,c.row_version,c.created_at,c.updated_at,c.protocol_config FROM project_channels c JOIN project_revisions r ON r.revision_id=c.revision_id ORDER BY c.revision_id,c.channel_id"),[&](QSqlQuery &q){
        Channel r; r.projectId=q.value(0).toString();r.revisionId=q.value(1).toString();r.channelId=q.value(2).toString();r.nodeId=q.value(3).toString();
        require(parseChannelRole(q.value(4).toString(),&r.role));r.protocolId=q.value(5).toString();r.enabled=boolean(q.value(6));r.rowVersion=number(q.value(7));r.createdAtUtc=utc(q.value(8));r.updatedAtUtc=utc(q.value(9));
        if(!q.value(10).isNull()){Iec104ClientSettings settings;require(decodeIec104ClientSettings(q.value(10).toByteArray(),&settings));r.iec104Client=settings;}
        c.write(ChannelPackageCodec::descriptor().participantId,ChannelPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT r.project_id,p.revision_id,p.point_id,p.point_type,p.point_name,p.unit,p.row_version,p.created_at,p.updated_at,p.iec104_inputs,p.history_policy FROM logical_points p JOIN project_revisions r ON r.revision_id=p.revision_id ORDER BY p.revision_id,p.point_id"),[&](QSqlQuery &q){
        LogicalPoint p;p.projectId=q.value(0).toString();p.revisionId=q.value(1).toString();p.pointId=q.value(2).toString();require(parseLogicalPointType(q.value(3).toString(),&p.type));p.name=q.value(4).toString();p.unit=q.value(5).toString();p.rowVersion=number(q.value(6));p.createdAtUtc=utc(q.value(7));p.updatedAtUtc=utc(q.value(8));
        if(!q.value(9).isNull())require(decodeIec104InputBindings(q.value(9).toByteArray(),&p.iec104Inputs));
        if(!q.value(10).isNull()){history::HistoryRecordPolicy policy;require(decodeHistoryRecordPolicy(q.value(10).toByteArray(),&policy));p.historyPolicy=policy;}
        c.write(LogicalPointPackageCodec::descriptor().participantId,LogicalPointPackageCodec::encode(p,PackageCoverage::FullBackup),p.projectId,true);
    });
    c.scan(QStringLiteral("SELECT r.project_id,a.revision_id,a.node_id,a.source_row_version,a.model_json,a.model_sha256,a.row_version,a.created_at,a.updated_at FROM project_node_runtime_artifacts a JOIN project_revisions r ON r.revision_id=a.revision_id ORDER BY a.revision_id,a.node_id"),[&](QSqlQuery &q){
        NodeRuntimeArtifact r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),number(q.value(3)),q.value(4).toByteArray(),q.value(5).toByteArray(),number(q.value(6)),utc(q.value(7)),utc(q.value(8))};
        c.write(NodeRuntimeArtifactPackageCodec::descriptor().participantId,NodeRuntimeArtifactPackageCodec::encode(r),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at FROM project_publication_tasks ORDER BY publication_id"),[&](QSqlQuery &q){
        PublicationTask r;r.publicationId=q.value(0).toString();r.projectId=q.value(1).toString();r.revisionId=q.value(2).toString();r.nodeId=q.value(3).toString();r.initiatedBy=q.value(4).toString();r.expectedActualRevision=q.value(5).toString();r.sourceRowVersion=number(q.value(6));r.artifactRowVersion=number(q.value(7));r.modelSha256=q.value(8).toByteArray();r.activationRequired=boolean(q.value(9));require(parsePublicationTaskStatus(q.value(10).toString(),&r.status));r.rowVersion=number(q.value(11));r.createdAtUtc=utc(q.value(12));r.updatedAtUtc=utc(q.value(13));
        c.write(PublicationTaskPackageCodec::descriptor().participantId,PublicationTaskPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT r.project_id,s.revision_id,s.screen_id,s.row_version,s.scene_json FROM project_screen_scenes s JOIN project_revisions r ON r.revision_id=s.revision_id ORDER BY s.revision_id,s.screen_id"),[&](QSqlQuery &q){
        screens::ScreenSceneRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),number(q.value(3)),q.value(4).toByteArray()};
        c.write(ScreenScenePackageCodec::descriptor().participantId,ScreenScenePackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT r.project_id,a.revision_id,a.rule_id,a.node_id,a.rule_version,a.point_id,a.binding_id,a.channel_id,a.enabled,a.row_version,a.conditions_json FROM project_alarm_rules a JOIN project_revisions r ON r.revision_id=a.revision_id ORDER BY a.revision_id,a.rule_id"),[&](QSqlQuery &q){
        auto conditions=object(q.value(10).toByteArray());const QStringList fields{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"};
        for(int i=0;i<fields.size();++i){require(!conditions.contains(fields[i]));conditions[fields[i]]=q.value(i).toString();}
        alarm::AlarmRuleRecord r;r.enabled=boolean(q.value(8));r.rowVersion=number(q.value(9));require(alarm::decodeAlarmRule(QJsonDocument(conditions).toJson(QJsonDocument::Compact),&r.rule));
        c.write(AlarmRulePackageCodec::descriptor().participantId,AlarmRulePackageCodec::encode(r,PackageCoverage::FullBackup),r.rule.projectId,true);
    });
    c.scan(QStringLiteral("SELECT r.project_id,e.revision_id,e.row_version,e.directory_json FROM project_equipment_directories e JOIN project_revisions r ON r.revision_id=e.revision_id ORDER BY e.revision_id"),[&](QSqlQuery &q){
        equipment::EquipmentDirectoryRecord r;r.projectId=q.value(0).toString();r.revisionId=q.value(1).toString();r.rowVersion=number(q.value(2));r.directoryJson=q.value(3).toByteArray();
        c.write(EquipmentDirectoryPackageCodec::descriptor().participantId,EquipmentDirectoryPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,saved_directory_row_version,saved_revision_row_version,created_at FROM project_equipment_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        equipment::EquipmentOperationRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),binaryDigest(q.value(4)),binaryDigest(q.value(5)),number(q.value(6)),number(q.value(7)),utc(q.value(8))};
        c.write(EquipmentOperationPackageCodec::descriptor().participantId,EquipmentOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT r.project_id,e.revision_id,e.row_version,e.setup_json FROM project_engineering_setups e JOIN project_revisions r ON r.revision_id=e.revision_id ORDER BY e.revision_id"),[&](QSqlQuery &q){
        EngineeringSetupRecord r{q.value(0).toString(),q.value(1).toString(),number(q.value(2)),q.value(3).toByteArray()};
        c.write(EngineeringSetupPackageCodec::descriptor().participantId,EngineeringSetupPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at FROM project_engineering_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        EngineeringOperationRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),q.value(4).toString(),q.value(5).toByteArray(),number(q.value(6)),number(q.value(7)),utc(q.value(8))};
        c.write(EngineeringOperationPackageCodec::descriptor().participantId,EngineeringOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT r.project_id,f.revision_id,f.row_version,f.configuration_json FROM project_forwarding_configs f JOIN project_revisions r ON r.revision_id=f.revision_id ORDER BY f.revision_id"),[&](QSqlQuery &q){
        ForwardingConfigurationRecord r;r.projectId=q.value(0).toString();r.revisionId=q.value(1).toString();r.rowVersion=number(q.value(2));r.configurationJson=q.value(3).toByteArray();
        c.write(ForwardingConfigurationPackageCodec::descriptor().participantId,ForwardingConfigurationPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,saved_config_row_version,saved_revision_row_version,created_at FROM project_forwarding_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        ForwardingOperationRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),binaryDigest(q.value(4)),binaryDigest(q.value(5)),number(q.value(6)),number(q.value(7)),utc(q.value(8))};
        c.write(ForwardingOperationPackageCodec::descriptor().participantId,ForwardingOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT r.project_id,t.revision_id,t.row_version,r.row_version,t.targets_json FROM project_control_targets t JOIN project_revisions r ON r.revision_id=t.revision_id ORDER BY t.revision_id"),[&](QSqlQuery &q){
        control::ControlTargetSet r;require(control::decodeControlTargetSet(q.value(4).toByteArray(),&r));require(r.projectId==q.value(0).toString()&&r.revisionId==q.value(1).toString()&&r.rowVersion==number(q.value(2)));r.revisionRowVersion=number(q.value(3));
        c.write(ControlTargetPackageCodec::descriptor().participantId,ControlTargetPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,operation_id,actor_id,request_sha256,result_json,created_at,revision_id FROM project_control_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        ControlTargetOperationRecord r;r.projectId=q.value(0).toString();r.operationId=q.value(1).toString();r.actorId=q.value(2).toString();r.requestSha256=q.value(3).toByteArray();require(control::decodeControlTargetSet(q.value(4).toByteArray(),&r.result));r.createdAtUtc=utc(q.value(5));require(r.result.projectId==r.projectId&&r.result.revisionId==q.value(6).toString());
        c.write(ControlTargetOperationPackageCodec::descriptor().participantId,ControlTargetOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT project_id,command_id,actor_id,node_id,target_binding_id,idempotency_key,request_sha256,row_version,command_status,archived,command_json FROM control_commands ORDER BY project_id,command_id"),[&](QSqlQuery &q){
        control::ControlCommand r;require(control::decodeControlCommand(q.value(10).toByteArray(),&r));require(r.projectId==q.value(0).toString()&&r.commandId==q.value(1).toString()&&r.actor.actorId==q.value(2).toString()&&r.target.nodeId==q.value(3).toString()&&r.target.targetBindingId==q.value(4).toString()&&r.idempotencyKey==q.value(5).toString()&&r.requestSha256==q.value(6).toByteArray()&&r.rowVersion==number(q.value(7))&&control::controlStatusName(r.status)==q.value(8).toString()&&r.archived==boolean(q.value(9)));
        c.write(ControlCommandPackageCodec::descriptor().participantId,ControlCommandPackageCodec::encode(r));
    });
}
}
