powercommscada_add_module(powercommscada_integration_forward)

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

# Internal command admission is independently testable without an IEC listener.
add_library(powercommscada_forward_control_admission STATIC
    include/powercommscada/integration/forward/ForwardControlAdmission.h
    src/ForwardControlAdmission.cpp
    include/powercommscada/integration/forward/ForwardControlSession.h
    src/ForwardControlSession.cpp)
target_include_directories(powercommscada_forward_control_admission PUBLIC include)
target_link_libraries(powercommscada_forward_control_admission PUBLIC powercommscada_control)

# New external execution is an optional capability of the Framework source
# checkout. Keep the locked/older deployment profile free of new API references.
if(TARGET PowerComm::IEC104 AND EXISTS "${POWERCOMMFRAMEWORK_SOURCE_DIR}/core/include/powercomm/iec104/iec104server.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${POWERCOMMFRAMEWORK_SOURCE_DIR}/core/include/powercomm/iec104/iec104server.h")
    file(STRINGS "${POWERCOMMFRAMEWORK_SOURCE_DIR}/core/include/powercomm/iec104/iec104server.h"
        _external_control_api REGEX "^#define POWERCOMM_IEC104_EXTERNAL_SINGLE_COMMAND_V1 1$")
    if(_external_control_api)
        add_library(powercommscada_forward_iec104_control STATIC
            include/powercommscada/integration/forward/ForwardIec104ControlBridge.h
            src/ForwardIec104ControlBridge.cpp)
        target_link_libraries(powercommscada_forward_iec104_control PUBLIC
            powercommscada_forward_control_admission PowerComm::IEC104)
    endif()
endif()

# Closed-by-default authenticated control ingress; never linked into a running
# product until its production credential and policy owners are configured.
add_library(powercommscada_forward_control_gateway STATIC
    include/powercommscada/integration/forward/ForwardControlGateway.h
    src/ForwardControlGateway.cpp)
target_link_libraries(powercommscada_forward_control_gateway PUBLIC
    powercommscada_forward_control_admission powercommscada_transport_qttlsframe)
