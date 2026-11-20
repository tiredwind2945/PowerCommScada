#pragma once

#include "powercommscada/alarm/AlarmStateMachine.h"

#include <QJsonObject>

namespace powercommscada::alarm {

inline constexpr qsizetype MaximumAlarmRuntimeRules = MaximumConfiguredAlarmRules;
inline constexpr qsizetype MaximumAlarmStateBytes = 64 * 1024;
inline constexpr qsizetype MaximumAlarmTransitionBytes = 128 * 1024;

struct AlarmRuntimeRecord
{
    AlarmRule rule;
    AlarmState state;
    QByteArray checkpointBytes;
};

struct AlarmTransitionRecord
{
    quint64 ordinal = 0;
    AlarmRule rule;
    AlarmTransition transition;
};

bool validateAlarmRuntimeRecord(const AlarmRuntimeRecord &record);
bool validateAlarmTransition(const AlarmRule &rule, const AlarmTransition &transition);
QByteArray encodeAlarmRuntimeRecord(const AlarmRuntimeRecord &record);
bool decodeAlarmRuntimeRecord(QByteArrayView bytes, AlarmRuntimeRecord *record);
QByteArray encodeAlarmTransitionRecord(const AlarmTransitionRecord &record);
bool decodeAlarmTransitionRecord(QByteArrayView bytes, AlarmTransitionRecord *record);

// Public JSON preserves typed values, raw quality and independent timestamps.
// Checkpoint bytes and internal persistence digests are never returned to Web.
QJsonObject encodeAlarmStateJson(const AlarmRuntimeRecord &record);
QJsonObject encodeAlarmTransitionJson(const AlarmTransitionRecord &record);

} // namespace powercommscada::alarm
