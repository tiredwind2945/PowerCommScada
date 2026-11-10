#include "powercommscada/realtime/PartitionedPointStore.h"

#include <QMutexLocker>
#include <QReadLocker>
#include <QRegularExpression>
#include <QSet>
#include <QWriteLocker>
#include <limits>
#include <vector>

namespace powercommscada::realtime {
namespace {
bool fail(QStringView code, QString *error)
{
    if (error) *error = code.toString();
    return false;
}
}
PartitionedPointStore::PartitionedPointStore(PowerComm::ForwardWire::RuntimePartitionPlan plan)
    : m_plan(std::move(plan)), m_digest(PowerComm::ForwardWire::runtimePartitionPlanDigest(m_plan))
{
    if (!valid()) return;
    for (const auto &definition : m_plan.partitions) {
        // Empty reserved identities are part of the immutable plan, but have no
        // data stream and must not prevent all live inputs becoming ready.
        if (definition.points.isEmpty()) continue;
        auto entry = std::make_shared<Entry>(); entry->definition = definition;
        for (const auto &point : definition.points) {
            entry->bindings.insert(point.pointId, point.bindingId);
            m_points.insert(point.pointId, entry);
        }
        m_entries.insert(definition.partitionId, std::move(entry));
    }
}
bool PartitionedPointStore::openSession(QString instance, quint64 epoch)
{
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    QWriteLocker lock(&m_lock);
    if (!valid() || !id.match(instance).hasMatch() || !epoch || epoch <= m_epoch) return false;
    for (const auto &entry : m_entries) {
        if (entry->store->readView()) entry->needsSynchronizationProof = true;
        entry->store->markStale(); entry->incarnation = 1;
    }
    m_instance = std::move(instance); m_epoch = epoch; m_open = true;
    return true;
}
void PartitionedPointStore::closeSession()
{
    QWriteLocker lock(&m_lock); m_open = false;
    for (const auto &entry : m_entries) {
        if (entry->store->readView()) entry->needsSynchronizationProof = true;
        entry->store->markStale();
    }
}
bool PartitionedPointStore::closeSessionIf(QStringView instanceId, quint64 epoch)
{
    QWriteLocker lock(&m_lock);
    if (!m_open || m_epoch != epoch || m_instance != instanceId) return false;
    m_open = false;
    for (const auto &entry : m_entries) {
        if (entry->store->readView()) entry->needsSynchronizationProof = true;
        entry->store->markStale();
    }
    return true;
}
bool PartitionedPointStore::matches(const RuntimePartitionCursor &cursor, const Entry &entry) const
{
    return m_open && entry.incarnation && cursor.planSha256 == m_digest && cursor.sessionEpoch == m_epoch
        && cursor.partitionId == entry.definition.partitionId && cursor.incarnation == entry.incarnation;
}
bool PartitionedPointStore::owns(const PointPartitionIdentity &identity) const
{
    return identity.projectId == m_plan.projectId && identity.configRevision == m_plan.revisionId
        && identity.nodeId == m_plan.nodeId && identity.instanceId == m_instance;
}
std::optional<RuntimePartitionCursor> PartitionedPointStore::cursor(QStringView id) const
{
    QReadLocker lock(&m_lock);
    const auto entry = m_entries.value(id.toString());
    if (!entry || !m_open) return std::nullopt;
    QMutexLocker entryLock(&entry->mutex);
    return RuntimePartitionCursor{id.toString(), m_digest, m_epoch, entry->incarnation};
}
bool PartitionedPointStore::snapshotMatches(const Entry &entry, const PointPartitionSnapshot &snapshot) const
{
    if (snapshot.identity.projectId != m_plan.projectId || snapshot.identity.nodeId != m_plan.nodeId
        || snapshot.identity.configRevision != m_plan.revisionId
        || snapshot.points.size() != entry.bindings.size()) return false;
    for (auto it = snapshot.points.cbegin(); it != snapshot.points.cend(); ++it)
        if (it.key() != it->pointId || !entry.bindings.contains(it.key())
            || entry.bindings.value(it.key()) != it->bindingId || it->channelId != entry.definition.channelId) return false;
    return true;
}
bool PartitionedPointStore::installSnapshot(const RuntimePartitionCursor &cursor, PointPartitionSnapshot snapshot, QString *error)
{
    QReadLocker lock(&m_lock);
    const auto entry = m_entries.value(cursor.partitionId);
    if (!entry) return fail(u"PARTITION_NOT_PUBLISHED", error);
    QMutexLocker entryLock(&entry->mutex);
    if (!matches(cursor, *entry) || !owns(snapshot.identity) || snapshot.sessionEpoch != m_epoch)
        return fail(u"PARTITION_SESSION_CHANGED", error);
    const auto current = entry->store->readView();
    if (current && current.availability() == PartitionAvailability::Current)
        return fail(u"PARTITION_SNAPSHOT_REQUIRES_RESYNC", error);
    if (!snapshotMatches(*entry, snapshot)) return fail(u"PARTITION_SNAPSHOT_OWNERSHIP", error);
    return entry->store->installResynchronizedSnapshot(std::move(snapshot), error);
}
void PartitionedPointStore::invalidate(Entry &entry)
{
    entry.needsSynchronizationProof = true;
    entry.store->markStale(); ++entry.resyncs;
    // Exhaustion is terminal for this session, never wrap into an old cursor.
    if (entry.incarnation != std::numeric_limits<quint64>::max()) ++entry.incarnation;
    else entry.incarnation = 0;
}
bool PartitionedPointStore::completeSynchronization(const RuntimePartitionCursor &cursor,
    const PartitionSynchronizationProof &proof, QString *error)
{
    QReadLocker lock(&m_lock);
    const auto entry = m_entries.value(cursor.partitionId);
    if (!entry) return fail(u"PARTITION_NOT_PUBLISHED", error);
    QMutexLocker entryLock(&entry->mutex);
    if (!matches(cursor, *entry)) return fail(u"PARTITION_SESSION_CHANGED", error);
    const auto view = entry->store->readView();
    if (!view || view.availability() != PartitionAvailability::Current || view.sequenceExhausted()
        || view.sessionEpoch() != cursor.sessionEpoch || proof.streamId.isEmpty() || proof.snapshotId.isEmpty()
        || proof.streamId != view.identity().streamId || proof.snapshotId != view.snapshotId()
        || !proof.nextSequence || proof.nextSequence != view.nextSequence())
        return fail(u"PARTITION_SYNCHRONIZATION_PROOF_INVALID", error);
    entry->needsSynchronizationProof = false;
    if (error) error->clear();
    return true;
}
bool PartitionedPointStore::apply(const RuntimePartitionCursor &cursor, PointPartitionBatch batch, QString *error)
{
    QReadLocker lock(&m_lock);
    const auto entry = m_entries.value(cursor.partitionId);
    if (!entry) return fail(u"PARTITION_NOT_PUBLISHED", error);
    QMutexLocker entryLock(&entry->mutex);
    if (!matches(cursor, *entry) || !owns(batch.identity) || batch.sessionEpoch != m_epoch)
        return fail(u"PARTITION_SESSION_CHANGED", error);
    const auto count = batch.updates.size();
    if (!entry->store->applyUpdates(std::move(batch), error)) {
        ++entry->rejected; invalidate(*entry); return false;
    }
    entry->applied += quint64(count);
    return true;
}
bool PartitionedPointStore::resynchronize(const RuntimePartitionCursor &cursor)
{
    QReadLocker lock(&m_lock);
    const auto entry = m_entries.value(cursor.partitionId);
    if (!entry) return false;
    QMutexLocker entryLock(&entry->mutex);
    if (!matches(cursor, *entry)) return false;
    invalidate(*entry); return true;
}
bool PartitionedPointStore::restore(const PartitionCheckpoint &record, QString *error)
{
    QWriteLocker lock(&m_lock);
    const auto entry = m_entries.value(record.partitionId);
    if (!entry || m_open || m_epoch || record.planSha256 != m_digest)
        return fail(u"PARTITION_CHECKPOINT_CONTEXT", error);
    PointPartitionSnapshot snapshot;
    if (!validatePointCheckpoint(record.checkpoint, &snapshot, error) || !snapshotMatches(*entry, snapshot))
        return fail(u"PARTITION_CHECKPOINT_INVALID", error);
    if (!entry->store->restoreStale(std::move(snapshot), error)) return false;
    entry->needsSynchronizationProof = true;
    return true;
}
std::optional<PartitionCheckpoint> PartitionedPointStore::checkpoint(QStringView id) const
{
    PointPartitionView view;
    {
        QReadLocker lock(&m_lock);
        const auto entry = m_entries.value(id.toString());
        if (!entry) return std::nullopt;
        QMutexLocker entryLock(&entry->mutex);
        if (entry->needsSynchronizationProof) return std::nullopt;
        view = entry->store->readView();
    }
    if (!view || view.availability() != PartitionAvailability::Current) return std::nullopt;
    PointCheckpoint record;
    if (!makePointCheckpoint(*view.materializeSnapshot(), &record)) return std::nullopt;
    return PartitionCheckpoint{id.toString(), m_digest, std::move(record)};
}
std::optional<PartitionedPointRead> PartitionedPointStore::read(const QVector<QString> &ids, qsizetype maximum, bool allowUnknown) const
{
    if (!valid() || ids.isEmpty() || maximum < 1 || maximum > PointPartitionStore::MaximumPoints || ids.size() > maximum) return std::nullopt;
    QReadLocker lock(&m_lock);
    PartitionedPointRead result{m_plan.revisionId, m_digest, {}};
    QSet<QString> seen;
    QHash<QString, QPair<PointPartitionView, RuntimePartitionCursor>> views;
    for (const auto &id : ids) {
        const auto entry = m_points.value(id);
        if (seen.contains(id)) return std::nullopt;
        seen.insert(id);
        if (!entry) {
            if (!allowUnknown) return std::nullopt;
            result.points.append({id, {}, {}, std::nullopt});
            continue;
        }
        const auto partitionId = entry->definition.partitionId;
        if (!views.contains(partitionId)) {
            QMutexLocker entryLock(&entry->mutex);
            auto view = entry->store->readView();
            if (entry->needsSynchronizationProof) view = view.asStale();
            views.insert(partitionId, {std::move(view),
                {partitionId, m_digest, m_epoch, entry->incarnation}});
        }
        const auto &fixed = views[partitionId];
        result.points.append({id, fixed.second, fixed.first, fixed.first.point(id)});
    }
    return result;
}
PartitionedPointStatus PartitionedPointStore::status() const
{
    QReadLocker lock(&m_lock);
    PartitionedPointStatus result;
    result.partitions = m_entries.size(); result.points = m_points.size();
    for (const auto &entry : m_entries) {
        QMutexLocker entryLock(&entry->mutex);
        const auto view = entry->store->readView();
        if (!view) ++result.missing;
        else if (view.availability() == PartitionAvailability::Current && !entry->needsSynchronizationProof) ++result.current;
        else ++result.stale;
        result.applied += entry->applied; result.rejected += entry->rejected; result.resynchronizations += entry->resyncs;
    }
    return result;
}
QVector<RuntimePartitionVersion> PartitionedPointStore::versionVector() const
{
    QReadLocker lock(&m_lock);
    QVector<RuntimePartitionVersion> result;
    for (const auto &definition : m_plan.partitions) {
        const auto entry = m_entries.value(definition.partitionId);
        if (!entry) continue;
        QMutexLocker entryLock(&entry->mutex);
        const auto view = entry->store->readView();
        RuntimePartitionVersion version;
        version.cursor = {definition.partitionId, m_digest, m_epoch, entry->incarnation};
        version.expectedPoints = entry->bindings.size();
        if (view) {
            version.availability = view.availability() == PartitionAvailability::Current && !entry->needsSynchronizationProof
                ? RuntimePartitionAvailability::Current : RuntimePartitionAvailability::Stale;
            version.streamId = view.identity().streamId;
            version.snapshotId = view.snapshotId();
            version.nextSequence = view.nextSequence();
        }
        result.append(std::move(version));
    }
    return result;
}
PartitionReadinessProof PartitionedPointStore::captureReadiness() const
{
    QReadLocker lock(&m_lock);
    PartitionReadinessProof result;
    result.projectId=m_plan.projectId;result.revisionId=m_plan.revisionId;
    result.nodeId=m_plan.nodeId;result.instanceId=m_instance;result.planSha256=m_digest;
    result.sessionEpoch=m_epoch;result.sessionOpen=m_open;
    // The stable plan order is also the global lock order. Writers acquire at
    // most one entry lock, so the vector represents one coherent instant.
    std::vector<std::unique_ptr<QMutexLocker<QMutex>>> locks;
    locks.reserve(static_cast<size_t>(m_entries.size()));
    for(const auto &definition:m_plan.partitions){
        const auto entry=m_entries.value(definition.partitionId);
        if(entry)locks.emplace_back(std::make_unique<QMutexLocker<QMutex>>(&entry->mutex));
    }
    for(const auto &definition:m_plan.partitions){
        if(definition.points.isEmpty())continue;
        const auto entry=m_entries.value(definition.partitionId);
        RuntimePartitionVersion version;
        version.cursor={definition.partitionId,m_digest,m_epoch,entry?entry->incarnation:0};
        version.expectedPoints=definition.points.size();
        const auto view=entry?entry->store->readView():PointPartitionView{};
        if(!view)++result.missing;
        else {
            version.streamId=view.identity().streamId;version.snapshotId=view.snapshotId();version.nextSequence=view.nextSequence();
            if(m_open && !entry->needsSynchronizationProof && view.availability()==PartitionAvailability::Current){
                version.availability=RuntimePartitionAvailability::Current;++result.current;
            } else {version.availability=RuntimePartitionAvailability::Stale;++result.stale;}
        }
        result.partitions.append(std::move(version));
    }
    return result;
}
bool PartitionedPointStore::validateReadiness(const PartitionReadinessProof &proof) const
{ return validateReadiness(proof, false); }
bool PartitionedPointStore::validateSessionReadiness(const PartitionReadinessProof &proof) const
{ return validateReadiness(proof, true); }
bool PartitionedPointStore::validateReadiness(const PartitionReadinessProof &proof, bool allowResynchronized) const
{
    if(!proof.allReady())return false;
    const auto current=captureReadiness();
    if(!current.allReady() || current.projectId!=proof.projectId || current.revisionId!=proof.revisionId
        ||current.nodeId!=proof.nodeId || current.instanceId!=proof.instanceId
        ||current.planSha256!=proof.planSha256 || current.sessionEpoch!=proof.sessionEpoch
        ||current.partitions.size()!=proof.partitions.size())return false;
    for(qsizetype i=0;i<proof.partitions.size();++i){
        const auto &a=proof.partitions[i],&b=current.partitions[i];
        if(a.availability!=RuntimePartitionAvailability::Current || a.cursor.partitionId!=b.cursor.partitionId
            ||a.cursor.planSha256!=b.cursor.planSha256 || a.cursor.sessionEpoch!=b.cursor.sessionEpoch
            ||!a.cursor.incarnation || b.cursor.incarnation<a.cursor.incarnation || a.expectedPoints!=b.expectedPoints
            ||a.streamId.isEmpty() || a.snapshotId.isEmpty() || !a.nextSequence)return false;
        if(a.cursor.incarnation==b.cursor.incarnation){
            if(a.streamId!=b.streamId || a.snapshotId!=b.snapshotId || b.nextSequence<a.nextSequence)return false;
        }else if(!allowResynchronized)return false;
    }
    return true;
}
} // namespace powercommscada::realtime
