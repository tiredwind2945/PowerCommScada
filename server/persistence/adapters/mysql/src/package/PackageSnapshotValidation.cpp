#include "powercommscada/project/AutomaticHistoryPackageCodec.h"
#include "powercommscada/project/StatisticsPackageCodec.h"
#include "powercommscada/project/ReportPackageCodec.h"
#include "powercommscada/project/ForwardNodePackageCodec.h"
#include "powercommscada/project/RuntimeBundlePackageCodec.h"
#include "powercommscada/project/PartitionCheckpointPackageCodec.h"
#include "powercommscada/project/EngineeringStaging.h"
#include "powercommscada/project/EngineeringInspection.h"
#include "powercommscada/project/HistoryRetentionPackageCodec.h"
#include "powercommscada/project/PublicationBatchPackageCodec.h"
#include "powercommscada/project/RetentionTaskPackageCodec.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/EngineeringPointBaseline.h"
#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/PackageRecoveryIsolation.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/PackageJobPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include "powercommscada/project/PublicationTaskPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentOperationPackageCodec.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include "powercommscada/project/ForwardingOperationPackageCodec.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AlarmRecoveryPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include "powercommscada/project/RecoveryObservationPackageCodec.h"
#include "powercommscada/project/ObservationMonoPackageCodec.h"
#include "powercommscada/project/CalculationConfigurationPackageCodec.h"
#include "powercommscada/project/CalculationOperationPackageCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"

