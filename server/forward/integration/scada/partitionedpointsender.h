#pragma once

#include "partitionedpointjournal.h"
#include <powercomm/forwardwire/PartitionDataFrame.h>
#include <QHash>
#include <optional>

namespace PowerCommForwarder::Scada {

// All methods run on the Store-owner thread. The caller transfers each offered
// frame through a bounded transport and calls completed() only after its bytes
// have left that transport. No Qt queued connection is used for this handoff.
struct PartitionSenderBudget {
    qsizetype nodeWireBytes = 8 * 1024 * 1024;
    int inFlightFrames = 8;
    int timeoutMs = 30000;
    int maxFrameBytes = 1024 * 1024;
    bool valid() const;
};
struct PartitionSenderOffer {
    quint64 ticket = 0;
    QByteArray encoded;
};
struct PartitionSenderStatus {
    qsizetype wireBytes = 0;
    qsizetype journalBytes = 0;
    qsizetype pendingBytes = 0;
    qsizetype pendingUpdates = 0;
    int inFlightFrames = 0;
    int resynchronizing = 0;
    quint64 resynchronizations = 0;
};
class PartitionedPointSender final {
public:
    bool begin(const PowerComm::ForwardWire::RuntimePartitionPlan &, QString instanceId, quint64 sessionEpoch,
        const QHash<QString, PowerComm::App::PointBinding> &, quint64 lastStoreSequence,
        const QHash<QString, PowerComm::App::PointStoreEvent> &latest,
        PartitionedJournalBudget journalBudget = {}, PartitionSenderBudget = {}, QString *error = nullptr,
        bool compactSnapshots = false);
    bool observe(const ProjectedPointObservation &, QString *error = nullptr);
    std::optional<PartitionSenderOffer> next(qint64 monotonicMs, QString *error = nullptr);
    bool completed(quint64 ticket, bool sent, qint64 monotonicMs);
    bool receive(const PowerComm::ForwardWire::PartitionDataFrame &, qint64 monotonicMs,
        const QHash<QString, PowerComm::App::PointStoreEvent> &latest, QString *error = nullptr);
    void expire(qint64 monotonicMs);
    PartitionSenderStatus status() const;
    QJsonArray unsettledPartitions() const;
    void clear();
private:
    enum class Phase { Snapshot, SendingSnapshot, SnapshotAck, Catchup, BarrierAck, Live, Resync };
    struct Entry {
        QString id, streamId, snapshotId;
        quint64 incarnation = 1, sequence = 1, catchupTarget = 1;
        Phase phase = Phase::Snapshot;
        EncodedPointSnapshot snapshot;
        qsizetype snapshotIndex = 0;
        QByteArray receipt;
        std::optional<PowerComm::ForwardWire::PartitionDataFrame> lastSnapshotAck, lastProgressAck, lastDeltaAck, lastBarrierAck;
        quint64 lastResyncAckIncarnation = 0;
        PowerComm::ForwardWire::PartitionDataKind sentKind = PowerComm::ForwardWire::PartitionDataKind::SnapshotBegin;
        quint64 sentSequence = 0, sentNextSequence = 0, ticket = 0;
        qsizetype wireBytes = 0;
        qint64 deadline = 0;
        bool transportDone = false, ackDone = false;
    };
    void fail(Entry &, const char *reason);
    void finish(Entry &, qint64 now);
    void applyJournalFailures();
    PowerComm::ForwardWire::PartitionDataIdentity identity(const Entry &) const;
    PartitionedPointJournal m_journal;
    PowerComm::ForwardWire::RuntimePartitionPlan m_plan;
    QByteArray m_planDigest;
    QString m_instance;
    quint64 m_sessionEpoch = 0, m_nextTicket = 1, m_resynchronizations = 0;
    int m_rawLimit = 0;
    PartitionSenderBudget m_budget;
    QHash<QString, Entry> m_entries;
    QHash<quint64, QString> m_tickets;
    QStringList m_order;
    qsizetype m_round = 0, m_recoveryRound = 0, m_wireBytes = 0;
    bool m_preferRecovery = true;
    bool m_active = false;
};
}
