powercommscada_add_module(powercommscada_project project)
target_sources(powercommscada_project PRIVATE include/powercommscada/project/IPackageRecoveryRuntimeGuard.h)

# Embed the same data vocabulary consumed by the Web; no runtime file or JS engine.
set(_point_name_rules "${PROJECT_SOURCE_DIR}/web/shared/point-recognition/rules.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_point_name_rules}")
file(READ "${_point_name_rules}" POINT_NAME_VOCABULARY)
configure_file(src/PointNameVocabulary.h.in "${CMAKE_CURRENT_BINARY_DIR}/PointNameVocabulary.h" @ONLY)
target_include_directories(powercommscada_project PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(powercommscada_project PRIVATE src/PointNameRecognition.cpp
    include/powercommscada/project/PointNameRecognition.h)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/EngineeringSetup.h
    include/powercommscada/project/IEngineeringSetupRepository.h
    src/EngineeringSetup.cpp src/EngineeringPlanner.cpp src/EngineeringGenerated.cpp
    src/EngineeringStructureDigest.cpp
    src/EngineeringSetupPackageCodec.cpp)
target_link_libraries(powercommscada_project PRIVATE powercomm_pointtable Qt6::Network PowerComm::AppModel)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/IPackageRecoveryTargetRepository.h
    src/PackageRecoveryTargetSnapshot.cpp
    include/powercommscada/project/PackageRecoveryCatalog.h
    src/PackageRecoveryCatalog.cpp
    include/powercommscada/project/PackageRecoverySourceCatalog.h
    src/PackageRecoverySourceCatalog.cpp
    src/PackageSensitiveKeyPrivate.h
    include/powercommscada/project/PackageRecoveryPlan.h
    src/PackageRecoveryPlan.cpp
    include/powercommscada/project/PackageRecoveryPlanningService.h
    src/PackageRecoveryPlanningService.cpp)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/PackageJob.h src/PackageJob.cpp
    include/powercommscada/project/IPackageJobRepository.h
    include/powercommscada/project/PackageJobPackageCodec.h src/PackageJobPackageCodec.cpp)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/PackageOperationAuthorization.h
    src/PackageOperationAuthorization.cpp)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ProductionPackagePayloadValidator.h src/ProductionPackagePayloadValidator.cpp
    include/powercommscada/project/PackageImportStaging.h src/PackageImportStaging.cpp
    include/powercommscada/project/PackageImportPreparationService.h src/PackageImportPreparationService.cpp)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ProductionPackageParticipants.h
    src/ProductionPackageParticipants.cpp
    include/powercommscada/project/EventInputStreamPackageCodec.h
    src/EventInputStreamPackageCodec.cpp
    include/powercommscada/project/EncryptedPackageCapture.h
    src/EncryptedPackageCapture.cpp)
target_link_libraries(powercommscada_project PRIVATE OpenSSL::Crypto)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ControlPackageCodec.h
    src/ControlPackageCodec.cpp)
target_link_libraries(powercommscada_project PUBLIC powercommscada_control)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ForwardingConfiguration.h
    include/powercommscada/project/IForwardingRepository.h
    src/ForwardingConfiguration.cpp
    include/powercommscada/project/ForwardingConfigurationPackageCodec.h
    include/powercommscada/project/ForwardingOperationPackageCodec.h
    src/ForwardingConfigurationPackageCodec.cpp
    src/ForwardingOperationPackageCodec.cpp)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/EquipmentDirectoryPackageCodec.h
    include/powercommscada/project/EquipmentOperationPackageCodec.h
    src/EquipmentDirectoryPackageCodec.cpp
    src/EquipmentOperationPackageCodec.cpp)
