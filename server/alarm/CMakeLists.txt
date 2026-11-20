powercommscada_add_module(powercommscada_alarm alarm)

target_sources(powercommscada_alarm PRIVATE
    src/AlarmCompositeEvidence.cpp
    src/AlarmCoverageEvidence.cpp
    src/AlarmInhibition.cpp
    src/AlarmConnectionEvidence.cpp
    include/powercommscada/alarm/AlarmRule.h
    include/powercommscada/alarm/AlarmStateMachine.h
    src/AlarmRule.cpp
    src/AlarmStateMachine.cpp
    include/powercommscada/alarm/AlarmRuleRecord.h
    include/powercommscada/alarm/IAlarmRuleRepository.h
    include/powercommscada/alarm/AlarmRuntimeRecord.h
    include/powercommscada/alarm/IAlarmRuntimeRepository.h
    include/powercommscada/alarm/AlarmRuntimeProcessor.h
    src/AlarmRuleRecord.cpp
    src/AlarmRuntimeRecord.cpp
    src/AlarmRuntimeProcessor.cpp
    include/powercommscada/alarm/AlarmEventRecovery.h
    include/powercommscada/alarm/IAlarmRecoveryRepository.h
    src/AlarmEventRecovery.cpp
    include/powercommscada/alarm/AlarmRecoveryAnchorRecord.h
    include/powercommscada/alarm/IAlarmRecoveryAnchorRepository.h
    src/AlarmRecoveryAnchorRecord.cpp
    include/powercommscada/alarm/AlarmAnchorReplay.h
    src/AlarmAnchorReplay.cpp
    include/powercommscada/alarm/AlarmRecoveryCheckpointRecord.h
    src/AlarmRecoveryCheckpointRecord.cpp
    include/powercommscada/alarm/AlarmCheckpointReplay.h
    src/AlarmCheckpointReplay.cpp
    include/powercommscada/alarm/AlarmTransitionQuery.h
    src/AlarmTransitionQuery.cpp
)
target_link_libraries(powercommscada_alarm PUBLIC powercommscada_realtime powercommscada_event powercommscada_integration_forward powercommscada_identity)

target_sources(powercommscada_alarm PRIVATE src/ObservationRecovery.cpp)
target_link_libraries(powercommscada_alarm PRIVATE powercomm_forwardwire ZLIB::ZLIB)

target_sources(powercommscada_alarm PRIVATE src/CalculatedAlarmEvidence.cpp)
target_sources(powercommscada_alarm PRIVATE src/ObservationMonoEvidence.cpp src/ObservationMonoCheckpoint.cpp src/ObservationMonoMachine.cpp)
