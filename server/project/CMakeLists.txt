powercommscada_add_module(powercommscada_project)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/PlainInstanceRecords.h
    src/package/PlainInstanceRecords.cpp)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ForwardBackupInventory.h
    src/package/ForwardBackupInventory.cpp
    include/powercommscada/project/ForwardConfigurationCapture.h
    src/package/ForwardConfigurationCapture.cpp
    include/powercommscada/project/ForwardConfigurationZip.h
    src/package/ForwardConfigurationZip.cpp
    include/powercommscada/project/ForwardConfigurationImport.h
    src/package/ForwardConfigurationImport.cpp)
target_link_libraries(powercommscada_project PRIVATE ZLIB::ZLIB)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/HistorySelection.h
    src/catalog/HistorySelection.cpp)
target_sources(powercommscada_project PRIVATE include/powercommscada/project/IPackageRecoveryRuntimeGuard.h)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/RecoveryEpochFence.h
    src/recovery/RecoveryEpochFence.cpp)

# Embed the same data vocabulary consumed by the Web; no runtime file or JS engine.
set(_point_name_rules "${PROJECT_SOURCE_DIR}/contracts/point-recognition/v1/rules.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_point_name_rules}")
file(READ "${_point_name_rules}" POINT_NAME_VOCABULARY)
configure_file(src/engineering/PointNameVocabulary.h.in "${CMAKE_CURRENT_BINARY_DIR}/PointNameVocabulary.h" @ONLY)
target_include_directories(powercommscada_project PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_sources(powercommscada_project PRIVATE src/engineering/PointNameRecognition.cpp
    include/powercommscada/project/PointNameRecognition.h)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/AuxiliarySite.h
    src/engineering/AuxiliarySite.cpp
    include/powercommscada/project/EngineeringSetup.h
    include/powercommscada/project/EngineeringGenerationOperation.h
    src/engineering/EngineeringGenerationOperation.cpp
    include/powercommscada/project/EngineeringGenerationRecoveryProof.h
    src/engineering/EngineeringGenerationRecoveryProof.cpp
    include/powercommscada/project/EngineeringSourceOrder.h
    include/powercommscada/project/IEngineeringSetupRepository.h
    src/engineering/EngineeringSetup.cpp src/engineering/EngineeringPlanner.cpp src/engineering/AuxiliaryPointMatching.cpp src/engineering/EngineeringGenerated.cpp src/engineering/EngineeringSourceOrder.cpp
    src/engineering/EngineeringStructureDigest.cpp
    src/engineering/EngineeringPointBaseline.cpp
    src/engineering/EngineeringStaging.cpp
    src/engineering/EngineeringReview.cpp
    src/engineering/EngineeringPreparation.cpp
    src/engineering/EngineeringVerification.cpp
    src/engineering/EngineeringInspection.cpp
    src/engineering/EngineeringPointFields.cpp src/engineering/EngineeringAutomaticPointTable.cpp
    src/engineering/PointFilePreview.cpp
    src/engineering/EngineeringInspectionSemantics.cpp
    src/package/EngineeringSetupPackageCodec.cpp
    src/package/EngineeringGenerationArchive.cpp)
target_link_libraries(powercommscada_project PUBLIC powercomm_pointtable PRIVATE Qt6::Network PowerComm::AppModel)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/IPackageRecoveryTargetRepository.h
    src/recovery/PackageRecoveryTargetSnapshot.cpp
    include/powercommscada/project/PackageRecoveryCatalog.h
    src/recovery/PackageRecoveryCatalog.cpp
    include/powercommscada/project/PackageRecoverySourceCatalog.h
    src/recovery/PackageRecoverySourceCatalog.cpp
    src/package/PackageSensitiveKeyPrivate.h
    include/powercommscada/project/PackageRecoveryPlan.h
    src/recovery/PackageRecoveryPlan.cpp
    include/powercommscada/project/PackageRecoveryPlanningService.h
    src/recovery/PackageRecoveryPlanningService.cpp)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/PackageJob.h src/package/PackageJob.cpp
    include/powercommscada/project/IPackageJobRepository.h
    include/powercommscada/project/PackageJobPackageCodec.h src/package/PackageJobPackageCodec.cpp)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/PackageOperationAuthorization.h
    src/package/PackageOperationAuthorization.cpp)
target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ProductionPackagePayloadValidator.h src/package/ProductionPackagePayloadValidator.cpp
    include/powercommscada/project/PackageImportStaging.h src/package/PackageImportStaging.cpp
    include/powercommscada/project/PackageImportPreparationService.h src/package/PackageImportPreparationService.cpp)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ProductionPackageParticipants.h
    src/package/ProductionPackageParticipants.cpp
    include/powercommscada/project/EventInputStreamPackageCodec.h
    src/package/EventInputStreamPackageCodec.cpp
    include/powercommscada/project/EncryptedPackageCapture.h
    src/package/EncryptedPackageCapture.cpp)
target_link_libraries(powercommscada_project PRIVATE OpenSSL::Crypto)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ControlPackageCodec.h
    src/package/ControlPackageCodec.cpp)
