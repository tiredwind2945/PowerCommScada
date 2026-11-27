#include "powercommscada/integration/forward/PartitionFrameReceiver.h"
#include "ForwardWireFields_p.h"

#include <QCryptographicHash>
#include <limits>
#include <QDeadlineTimer>
#include <QDebug>
#include <QElapsedTimer>

namespace powercommscada::integration::forward_ {
using namespace PowerComm::ForwardWire;
using namespace realtime;
namespace {
bool sameCursor(const RuntimePartitionCursor &a, const RuntimePartitionCursor &b)
{
    return a.partitionId == b.partitionId && a.planSha256 == b.planSha256
        && a.sessionEpoch == b.sessionEpoch && a.incarnation == b.incarnation;
}
bool sameRoute(const PartitionWriterRoute &a, const PartitionWriterRoute &b)
{
    return a.projectId == b.projectId && a.nodeId == b.nodeId
        && a.revisionId == b.revisionId && a.version == b.version;
}
QByteArray sha(QByteArrayView value)
{ return QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex(); }
}

bool PartitionFrameBudget::valid() const
{
    return partitionBytes >= 1024 * 1024 && partitionBytes <= 256 * 1024 * 1024
        && nodeBytes >= partitionBytes && nodeBytes <= qsizetype(1024) * 1024 * 1024
        && snapshotTimeoutMs >= 1000 && snapshotTimeoutMs <= 300000;
}

struct PartitionFrameReceiver::Impl {
    struct Entry {
        QHash<QString, TrustedSnapshotBinding> bindings;
        PointSnapshotStaging staging;
        PointSnapshotCursor cursor;
        PointBatchSequenceGate gate;
        PointStreamIdentity stream;
        QString snapshotId;
        RuntimePartitionCursor stagingCursor;
        PartitionDataIdentity stagingIdentity;
        std::optional<PartitionDataIdentity> lastResyncRequest;
        std::optional<PartitionDataFrame> lastResyncAck;
        QByteArray lastDelta, lastBarrier;
        quint64 lastDeltaSequence = 0;
        quint64 snapshotSequence = 0;
        qsizetype bytes = 0;
        qint64 deadline = 0;
        bool receiving = false, hasCursor = false, ready = false, synchronized = false;
        quint64 pending = 0;
    };
    struct Pending {
        QString partition;
        RuntimePartitionCursor cursor;
        PartitionDataFrame ack;
        PointBatchSequenceGate gate;
        PointStreamIdentity stream;
        QString snapshotId;
        std::optional<PointPartitionBatch> historyBatch;
        QDeadlineTimer historyDeadline{30000};
        std::optional<PointPartitionSnapshot> alarmBoundary;
    };
    DeltaConsumer consume;
    BoundaryConsumer boundary;
    RuntimePartitionPlan plan;
    PartitionWriterRoute route;
    std::shared_ptr<PartitionedPointStore> store;
    GlobalPartitionWriterPool *pool = nullptr;
    PartitionFrameBudget budget;
    QHash<QString, std::shared_ptr<Entry>> entries;
    QHash<quint64, Pending> pending;
    qsizetype bytes = 0;
    bool good = false;

