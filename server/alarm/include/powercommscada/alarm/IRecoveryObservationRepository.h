#pragma once
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonArray>
#include <QJsonObject>
#include <optional>
namespace powercommscada::alarm {
struct RecoveryObservationStream {
    QString streamId;QJsonObject context;quint64 nextSequence=1,rowVersion=0,lastStoreSequence=0,lastMonotonicNanos=0;
    QString checkpointId;
    bool captureClosed=false;
    quint64 consumerRetainedFrom=0,consumerNextSequence=0,consumerRowVersion=0;
    QString consumerInstallationId;
    int recordSchemaVersion=1;
    quint64 lastFenceSequence=0,lastFenceMonotonicNanos=0;
    QJsonObject sourcePositions;
};
struct RecoveryObservationReceipt {QString streamId,checkpointId;quint64 nextSequence=1,rowVersion=0;};
struct RecoveryObservationBoundaryRecord {QJsonObject boundary;quint64 anchorOrdinal=0;};
// Authentication/published provenance is checked by the owning transport before
// this boundary; raw input persistence never installs state or executes actions.
class IRecoveryObservationRepository {
public:
    virtual ~IRecoveryObservationRepository()=default;
    virtual persistence::DbResult<RecoveryObservationReceipt> persist(const QString &streamId,const QJsonArray &records)=0;
    virtual persistence::DbResult<std::optional<RecoveryObservationStream>> stream(QStringView streamId)=0;
    virtual persistence::DbResult<QJsonArray> read(QStringView streamId,quint64 afterSequence,int limit)=0;
    // false means the raw authenticated input has not reached the frozen fence
    // yet; callers retry the same boundary without blocking inbox workers.
    virtual persistence::DbResult<bool> appendBoundary(const QJsonObject &)=0;
    virtual persistence::DbResult<std::optional<RecoveryObservationBoundaryRecord>> boundary(QStringView boundaryId)=0;
    virtual persistence::DbResult<QJsonArray> boundaries(QStringView projectId,QStringView nodeId,QStringView afterBoundaryId,int limit)=0;
};
}