target_link_libraries(powercommscada_project PUBLIC powercommscada_control)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/ForwardingConfiguration.h
    include/powercommscada/project/IForwardingRepository.h
    src/catalog/ForwardingConfiguration.cpp
    src/catalog/ForwardingRanges.cpp
    include/powercommscada/project/ForwardingConfigurationPackageCodec.h
    include/powercommscada/project/ForwardingOperationPackageCodec.h
    src/package/ForwardingConfigurationPackageCodec.cpp
    src/package/ForwardingOperationPackageCodec.cpp)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/EquipmentDirectoryPackageCodec.h
    include/powercommscada/project/EquipmentOperationPackageCodec.h
    src/package/EquipmentDirectoryPackageCodec.cpp
    src/package/EquipmentOperationPackageCodec.cpp)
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
    src/package/PackageParticipantRegistry.cpp
    src/package/AuthorizationPackageCodec.cpp
    src/package/IdentityPackageCodec.cpp
    src/package/IdentityAdministrationPackageCodec.cpp
    src/package/PackageImportWorkflow.cpp
    src/package/PackageManifest.cpp
    src/catalog/Project.cpp
    src/catalog/ProjectRevision.cpp
    src/publication/ForwardPublicationWorkflow.cpp
    src/catalog/DraftRuntimeModelService.cpp
    src/catalog/DraftArtifactWorker.cpp
    src/catalog/NodeRuntimeArtifact.cpp
    src/package/NodeRuntimeArtifactPackageCodec.cpp
    src/publication/PublicationTask.cpp
    src/publication/PublicationPreparationGate.cpp
    src/publication/PublicationPreparationWorker.cpp
    src/package/PublicationTaskPackageCodec.cpp
    src/package/PointCheckpointPackageCodec.cpp
    src/package/HistorySamplePackageCodec.cpp
    src/package/EventInputPackageCodec.cpp
    src/package/EventConsumerCheckpointPackageCodec.cpp
    src/package/EventHistorySamplePackageCodec.cpp
    src/catalog/LogicalPoint.cpp
    src/catalog/Channel.cpp
    src/package/ChannelPackageCodec.cpp
    src/package/ScreenScenePackageCodec.cpp
    src/package/AlarmRulePackageCodec.cpp
    src/package/AlarmRuntimePackageCodec.cpp
    src/recovery/AlarmRecoveryPackageCodec.cpp
    src/recovery/AlarmRecoveryAnchorPackageCodec.cpp
    include/powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h
    src/recovery/AlarmRecoveryCheckpointPackageCodec.cpp
    src/package/LogicalPointPackageCodec.cpp
    src/package/ProjectRevisionPackageCodec.cpp
    src/package/ProjectPackageCodec.cpp
    src/catalog/ReferenceRewriteMap.cpp
)

target_link_libraries(powercommscada_project
    PUBLIC powercommscada_persistence powercommscada_identity
           powercommscada_integration_forward powercommscada_history powercommscada_event)
target_link_libraries(powercommscada_project PUBLIC powercommscada_screens)
target_link_libraries(powercommscada_project PUBLIC powercommscada_alarm)
target_sources(powercommscada_project PRIVATE src/catalog/CalculationConfiguration.cpp
    src/publication/PublicationBatch.cpp src/package/PublicationBatchPackageCodec.cpp src/package/RetentionTaskPackageCodec.cpp src/catalog/RetentionCatalogProof.cpp
    src/package/CalculationConfigurationPackageCodec.cpp src/package/CalculationOperationPackageCodec.cpp
    src/recovery/RecoveryObservationPackageCodec.cpp src/package/ObservationMonoPackageCodec.cpp src/package/HistoryRetentionPackageCodec.cpp)
target_link_libraries(powercommscada_project PUBLIC powercommscada_rules)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/PackageRecoveryIsolation.h
    include/powercommscada/project/IPackageRecoveryIsolationRepository.h
    include/powercommscada/project/PackageRecoveryIsolationService.h
    src/recovery/PackageRecoveryIsolation.cpp
    src/recovery/PackageRecoveryIsolationService.cpp
    include/powercommscada/project/PackageRecoveryStoredSourceService.h
    src/recovery/PackageRecoveryStoredSourceService.cpp
    src/recovery/PackageRecoveryIsolationReceipt.cpp)

target_sources(powercommscada_project PRIVATE
 src/package/EquipmentScopePackageCodec.cpp
 include/powercommscada/project/EquipmentScopePackageCodec.h)

target_sources(powercommscada_project PRIVATE src/catalog/RcdInspection.cpp include/powercommscada/project/RcdInspection.h)
target_link_libraries(powercommscada_project PRIVATE PowerComm::Data)

target_sources(powercommscada_project PRIVATE src/package/RuntimeBundlePackageCodec.cpp)

target_sources(powercommscada_project PRIVATE src/package/ReportPackageCodec.cpp)
target_sources(powercommscada_project PRIVATE src/package/ForwardNodePackageCodec.cpp)
target_link_libraries(powercommscada_project PRIVATE powercommscada_report)

target_sources(powercommscada_project PRIVATE src/package/StatisticsPackageCodec.cpp)
target_link_libraries(powercommscada_project PRIVATE powercommscada_statistics)

target_sources(powercommscada_project PRIVATE src/engineering/SclAcquisition.cpp)
target_link_libraries(powercommscada_project PRIVATE Qt6::Xml)
