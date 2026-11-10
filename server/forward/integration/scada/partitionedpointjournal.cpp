#include "partitionedpointjournal.h"
#include <QUuid>
#include <QDebug>
#include <QCryptographicHash>
#include <limits>

namespace PowerCommForwarder::Scada {
namespace {
bool fail(QString *error, const char *code) { if (error) *error = QString::fromLatin1(code); return false; }
}
bool PartitionedJournalBudget::valid() const
{
    return partitionUpdates > 0 && partitionUpdates <= PointStreamJournal::MaximumPendingUpdates && nodeUpdates >= partitionUpdates
        && nodeUpdates <= 131072 && partitionBytes >= 1024 && partitionBytes <= 128 * 1024 * 1024
        && nodeBytes >= partitionBytes && nodeBytes <= 128 * 1024 * 1024
        && maxSnapshotBytes >= 4 * 1024 * 1024 && maxSnapshotBytes <= 128 * 1024 * 1024
        && inFlightBytes >= maxSnapshotBytes && inFlightBytes <= 256 * 1024 * 1024
        && inFlightTransfers >= 1 && inFlightTransfers <= 16;
}
void PartitionedPointJournal::clear()
{
    m_active = false; m_partitions.clear(); m_owners.clear(); m_order.clear(); m_resyncTransitions.clear();
    m_pendingBytes = 0; m_pendingUpdates = 0; m_snapshotRound = 0; m_batchRound = 0; m_lastSequence = 0;
    m_inFlightBytes = 0; m_inFlightTransfers = 0; m_compactSnapshots = false;
}
bool PartitionedPointJournal::initialize(Partition &partition,
    const QHash<QString, PowerComm::App::PointStoreEvent> &latest, QString *error)
{
    auto journal = std::make_unique<PointStreamJournal>(m_budget.partitionUpdates, m_budget.partitionBytes);
    const auto stream = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto snapshot = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!journal->begin({m_plan.projectId, m_plan.nodeId, m_instance, m_plan.revisionId, stream, snapshot},
                        partition.bindings, m_lastSequence, error)) return false;
    QHash<QString, PowerComm::App::PointStoreEvent> seed;
    for (auto it = partition.bindings.cbegin(); it != partition.bindings.cend(); ++it) {
        const auto value = latest.constFind(it.key());
        if (value != latest.cend()) seed.insert(it.key(), *value);
    }
    if (!journal->seed(seed, error)) return false;
    partition.journal = std::move(journal);
    partition.snapshotSent = false; partition.snapshotAcknowledged = false;
    partition.batchPending = false; partition.resync = false;
    partition.snapshotReceipt.clear(); partition.batchReceipt.clear();
    return true;
}
bool PartitionedPointJournal::begin(const PowerComm::ForwardWire::RuntimePartitionPlan &plan,
    QString instance, const QHash<QString, PowerComm::App::PointBinding> &bindings,
    quint64 lastSequence, const QHash<QString, PowerComm::App::PointStoreEvent> &latest,
    PartitionedJournalBudget budget, QString *error, bool compactSnapshots)
{
    if (m_active) return fail(error, "PARTITION_JOURNAL_BUSY");
    clear();
    if (!budget.valid() || (plan.schemaVersion == 2 && !compactSnapshots)
        || !PowerComm::ForwardWire::validateRuntimePartitionPlan(plan, error)
        || bindings.size() > PowerComm::ForwardWire::RuntimePartitionLimits::Points
        || latest.size() > bindings.size()) return fail(error, "PARTITION_JOURNAL_INPUT");
    m_plan = plan; m_instance = std::move(instance); m_budget = budget; m_lastSequence = lastSequence; m_compactSnapshots = compactSnapshots;
    for (const auto &definition : plan.partitions) {
        if (definition.points.isEmpty()) continue;
        auto partition = std::make_shared<Partition>(); partition->id = definition.partitionId;
        for (const auto &point : definition.points) {
            const auto binding = bindings.constFind(point.pointId);
            if (binding == bindings.cend() || binding->id.value != point.bindingId
                || binding->channelId.value != definition.channelId) {
                clear(); return fail(error, "PARTITION_JOURNAL_OWNERSHIP");
            }
            partition->bindings.insert(point.pointId, *binding);
            m_owners.insert(point.pointId, partition);
        }
        if (!initialize(*partition, latest, error)) { clear(); return false; }
        m_order.append(partition->id); m_partitions.insert(partition->id, std::move(partition));
    }
    if (m_owners.size() != bindings.size()) { clear(); return fail(error, "PARTITION_JOURNAL_OWNERSHIP"); }
    for (auto it = latest.cbegin(); it != latest.cend(); ++it)
        if (!m_owners.contains(it.key())) { clear(); return fail(error, "PARTITION_JOURNAL_SEED_OWNERSHIP"); }
    m_active = true; return true;
}
void PartitionedPointJournal::invalidate(Partition &partition)
{
    if (!partition.resync) m_resyncTransitions.append(partition.id);
    if (partition.inFlightBytes) {
        m_inFlightBytes -= partition.inFlightBytes; --m_inFlightTransfers; partition.inFlightBytes = 0;
    }
    if (partition.journal) {
        m_pendingUpdates -= partition.journal->pendingCount();
        m_pendingBytes -= partition.journal->pendingBytes();
        partition.journal.reset();
    }
    partition.resync = true; partition.batchPending = false;
    partition.snapshotReceipt.clear(); partition.batchReceipt.clear();
}
bool PartitionedPointJournal::observe(const ProjectedPointObservation &observation, QString *error)
{
    if (!m_active) return fail(error, "PARTITION_JOURNAL_INACTIVE");
    const auto sequence = observation.event().sequence;
    if (m_lastSequence == std::numeric_limits<quint64>::max() || sequence != m_lastSequence + 1) {
        for (const auto &partition : m_partitions) invalidate(*partition);
        m_active = false; return fail(error, "PARTITION_STORE_SEQUENCE_GAP");
    }
    m_lastSequence = sequence;
    const auto partition = m_owners.value(observation.event().current.pointId.value);
    if (!partition) return true;
    if (partition->resync) return true;
    if (!observation.hasUpdate()) { qWarning().noquote()<<"PARTITION_JOURNAL_UNPROJECTABLE"<<partition->id<<"incarnation"<<partition->incarnation; invalidate(*partition); return true; }
    const auto beforeCount = partition->journal->pendingCount();
    const auto beforeBytes = partition->journal->pendingBytes();
    const bool accepted = partition->journal->observeRouted(observation, error);
    m_pendingUpdates += partition->journal->pendingCount() - beforeCount;
    m_pendingBytes += partition->journal->pendingBytes() - beforeBytes;
    if (!accepted || m_pendingUpdates > m_budget.nodeUpdates || m_pendingBytes > m_budget.nodeBytes) {
        qWarning().noquote()<<"PARTITION_JOURNAL_REJECTED"<<partition->id<<"incarnation"<<partition->incarnation<<"accepted"<<accepted<<"code"<<(error?*error:QString{})<<"pendingUpdates"<<m_pendingUpdates<<"pendingBytes"<<m_pendingBytes;
        invalidate(*partition);
    }
    return true;
}
std::optional<PartitionJournalSnapshot> PartitionedPointJournal::nextSnapshot(int maxBytes, QString *error)
{
    if (!m_active || maxBytes < 1024 || maxBytes > 1024 * 1024
        || m_inFlightTransfers >= m_budget.inFlightTransfers
        || m_inFlightBytes > m_budget.inFlightBytes - m_budget.maxSnapshotBytes) return std::nullopt;
    for (qsizetype n = 0; n < m_order.size(); ++n) {
        const auto partition = m_partitions.value(m_order[m_snapshotRound]);
        m_snapshotRound = (m_snapshotRound + 1) % m_order.size();
        if (auto result = takeSnapshot(partition, maxBytes, error)) return result;
    }
    return std::nullopt;
}
std::optional<PartitionJournalSnapshot> PartitionedPointJournal::nextSnapshotFor(QStringView id, int maxBytes, QString *error)
{
    if (!m_active || maxBytes < 1024 || maxBytes > 1024 * 1024
        || m_inFlightTransfers >= m_budget.inFlightTransfers
        || m_inFlightBytes > m_budget.inFlightBytes - m_budget.maxSnapshotBytes) return std::nullopt;
    return takeSnapshot(m_partitions.value(id.toString()), maxBytes, error);
}
std::optional<PartitionJournalSnapshot> PartitionedPointJournal::takeSnapshot(
    const std::shared_ptr<Partition> &partition, int maxBytes, QString *error)
{
    if (!partition || partition->resync || partition->snapshotSent) return std::nullopt;
    EncodedPointSnapshot snapshot;
    if (!partition->journal->freezeSnapshot(maxBytes, &snapshot, error, m_compactSnapshots && m_plan.schemaVersion == 2)) return std::nullopt;
    qsizetype charge = snapshot.begin.size() + snapshot.cursor.size() + snapshot.end.size();
    for (const auto &chunk : snapshot.chunks) charge += chunk.size();
    if (charge > m_budget.maxSnapshotBytes) { invalidate(*partition); return std::nullopt; }
    partition->inFlightBytes = charge; m_inFlightBytes += charge; ++m_inFlightTransfers;
    partition->snapshotSent = true;
    partition->snapshotReceipt = QCryptographicHash::hash(snapshot.end, QCryptographicHash::Sha256).toHex();
    return PartitionJournalSnapshot{partition->id, partition->incarnation, partition->snapshotReceipt, std::move(snapshot)};
}
bool PartitionedPointJournal::acknowledgeSnapshot(QStringView id, quint64 incarnation, const QByteArray &receiptDigest)
{
    const auto partition = m_partitions.value(id.toString());
    if (!m_active || !partition || partition->resync || !partition->snapshotSent || partition->incarnation != incarnation
        || receiptDigest.isEmpty() || partition->snapshotReceipt != receiptDigest)
        return false;
    if (!partition->snapshotAcknowledged) {
        m_inFlightBytes -= partition->inFlightBytes; --m_inFlightTransfers; partition->inFlightBytes = 0;
    }
    partition->snapshotAcknowledged = true; return true;
}
std::optional<PartitionJournalBatch> PartitionedPointJournal::nextBatch(int maxBytes, QString *error)
{
    if (!m_active || maxBytes < 1024 || maxBytes > 1024 * 1024
        || m_inFlightTransfers >= m_budget.inFlightTransfers
        || m_inFlightBytes > m_budget.inFlightBytes - maxBytes) return std::nullopt;
    for (qsizetype n = 0; n < m_order.size(); ++n) {
        const auto partition = m_partitions.value(m_order[m_batchRound]);
        m_batchRound = (m_batchRound + 1) % m_order.size();
        if (auto result = takeBatch(partition, maxBytes, error)) return result;
    }
    return std::nullopt;
}
std::optional<PartitionJournalBatch> PartitionedPointJournal::nextBatchFor(QStringView id, int maxBytes, QString *error)
{
    if (!m_active || maxBytes < 1024 || maxBytes > 1024 * 1024
        || m_inFlightTransfers >= m_budget.inFlightTransfers
        || m_inFlightBytes > m_budget.inFlightBytes - maxBytes) return std::nullopt;
    return takeBatch(m_partitions.value(id.toString()), maxBytes, error);
}
std::optional<PartitionJournalBatch> PartitionedPointJournal::takeBatch(
    const std::shared_ptr<Partition> &partition, int maxBytes, QString *error)
{
    if (!partition || partition->resync || !partition->snapshotAcknowledged || partition->batchPending
        || !partition->journal->pendingCount()) return std::nullopt;
    QByteArray bytes;
    if (!partition->journal->previewBatch(maxBytes, &bytes, error)) { invalidate(*partition); return std::nullopt; }
    partition->batchPending = true;
    partition->inFlightBytes = bytes.size(); m_inFlightBytes += bytes.size(); ++m_inFlightTransfers;
    partition->batchReceipt = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    return PartitionJournalBatch{partition->id, partition->incarnation, partition->batchReceipt, std::move(bytes)};
}
bool PartitionedPointJournal::acknowledgeBatch(QStringView id, quint64 incarnation, const QByteArray &receiptDigest)
{
    const auto partition = m_partitions.value(id.toString());
    if (!m_active || !partition || partition->resync || !partition->batchPending || partition->incarnation != incarnation
        || receiptDigest.isEmpty() || partition->batchReceipt != receiptDigest)
        return false;
    const auto beforeCount = partition->journal->pendingCount();
    const auto beforeBytes = partition->journal->pendingBytes();
    if (!partition->journal->confirmBatch()) return false;
    m_pendingUpdates += partition->journal->pendingCount() - beforeCount;
    m_pendingBytes += partition->journal->pendingBytes() - beforeBytes;
    m_inFlightBytes -= partition->inFlightBytes; --m_inFlightTransfers; partition->inFlightBytes = 0;
    partition->batchPending = false; partition->batchReceipt.clear(); return true;
}
bool PartitionedPointJournal::restartPartition(QStringView id, quint64 expected,
    const QHash<QString, PowerComm::App::PointStoreEvent> &latest, QString *error)
{
    const auto partition = m_partitions.value(id.toString());
    if (!m_active || !partition || partition->incarnation != expected || expected == std::numeric_limits<quint64>::max())
        return fail(error, "PARTITION_JOURNAL_RESTART_CONTEXT");
    invalidate(*partition);
    if (!initialize(*partition, latest, error)) return false;
    m_resyncTransitions.removeAll(partition->id);
    ++partition->incarnation; return true;
}
bool PartitionedPointJournal::failPartition(QStringView id, quint64 expected)
{
    const auto partition = m_partitions.value(id.toString());
    if (!m_active || !partition || partition->incarnation != expected) return false;
    if (!partition->resync) invalidate(*partition);
    return true;
}
std::optional<quint64> PartitionedPointJournal::nextSequence(QStringView id, quint64 incarnation) const
{
    const auto partition = m_partitions.value(id.toString());
    if (!m_active || !partition || partition->resync || partition->incarnation != incarnation || !partition->journal)
        return std::nullopt;
    return partition->journal->nextStreamSequence();
}
QStringList PartitionedPointJournal::resyncPartitions() const
{
    QStringList result;
    for (const auto &id : m_order) if (m_partitions.value(id)->resync) result.append(id);
    return result;
}
QStringList PartitionedPointJournal::takeResyncTransitions()
{
    QStringList result; result.swap(m_resyncTransitions); return result;
}
} // namespace PowerCommForwarder::Scada
