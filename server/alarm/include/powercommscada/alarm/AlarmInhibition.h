#pragma once
#include "powercommscada/alarm/AlarmStateMachine.h"

namespace powercommscada::alarm {
enum class AlarmInhibitionStatus { Allowed, Suppressed, Unknown };
// The caller separately proves both machines are current in the live pipeline.
AlarmInhibitionStatus evaluateAlarmInhibition(const AlarmRule &target, const AlarmState &,
    const AlarmRule *source, const AlarmState *);
QString alarmInhibitionStatusName(AlarmInhibitionStatus);
} // namespace powercommscada::alarm
