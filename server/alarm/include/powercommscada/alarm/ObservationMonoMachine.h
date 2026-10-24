#pragma once
#include "ObservationMonoCheckpoint.h"
#include "powercommscada/persistence/DbContracts.h"
namespace powercommscada::alarm {
struct ObservationMonoStep { ObservationMonoCheckpoint checkpoint;QVector<AlarmTransitionRecord> transitions; };
class ObservationMonoMachine final {
public:
    static persistence::DbResult<ObservationMonoCheckpoint> seed(const QVector<AlarmRule> &,
        const QJsonObject &originalFence,const realtime::PointPartitionSnapshot &,
        const QJsonArray &originalPointObservations,const QVector<AlarmRuntimeRecord> &current={},QString baselineBoundaryId={});
    static persistence::DbResult<ObservationMonoCheckpoint> mergeConcurrent(const ObservationMonoCheckpoint &,const QVector<AlarmRuntimeRecord> &,bool advanceRowVersions=false,bool allowStaleReadback=false);
    static persistence::DbResult<ObservationMonoCheckpoint> staleInstallation(const ObservationMonoCheckpoint &,const QVector<AlarmRuntimeRecord> &current);
    static persistence::DbResult<ObservationMonoStep> advance(const ObservationMonoCheckpoint &,
        const QJsonObject &originalRecord,realtime::UtcInstant processedTime);
private:
    static AlarmRuntimeRecord materialize(const AlarmRule &,AlarmState);
};
}
