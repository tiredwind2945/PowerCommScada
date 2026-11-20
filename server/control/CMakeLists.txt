powercommscada_add_module(powercommscada_control control)

target_sources(powercommscada_control PRIVATE
    include/powercommscada/control/Control.h
    include/powercommscada/control/IControlRepository.h
    include/powercommscada/control/ControlService.h
    src/Control.cpp
    src/ControlOperation.cpp
    include/powercommscada/control/ControlConfiguration.h
    src/ControlConfiguration.cpp
    src/ControlSceneRun.cpp
    include/powercommscada/control/ControlSceneRun.h
    src/ControlTargetV2.cpp
    include/powercommscada/control/ControlOperation.h
    src/ControlService.cpp)
target_link_libraries(powercommscada_control PUBLIC powercommscada_identity powercommscada_persistence powercommscada_realtime)

target_sources(powercommscada_control PRIVATE src/ProtocolControlAuthorization.cpp include/powercommscada/control/ProtocolControlAuthorization.h)
target_link_libraries(powercommscada_control PUBLIC powercomm_controlwire)

target_sources(powercommscada_control PRIVATE src/ControlRecoveryService.cpp include/powercommscada/control/ControlRecoveryService.h include/powercommscada/control/ControlRecoveryEvidence.h)
