#pragma once

#include "powercommscada/alarm/AlarmEventRecovery.h"

namespace powercommscada::alarm {
class IAlarmRecoveryRepository {
public:
    virtual ~IAlarmRecoveryRepository() = default;
    // Historical records and the independent consumer checkpoint commit in one
    // transaction. Current runtime states and acknowledgement rows are excluded.
    virtual persistence::DbResult<event::EventConsumerCheckpoint> commit(
        const AlarmRecoveryCandidate &candidate) = 0;
    virtual persistence::DbResult<QVector<AlarmRecoveryStoredRecord>> query(
        QStringView projectId, QStringView pointId, qsizetype limit,
        quint64 afterOrdinal = 0) = 0;
};
} // namespace powercommscada::alarm