namespace powercommscada::persistence::mysql::package_snapshot {
using namespace project;
bool validateSnapshotPayload(QStringView id,QByteArrayView bytes) {
    const auto mode=ProjectPackageImportMode::BackupRestore;const ReferenceRewriteMap rewrites;
    if(id==u"forward.credentials" || id==u"forward.projectGrants"){std::optional<QJsonObject> r;return ForwardNodePackageCodec::decode(id.mid(8),bytes,mode,&r);}
    if(id==u"project.recoveryGenerations")return PackageRecoveryGenerationPackageCodec::validateArchive(bytes);
    if(id==u"project.packageJobs"){std::optional<PackageJobArchive> r;return PackageJobPackageCodec::decode(bytes,mode,&r);}
    if(id==u"screens.operations"){std::optional<screens::ScreenBatchOperation> r;return ScreenOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.engineeringStagingTasks"){std::optional<EngineeringStagingTask> r;return EngineeringStagingPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.engineeringStagedRows"){std::optional<QJsonObject> r;return EngineeringStagingPackageCodec::decodeRow(bytes,mode,&r);}
    if(id.startsWith(u"statistics.")){std::optional<QJsonObject> r;return StatisticsPackageCodec::decode(id.mid(11),bytes,mode,&r);}
    if(id.startsWith(u"report.")){std::optional<QJsonObject> r;return ReportPackageCodec::decode(id.mid(7),bytes,mode,&r);}
    if(id==u"project.engineeringInspections"){std::optional<EngineeringInspectionTask> r;return EngineeringInspectionPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.engineeringPointBaselines"){EngineeringPointBaseline r;return EngineeringPointBaselinePackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.engineeringSetups"){EngineeringSetupRecord r;return EngineeringSetupPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.engineeringOperations"){std::optional<EngineeringOperationRecord> r;return EngineeringOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.metadata"){Project r;return ProjectPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.revisions"){ProjectRevision r;return ProjectRevisionPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.logicalPoints"){LogicalPoint r;return LogicalPointPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.channels"){Channel r;return ChannelPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.nodeRuntimeArtifacts"){std::optional<NodeRuntimeArtifact> r;return NodeRuntimeArtifactPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.publicationTasks"){std::optional<PublicationTask> r;return PublicationTaskPackageCodec::decode(bytes,mode,&r);}
    for(const auto kind:{u"batch",u"node",u"operation"})if(id==PublicationBatchPackageCodec::descriptor(kind).participantId){std::optional<QJsonObject> r;return PublicationBatchPackageCodec::decode(kind,bytes,mode,&r);}
    if(id==u"identity.accounts"){IdentityPackageRecord r;return IdentityPackageCodec::decode(bytes,IdentityPackageImportMode::SameIdentityDomainRestore,rewrites,&r);}
    if(id==u"identity.authorization"){AuthorizationPackageRecord r;return AuthorizationPackageCodec::decode(bytes,AuthorizationPackageImportMode::SameIdentityDomainRestore,rewrites,&r);}
    if(id==u"identity.systemSubjects"){identity::SystemSubject r;return SystemSubjectPackageCodec::decode(bytes,SystemSubjectPackageImportMode::SameIdentityDomainBackupRestore,rewrites,&r);}
    if(id==u"identity.projectDirectory"){IdentityDirectoryPackageRecord r;return IdentityDirectoryPackageCodec::decode(bytes,false,rewrites,&r);}
    if(id==u"identity.administrationAudit"){std::optional<IdentityAuditPackageRecord> r;return IdentityAuditPackageCodec::decode(bytes,mode,&r);}
    if(id==u"screens.scenes"){screens::ScreenSceneRecord r;return ScreenScenePackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"equipment.directory"){equipment::EquipmentDirectoryRecord r;return EquipmentDirectoryPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"equipment.pointAssignments"){equipment::PointAssignmentRecord r;if(PointAssignmentPackageCodec::decode(bytes,mode,rewrites,&r))return true;PointAssignmentSegment segment;return PointAssignmentSegmentPackageCodec::decode(bytes,mode,rewrites,&segment);}
    if(id==u"equipment.scopeSecurity"){std::optional<EquipmentScopeSecurityArchive> r;return EquipmentScopeSecurityPackageCodec::decode(bytes,mode,&r);}
    if(id==u"equipment.scopePlans"){std::optional<EquipmentScopePlanArchive> r;return EquipmentScopePlanPackageCodec::decode(bytes,mode,&r);}
    if(id==u"equipment.scopeOperations"){std::optional<equipment::EquipmentScopeOperation> r;return EquipmentScopeOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"equipment.operations"){std::optional<equipment::EquipmentOperationRecord> r;return EquipmentOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.calculationConfiguration"){CalculationConfigurationRecord r;return CalculationConfigurationPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.calculationOperations"){std::optional<CalculationOperationRecord> r;return CalculationOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.forwardingConfiguration"){ForwardingConfigurationRecord r;return ForwardingConfigurationPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"project.forwardingOperations"){std::optional<ForwardingOperationRecord> r;return ForwardingOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"control.targets"){control::ControlTargetSet r;return ControlTargetPackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"control.commands"){std::optional<control::ControlCommand> r;return ControlCommandPackageCodec::decode(bytes,mode,&r);}
    if(id==u"control.recovery"){std::optional<control::ControlRecoveryRecord> r;return ControlRecoveryPackageCodec::decode(bytes,mode,&r);}
    if(id==u"control.targetOperations"){std::optional<ControlTargetOperationRecord> r;return ControlTargetOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.rules"){alarm::AlarmRuleRecord r;return AlarmRulePackageCodec::decode(bytes,mode,rewrites,&r);}
    if(id==u"alarm.runtimeStates"){std::optional<alarm::AlarmRuntimeRecord> r;return AlarmRuntimePackageCodec::decodeState(bytes,mode,&r);}
    if(id==u"alarm.transitions"){std::optional<alarm::AlarmTransitionRecord> r;return AlarmRuntimePackageCodec::decodeTransition(bytes,mode,&r);}
    if(id==u"alarm.recoveryRecords"){std::optional<alarm::AlarmRecoveryStoredRecord> r;return AlarmRecoveryPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.recoveryAnchors"){std::optional<alarm::AlarmRecoveryAnchorRecord> r;return AlarmRecoveryAnchorPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.recoveryCheckpoints"){std::optional<alarm::AlarmRecoveryCheckpointRecord> r;return AlarmRecoveryCheckpointPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.recoveryObservationStreams"){std::optional<alarm::RecoveryObservationStream> r;return RecoveryObservationStreamPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.recoveryObservations"){std::optional<QJsonObject> r;return RecoveryObservationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.recoveryObservationBoundaries"){std::optional<alarm::RecoveryObservationBoundaryRecord> r;return RecoveryObservationBoundaryPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.recoveryObservationOperations"){std::optional<alarm::ObservationRecoveryOperation> r;return RecoveryObservationOperationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.recoveryObservationInstallations"){std::optional<alarm::ObservationRecoveryInstallation> r;return RecoveryObservationInstallationPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.observationMonoHeads"){std::optional<alarm::ObservationMonoCheckpoint> r;return ObservationMonoHeadPackageCodec::decode(bytes,mode,&r);}
    if(id==u"alarm.observationMonoBoundaries"){std::optional<alarm::ObservationMonoBoundary> r;return ObservationMonoBoundaryPackageCodec::decode(bytes,mode,&r);}
    if(id==u"project.runtimeBundles"){RuntimeBundleArtifact a;return RuntimeBundlePackageCodec::decode(bytes,&a);}
    if(id==u"project.runtimeBundleBlocks"){RuntimeBundleBlockRecord b;return RuntimeBundlePackageCodec::decodeBlock(bytes,&b);}
    if(id==u"project.publicationBundleBindings"){std::optional<PublicationBundleBindingRecord> b;return RuntimeBundlePackageCodec::decodeBinding(bytes,&b,mode);}
    if(id==u"realtime.partitionCheckpoints"){std::optional<realtime::PartitionCheckpointRecord> r;return PartitionCheckpointPackageCodec::decode(bytes,mode,&r);}
    if(id==u"realtime.pointCheckpoints"){std::optional<realtime::PointCheckpoint> r;return PointCheckpointPackageCodec::decode(bytes,mode,&r);}
    if(id==u"history.retention"){std::optional<history::HistoryRetentionRecord> r;return HistoryRetentionPackageCodec::decode(bytes,mode,&r);}
    if(id==u"history.automaticCleanup")return project::AutomaticHistoryPackageCodec::valid(QJsonDocument::fromJson(bytes.toByteArray()).object());
    if(id==u"history.retentionTasks"){std::optional<history::RetentionTaskRecord> r;return RetentionTaskPackageCodec::decode(bytes,mode,&r);}
    if(id==u"history.calculatedSamples"){std::optional<history::HistorySample> r;return HistorySamplePackageCodec::decodeCalculated(bytes,mode,&r);}
    if(id==u"history.samples"){std::optional<history::HistorySample> r;return HistorySamplePackageCodec::decode(bytes,mode,&r);}
    if(id==u"event.inputs"){std::optional<event::EventInputBatch> r;return EventInputPackageCodec::decode(bytes,mode,&r);}
    if(id==u"event.inputStreamCheckpoints"){std::optional<event::EventInputStreamCheckpoint> r;return EventInputStreamPackageCodec::decode(bytes,mode,&r);}
    if(id==u"event.consumerCheckpoints"){std::optional<event::EventConsumerCheckpoint> r;return EventConsumerCheckpointPackageCodec::decode(bytes,mode,&r);}
    if(id==u"history.eventSamples"){std::optional<history::EventHistorySample> r;return EventHistorySamplePackageCodec::decode(bytes,mode,&r);}
    return false;
}
}