target_link_libraries(powercommscada_project PUBLIC powercommscada_equipment)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/IProjectRepository.h
    include/powercommscada/project/IProjectRevisionRepository.h
    include/powercommscada/project/ILogicalPointRepository.h
    include/powercommscada/project/IChannelRepository.h
    include/powercommscada/project/Channel.h
    include/powercommscada/project/ChannelPackageCodec.h
    include/powercommscada/project/ScreenScenePackageCodec.h
    include/powercommscada/project/LogicalPoint.h
    include/powercommscada/project/RuntimeCatalog.h
    include/powercommscada/project/LogicalPointPackageCodec.h
    include/powercommscada/project/AuthorizationPackageCodec.h
    include/powercommscada/project/IdentityPackageCodec.h
    include/powercommscada/project/IdentityAdministrationPackageCodec.h
    include/powercommscada/project/PackageImportWorkflow.h
    include/powercommscada/project/PackageManifest.h
    include/powercommscada/project/PackageParticipantRegistry.h
    include/powercommscada/project/Project.h
    include/powercommscada/project/ProjectRevision.h
    include/powercommscada/project/ForwardPublicationWorkflow.h
    include/powercommscada/project/DraftRuntimeModelService.h
    include/powercommscada/project/DraftArtifactWorker.h
    include/powercommscada/project/NodeRuntimeArtifact.h
    include/powercommscada/project/INodeRuntimeArtifactRepository.h
    include/powercommscada/project/NodeRuntimeArtifactPackageCodec.h
    include/powercommscada/project/PublicationTask.h
    include/powercommscada/project/IPublicationTaskRepository.h
    include/powercommscada/project/PublicationPreparationGate.h
    include/powercommscada/project/PublicationPreparationWorker.h
    include/powercommscada/project/PublicationTaskPackageCodec.h
    include/powercommscada/project/PointCheckpointPackageCodec.h
    include/powercommscada/project/HistorySamplePackageCodec.h
    include/powercommscada/project/ProjectRevisionPackageCodec.h
    include/powercommscada/project/ProjectPackageCodec.h
    include/powercommscada/project/ReferenceRewriteMap.h
    src/PackageParticipantRegistry.cpp
    src/AuthorizationPackageCodec.cpp
    src/IdentityPackageCodec.cpp
    src/IdentityAdministrationPackageCodec.cpp
    src/PackageImportWorkflow.cpp
    src/PackageManifest.cpp
    src/Project.cpp
    src/ProjectRevision.cpp
    src/ForwardPublicationWorkflow.cpp
    src/DraftRuntimeModelService.cpp
    src/DraftArtifactWorker.cpp
    src/NodeRuntimeArtifact.cpp
    src/NodeRuntimeArtifactPackageCodec.cpp
    src/PublicationTask.cpp
    src/PublicationPreparationGate.cpp
    src/PublicationPreparationWorker.cpp
    src/PublicationTaskPackageCodec.cpp
    src/PointCheckpointPackageCodec.cpp
    src/HistorySamplePackageCodec.cpp
    src/EventInputPackageCodec.cpp
    src/EventConsumerCheckpointPackageCodec.cpp
    src/EventHistorySamplePackageCodec.cpp
    src/LogicalPoint.cpp
    src/Channel.cpp
    src/ChannelPackageCodec.cpp
    src/ScreenScenePackageCodec.cpp
    src/AlarmRulePackageCodec.cpp
    src/AlarmRuntimePackageCodec.cpp
    src/AlarmRecoveryPackageCodec.cpp
    src/AlarmRecoveryAnchorPackageCodec.cpp
    include/powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h
    src/AlarmRecoveryCheckpointPackageCodec.cpp
    src/LogicalPointPackageCodec.cpp
    src/ProjectRevisionPackageCodec.cpp
    src/ProjectPackageCodec.cpp
    src/ReferenceRewriteMap.cpp
)

target_link_libraries(powercommscada_project
    PUBLIC powercommscada_persistence powercommscada_identity
           powercommscada_integration_forward powercommscada_history powercommscada_event)
target_link_libraries(powercommscada_project PUBLIC powercommscada_screens)
target_link_libraries(powercommscada_project PUBLIC powercommscada_alarm)
target_sources(powercommscada_project PRIVATE src/CalculationConfiguration.cpp
    src/PublicationBatch.cpp src/PublicationBatchPackageCodec.cpp src/RetentionTaskPackageCodec.cpp src/RetentionCatalogProof.cpp
    src/CalculationConfigurationPackageCodec.cpp src/CalculationOperationPackageCodec.cpp
    src/RecoveryObservationPackageCodec.cpp src/ObservationMonoPackageCodec.cpp src/HistoryRetentionPackageCodec.cpp)
target_link_libraries(powercommscada_project PUBLIC powercommscada_rules)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/PackageRecoveryIsolation.h
    include/powercommscada/project/IPackageRecoveryIsolationRepository.h
    include/powercommscada/project/PackageRecoveryIsolationService.h
    src/PackageRecoveryIsolation.cpp
    src/PackageRecoveryIsolationService.cpp
    include/powercommscada/project/PackageRecoveryStoredSourceService.h
    src/PackageRecoveryStoredSourceService.cpp
    src/PackageRecoveryIsolationReceipt.cpp)

target_sources(powercommscada_project PRIVATE
 src/EquipmentScopePackageCodec.cpp
 include/powercommscada/project/EquipmentScopePackageCodec.h)

target_sources(powercommscada_project PRIVATE src/RcdInspection.cpp include/powercommscada/project/RcdInspection.h)
target_link_libraries(powercommscada_project PRIVATE PowerComm::Data)
