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
    src/ParsedFrame_p.h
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
    powercommscada_integration_forward powercommscada_project powercommforwarder_local_config powercomm_local_transport powercomm_pointtable Qt6::Core Qt6::Network PRIVATE ZLIB::ZLIB)

# Internal command admission is independently testable without an IEC listener.
add_library(powercommscada_forward_control_admission STATIC
    include/powercommscada/integration/forward/ForwardControlAdmission.h
    src/ForwardControlAdmission.cpp
    include/powercommscada/integration/forward/ForwardControlSession.h
    src/ForwardControlSession.cpp)
target_include_directories(powercommscada_forward_control_admission PUBLIC include)
target_link_libraries(powercommscada_forward_control_admission PUBLIC powercommscada_control)

# Older SDKs can still build monitoring-only. Native IEC104 control must use
# the checked setup, dispatch permit, and hot reload APIs from the same SDK.
option(POWERCOMMSCADA_REQUIRE_NATIVE_104_BRIDGE "Require a matched SDK for native IEC104 control" OFF)
set(_native_104_ready FALSE)
if(TARGET PowerComm::IEC104 AND TARGET PowerComm::App)
    get_target_property(_iec104_imported PowerComm::IEC104 IMPORTED)
    get_target_property(_app_imported PowerComm::App IMPORTED)
    if(_iec104_imported AND _app_imported)
        include(CheckCXXSourceCompiles)
        include(CMakePushCheckState)
        cmake_push_check_state(RESET)
        set(CMAKE_REQUIRED_LIBRARIES PowerComm::App PowerComm::IEC104)
        unset(POWERCOMMSCADA_CHECKED_RELAY_SDK CACHE)
        check_cxx_source_compiles([=[
#include <powercomm/iec104/iec104server.h>
#include <powercomm/app/runtime/channelmanager.h>
#if !defined(POWERCOMM_IEC104_EXTERNAL_DISPATCH_PERMIT_V1) || !defined(POWERCOMM_IEC104_CONTROL_HOT_RELOAD_V1) || !defined(POWERCOMM_APP_IEC104_CHECKED_SERVER_SETUP_V1)
#error Native IEC104 control requires the checked relay SDK
#endif
int main() {
    PowerComm::App::ChannelManager manager;
    PowerComm::Iec104::Iec104Server server;
    const auto setup = manager.setCheckedIec104ServerSetup({}, {});
    const auto reload = manager.withRunningIec104Server({}, 0, {});
#if defined(POWERCOMM_IEC104_EXTERNAL_DIRECT_V1)
    if (server.configureExternalControlCommandsWithModes({}, {}, {}, {})
        && server.reloadExternalControlCommandsWithModes({}, {}, {}, {})) return 1;
#endif
    return !setup || bool(reload) || bool(server.claimExternalExecute(0, 0))
        || server.reloadExternalControlCommands({}, {});
}
]=] POWERCOMMSCADA_CHECKED_RELAY_SDK)
        cmake_pop_check_state()
        set(_native_104_ready ${POWERCOMMSCADA_CHECKED_RELAY_SDK})
    elseif(NOT _iec104_imported AND NOT _app_imported)
        get_target_property(_app_dir PowerComm::App SOURCE_DIR)
        get_target_property(_iec104_dir PowerComm::IEC104 SOURCE_DIR)
        set(_app_header "${_app_dir}/include/powercomm/app/runtime/channelmanager.h")
        set(_core_header "${_iec104_dir}/include/powercomm/iec104/iec104server.h")
        if(EXISTS "${_app_header}" AND EXISTS "${_core_header}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_app_header}" "${_core_header}")
            file(STRINGS "${_app_header}" _checked_setup REGEX "^#define POWERCOMM_APP_IEC104_CHECKED_SERVER_SETUP_V1 1$")
            file(STRINGS "${_core_header}" _dispatch_permit REGEX "^#define POWERCOMM_IEC104_EXTERNAL_DISPATCH_PERMIT_V1 1$")
            file(STRINGS "${_core_header}" _hot_reload REGEX "^#define POWERCOMM_IEC104_CONTROL_HOT_RELOAD_V1 1$")
            if(_checked_setup AND _dispatch_permit AND _hot_reload)
                set(_native_104_ready TRUE)
            endif()
        endif()
    endif()
endif()
if(_native_104_ready)
    add_library(powercommscada_forward_iec104_control STATIC
        include/powercommscada/integration/forward/ForwardIec104ControlBridge.h
        src/ForwardIec104ControlBridge.cpp)
    target_link_libraries(powercommscada_forward_iec104_control PUBLIC
        powercommscada_forward_control_admission PowerComm::IEC104)
elseif(POWERCOMMSCADA_REQUIRE_NATIVE_104_BRIDGE)
    message(FATAL_ERROR "Native IEC104 control requires matching PowerCommFramework Core >= 1.5.1 and App >= 0.10.1 with the checked relay APIs. Rebuild/install both from one checkout.")
else()
    message(STATUS "Native IEC104 control disabled: matching checked relay SDK APIs not available")
endif()

# Closed-by-default authenticated control ingress; never linked into a running
# product until its production credential and policy owners are configured.
add_library(powercommscada_forward_control_gateway STATIC
    include/powercommscada/integration/forward/ForwardControlGateway.h
    src/ForwardControlGateway.cpp)
target_link_libraries(powercommscada_forward_control_gateway PUBLIC
    powercommscada_forward_control_admission powercommscada_transport_qttlsframe)
