#pragma once

#include "pointsnapshotencoder.h"
#include "pointobservationprojector.h"

#include <QHash>
#include <QQueue>
#include <QJsonObject>

namespace PowerCommForwarder::Scada {

// Single-threaded stream state. Subscribe to every PointRuntimeStore event
// before the runtime starts; pass all events in store-sequence order, including
// points outside the managed input set. No event is silently discarded.
class PointStreamJournal final
{
public:
    static constexpr int MaximumPendingUpdates = 4096;
    static constexpr int MaximumBatchUpdates = 1024;

    enum class State { Idle, Collecting, SnapshotReady, ResyncRequired };

    explicit PointStreamJournal(int pendingCapacity = MaximumPendingUpdates);

    bool begin(PointSnapshotIdentity identity,
               QHash<QString, PowerComm::App::PointBinding> bindings,
               quint64 lastStoreSequence, QString *error = nullptr);
    bool seed(const QHash<QString, PowerComm::App::PointStoreEvent> &latest,
              QString *error = nullptr);
    bool observe(const PowerComm::App::PointStoreEvent &event,
                 QString *error = nullptr);
    bool observe(const ProjectedPointObservation &observation, QString *error = nullptr);
    bool freezeSnapshot(int maxBatchBytes, EncodedPointSnapshot *snapshot,
                        QString *error = nullptr);
    bool previewBatch(int maxBatchBytes, QByteArray *payload,
                      QString *error = nullptr);
    bool confirmBatch(QString *error = nullptr);

    State state() const noexcept { return m_state; }
    int pendingCount() const noexcept { return m_pending.size(); }

private:
    bool observeImpl(const PowerComm::App::PointStoreEvent &event,
                     const ProjectedPointObservation *projected, QString *error);
    bool resync(const QString &reason, QString *error);
    QByteArray encodePrefix(int count) const;

    const int m_pendingCapacity;
    State m_state = State::Idle;
    PointSnapshotIdentity m_identity;
    QString m_lastStreamId;
    QHash<QString, PowerComm::App::PointBinding> m_bindings;
    QHash<QString, PowerComm::App::PointStoreEvent> m_latest;
    QHash<QString, quint64> m_generations;
    QQueue<QJsonObject> m_pending;
    quint64 m_nextStoreSequence = 0;
    quint64 m_nextStreamSequence = 1;
    int m_previewCount = 0;
};

} // namespace PowerCommForwarder::Scada
