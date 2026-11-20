#pragma once
#include "AlarmRuntimeRecord.h"
#include <QMap>
namespace powercommscada::alarm {
struct ObservationMonoPointOrigin { quint64 sequence=0,storeSequence=0,monotonicNanos=0; };
struct ObservationMonoCheckpoint {
    QString streamId,baselineBoundaryId;
    QJsonObject context;
    quint64 nextSequence=0,rowVersion=0,lastStoreSequence=0,lastMonotonicNanos=0;
    QJsonObject lastFence;
    QMap<QString,QJsonObject> points; // Original point wire values, never rounded.
    QMap<QString,ObservationMonoPointOrigin> origins;
    QVector<AlarmRuntimeRecord> states;
    QVector<PowerComm::ForwardWire::PointCoverageBinding> coverageCatalog;
    QByteArray catalogDigest;
};
struct ObservationMonoBoundary { QString boundaryId;ObservationMonoCheckpoint checkpoint;QJsonObject anchor;bool boundToAnchor=false;realtime::PointPartitionSnapshot snapshot; };
QByteArray observationMonoInputCommitment(quint64 sequence,QByteArrayView recordSha256,quint64 recordBytes);
QByteArray observationMonoInputCommitment(const QJsonObject &originalRecord);
QByteArray observationMonoConditionCheckpoint(const AlarmRuntimeRecord &);
bool validateObservationMonoCheckpoint(const ObservationMonoCheckpoint &);
QByteArray encodeObservationMonoCheckpoint(const ObservationMonoCheckpoint &);
bool decodeObservationMonoCheckpoint(QByteArrayView,ObservationMonoCheckpoint *);
QByteArray encodeObservationMonoBoundary(const ObservationMonoBoundary &);
bool decodeObservationMonoBoundary(QByteArrayView,ObservationMonoBoundary *);
bool validateObservationMonoZeroOrigins(const ObservationMonoCheckpoint &,const ObservationMonoBoundary &);
bool observationMonoPoint(const QJsonObject &wire,const QJsonObject &context,QStringView streamId,realtime::PointState *);
QJsonObject observationMonoPointWire(const realtime::PointState &,quint64 originalSequence=1);
}
