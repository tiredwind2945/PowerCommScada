#pragma once

#include "pointstreamjournal.h"
#include <powercomm/forwardwire/RuntimePartitionPlan.h>
#include <memory>

namespace PowerCommForwarder::Scada {
struct PartitionedJournalBudget {
    qsizetype partitionBytes = 4 * 1024 * 1024;
    qsizetype nodeBytes = 64 * 1024 * 1024;
    qsizetype nodeUpdates = 65536;
    int partitionUpdates = 4096;
    qsizetype inFlightBytes = 8 * 1024 * 1024;
    qsizetype maxSnapshotBytes = 4 * 1024 * 1024;
    int inFlightTransfers = 4;
    bool valid() const;
};
struct PartitionJournalSnapshot {
    QString partitionId;
    quint64 incarnation = 0;
    QByteArray receiptDigest;
    EncodedPointSnapshot snapshot;
};
struct PartitionJournalBatch {
    QString partitionId;
    quint64 incarnation = 0;
    QByteArray receiptDigest;
    QByteArray payload;
};

// Single owner-thread dispatcher. Checks global sequence once, then routes each
// event once. Fair polling never waits for a stalled partition's acknowledgement.
class PartitionedPointJournal final {
public:
    bool begin(const PowerComm::ForwardWire::RuntimePartitionPlan &, QString instanceId,
        const QHash<QString, PowerComm::App::PointBinding> &, quint64 lastStoreSequence,
        const QHash<QString, PowerComm::App::PointStoreEvent> &latest,
        PartitionedJournalBudget budget = {}, QString *error = nullptr, bool compactSnapshots = false);
    bool observe(const ProjectedPointObservation &, QString *error = nullptr);
    std::optional<PartitionJournalSnapshot> nextSnapshot(int maxBytes, QString *error = nullptr);
    std::optional<PartitionJournalSnapshot> nextSnapshotFor(QStringView partitionId, int maxBytes, QString *error = nullptr);
    bool acknowledgeSnapshot(QStringView partitionId, quint64 incarnation, const QByteArray &receiptDigest);
    std::optional<PartitionJournalBatch> nextBatch(int maxBytes, QString *error = nullptr);
    std::optional<PartitionJournalBatch> nextBatchFor(QStringView partitionId, int maxBytes, QString *error = nullptr);
    bool acknowledgeBatch(QStringView partitionId, quint64 incarnation, const QByteArray &receiptDigest);
    bool restartPartition(QStringView partitionId, quint64 expectedIncarnation,
        const QHash<QString, PowerComm::App::PointStoreEvent> &latest, QString *error = nullptr);
    bool failPartition(QStringView partitionId, quint64 expectedIncarnation);
    std::optional<quint64> nextSequence(QStringView partitionId, quint64 incarnation) const;
    QStringList resyncPartitions() const;
    // Drains only transitions, so the hot path does not scan all partitions
    // for every individual Store event.
    QStringList takeResyncTransitions();
    qsizetype pendingUpdates() const { return m_pendingUpdates; }
    qsizetype pendingBytes() const { return m_pendingBytes; }
    qsizetype inFlightBytes() const { return m_inFlightBytes; }
    bool active() const { return m_active; }
    void clear();
private:
    struct Partition {
        QString id;
        quint64 incarnation = 1;
        QHash<QString, PowerComm::App::PointBinding> bindings;
        std::unique_ptr<PointStreamJournal> journal;
        QByteArray snapshotReceipt, batchReceipt;
        qsizetype inFlightBytes = 0;
        bool snapshotSent = false, snapshotAcknowledged = false, batchPending = false, resync = false;
    };
    bool initialize(Partition &, const QHash<QString, PowerComm::App::PointStoreEvent> &, QString *error);
    std::optional<PartitionJournalSnapshot> takeSnapshot(const std::shared_ptr<Partition> &, int, QString *);
    std::optional<PartitionJournalBatch> takeBatch(const std::shared_ptr<Partition> &, int, QString *);
    void invalidate(Partition &);
    PowerComm::ForwardWire::RuntimePartitionPlan m_plan;
    QString m_instance;
    PartitionedJournalBudget m_budget;
    QHash<QString, std::shared_ptr<Partition>> m_partitions;
    QHash<QString, std::shared_ptr<Partition>> m_owners;
    QStringList m_order;
    QStringList m_resyncTransitions;
    qsizetype m_snapshotRound = 0, m_batchRound = 0;
    qsizetype m_pendingUpdates = 0, m_pendingBytes = 0;
    qsizetype m_inFlightBytes = 0;
    int m_inFlightTransfers = 0;
    quint64 m_lastSequence = 0;
    bool m_active = false;
    bool m_compactSnapshots = false;
};
} // namespace PowerCommForwarder::Scada
