#pragma once

#include "pointsnapshotencoder.h"
#include "pointobservationprojector.h"

#include <QHash>
#include <QQueue>
#include <QJsonObject>
#include <QSet>

namespace PowerCommForwarder::Scada {

// Single-threaded stream state. Subscribe to every PointRuntimeStore event
// before the runtime starts; pass all events in store-sequence order, including
// points outside the managed input set. No event is silently discarded.
class PointStreamJournal final
{
public:
    static constexpr int DefaultPendingUpdates = 4096;
    static constexpr int MaximumPendingUpdates = 131072;
    static constexpr int MaximumBatchUpdates = 1024;

    enum class State { Idle, Collecting, SnapshotReady, ResyncRequired };

    explicit PointStreamJournal(int pendingCapacity = DefaultPendingUpdates,
                                qsizetype pendingByteCapacity = 0);

    bool begin(PointSnapshotIdentity identity,
               QHash<QString, PowerComm::App::PointBinding> bindings,
               quint64 lastStoreSequence, QString *error = nullptr);
    bool seed(const QHash<QString, PowerComm::App::PointStoreEvent> &latest,
              QString *error = nullptr);
    bool observe(const PowerComm::App::PointStoreEvent &event,
                 QString *error = nullptr);
    bool observe(const ProjectedPointObservation &observation, QString *error = nullptr);
    // Only for a dispatcher that has already checked every global Store event.
    // Routed partitions see strictly increasing, possibly non-contiguous Store
    // sequences; their own wire sequences remain contiguous.
    bool observeRouted(const ProjectedPointObservation &observation, QString *error = nullptr);
    bool freezeSnapshot(int maxBatchBytes, EncodedPointSnapshot *snapshot,
                        QString *error = nullptr, bool compactCursor = false,
                        QHash<QString, quint64> *frozenGenerations = nullptr,
                        bool allowSubset = false,
                        const QVector<PowerComm::ForwardWire::PointCoverageBinding> *coverageCatalog = nullptr);
    // Called only from trusted, serialized source lifecycle evidence. Does not
    // consume or invent a PointRuntimeStore observation or its timestamp.
    bool invalidateScope(QStringView scopeId, bool channel, QString *error = nullptr);
    bool advanceLocalInvalidation(quint64 storeSequence, QString *error = nullptr);
    bool previewBatch(int maxBatchBytes, QByteArray *payload,
                      QString *error = nullptr);
    bool confirmBatch(QString *error = nullptr);

    State state() const noexcept { return m_state; }
    int pendingCount() const noexcept { return m_pending.size(); }
    qsizetype pendingBytes() const noexcept { return m_pendingBytes; }
    quint64 nextStreamSequence() const noexcept { return m_nextStreamSequence; }

private:
    bool observeImpl(const PowerComm::App::PointStoreEvent &event,
                     const ProjectedPointObservation *projected, QString *error, bool routed = false);
    bool resync(const QString &reason, QString *error);
    QByteArray encodePrefix(int count) const;

    const int m_pendingCapacity;
    const qsizetype m_pendingByteCapacity;
    qsizetype m_pendingBytes = 0;
    QQueue<qsizetype> m_pendingCharges;
    State m_state = State::Idle;
    PointSnapshotIdentity m_identity;
    QString m_lastStreamId;
    QHash<QString, PowerComm::App::PointBinding> m_bindings;
    QHash<QString, PowerComm::App::PointStoreEvent> m_latest;
    QSet<QString> m_snapshotPoints;
    QByteArray m_catalogDigest;
    QSet<QString> m_unavailablePoints;
    QHash<QString, QStringList> m_channelPoints;
    QHash<QString, quint64> m_generations;
    QQueue<QJsonObject> m_pending;
    quint64 m_nextStoreSequence = 0;
    quint64 m_nextStreamSequence = 1;
    int m_previewCount = 0;
};

} // namespace PowerCommForwarder::Scada
