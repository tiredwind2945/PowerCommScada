#pragma once

#include <powercomm/app/runtime/pointruntimestore.h>
#include <powercomm/forwardwire/PointCoverageCatalog.h>

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVector>

namespace PowerCommForwarder::Scada {

struct PointSnapshotIdentity
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    QString configRevision;
    QString streamId;
    QString snapshotId;
};

struct EncodedPointSnapshot
{
    QByteArray begin;
    QVector<QByteArray> chunks;
    QByteArray cursor;
    QByteArray end;
};

// Encodes one already-frozen stream boundary. The caller must retain every
// update after nextSequence while the snapshot is transferred.
class PointSnapshotEncoder final
{
public:
    static constexpr int MaximumPoints = 200000;
    static constexpr int MaximumPointsPerChunk = 256;
    static constexpr int MaximumMessageBytes = 1024 * 1024;

    static bool encode(const PointSnapshotIdentity &identity,
                       const QHash<QString, PowerComm::App::PointBinding> &bindings,
                       const QVector<PowerComm::App::PointStoreEvent> &observations,
                       quint64 nextSequence, int maxBatchBytes,
                       EncodedPointSnapshot *result, QString *error = nullptr,
                       bool compactCursor = false,
                       const QVector<PowerComm::ForwardWire::PointCoverageBinding> *coverageCatalog = nullptr,
                       bool recoveryDisplayOnly = false);
};

} // namespace PowerCommForwarder::Scada