    void clearStage(Entry &e) {
        bytes -= e.bytes; e.bytes = 0; e.staging.clear(); e.cursor = {};
        e.receiving = false; e.hasCursor = false; e.deadline = 0;
    }
    bool charge(Entry &e, qsizetype size) {
        // JSON UTF-16 strings, hash nodes and verifier state are charged with
        // conservative amplification as well as per-frame bookkeeping.
        if (size < 0 || size > (std::numeric_limits<qsizetype>::max() - 4096) / 4) return false;
        const qsizetype amount = size * 4 + 4096;
        if (amount > budget.partitionBytes - e.bytes || amount > budget.nodeBytes - bytes) return false;
        e.bytes += amount; bytes += amount; return true;
    }
    PartitionFrameResult invalidate(const PartitionDataIdentity &identity,
                                    const RuntimePartitionCursor &cursor, Entry &e) {
        clearStage(e); e.gate.clear(); e.ready = e.synchronized = false;
        e.lastDelta.clear(); e.lastBarrier.clear(); e.snapshotId.clear(); e.pending = 0;
        store->resynchronize(cursor);
        const auto next = store->cursor(cursor.partitionId);
        if (identity.incarnation == std::numeric_limits<quint64>::max() || !next
            || next->sessionEpoch != identity.sessionEpoch || next->planSha256 != identity.planSha256
            || next->incarnation != identity.incarnation + 1)
            return {PartitionFrameResult::Outcome::ResyncRequired, {}};
        PartitionDataFrame reply; reply.identity = identity; reply.identity.incarnation = next->incarnation;
        reply.kind = PartitionDataKind::ResyncAck; reply.sequence = 1;
        e.lastResyncRequest = identity; e.lastResyncAck = reply;
        return {PartitionFrameResult::Outcome::ResyncRequired, reply};
    }
    bool matches(const PartitionDataIdentity &id, const ForwardSessionGuard &session) const {
        const auto *welcome = session.welcome();
        if (!good || !welcome || !welcome->negotiatedCapabilities.contains("partitionedPointStreamV1")
            || id.projectId != route.projectId || id.revisionId != route.revisionId
            || id.nodeId != route.nodeId || id.instanceId != welcome->instanceId
            || id.sessionEpoch != welcome->sessionEpoch || id.planSha256 != store->planDigest()
            || welcome->nodeId != route.nodeId
            || welcome->expectedConfigRevisions.value(route.projectId) != route.revisionId
            || !session.allowsPointStream({id.projectId,id.nodeId,id.instanceId,id.revisionId,
                                           QStringLiteral("partition-context")}))
            return false;
        const auto cursor = store->cursor(id.partitionId);
        return cursor && cursor->sessionEpoch == id.sessionEpoch
            && cursor->incarnation == id.incarnation && cursor->planSha256 == id.planSha256;
    }
};

PartitionFrameReceiver::PartitionFrameReceiver(RuntimePartitionPlan plan,
    QHash<QString, TrustedSnapshotBinding> bindings, PartitionWriterRoute route,
    std::shared_ptr<PartitionedPointStore> store, GlobalPartitionWriterPool &pool,
    PartitionFrameBudget budget, DeltaConsumer consume, BoundaryConsumer boundary) : m_impl(std::make_unique<Impl>())
{
    auto &s = *m_impl; s.plan = std::move(plan); s.route = std::move(route);
    s.store = std::move(store); s.pool = &pool; s.budget = budget; s.consume = std::move(consume); s.boundary=std::move(boundary);
    if (!validateRuntimePartitionPlan(s.plan) || !budget.valid() || !s.store || !s.store->valid()
        || !s.route.version || s.route.projectId != s.plan.projectId || s.route.nodeId != s.plan.nodeId
        || s.route.revisionId != s.plan.revisionId || s.store->planDigest() != runtimePartitionPlanDigest(s.plan)
        || s.store->projectId() != s.route.projectId || s.store->nodeId() != s.route.nodeId
        || s.store->revisionId() != s.route.revisionId || !pool.valid()) return;
    qsizetype count = 0;
    for (const auto &part : s.plan.partitions) {
        auto entry = std::make_shared<Impl::Entry>();
        for (const auto &point : part.points) {
            const auto it = bindings.constFind(point.pointId);
            if (it == bindings.cend() || it->bindingId != point.bindingId || it->channelId != part.channelId
                || (it->sourceProtocol != u"iec104" && it->sourceProtocol != u"iec61850") || it->valueKind.isEmpty())
                return;
            entry->bindings.insert(point.pointId, *it); ++count;
        }
        s.entries.insert(part.partitionId, std::move(entry));
    }
    s.good = count == bindings.size();
}
PartitionFrameReceiver::~PartitionFrameReceiver() = default;
bool PartitionFrameReceiver::valid() const { return m_impl->good; }
qsizetype PartitionFrameReceiver::stagedBytes() const { return m_impl->bytes; }
bool PartitionFrameReceiver::awaitingSynchronization(QStringView partitionId) const
{
    const auto entry=m_impl->entries.value(partitionId.toString());
    return entry && !entry->synchronized;
}
bool PartitionFrameReceiver::resetForNewSession()
{
    auto &s = *m_impl;
    if (!s.good || !s.pending.isEmpty()) return false;
    for (auto it = s.entries.begin(); it != s.entries.end(); ++it) {
        auto replacement = std::make_shared<Impl::Entry>();
        replacement->bindings = std::move(it.value()->bindings);
        it.value() = std::move(replacement);
    }
    s.bytes = 0;
    return true;
}

PartitionFrameResult PartitionFrameReceiver::receive(const PartitionDataFrame &frame,
    const PartitionFrameSessionSnapshot &sessionSnapshot, qint64 now)
{
    auto &s = *m_impl;
    const auto &session = sessionSnapshot.m_guard;
    const auto found = s.entries.value(frame.identity.partitionId);
    const auto encodedFrame = encodePartitionDataFrame(frame);
    if (!found || now < 0 || encodedFrame.isEmpty())
        return {};
    auto &e = *found;
    if (frame.kind == PartitionDataKind::Resync && e.lastResyncRequest && e.lastResyncAck
        && frame.identity == *e.lastResyncRequest && frame.sequence == 1
        && s.matches(e.lastResyncAck->identity, session))
        return {PartitionFrameResult::Outcome::Duplicate, e.lastResyncAck};
    if (!s.matches(frame.identity, session)) return {};
    const auto *welcome = session.welcome();
    const auto activeCursor = s.store->cursor(frame.identity.partitionId);
    if (!activeCursor || activeCursor->sessionEpoch != frame.identity.sessionEpoch
        || activeCursor->incarnation != frame.identity.incarnation
        || activeCursor->planSha256 != frame.identity.planSha256) return {};
    const auto cursor = *activeCursor;
    const auto failure = [&]() {
        qWarning().noquote()<<"PARTITION_FRAME_RESYNC"<<frame.identity.partitionId<<"incarnation"<<frame.identity.incarnation
            <<"kind"<<int(frame.kind)<<"pending"<<e.pending<<"receiving"<<e.receiving<<"ready"<<e.ready;
        return s.invalidate(frame.identity, cursor, e);
    };
    const auto snapshotProgress = [&]() -> PartitionFrameResult {
        if (s.plan.schemaVersion != 2) return {PartitionFrameResult::Outcome::Accepted, {}};
        if (!welcome->negotiatedCapabilities.contains("pointSnapshotCompactV2")) return failure();
        PartitionDataFrame ack;ack.identity=frame.identity;ack.kind=PartitionDataKind::SnapshotProgressAck;
        ack.sequence=frame.sequence;ack.receiptSha256=sha(frame.payload);
        return {PartitionFrameResult::Outcome::Accepted, ack};
    };
    if (encodedFrame.size() + 4 > welcome->maxBatchBytes) return failure();
    if (e.pending) {
        const auto pending = s.pending.constFind(e.pending);
        if (pending == s.pending.cend()) return failure();
        const auto kind = pending->ack.kind;
        const bool sameKind = (kind == PartitionDataKind::SnapshotAck && frame.kind == PartitionDataKind::SnapshotEnd)
            || (kind == PartitionDataKind::DeltaAck && frame.kind == PartitionDataKind::Delta)
            || (kind == PartitionDataKind::SyncBarrierAck && frame.kind == PartitionDataKind::SyncBarrier);
        const auto bytes = frame.kind == PartitionDataKind::SyncBarrier
            ? encodePartitionDataFrame(frame) : frame.payload;
        if (sameKind && frame.sequence == pending->ack.sequence
            && pending->ack.receiptSha256 == sha(bytes))
            return {PartitionFrameResult::Outcome::Pending, {}};
        // No unbounded per-partition queue: a distinct frame that arrived
        // before the prior one applied is explicitly fenced and resynced.
        return failure();
    }
    if (frame.identity.incarnation>1 && (frame.kind==PartitionDataKind::SnapshotBegin || frame.kind==PartitionDataKind::SnapshotEnd))
        qInfo().noquote()<<"PARTITION_RESYNC_SNAPSHOT"<<frame.identity.partitionId<<"incarnation"<<frame.identity.incarnation<<"kind"<<int(frame.kind)<<"pending"<<e.pending;
    if (frame.kind == PartitionDataKind::SnapshotBegin) {
        if (e.receiving || e.ready || now > std::numeric_limits<qint64>::max() - s.budget.snapshotTimeoutMs)
            return failure();
        PointSnapshotBoundary begin;
        if (!PointSnapshotTransferCodec::decodeBegin(frame.payload, &begin)
            || begin.schemaVersion != s.plan.schemaVersion
            || begin.nextSequence != frame.sequence || !session.allowsPointStream(begin.identity)
            || !s.charge(e, frame.payload.size()) || !e.staging.begin(frame.payload, *welcome, e.bindings))
            return failure();
        e.receiving = true; e.snapshotSequence = frame.sequence; e.stagingCursor = cursor;
        e.stagingIdentity = frame.identity;
        e.deadline = now + s.budget.snapshotTimeoutMs;
        return snapshotProgress();
    }
    if (frame.kind == PartitionDataKind::SnapshotChunk || frame.kind == PartitionDataKind::SnapshotCursor
        || frame.kind == PartitionDataKind::SnapshotEnd) {
        if (!e.receiving || now > e.deadline || frame.sequence != e.snapshotSequence
            || !s.charge(e, frame.payload.size())) return failure();
        if (frame.kind == PartitionDataKind::SnapshotChunk) {
            if (e.hasCursor || !e.staging.acceptChunk(frame.payload, *welcome)) return failure();
            if (s.plan.schemaVersion == 2) {
                if (now > std::numeric_limits<qint64>::max() - s.budget.snapshotTimeoutMs) return failure();
                e.deadline = now + s.budget.snapshotTimeoutMs;
            }
            return snapshotProgress();
        }
        if (frame.kind == PartitionDataKind::SnapshotCursor) {
            if (e.hasCursor || !PointSnapshotCursorCodec::decode(frame.payload, &e.cursor)
                || !session.allowsSnapshotCursor(e.cursor) || e.cursor.nextSequence != frame.sequence)
                return failure();
            e.hasCursor = true;
            if (s.plan.schemaVersion == 2) {
                if (now > std::numeric_limits<qint64>::max() - s.budget.snapshotTimeoutMs) return failure();
                e.deadline = now + s.budget.snapshotTimeoutMs;
            }
            return snapshotProgress();
        }
        if (!e.hasCursor || !e.staging.finish(frame.payload, e.cursor, *welcome)) return failure();
        PointSnapshotImage image;
        if (!e.staging.takeCompleted(*welcome, &image)) return failure();
        PointBatchSequenceGate gate;
        if (!gate.establishFromSnapshot(image.identity, image.nextSequence, image.sourceGenerations)) return failure();
        PointPartitionSnapshot snapshot;
        snapshot.identity = {image.identity.projectId,image.identity.nodeId,image.identity.instanceId,
                             image.identity.configRevision,image.identity.streamId};
        snapshot.snapshotId = image.snapshotId; snapshot.sessionEpoch = image.sessionEpoch;
        snapshot.nextSequence = image.nextSequence; snapshot.sourceGenerations = std::move(image.sourceGenerations);
        for (auto it = image.points.begin(); it != image.points.end(); ++it) {
            auto &p = it.value();
            snapshot.points.insert(it.key(), {p.pointId,p.bindingId,p.channelId,p.sourceGeneration,
                std::move(p.value),std::move(p.quality),std::move(p.sourceTime),p.receivedTime});
        }
        auto alarmBoundary=s.boundary?std::optional<PointPartitionSnapshot>{snapshot}:std::nullopt;
        const auto ticket = s.pool->submitSnapshot(s.route, cursor, std::move(snapshot));
        if (!ticket) return failure();
        PartitionDataFrame ack; ack.identity = frame.identity; ack.kind = PartitionDataKind::SnapshotAck;
        ack.sequence = frame.sequence; ack.receiptSha256 = sha(frame.payload);
        s.pending.insert(*ticket, {frame.identity.partitionId,cursor,ack,std::move(gate),image.identity,image.snapshotId});
        s.pending[*ticket].alarmBoundary=std::move(alarmBoundary);
        e.pending = *ticket; if(!s.boundary)s.clearStage(e);
        return {PartitionFrameResult::Outcome::Pending, {}, *ticket};
    }
    if (frame.kind == PartitionDataKind::Delta) {
        if (!e.ready || e.receiving) return failure();
        PointUpdateBatch decoded;
        if (!PointUpdateBatchCodec::decode(frame.payload, &decoded)
            || !session.allowsPointBatch(decoded, encodedFrame.size() + 4) || decoded.updates.isEmpty()
            || decoded.updates.first().sequence != frame.sequence) return failure();
        auto gate = e.gate;
        const auto decision = gate.inspect(decoded);
        const auto digest = sha(frame.payload);
        if (decision == PointBatchGateOutcome::Duplicate && e.lastDelta == digest
            && e.lastDeltaSequence == frame.sequence) {
            PartitionDataFrame ack; ack.identity=frame.identity; ack.kind=PartitionDataKind::DeltaAck;
            ack.sequence=frame.sequence; ack.receiptSha256=digest;
            return {PartitionFrameResult::Outcome::Duplicate, ack};
        }
        if (decision != PointBatchGateOutcome::Accepted) return failure();
        PointPartitionBatch batch;
        batch.identity = {decoded.projectId,decoded.nodeId,decoded.instanceId,decoded.configRevision,decoded.streamId};
        batch.sessionEpoch = welcome->sessionEpoch;
        for (auto &p : decoded.updates) {
            const auto binding = e.bindings.constFind(p.pointId);
            if (binding == e.bindings.cend() || binding->bindingId != p.bindingId || binding->channelId != p.channelId
                || !wire::sourceValue(binding->sourceProtocol,binding->valueKind,p.value,p.quality,binding->typeId,p.sourceTime)
                || (binding->sourceProtocol == "iec61850" && !welcome->negotiatedCapabilities.contains("iec61850DataV1")))
                return failure();
            PointPartitionUpdate update;
            update.sequence=p.sequence;
            update.point={p.pointId,p.bindingId,p.channelId,p.sourceGeneration,std::move(p.value),
                          std::move(p.quality),std::move(p.sourceTime),p.receivedTime};
            batch.updates.append(std::move(update));
        }
        std::optional<PointPartitionBatch> historyBatch;
        if (s.consume) {
            // Account the retained decoded copy until history commits; no unbounded signal queue.
            if (!s.charge(e, frame.payload.size())) return failure();
            historyBatch = batch;
        }
        const auto ticket = s.pool->submitBatch(s.route,cursor,std::move(batch));
        if (!ticket) return failure();
        PartitionDataFrame ack; ack.identity=frame.identity; ack.kind=PartitionDataKind::DeltaAck;
        ack.sequence=frame.sequence; ack.receiptSha256=digest;
        s.pending.insert(*ticket,{frame.identity.partitionId,cursor,ack,std::move(gate),e.stream,e.snapshotId,std::move(historyBatch)});
        e.pending=*ticket;
        return {PartitionFrameResult::Outcome::Pending, {}, *ticket};
    }
    if (frame.kind == PartitionDataKind::SyncBarrier) {
        if (!e.ready || e.receiving || frame.streamId != e.stream.streamId || frame.snapshotId != e.snapshotId
            || frame.sequence != e.gate.nextSequence()) return failure();
        const auto digest = sha(encodePartitionDataFrame(frame));
        PartitionDataFrame ack; ack.identity=frame.identity; ack.kind=PartitionDataKind::SyncBarrierAck;
        ack.sequence=frame.sequence; ack.streamId=frame.streamId; ack.snapshotId=frame.snapshotId; ack.receiptSha256=digest;
        if (e.synchronized && e.lastBarrier == digest) return {PartitionFrameResult::Outcome::Duplicate,ack};
        const auto ticket=s.pool->submitSynchronizationProof(s.route,cursor,{frame.streamId,frame.snapshotId,frame.sequence});
        if (!ticket) return failure();
        s.pending.insert(*ticket,{frame.identity.partitionId,cursor,ack,e.gate,e.stream,e.snapshotId});
        e.pending=*ticket;
        return {PartitionFrameResult::Outcome::Pending, {}, *ticket};
    }
    if (frame.kind == PartitionDataKind::Resync) return failure();
    return {};
}

PartitionFrameResult PartitionFrameReceiver::completed(const GlobalPartitionWriteResult &result,
                                                       const PartitionFrameSessionSnapshot &sessionSnapshot)
{
    auto &s=*m_impl;
    const auto &session = sessionSnapshot.m_guard;
    const auto it=s.pending.find(result.write.ticket);
    if (it==s.pending.end()) return {};
    if(it->cursor.incarnation>1 && it->ack.kind==PartitionDataKind::SnapshotAck)
        qInfo().noquote()<<"PARTITION_RESYNC_SNAPSHOT_APPLIED"<<it->partition<<"incarnation"<<it->cursor.incarnation
            <<"ticket"<<result.write.ticket<<"applied"<<result.write.applied<<"current"<<s.matches(it->ack.identity,session);
    if ((it->historyBatch || it->alarmBoundary) && result.write.applied && sameRoute(result.route,s.route)
        && sameCursor(result.write.cursor,it->cursor) && s.matches(it->ack.identity,session)) {
        QElapsedTimer consumerTimer; consumerTimer.start();
        bool committed = false;
        try { committed = it->alarmBoundary?s.boundary(it->partition,*it->alarmBoundary)
            :s.consume(it->partition, *it->historyBatch); } catch (...) {}
        if(it->alarmBoundary && it->cursor.incarnation>1)
            qInfo().noquote()<<"PARTITION_RESYNC_BOUNDARY"<<it->partition<<"incarnation"<<it->cursor.incarnation<<"committed"<<committed<<"elapsedMs"<<consumerTimer.elapsed();
        if (!committed && !it->historyDeadline.hasExpired())
            return {PartitionFrameResult::Outcome::ConsumerRetry, {}};
        if (!committed) {
            const auto entry = s.entries.value(it->partition);
            if (entry && entry->pending == result.write.ticket) { entry->pending = 0; s.clearStage(*entry); }
            s.pending.erase(it);
            s.store->closeSession();
            return {PartitionFrameResult::Outcome::ConsumerFailed, {}};
        }
    }
    auto pending=std::move(it.value()); s.pending.erase(it);
    if (pending.historyBatch || pending.alarmBoundary) {
        const auto entry = s.entries.value(pending.partition);
        if (entry && entry->pending == result.write.ticket) s.clearStage(*entry);
    }
    const auto entry=s.entries.value(pending.partition);
    if (!entry || entry->pending!=result.write.ticket) return {};
    entry->pending=0;
    if (!sameRoute(result.route,s.route) || !sameCursor(result.write.cursor,pending.cursor)) return {};
    if (!s.matches(pending.ack.identity,session)) {
        auto next = pending.ack.identity;
        if (next.incarnation != std::numeric_limits<quint64>::max()) {
            ++next.incarnation;
            if (s.matches(next,session)) return s.invalidate(pending.ack.identity,pending.cursor,*entry);
        }
        return {};
    }
    if (!result.write.applied) {
        qWarning().noquote() << "PARTITION_FRAME_WRITE_REJECTED" << pending.partition
            << "incarnation" << pending.cursor.incarnation << "ackKind" << int(pending.ack.kind);
        return s.invalidate(pending.ack.identity,pending.cursor,*entry);
    }
    entry->gate=std::move(pending.gate); entry->stream=std::move(pending.stream); entry->snapshotId=std::move(pending.snapshotId);
    if (pending.ack.kind==PartitionDataKind::SnapshotAck) entry->ready=true;
    else if (pending.ack.kind==PartitionDataKind::DeltaAck) {
        entry->lastDelta=pending.ack.receiptSha256; entry->lastDeltaSequence=pending.ack.sequence;
    } else if (pending.ack.kind==PartitionDataKind::SyncBarrierAck) {
        entry->synchronized=true; entry->lastBarrier=pending.ack.receiptSha256;
    }
    if(pending.ack.kind==PartitionDataKind::SnapshotAck && pending.cursor.incarnation>1)
        qInfo().noquote()<<"PARTITION_RESYNC_ACK_READY"<<pending.partition<<"incarnation"<<pending.cursor.incarnation;
    return {PartitionFrameResult::Outcome::Accepted,std::move(pending.ack)};
}

QVector<PartitionDataFrame> PartitionFrameReceiver::expire(qint64 now)
{
    QVector<PartitionDataFrame> expired;
    if (now < 0) return expired;
    auto &s=*m_impl;
    for (auto it=s.entries.begin();it!=s.entries.end();++it)
        if (it.value()->receiving && now>it.value()->deadline) {
            qWarning().noquote() << "PARTITION_FRAME_EXPIRED" << it.key()
                << "incarnation" << it.value()->stagingCursor.incarnation
                << "pending" << it.value()->pending;
            const auto result = s.invalidate(it.value()->stagingIdentity,it.value()->stagingCursor,*it.value());
            if (result.ack) expired.append(*result.ack);
        }
    return expired;
}
PartitionFrameResult PartitionFrameReceiver::requestResync(QStringView partition,
    const PartitionFrameSessionSnapshot &session, qint64 now)
{
    const auto *welcome = session.welcome();
    const auto cursor = m_impl->store ? m_impl->store->cursor(partition) : std::nullopt;
    if (!welcome || !cursor) return {};
    PartitionDataFrame frame;
    frame.identity = {m_impl->route.projectId,m_impl->route.revisionId,m_impl->route.nodeId,
        welcome->instanceId,partition.toString(),cursor->planSha256,cursor->sessionEpoch,cursor->incarnation};
    frame.kind = PartitionDataKind::Resync; frame.sequence = 1;
    return receive(frame,session,now);
}
} // namespace powercommscada::integration::forward_
