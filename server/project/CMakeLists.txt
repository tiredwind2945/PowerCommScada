powercommscada_add_module(powercommscada_project project)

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
    src/LogicalPointPackageCodec.cpp
    src/ProjectRevisionPackageCodec.cpp
    src/ProjectPackageCodec.cpp
    src/ReferenceRewriteMap.cpp
)

target_link_libraries(powercommscada_project
    PUBLIC powercommscada_persistence powercommscada_identity
           powercommscada_integration_forward powercommscada_history powercommscada_event)
target_link_libraries(powercommscada_project PUBLIC powercommscada_screens)

target_sources(powercommscada_project PRIVATE
    include/powercommscada/project/AlarmRecoveryAnchorPackageCodec.h
    include/powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h
    include/powercommscada/project/AlarmRecoveryPackageCodec.h
    include/powercommscada/project/AlarmRulePackageCodec.h
    include/powercommscada/project/AlarmRuntimePackageCodec.h
    src/AlarmRecoveryAnchorPackageCodec.cpp
    src/AlarmRecoveryCheckpointPackageCodec.cpp
    src/AlarmRecoveryPackageCodec.cpp
    src/AlarmRulePackageCodec.cpp
    src/AlarmRuntimePackageCodec.cpp
)
target_link_libraries(powercommscada_project PUBLIC powercommscada_alarm)
