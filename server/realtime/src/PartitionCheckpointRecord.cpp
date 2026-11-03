#include "powercommscada/realtime/PartitionCheckpointRecord.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <limits>

namespace powercommscada::realtime {
QByteArray encodePartitionCheckpointRecord(const PartitionCheckpointRecord &r)
{
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    static const QRegularExpression sha("^[0-9a-f]{64}$");
    const auto &p = r.value;
    const auto &c = p.checkpoint;
    if (!r.rowVersion || !id.match(p.partitionId).hasMatch()
        || !sha.match(QString::fromLatin1(p.planSha256)).hasMatch()
        || c.encodedSnapshot.size() > 5 * 1024 * 1024 || !validatePointCheckpoint(c)) return {};
    const auto bytes = QJsonDocument(QJsonObject{
        {"schemaVersion", 1}, {"recordType", "partitionCheckpoint"},
        {"projectId", c.projectId}, {"configRevision", c.configRevision}, {"nodeId", c.nodeId},
        {"partitionId", p.partitionId}, {"planSha256", QString::fromLatin1(p.planSha256)},
        {"rowVersion", QString::number(r.rowVersion)}, {"checkpointId", c.checkpointId},
        {"nextSequence", QString::number(c.nextSequence)},
        {"snapshotBase64", QString::fromLatin1(c.encodedSnapshot.toBase64())}
    }).toJson(QJsonDocument::Compact);
    return bytes.size() <= MaximumPartitionCheckpointRecordBytes ? bytes : QByteArray{};
}
bool decodePartitionCheckpointRecord(QByteArrayView bytes, PartitionCheckpointRecord *out)
{
    if (!out || bytes.isEmpty() || bytes.size() > MaximumPartitionCheckpointRecordBytes) return false;
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(bytes.toByteArray(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return false;
    const auto o = doc.object();
    PartitionCheckpointRecord r;
    auto &p = r.value; auto &c = p.checkpoint;
    c.projectId = o["projectId"].toString(); c.configRevision = o["configRevision"].toString();
    c.nodeId = o["nodeId"].toString(); c.checkpointId = o["checkpointId"].toString();
    c.nextSequence = o["nextSequence"].toString().toULongLong();
    c.encodedSnapshot = QByteArray::fromBase64(o["snapshotBase64"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    p.partitionId = o["partitionId"].toString(); p.planSha256 = o["planSha256"].toString().toLatin1();
    r.rowVersion = o["rowVersion"].toString().toULongLong();
    if (encodePartitionCheckpointRecord(r) != bytes) return false;
    *out = std::move(r); return true;
}

PartitionCheckpointCommitResolution resolvePartitionCheckpointCommit(
    IPartitionCheckpointRepository &repository, const PartitionCheckpointRecord &record,
    quint64 expected)
{
    using Resolution = PartitionCheckpointCommitResolution;
    const auto bytes = encodePartitionCheckpointRecord(record);
    if (bytes.isEmpty() || expected == std::numeric_limits<quint64>::max()
        || record.rowVersion != expected + 1) return Resolution::Unknown;
    const auto &checkpoint = record.value.checkpoint;
    const auto loaded = repository.loadPartition(checkpoint.projectId, checkpoint.configRevision,
        checkpoint.nodeId, record.value.partitionId);
    if (!loaded) return Resolution::Unknown;
    if (!loaded.value()) return expected == 0 ? Resolution::NotCommitted : Resolution::Conflict;
    const auto &stored = *loaded.value();
    const auto storedBytes = encodePartitionCheckpointRecord(stored);
    if (storedBytes.isEmpty()) return Resolution::Unknown;
    if (storedBytes == bytes) return Resolution::Committed;
    if (stored.value.checkpoint.projectId != checkpoint.projectId
        || stored.value.checkpoint.configRevision != checkpoint.configRevision
        || stored.value.checkpoint.nodeId != checkpoint.nodeId
        || stored.value.partitionId != record.value.partitionId
        || stored.value.planSha256 != record.value.planSha256) return Resolution::Conflict;
    return expected && stored.rowVersion == expected
        ? Resolution::NotCommitted : Resolution::Conflict;
}

std::optional<PartitionCheckpointRestoreSummary> restorePartitionCheckpoints(
    IPartitionCheckpointRepository &repository,
    const PowerComm::ForwardWire::RuntimePartitionPlan &plan,
    PartitionedPointStore &store)
{
    using namespace PowerComm::ForwardWire;
    if (!validateRuntimePartitionPlan(plan) || !store.valid()) return std::nullopt;
    const auto digest = runtimePartitionPlanDigest(plan);
    const auto vector = store.versionVector();
    if (digest.isEmpty() || vector.size() != plan.partitions.size()) return std::nullopt;
    QHash<QString, qsizetype> expected;
    for (const auto &partition : plan.partitions)
        expected.insert(partition.partitionId, partition.points.size());
    for (const auto &entry : vector) {
        if (entry.cursor.planSha256 != digest || entry.cursor.sessionEpoch != 0
            || !expected.contains(entry.cursor.partitionId)
            || expected.value(entry.cursor.partitionId) != entry.expectedPoints)
            return std::nullopt;
    }
    PartitionCheckpointRestoreSummary summary;
    summary.expected = plan.partitions.size();
    for (const auto &partition : plan.partitions) {
        const auto loaded = repository.loadPartition(plan.projectId, plan.revisionId,
                                                       plan.nodeId, partition.partitionId);
        if (!loaded) {
            if (loaded.error().code == persistence::DbErrorCode::InvalidData) ++summary.rejected;
            else ++summary.unavailable;
            continue;
        }
        if (!loaded.value()) { ++summary.missing; continue; }
        const auto &record = *loaded.value();
        const auto &checkpoint = record.value.checkpoint;
        if (encodePartitionCheckpointRecord(record).isEmpty()
            || record.value.planSha256 != digest || record.value.partitionId != partition.partitionId
            || checkpoint.projectId != plan.projectId || checkpoint.configRevision != plan.revisionId
            || checkpoint.nodeId != plan.nodeId || !store.restore(record.value)) {
            ++summary.rejected;
            continue;
        }
        ++summary.restored;
    }
    return summary;
}
}
