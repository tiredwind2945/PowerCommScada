powercommscada_add_module(powercommscada_integration_forward integration/forward)

target_sources(powercommscada_integration_forward PRIVATE
    include/powercommscada/integration/forward/ForwardSessionCloseReason.h
    src/ConfigState.cpp
    include/powercommscada/integration/forward/ConfigState.h
    include/powercommscada/integration/forward/PointUpdateBatch.h
    include/powercommscada/integration/forward/PointBatchSequenceGate.h
    include/powercommscada/integration/forward/PointSnapshotTransfer.h
    include/powercommscada/integration/forward/PointSnapshotStaging.h
    include/powercommscada/integration/forward/PointSnapshotInstaller.h
    include/powercommscada/integration/forward/PointBatchApplier.h
    include/powercommscada/integration/forward/PointStreamReceiver.h
    include/powercommscada/integration/forward/PartitionFrameReceiver.h
    include/powercommscada/integration/forward/PartitionFrameWorkerGroup.h
    include/powercommscada/integration/forward/SharedPartitionFrameWorkerGroup.h
    include/powercommscada/integration/forward/PointSnapshotCursor.h
    include/powercommscada/integration/forward/ForwardHello.h
    include/powercommscada/integration/forward/ForwardSessionGuard.h
    include/powercommscada/integration/forward/ConfigPublication.h
    include/powercommscada/integration/forward/RuntimeModelValidator.h
    include/powercommscada/integration/forward/RuntimeModelBuilder.h
    include/powercommscada/integration/forward/ForwardTlsSession.h
    include/powercommscada/integration/forward/PointResume.h
    include/powercommscada/integration/forward/EventBatch.h
    include/powercommscada/integration/forward/DataAck.h
    include/powercommscada/integration/forward/EventBatchSequenceGate.h
    src/ForwardWireFields_p.h
    src/ForwardWireFields.cpp
    src/PointUpdateBatch.cpp
    src/PointEvidenceBatch.cpp
    src/PointBatchSequenceGate.cpp
    src/PointSnapshotTransfer.cpp
    src/PointSnapshotStaging.cpp
    src/PointSnapshotInstaller.cpp
    src/PointBatchApplier.cpp
    src/PointStreamReceiver.cpp
    src/PartitionFrameReceiver.cpp
    src/PartitionFrameWorkerGroup.cpp
    src/SharedPartitionFrameWorkerGroup.cpp
    src/PointSnapshotCursor.cpp
    src/ForwardHello.cpp
    src/ForwardSessionGuard.cpp
    src/ConfigPublication.cpp
    src/RuntimeModelValidator.cpp
    src/RuntimeModelBuilder.cpp
    src/RuntimeBundleBuilder.cpp
    src/ForwardTlsSession.cpp
    src/ChannelStateReceiver.cpp
    src/PointResume.cpp
    src/EventHistorySampleCodec.cpp
    src/EventBatch.cpp
    src/DataAck.cpp
    src/EventBatchSequenceGate.cpp
    include/powercommscada/integration/forward/AlarmRecoveryAnchor.h
    src/AlarmRecoveryAnchor.cpp
)


target_link_libraries(powercommscada_integration_forward PUBLIC
    powercommscada_realtime powercommscada_history powercomm_controlwire powercomm_forwardwire
    powercommscada_transport_qttlsframe)

if(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    target_link_libraries(powercommscada_integration_forward PRIVATE PowerComm::App powercomm_forwardmodel)
    target_compile_definitions(powercommscada_integration_forward PRIVATE
        POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
endif()

# Local-only configuration projection is separate from the managed-node path.
add_library(powercommscada_forward_local_model STATIC
    include/powercommscada/integration/forward/LocalForwardRuntimeModel.h
    include/powercommscada/integration/forward/LocalRuntimeClient.h
    include/powercommscada/integration/forward/LocalForwardCoordinator.h
    include/powercommscada/integration/forward/LocalForwardPointImport.h
    src/LocalForwardRuntimeModel.cpp src/LocalRuntimeClient.cpp src/LocalForwardCoordinator.cpp
    src/LocalForwardPointImport.cpp
    src/LocalForwardPointReimport.cpp)
target_include_directories(powercommscada_forward_local_model PUBLIC include)
target_link_libraries(powercommscada_forward_local_model PUBLIC
    powercommscada_integration_forward powercommscada_project powercommforwarder_local_config powercomm_local_transport powercomm_pointtable Qt6::Core Qt6::Network)
