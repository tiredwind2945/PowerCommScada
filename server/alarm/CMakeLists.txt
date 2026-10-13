powercommscada_add_module(powercommscada_alarm alarm)

target_sources(powercommscada_alarm PRIVATE
    include/powercommscada/alarm/AlarmAnchorReplay.h
    include/powercommscada/alarm/AlarmCheckpointReplay.h
    include/powercommscada/alarm/AlarmEventRecovery.h
    include/powercommscada/alarm/AlarmRecoveryAnchorRecord.h
    include/powercommscada/alarm/AlarmRecoveryCheckpointRecord.h
    include/powercommscada/alarm/AlarmRule.h
    include/powercommscada/alarm/AlarmRuleRecord.h
    include/powercommscada/alarm/AlarmRuntimeProcessor.h
    include/powercommscada/alarm/AlarmRuntimeRecord.h
    include/powercommscada/alarm/AlarmStateMachine.h
    include/powercommscada/alarm/AlarmTransitionQuery.h
    include/powercommscada/alarm/IAlarmRecoveryAnchorRepository.h
    include/powercommscada/alarm/IAlarmRecoveryRepository.h
    include/powercommscada/alarm/IAlarmRuleRepository.h
    include/powercommscada/alarm/IAlarmRuntimeRepository.h
    src/AlarmAnchorReplay.cpp
    src/AlarmCheckpointReplay.cpp
    src/AlarmEventRecovery.cpp
    src/AlarmRecoveryAnchorRecord.cpp
    src/AlarmRecoveryCheckpointRecord.cpp
    src/AlarmRule.cpp
    src/AlarmRuleRecord.cpp
    src/AlarmRuntimeProcessor.cpp
    src/AlarmRuntimeRecord.cpp
    src/AlarmStateMachine.cpp
    src/AlarmTransitionQuery.cpp
)
target_link_libraries(powercommscada_alarm PUBLIC powercommscada_realtime powercommscada_event powercommscada_integration_forward powercommscada_identity)
