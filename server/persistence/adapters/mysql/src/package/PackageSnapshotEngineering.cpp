#include "../infrastructure/ControlConfigurationStorage.h"
#include "powercommscada/project/EngineeringStaging.h"
#include "powercommscada/project/EngineeringPointBaseline.h"
#include "powercommscada/project/EngineeringInspection.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include "powercommscada/project/RuntimeBundlePackageCodec.h"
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
void captureRuntimeBundles(Context &);
void captureEngineering(Context &c) {
    c.scan(QStringLiteral("SELECT project_id,operation_id,revision_id,actor_user_id,request_sha256,result_json FROM project_screen_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        const auto result=QJsonDocument::fromJson(q.value(5).toByteArray()).object();require(result["projectId"]==q.value(0).toString()&&result["operationId"]==q.value(1).toString()&&result["revisionId"]==q.value(2).toString());
        c.write(ScreenOperationPackageCodec::descriptor().participantId,ScreenOperationPackageCodec::encode({q.value(3).toString(),q.value(4).toString(),result}));
    });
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
    c.scan(QStringLiteral("SELECT project_id,task_id,row_version,record_json FROM project_engineering_inspections ORDER BY project_id,task_id"),[&](QSqlQuery &q){
        EngineeringInspectionTask t;require(decodeEngineeringInspection(q.value(3).toByteArray(),&t));
        require(t.projectId==q.value(0).toString()&&t.taskId==q.value(1).toString()&&t.rowVersion==number(q.value(2)));
        c.write(EngineeringInspectionPackageCodec::descriptor().participantId,EngineeringInspectionPackageCodec::encode(t));
    });
    c.scan(QStringLiteral("SELECT project_id,task_id,row_version,record_json FROM project_engineering_staging_tasks ORDER BY project_id,task_id"),[&](QSqlQuery &q){
        EngineeringStagingTask t;require(decodeEngineeringStaging(q.value(3).toByteArray(),&t));
        require(t.projectId==q.value(0).toString()&&t.taskId==q.value(1).toString()&&t.rowVersion==number(q.value(2)));
        c.write(EngineeringStagingPackageCodec::descriptor().participantId,EngineeringStagingPackageCodec::encode(t));
    });
    // End each bounded result before checking the capture lease. Processing a
    // large buffered result can otherwise leave the server session idle beyond
    // wait_timeout, losing the snapshot/retention lock while the sink validates.
    QString stagingProject=QStringLiteral(""),stagingTask=QStringLiteral("");int stagingSequence=0;
    while(true){int count=0;
        c.scanPrepared(QStringLiteral("SELECT project_id,task_id,row_sequence,point_id,point_name,diff_status,record_json FROM project_engineering_staged_rows FORCE INDEX(PRIMARY) WHERE project_id>? OR (project_id=? AND task_id>?) OR (project_id=? AND task_id=? AND row_sequence>?) ORDER BY project_id,task_id,row_sequence LIMIT 500"),
            {stagingProject,stagingProject,stagingTask,stagingProject,stagingTask,stagingSequence},[&](QSqlQuery &q){
                const auto row=QJsonDocument::fromJson(q.value(6).toByteArray()).object();require(validateEngineeringStagedRow(row));
                require(row["projectId"]==q.value(0).toString()&&row["taskId"]==q.value(1).toString()&&row["sequence"].toInt()==q.value(2).toInt()&&row["pointId"]==q.value(3).toString()&&row["name"]==q.value(4).toString()&&row["status"]==q.value(5).toString());
                stagingProject=q.value(0).toString();stagingTask=q.value(1).toString();stagingSequence=q.value(2).toInt();++count;
                c.write(EngineeringStagingPackageCodec::rowDescriptor().participantId,EngineeringStagingPackageCodec::encodeRow(row));
            });
        if(count<500)break;
    }
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_channels_c.revision_id,project_channels_c.channel_id,project_channels_c.node_id,project_channels_c.channel_role,project_channels_c.protocol_id,project_channels_c.enabled,project_channels_c.row_version,project_channels_c.created_at,project_channels_c.updated_at,project_channels_c.protocol_config FROM project_channels project_channels_c JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_channels_c.revision_id ORDER BY project_channels_c.revision_id,project_channels_c.channel_id"),[&](QSqlQuery &q){
        Channel r; r.projectId=q.value(0).toString();r.revisionId=q.value(1).toString();r.channelId=q.value(2).toString();r.nodeId=q.value(3).toString();
        require(parseChannelRole(q.value(4).toString(),&r.role));r.protocolId=q.value(5).toString();r.enabled=boolean(q.value(6));r.rowVersion=number(q.value(7));r.createdAtUtc=utc(q.value(8));r.updatedAtUtc=utc(q.value(9));
        if(!q.value(10).isNull()){Iec104ClientSettings settings;require(decodeIec104ClientSettings(q.value(10).toByteArray(),&settings));r.iec104Client=settings;}
        c.write(ChannelPackageCodec::descriptor().participantId,ChannelPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,logical_points_p.revision_id,logical_points_p.point_id,logical_points_p.point_type,logical_points_p.point_name,logical_points_p.unit,logical_points_p.row_version,logical_points_p.created_at,logical_points_p.updated_at,logical_points_p.iec104_inputs,logical_points_p.history_policy,logical_points_p.state_semantics FROM logical_points logical_points_p JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=logical_points_p.revision_id ORDER BY logical_points_p.revision_id,logical_points_p.point_id"),[&](QSqlQuery &q){
        LogicalPoint p;p.projectId=q.value(0).toString();p.revisionId=q.value(1).toString();p.pointId=q.value(2).toString();require(parseLogicalPointType(q.value(3).toString(),&p.type));p.name=q.value(4).toString();p.unit=q.value(5).toString();p.rowVersion=number(q.value(6));p.createdAtUtc=utc(q.value(7));p.updatedAtUtc=utc(q.value(8));
        if(!q.value(9).isNull())require(decodeIec104InputBindings(q.value(9).toByteArray(),&p.iec104Inputs));
        if(!q.value(10).isNull()){history::HistoryRecordPolicy policy;require(decodeHistoryRecordPolicy(q.value(10).toByteArray(),&policy));p.historyPolicy=policy;}
        if(!q.value(11).isNull()){SinglePointStateSemantics mapping;require(decodeSinglePointStateSemantics(q.value(11).toByteArray(),&mapping));p.stateSemantics=mapping;}
        c.write(LogicalPointPackageCodec::descriptor().participantId,LogicalPointPackageCodec::encode(p,PackageCoverage::FullBackup),p.projectId,true);
    });
    captureRuntimeBundles(c);
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_node_runtime_artifacts_a.revision_id,project_node_runtime_artifacts_a.node_id,project_node_runtime_artifacts_a.source_row_version,project_node_runtime_artifacts_a.model_json,project_node_runtime_artifacts_a.model_sha256,project_node_runtime_artifacts_a.row_version,project_node_runtime_artifacts_a.created_at,project_node_runtime_artifacts_a.updated_at FROM project_node_runtime_artifacts project_node_runtime_artifacts_a JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_node_runtime_artifacts_a.revision_id ORDER BY project_node_runtime_artifacts_a.revision_id,project_node_runtime_artifacts_a.node_id"),[&](QSqlQuery &q){
        NodeRuntimeArtifact r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),number(q.value(3)),q.value(4).toByteArray(),q.value(5).toByteArray(),number(q.value(6)),utc(q.value(7)),utc(q.value(8))};
        c.write(NodeRuntimeArtifactPackageCodec::descriptor().participantId,NodeRuntimeArtifactPackageCodec::encode(r),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_publication_tasks_t.publication_id,project_publication_tasks_t.project_id,project_publication_tasks_t.revision_id,project_publication_tasks_t.node_id,project_publication_tasks_t.initiated_by,project_publication_tasks_t.expected_actual_revision,project_publication_tasks_t.source_row_version,project_publication_tasks_t.artifact_row_version,project_publication_tasks_t.model_sha256,project_publication_tasks_t.activation_required,project_publication_tasks_t.task_status,project_publication_tasks_t.row_version,project_publication_tasks_t.created_at,project_publication_tasks_t.updated_at,project_publication_tasks_t.artifact_format,project_publication_bundle_bindings_b.publication_id FROM project_publication_tasks project_publication_tasks_t LEFT JOIN project_publication_bundle_bindings project_publication_bundle_bindings_b ON project_publication_bundle_bindings_b.publication_id=project_publication_tasks_t.publication_id ORDER BY project_publication_tasks_t.publication_id"),[&](QSqlQuery &q){
        PublicationTask r;r.publicationId=q.value(0).toString();r.projectId=q.value(1).toString();r.revisionId=q.value(2).toString();r.nodeId=q.value(3).toString();r.initiatedBy=q.value(4).toString();r.expectedActualRevision=q.value(5).toString();r.sourceRowVersion=number(q.value(6));r.artifactRowVersion=number(q.value(7));r.modelSha256=q.value(8).toByteArray();r.activationRequired=boolean(q.value(9));require(parsePublicationTaskStatus(q.value(10).toString(),&r.status));r.rowVersion=number(q.value(11));r.createdAtUtc=utc(q.value(12));r.updatedAtUtc=utc(q.value(13));
        r.artifactFormat=q.value(14).toString();require((r.artifactFormat==QStringLiteral("bundle_v1"))==!q.value(15).isNull(),QStringLiteral("PACKAGE_PUBLICATION_BUNDLE_BINDING_MISSING"));
        c.write(PublicationTaskPackageCodec::descriptor().participantId,PublicationTaskPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT project_publication_bundle_bindings_b.publication_id,project_publication_tasks_t.project_id,project_publication_tasks_t.revision_id,project_publication_tasks_t.node_id,project_publication_bundle_bindings_b.manifest_sha256,project_publication_bundle_bindings_b.plan_sha256,project_publication_tasks_t.model_sha256 FROM project_publication_bundle_bindings project_publication_bundle_bindings_b JOIN project_publication_tasks project_publication_tasks_t ON project_publication_tasks_t.publication_id=project_publication_bundle_bindings_b.publication_id ORDER BY project_publication_bundle_bindings_b.publication_id"),[&](QSqlQuery &q){
        PublicationBundleBindingRecord b{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),q.value(4).toByteArray(),q.value(5).toByteArray()};
        require(b.manifestSha256==q.value(6).toByteArray(),QStringLiteral("PACKAGE_PUBLICATION_BUNDLE_BINDING_MISMATCH"));
        c.write(RuntimeBundlePackageCodec::bindingDescriptor().participantId,RuntimeBundlePackageCodec::encodeBinding(b));
    });
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_screen_scenes_s.revision_id,project_screen_scenes_s.screen_id,project_screen_scenes_s.row_version,project_screen_scenes_s.scene_json FROM project_screen_scenes project_screen_scenes_s JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_screen_scenes_s.revision_id ORDER BY project_screen_scenes_s.revision_id,project_screen_scenes_s.screen_id"),[&](QSqlQuery &q){
        screens::ScreenSceneRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),number(q.value(3)),q.value(4).toByteArray()};
        c.write(ScreenScenePackageCodec::descriptor().participantId,ScreenScenePackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_alarm_rules_a.revision_id,project_alarm_rules_a.rule_id,project_alarm_rules_a.node_id,project_alarm_rules_a.rule_version,project_alarm_rules_a.point_id,project_alarm_rules_a.binding_id,project_alarm_rules_a.channel_id,project_alarm_rules_a.enabled,project_alarm_rules_a.row_version,project_alarm_rules_a.conditions_json FROM project_alarm_rules project_alarm_rules_a JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_alarm_rules_a.revision_id ORDER BY project_alarm_rules_a.revision_id,project_alarm_rules_a.rule_id"),[&](QSqlQuery &q){
        auto conditions=object(q.value(10).toByteArray());const QStringList fields{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"};
        for(int i=0;i<fields.size();++i){require(!conditions.contains(fields[i]));if(conditions["schemaVersion"]==QJsonValue(10)&&(i==3||i==6||i==7)){require(q.value(i).isNull());continue;}conditions[fields[i]]=q.value(i).toString();}
        alarm::AlarmRuleRecord r;r.enabled=boolean(q.value(8));r.rowVersion=number(q.value(9));require(alarm::decodeAlarmRule(QJsonDocument(conditions).toJson(QJsonDocument::Compact),&r.rule));
        c.write(AlarmRulePackageCodec::descriptor().participantId,AlarmRulePackageCodec::encode(r,PackageCoverage::FullBackup),r.rule.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_equipment_directories_e.revision_id,project_equipment_directories_e.row_version,project_equipment_directories_e.directory_json FROM project_equipment_directories project_equipment_directories_e JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_equipment_directories_e.revision_id ORDER BY project_equipment_directories_e.revision_id"),[&](QSqlQuery &q){
        equipment::EquipmentDirectoryRecord r;r.projectId=q.value(0).toString();r.revisionId=q.value(1).toString();r.rowVersion=number(q.value(2));r.directoryJson=q.value(3).toByteArray();
        c.write(EquipmentDirectoryPackageCodec::descriptor().participantId,EquipmentDirectoryPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    QString baselineRevision=QStringLiteral(""),baselinePoint=QStringLiteral("");
    for(;;) {
        int count=0;
        c.scanPrepared(QStringLiteral("SELECT r.project_id,b.revision_id,b.point_id,b.source_sha256,b.row_version,CASE WHEN OCTET_LENGTH(b.point_json)<=16384 THEN b.point_json END,CASE WHEN OCTET_LENGTH(b.origin_json)<=16384 THEN b.origin_json END FROM project_engineering_point_baselines b FORCE INDEX(PRIMARY) STRAIGHT_JOIN project_revisions r ON r.revision_id=b.revision_id WHERE b.revision_id>? OR (b.revision_id=? AND b.point_id>?) ORDER BY b.revision_id,b.point_id LIMIT 500"),
            {baselineRevision,baselineRevision,baselinePoint},[&](QSqlQuery &q) {
                EngineeringPointBaseline row{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),number(q.value(4)),
                    QJsonDocument::fromJson(q.value(5).toByteArray()).object(),QJsonDocument::fromJson(q.value(6).toByteArray()).object()};
                require(validateEngineeringPointBaseline(row)&&engineeringBaselineSourceKey(row.origin)==q.value(3).toByteArray());
                c.write(EngineeringPointBaselinePackageCodec::descriptor().participantId,EngineeringPointBaselinePackageCodec::encode(row),row.projectId,true);
                baselineRevision=row.revisionId;baselinePoint=row.pointId;++count;
            });
        if(count<500)break;
    }

    c.scan(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,saved_directory_row_version,saved_revision_row_version,created_at FROM project_equipment_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        equipment::EquipmentOperationRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),binaryDigest(q.value(4)),binaryDigest(q.value(5)),number(q.value(6)),number(q.value(7)),utc(q.value(8))};
        c.write(EquipmentOperationPackageCodec::descriptor().participantId,EquipmentOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_engineering_setups_e.revision_id,project_engineering_setups_e.row_version,project_engineering_setups_e.setup_json FROM project_engineering_setups project_engineering_setups_e JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_engineering_setups_e.revision_id ORDER BY project_engineering_setups_e.revision_id"),[&](QSqlQuery &q){
        EngineeringSetupRecord r{q.value(0).toString(),q.value(1).toString(),number(q.value(2)),q.value(3).toByteArray()};
        c.write(EngineeringSetupPackageCodec::descriptor().participantId,EngineeringSetupPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at FROM project_engineering_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        EngineeringOperationRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),q.value(4).toString(),q.value(5).toByteArray(),number(q.value(6)),number(q.value(7)),utc(q.value(8))};
        c.write(EngineeringOperationPackageCodec::descriptor().participantId,EngineeringOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_forwarding_configs_f.revision_id,project_forwarding_configs_f.row_version,project_forwarding_configs_f.configuration_json FROM project_forwarding_configs project_forwarding_configs_f JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_forwarding_configs_f.revision_id ORDER BY project_forwarding_configs_f.revision_id"),[&](QSqlQuery &q){
        ForwardingConfigurationRecord r;r.projectId=q.value(0).toString();r.revisionId=q.value(1).toString();r.rowVersion=number(q.value(2));r.configurationJson=q.value(3).toByteArray();
        c.write(ForwardingConfigurationPackageCodec::descriptor().participantId,ForwardingConfigurationPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,saved_config_row_version,saved_revision_row_version,created_at FROM project_forwarding_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        ForwardingOperationRecord r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),binaryDigest(q.value(4)),binaryDigest(q.value(5)),number(q.value(6)),number(q.value(7)),utc(q.value(8))};
        c.write(ForwardingOperationPackageCodec::descriptor().participantId,ForwardingOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_control_targets_t.revision_id,project_control_targets_t.row_version,project_revisions_r.row_version,project_control_targets_t.targets_json FROM project_control_targets project_control_targets_t JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_control_targets_t.revision_id ORDER BY project_control_targets_t.revision_id"),[&](QSqlQuery &q){
        control::ControlTargetSet r;require(decodeStoredControlTargets(c.db,q.value(4).toByteArray(),&r));require(r.projectId==q.value(0).toString()&&r.revisionId==q.value(1).toString()&&r.rowVersion==number(q.value(2)));r.revisionRowVersion=number(q.value(3));
        c.write(ControlTargetPackageCodec::descriptor().participantId,ControlTargetPackageCodec::encode(r,PackageCoverage::FullBackup),r.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,operation_id,actor_id,request_sha256,result_json,created_at,revision_id FROM project_control_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        ControlTargetOperationRecord r;r.projectId=q.value(0).toString();r.operationId=q.value(1).toString();r.actorId=q.value(2).toString();r.requestSha256=q.value(3).toByteArray();require(r.decodeResult(q.value(4).toByteArray()));r.createdAtUtc=utc(q.value(5));require(r.revisionId()==q.value(6).toString());
        c.write(ControlTargetOperationPackageCodec::descriptor().participantId,ControlTargetOperationPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT project_id,command_id,actor_id,node_id,target_binding_id,idempotency_key,request_sha256,row_version,command_status,archived,command_json FROM control_commands ORDER BY project_id,command_id"),[&](QSqlQuery &q){
        control::ControlCommand r;require(control::decodeControlCommand(q.value(10).toByteArray(),&r));require(r.projectId==q.value(0).toString()&&r.commandId==q.value(1).toString()&&r.actor.actorId==q.value(2).toString()&&r.target.nodeId==q.value(3).toString()&&r.target.targetBindingId==q.value(4).toString()&&r.idempotencyKey==q.value(5).toString()&&r.requestSha256==q.value(6).toByteArray()&&r.rowVersion==number(q.value(7))&&control::controlStatusName(r.status)==q.value(8).toString()&&r.archived==boolean(q.value(9)));
        c.write(ControlCommandPackageCodec::descriptor().participantId,ControlCommandPackageCodec::encode(r));
    });
    c.scan(QStringLiteral("SELECT project_id,record_kind,record_id,command_id,row_version,archived,occupied,resource_key,record_json FROM control_recovery_records ORDER BY project_id,record_kind,record_id"),[&](QSqlQuery &q){
        control::ControlRecoveryRecord r;require(control::decodeControlRecoveryRecord(object(q.value(8).toByteArray()),&r));
        require(r.projectId==q.value(0).toString()&&r.kind==q.value(1).toString()&&r.recordId==q.value(2).toString()
            &&r.commandId==q.value(3).toString()&&r.rowVersion==number(q.value(4))&&r.archived==boolean(q.value(5))
            &&r.occupied==boolean(q.value(6))&&r.resourceKey==q.value(7).toString());
        c.write(ControlRecoveryPackageCodec::descriptor().participantId,ControlRecoveryPackageCodec::encode(r));
    });
}
}
