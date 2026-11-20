#pragma once

#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/alarm/AlarmRuntimeRecord.h"

namespace powercommscada::alarm {
inline constexpr qsizetype MaximumAlarmRecoveryCheckpointBytes=128*1024;
inline constexpr qsizetype MaximumAlarmRecoveryCheckpoints=MaximumConfiguredAlarmRules;
struct AlarmRecoveryCheckpointRecord {
    quint64 anchorOrdinal=0;
    QString checkpointId;
    integration::forward_::AlarmRecoveryAnchor anchor;
    realtime::UtcInstant capturedTime;
    AlarmRuntimeRecord runtime;
};
// These exact bytes are historical postBoundary evidence. They are never
// installed through the current-state restore path or given live availability.
QString alarmRecoveryCheckpointId(const integration::forward_::AlarmRecoveryAnchor &,const AlarmRuntimeRecord &);
bool validateAlarmRecoveryCheckpointRecord(const AlarmRecoveryCheckpointRecord &);
bool alarmRecoveryCheckpointMatchesSnapshot(const AlarmRecoveryCheckpointRecord &,const realtime::PointPartitionSnapshot &);
bool validateAlarmRecoveryCheckpointRecord(const AlarmRecoveryCheckpointRecord &,const AlarmRecoveryAnchorView &);
QByteArray encodeAlarmRecoveryCheckpointRecord(const AlarmRecoveryCheckpointRecord &);
bool decodeAlarmRecoveryCheckpointRecord(QByteArrayView,AlarmRecoveryCheckpointRecord *);
} // namespace powercommscada::alarm
