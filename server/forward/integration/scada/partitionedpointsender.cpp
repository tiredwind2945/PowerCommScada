#include "partitionedpointsender.h"
#include <QDebug>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <limits>

namespace PowerCommForwarder::Scada {
using namespace PowerComm::ForwardWire;
namespace {
bool failWith(QString *error, const char *value) { if (error) *error = QString::fromLatin1(value); return false; }
QByteArray sha(QByteArrayView data) { return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex(); }
bool needsAck(PartitionDataKind kind, bool compact) { return kind == PartitionDataKind::SnapshotEnd || kind == PartitionDataKind::Delta
    || kind == PartitionDataKind::SyncBarrier || kind == PartitionDataKind::Resync
    || (compact && (kind == PartitionDataKind::SnapshotBegin || kind == PartitionDataKind::SnapshotChunk || kind == PartitionDataKind::SnapshotCursor)); }
bool sameAck(const PartitionDataFrame &a, const PartitionDataFrame &b) {
    return a.identity == b.identity && a.kind == b.kind && a.sequence == b.sequence
        && a.receiptSha256 == b.receiptSha256 && a.streamId == b.streamId && a.snapshotId == b.snapshotId;
}
}
bool PartitionSenderBudget::valid() const
{
    return maxFrameBytes >= 4096 && maxFrameBytes <= PartitionDataFrameLimits::CompleteFrameBytes
        && nodeWireBytes >= maxFrameBytes && nodeWireBytes <= 64 * 1024 * 1024
        && inFlightFrames >= 1 && inFlightFrames <= 128 && timeoutMs >= 1000 && timeoutMs <= 300000;
}
void PartitionedPointSender::clear()
{
    m_active = false; m_journal.clear(); m_entries.clear(); m_tickets.clear(); m_order.clear();
    // Never reuse a handoff ticket when a session is replaced: a late
    // transport completion must not release a new session's frame budget.
    m_plan = {}; m_planDigest.clear(); m_instance.clear(); m_sessionEpoch = 0;
    m_round = m_recoveryRound = 0; m_preferRecovery = true; m_wireBytes = 0; m_resynchronizations = 0;
}
bool PartitionedPointSender::begin(const RuntimePartitionPlan &plan, QString instance, quint64 epoch,
    const QHash<QString, PowerComm::App::PointBinding> &bindings, quint64 sequence,
    const QHash<QString, PowerComm::App::PointStoreEvent> &latest, PartitionedJournalBudget journalBudget,
    PartitionSenderBudget budget, QString *error, bool compactSnapshots)
{
    if (m_active || !m_entries.isEmpty() || !m_tickets.isEmpty() || !budget.valid() || !epoch)
        return failWith(error, "SENDER_INPUT");
    const auto encoded = encodeRuntimePartitionPlan(plan);
    if (encoded.isEmpty()) return failWith(error, "SENDER_PLAN");
    if (!m_journal.begin(plan, instance, bindings, sequence, latest, journalBudget, error, compactSnapshots)) return false;
    m_plan = plan; m_instance = std::move(instance); m_sessionEpoch = epoch; m_budget = budget;
    m_planDigest = sha(encoded);
    // Base64 expansion, identity fields, JSON and the four-byte prefix must all
    // fit in the negotiated complete-frame budget even for 64-byte IDs.
    m_rawLimit = qMin<int>(PartitionDataFrameLimits::PayloadBytes, (budget.maxFrameBytes - 2048) / 4 * 3);
    for (const auto &partition : plan.partitions) if (!partition.points.isEmpty()) {
        Entry e; e.id = partition.partitionId; m_entries.insert(e.id, e); m_order.append(e.id);
    }
    m_active = true; if (error) error->clear(); return true;
}
PartitionDataIdentity PartitionedPointSender::identity(const Entry &e) const
{
    return {m_plan.projectId,m_plan.revisionId,m_plan.nodeId,m_instance,e.id,m_planDigest,m_sessionEpoch,e.incarnation};
}
void PartitionedPointSender::fail(Entry &e, const char *reason)
{
    if (e.phase == Phase::Resync) return;
    qWarning().noquote()<<"PARTITION_SENDER_RESYNC"<<e.id<<"reason"<<reason<<"incarnation"<<e.incarnation<<"phase"<<int(e.phase)<<"sentKind"<<int(e.sentKind)<<"ticket"<<e.ticket<<"transportDone"<<e.transportDone<<"ackDone"<<e.ackDone;
    m_journal.failPartition(e.id, e.incarnation);
    e.phase = Phase::Resync; e.snapshot = {}; e.receipt.clear(); e.deadline = 0;
    e.ackDone = false; ++m_resynchronizations;
    if (e.ticket && e.transportDone) {
        m_wireBytes -= e.wireBytes; m_tickets.remove(e.ticket); e.ticket = 0; e.wireBytes = 0;
    }
    // A handed-off frame still consumes its budget until completed().
}
void PartitionedPointSender::applyJournalFailures()
{
    for (const auto &id : m_journal.takeResyncTransitions()) {
        auto it = m_entries.find(id); if (it != m_entries.end()) fail(*it, "journal");
    }
}
bool PartitionedPointSender::observe(const ProjectedPointObservation &value, QString *error)
{
    if (!m_active) return failWith(error, "SENDER_INACTIVE");
    if (!m_journal.observe(value, error)) { m_active = false; return false; }
    applyJournalFailures(); return true;
}
void PartitionedPointSender::expire(qint64 now)
{
    if (!m_active || now < 0) return;
    applyJournalFailures();
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        auto &e = *it;
        if (!e.deadline || now < e.deadline) continue;
        if (e.phase != Phase::Resync) {qWarning().noquote()<<"PARTITION_SENDER_TIMEOUT"<<e.id<<"now"<<now<<"deadline"<<e.deadline; fail(e, "timeout");}
        else if (e.ticket && e.transportDone) {
            // The response was lost. Retry the same old incarnation; the
            // authority must return its cached old-to-new decision.
            m_wireBytes -= e.wireBytes; m_tickets.remove(e.ticket); e.ticket = 0; e.wireBytes = 0; e.deadline = 0;
        }
    }
}
std::optional<PartitionSenderOffer> PartitionedPointSender::next(qint64 now, QString *error)
{
    if (!m_active || now < 0 || now > std::numeric_limits<qint64>::max() - m_budget.timeoutMs) return std::nullopt;
    expire(now);
    if (m_tickets.size() >= m_budget.inFlightFrames || m_order.isEmpty()) return std::nullopt;
    // Reserve before previewing: a preview changes journal state and cannot
    // be rolled back if the transport budget turns out to be full.
    if (m_budget.maxFrameBytes > m_budget.nodeWireBytes - m_wireBytes) return std::nullopt;
    // Alternate recovery and live work, round-robin within each class.
    // Otherwise each frame of a recovering snapshot waits behind every live
    // partition's durable ACK, exhausting the whole-snapshot deadline even
    // when the wire and consumer are healthy. No extra credits or deadlines.
    for (int pass = 0; pass < 2; ++pass) {
      const bool recovery = pass == 0 ? m_preferRecovery : !m_preferRecovery;
      auto &round = recovery ? m_recoveryRound : m_round;
      for (qsizetype count = 0; count < m_order.size(); ++count) {
        auto &e = m_entries[m_order[round]]; round = (round + 1) % m_order.size();
        if (e.ticket || recovery != (e.phase != Phase::Live)) continue;
        PartitionDataFrame frame; frame.identity = identity(e);
        if (e.phase == Phase::Snapshot) {
            QString snapshotError;
            auto snapshot = m_journal.nextSnapshotFor(e.id, m_rawLimit, &snapshotError);
            if (!snapshot) {
                if (!snapshotError.isEmpty() && snapshotError != QStringLiteral("SNAPSHOT_POINT_SET_INCOMPLETE")) {
                    if (error) *error = snapshotError;
                    fail(e, "snapshot_encode");
                }
                continue;
            }
            const auto begin = QJsonDocument::fromJson(snapshot->snapshot.begin).object();
            bool ok = false; const auto sequence = begin.value("nextSequence").toString().toULongLong(&ok);
            if (!ok || !sequence || begin.value("streamId").toString().isEmpty()
                || begin.value("snapshotId").toString().isEmpty()) { fail(e, "snapshot_metadata"); continue; }
            e.sequence = sequence; e.streamId = begin.value("streamId").toString();
            e.snapshotId = begin.value("snapshotId").toString(); e.snapshot = std::move(snapshot->snapshot);
            e.snapshotIndex = 0; e.phase = Phase::SendingSnapshot; e.deadline = now + m_budget.timeoutMs;
        }
        if (e.phase == Phase::SendingSnapshot) {
            const auto chunks = e.snapshot.chunks.size();
            if (e.snapshotIndex == 0) { frame.kind = PartitionDataKind::SnapshotBegin; frame.payload = e.snapshot.begin; }
            else if (e.snapshotIndex <= chunks) { frame.kind = PartitionDataKind::SnapshotChunk; frame.payload = e.snapshot.chunks[e.snapshotIndex - 1]; }
            else if (e.snapshotIndex == chunks + 1) { frame.kind = PartitionDataKind::SnapshotCursor; frame.payload = e.snapshot.cursor; }
            else { frame.kind = PartitionDataKind::SnapshotEnd; frame.payload = e.snapshot.end; }
            frame.sequence = e.sequence;
        } else if (e.phase == Phase::Catchup || e.phase == Phase::Live) {
            if (e.phase == Phase::Catchup && e.sequence >= e.catchupTarget) {
                frame.kind = PartitionDataKind::SyncBarrier; frame.sequence = e.sequence;
                frame.streamId = e.streamId; frame.snapshotId = e.snapshotId;
            } else {
                const auto batch = m_journal.nextBatchFor(e.id, m_rawLimit, error);
                if (!batch) continue;
                const auto updates = QJsonDocument::fromJson(batch->payload).object().value("updates").toArray();
                bool okFirst = false, okLast = false;
                const auto first = updates.isEmpty() ? 0 : updates.first().toObject().value("sequence").toString().toULongLong(&okFirst);
                const auto last = updates.isEmpty() ? 0 : updates.last().toObject().value("sequence").toString().toULongLong(&okLast);
                if (!okFirst || !okLast || first != e.sequence || last < first || last == std::numeric_limits<quint64>::max()) { fail(e, "batch_sequence"); continue; }
                frame.kind = PartitionDataKind::Delta; frame.sequence = first; frame.payload = batch->payload;
                e.sentNextSequence = last + 1;
            }
        } else if (e.phase == Phase::Resync) {
            frame.kind = PartitionDataKind::Resync; frame.sequence = 1;
        } else continue;
        const auto bytes = encodePartitionDataFrame(frame);
        if (bytes.isEmpty() || bytes.size() + 4 > m_budget.maxFrameBytes) { fail(e, "frame_encode"); continue; }
        const auto charge = bytes.size() + 4;
        if (charge > m_budget.nodeWireBytes - m_wireBytes) continue;
        if (m_nextTicket == std::numeric_limits<quint64>::max()) { m_active = false; return std::nullopt; }
        e.ticket = m_nextTicket++; e.wireBytes = charge; m_wireBytes += charge; m_tickets.insert(e.ticket,e.id);
        e.sentKind = frame.kind; e.sentSequence = frame.sequence; e.transportDone = false; e.ackDone = false;
        if (frame.kind == PartitionDataKind::SnapshotEnd || frame.kind == PartitionDataKind::Delta
            || (m_plan.schemaVersion == 2 && (frame.kind == PartitionDataKind::SnapshotBegin || frame.kind == PartitionDataKind::SnapshotChunk || frame.kind == PartitionDataKind::SnapshotCursor))) e.receipt = sha(frame.payload);
        else if (frame.kind == PartitionDataKind::SyncBarrier) e.receipt = sha(bytes);
        else e.receipt.clear();
        if (e.phase != Phase::SendingSnapshot) e.deadline = now + m_budget.timeoutMs;
        m_preferRecovery = !recovery;
        return PartitionSenderOffer{e.ticket, bytes};
      }
    }
    return std::nullopt;
}
void PartitionedPointSender::finish(Entry &e, qint64 now)
{
    if (!e.ticket || !e.transportDone || (needsAck(e.sentKind,m_plan.schemaVersion == 2) && !e.ackDone)) return;
    m_wireBytes -= e.wireBytes; m_tickets.remove(e.ticket); e.ticket = 0; e.wireBytes = 0;
    if (e.phase == Phase::Resync) return;
    if (e.sentKind == PartitionDataKind::SnapshotEnd) {
        if (!m_journal.acknowledgeSnapshot(e.id,e.incarnation,e.receipt)) { fail(e, "snapshot_receipt"); return; }
        const auto target = m_journal.nextSequence(e.id,e.incarnation);
        if (!target) { fail(e, "snapshot_sequence"); return; }
        e.catchupTarget = *target; e.phase = Phase::Catchup; e.snapshot = {}; e.deadline = 0;
    } else if (e.sentKind == PartitionDataKind::Delta) {
        if (!m_journal.acknowledgeBatch(e.id,e.incarnation,e.receipt)) { fail(e, "batch_receipt"); return; }
        e.sequence = e.sentNextSequence; e.deadline = 0;
    } else if (e.sentKind == PartitionDataKind::SyncBarrier) {
        e.phase = Phase::Live; e.deadline = 0;
    } else if (e.phase == Phase::SendingSnapshot) {
        ++e.snapshotIndex;
        if (m_plan.schemaVersion == 2) e.deadline = now + m_budget.timeoutMs;
    }
    Q_UNUSED(now);
}
bool PartitionedPointSender::completed(quint64 ticket, bool sent, qint64 now)
{
    const auto id = m_tickets.value(ticket); auto it = m_entries.find(id);
    if (!m_active || now < 0 || now > std::numeric_limits<qint64>::max() - m_budget.timeoutMs
        || it == m_entries.end() || it->ticket != ticket || it->transportDone) return false;
    auto &e = *it; e.transportDone = true;
    if (!sent) { m_wireBytes -= e.wireBytes; m_tickets.remove(ticket); e.ticket = 0; e.wireBytes = 0; fail(e, "transport"); return true; }
    if (e.phase == Phase::Resync && e.sentKind != PartitionDataKind::Resync) {
        m_wireBytes -= e.wireBytes; m_tickets.remove(ticket); e.ticket = 0; e.wireBytes = 0; return true;
    }
    finish(e, now); return true;
}
bool PartitionedPointSender::receive(const PartitionDataFrame &frame, qint64 now,
    const QHash<QString, PowerComm::App::PointStoreEvent> &latest, QString *error)
{
    if (!m_active || now < 0 || now > std::numeric_limits<qint64>::max() - m_budget.timeoutMs
        || encodePartitionDataFrame(frame).isEmpty()) return false;
    auto it = m_entries.find(frame.identity.partitionId); if (it == m_entries.end()) return false;
    auto &e = *it; auto expected = identity(e);
    if(frame.kind==PartitionDataKind::SnapshotAck && frame.identity.incarnation>1)
        qInfo().noquote()<<"PARTITION_SENDER_SNAPSHOT_ACK"<<e.id<<"incarnation"<<frame.identity.incarnation<<"now"<<now<<"deadline"<<e.deadline<<"phase"<<int(e.phase)<<"sentKind"<<int(e.sentKind)<<"sequenceMatches"<<(frame.sequence==e.sentSequence)<<"receiptMatches"<<(frame.receiptSha256==e.receipt);
    if (frame.kind == PartitionDataKind::ResyncAck) {
        if (frame.identity == expected && frame.sequence == 1
            && e.lastResyncAckIncarnation == e.incarnation) return true;
        if (e.incarnation == std::numeric_limits<quint64>::max()) return false;
        ++expected.incarnation;
        if (!(frame.identity == expected) || frame.sequence != 1) return false;
        // The center may have detected a gap first. Fence this partition
        // immediately, then either consume its authorization or ask again
        // after an outstanding transport write completes.
        if (e.phase != Phase::Resync) fail(e, "peer_resync");
        if (e.ticket && !e.transportDone) return true;
        if (e.ticket) { m_wireBytes -= e.wireBytes; m_tickets.remove(e.ticket); e.ticket = 0; e.wireBytes = 0; }
        if (!m_journal.restartPartition(e.id,e.incarnation,latest,error)) return false;
        ++e.incarnation; e.lastResyncAckIncarnation = e.incarnation;
        e.lastSnapshotAck.reset(); e.lastProgressAck.reset(); e.lastDeltaAck.reset(); e.lastBarrierAck.reset();
        e.phase = Phase::Snapshot; e.deadline = 0; e.snapshot = {}; return true;
    }
    if (frame.kind != PartitionDataKind::SnapshotAck && frame.kind != PartitionDataKind::SnapshotProgressAck && frame.kind != PartitionDataKind::DeltaAck
        && frame.kind != PartitionDataKind::SyncBarrierAck) return false;
    // A delayed receipt from an earlier incarnation is authenticated but may
    // never advance the new stream. It is safe to ignore.
    auto old = expected; old.incarnation = frame.identity.incarnation;
    if (frame.identity.incarnation < e.incarnation && frame.identity == old) return true;
    if (!(frame.identity == expected)) return false;
    if (e.phase == Phase::Resync) return true;
    const auto &previous = frame.kind == PartitionDataKind::SnapshotAck ? e.lastSnapshotAck
        : frame.kind == PartitionDataKind::SnapshotProgressAck ? e.lastProgressAck
        : frame.kind == PartitionDataKind::DeltaAck ? e.lastDeltaAck : e.lastBarrierAck;
    if (previous && sameAck(*previous,frame)) return true;
    if (frame.kind == PartitionDataKind::DeltaAck && frame.sequence < e.sequence) return true;
    const bool matches = (e.sentKind == PartitionDataKind::SnapshotEnd && frame.kind == PartitionDataKind::SnapshotAck)
        || (m_plan.schemaVersion == 2 && frame.kind == PartitionDataKind::SnapshotProgressAck
            && (e.sentKind == PartitionDataKind::SnapshotBegin || e.sentKind == PartitionDataKind::SnapshotChunk || e.sentKind == PartitionDataKind::SnapshotCursor))
        || (e.sentKind == PartitionDataKind::Delta && frame.kind == PartitionDataKind::DeltaAck)
        || (e.sentKind == PartitionDataKind::SyncBarrier && frame.kind == PartitionDataKind::SyncBarrierAck
            && frame.streamId == e.streamId && frame.snapshotId == e.snapshotId);
    if (!e.ticket || e.ackDone || frame.sequence != e.sentSequence || frame.receiptSha256 != e.receipt || !matches) {
        qWarning().noquote() << "PARTITION_SENDER_ACK_MISMATCH" << e.id
            << "receivedKind" << int(frame.kind) << "sentKind" << int(e.sentKind)
            << "ticket" << e.ticket << "ackDone" << e.ackDone
            << "sequenceMatches" << (frame.sequence == e.sentSequence)
            << "receiptMatches" << (frame.receiptSha256 == e.receipt) << "kindMatches" << matches;
        fail(e, "unexpected_ack"); return true;
    }
    if (frame.kind == PartitionDataKind::SnapshotAck) e.lastSnapshotAck=frame;
    else if (frame.kind == PartitionDataKind::SnapshotProgressAck) e.lastProgressAck=frame;
    else if (frame.kind == PartitionDataKind::DeltaAck) e.lastDeltaAck=frame;
    else e.lastBarrierAck=frame;
    e.ackDone = true; finish(e, now); return true;
}
QJsonArray PartitionedPointSender::unsettledPartitions() const
{
    QJsonArray rows;
    for(const auto &id:m_order){const auto &e=m_entries[id];if(e.phase==Phase::Live)continue;
        rows.append(QJsonObject{{"partitionId",id},{"phase",int(e.phase)},{"incarnation",QString::number(e.incarnation)},
            {"nextSequence",QString::number(e.sequence)},{"catchupTarget",QString::number(e.catchupTarget)},
            {"ticket",QString::number(e.ticket)},{"transportDone",e.transportDone},{"ackDone",e.ackDone},
            {"sentKind",int(e.sentKind)},{"deadline",e.deadline}});
    }
    return rows;
}
PartitionSenderStatus PartitionedPointSender::status() const
{
    PartitionSenderStatus result; result.wireBytes = m_wireBytes; result.journalBytes = m_journal.inFlightBytes();
    result.pendingBytes = m_journal.pendingBytes(); result.pendingUpdates = m_journal.pendingUpdates();
    result.inFlightFrames = int(m_tickets.size()); result.resynchronizations = m_resynchronizations;
    for (const auto &e : m_entries) if (e.phase == Phase::Resync) ++result.resynchronizing;
    return result;
}
}
