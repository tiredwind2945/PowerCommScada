#pragma once
#include "ObservationMonoMachine.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
namespace powercommscada::alarm {
struct ObservationMonoCommit {
    ObservationMonoCheckpoint checkpoint;
    QVector<AlarmTransitionRecord> transitions;
    bool duplicate=false;
};
class IObservationMonoRepository {
public:
 virtual ~IObservationMonoRepository()=default;
 // Exact original cursor and complete frozen point snapshot. No notifications.
 virtual persistence::DbResult<ObservationMonoBoundary> capture(
    const integration::forward_::AlarmRecoveryAnchor &,const realtime::PointPartitionSnapshot &)=0;
 // Bounded ordered durable input consumer. Caller controls live publication only
 // after same-ID readback; duplicate commits never return transitions again.
 virtual persistence::DbResult<ObservationMonoCommit> consume(QStringView streamId,quint64 throughSequence,realtime::UtcInstant)=0;
 virtual persistence::DbResult<std::optional<ObservationMonoCheckpoint>> head(QStringView streamId)=0;
 virtual persistence::DbResult<std::optional<ObservationMonoBoundary>> monoBoundary(QStringView boundaryId)=0;
};
}
