#include "pointsnapshotencoder.h"

#include "pointobservationprojector.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

namespace PowerCommForwarder::Scada {
namespace {

bool fail(QString *error, const QString &reason)
{
    if (error) *error = reason;
    return false;
}

bool validId(const QString &id)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(id).hasMatch();
}

QJsonObject commonFields(const PointSnapshotIdentity &identity,
                         const QString &messageType)
{
    return {{QStringLiteral("protocolVersion"), QStringLiteral("1")},
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("messageType"), messageType},
            {QStringLiteral("projectId"), identity.projectId},
            {QStringLiteral("nodeId"), identity.nodeId},
            {QStringLiteral("instanceId"), identity.instanceId},
            {QStringLiteral("configRevision"), identity.configRevision},
            {QStringLiteral("streamId"), identity.streamId},
            {QStringLiteral("snapshotId"), identity.snapshotId}};
}

QByteArray bytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool within(const QByteArray &payload, int maxBatchBytes)
{
    return !payload.isEmpty() && payload.size() <= maxBatchBytes;
}

void addChunkDigest(QCryptographicHash *digest, const QByteArray &chunk)
{
    const quint64 size = quint64(chunk.size());
    char prefix[8];
    for (int i = 0; i < 8; ++i)
        prefix[i] = static_cast<char>((size >> (56 - i * 8)) & 0xff);
    digest->addData(QByteArrayView(prefix, 8));
    digest->addData(chunk);
}

} // namespace

bool PointSnapshotEncoder::encode(
    const PointSnapshotIdentity &identity,
    const QHash<QString, PowerComm::App::PointBinding> &bindings,
    const QVector<PowerComm::App::PointStoreEvent> &observations,
    quint64 nextSequence, int maxBatchBytes,
    EncodedPointSnapshot *result, QString *error, bool compactCursor,
    const QVector<PowerComm::ForwardWire::PointCoverageBinding> *coverageCatalog,
    bool recoveryDisplayOnly)
{
    if (!result || !nextSequence || maxBatchBytes <= 0
        || maxBatchBytes > MaximumMessageBytes
        || !validId(identity.projectId) || !validId(identity.nodeId)
        || !validId(identity.instanceId) || !validId(identity.configRevision)
        || !validId(identity.streamId) || !validId(identity.snapshotId))
        return fail(error, QStringLiteral("SNAPSHOT_CONTEXT_INVALID"));
    const bool coverage = coverageCatalog != nullptr;
    if (recoveryDisplayOnly && (coverage || bindings.isEmpty()))
        return fail(error, QStringLiteral("RECOVERY_DISPLAY_CONTEXT_INVALID"));
    if (coverage) compactCursor = true;
    QByteArray catalogDigest;
    if (coverage) {
        catalogDigest = PowerComm::ForwardWire::pointCoverageCatalogDigest(identity.projectId,
            identity.configRevision, identity.nodeId, *coverageCatalog);
        if (catalogDigest.isEmpty() || coverageCatalog->size() != bindings.size())
            return fail(error, QStringLiteral("SNAPSHOT_CATALOG_INVALID"));
        for (const auto &entry : *coverageCatalog) {
            const auto found = bindings.constFind(entry.pointId);
            if (found == bindings.cend() || found->pointId.value != entry.pointId
                || found->id.value != entry.bindingId || found->channelId.value != entry.channelId)
                return fail(error, QStringLiteral("SNAPSHOT_CATALOG_BINDING_MISMATCH"));
        }
    }
    if (bindings.size() > MaximumPoints || (!compactCursor && bindings.size() > 4096)
        || (coverage ? observations.size() > bindings.size() : observations.size() != bindings.size()))
        return fail(error, QStringLiteral("SNAPSHOT_POINT_SET_INCOMPLETE"));

    QHash<QString, QJsonObject> projected;
    QHash<QString, quint64> generations;
    projected.reserve(observations.size());
    for (const auto &event : observations) {
        const QString pointId = event.current.pointId.value;
        const auto binding = bindings.constFind(pointId);
        if (binding == bindings.cend() || projected.contains(pointId))
            return fail(error, QStringLiteral("SNAPSHOT_POINT_SET_INCOMPLETE"));
        QJsonObject point;
        QString projectionError;
        if (!PointObservationProjector::projectUpdate(
                event, *binding, 1, &point, &projectionError))
            return fail(error, projectionError);
        point.remove(QStringLiteral("sequence"));
        const auto generation = generations.constFind(binding->id.value);
        if (generation != generations.cend()
            && *generation != event.propagation.originGeneration)
            return fail(error, QStringLiteral("SNAPSHOT_SOURCE_GENERATION_MISMATCH"));
        generations.insert(binding->id.value, event.propagation.originGeneration);
        if (coverage) point.insert(QStringLiteral("availability"), QStringLiteral("current"));
        projected.insert(pointId, std::move(point));
    }

    if (coverage) {
        for (const auto &entry : *coverageCatalog) {
            if (projected.contains(entry.pointId)) continue;
            projected.insert(entry.pointId, {{QStringLiteral("pointId"), entry.pointId},
                {QStringLiteral("bindingId"), entry.bindingId}, {QStringLiteral("channelId"), entry.channelId},
                {QStringLiteral("availability"), QStringLiteral("missingFirstValue")}});
        }
    }
    QStringList pointIds = projected.keys();
    std::sort(pointIds.begin(), pointIds.end());
    EncodedPointSnapshot encoded;
    QCryptographicHash digest(QCryptographicHash::Sha256);
    QJsonArray points;
    auto emptyChunk = [&]() {
        QJsonObject chunk = commonFields(identity, QStringLiteral("PointSnapshotChunk"));
        if (compactCursor) chunk.insert(QStringLiteral("schemaVersion"), coverage ? 3 : 2);
        chunk.insert(QStringLiteral("chunkIndex"), encoded.chunks.size());
        chunk.insert(QStringLiteral("points"), QJsonArray{});
        return chunk;
    };
    QJsonObject chunk = emptyChunk();
    qsizetype chunkBytes = bytes(chunk).size();
    auto flushChunk = [&]() -> bool {
        if (points.isEmpty()) return true;
        chunk.insert(QStringLiteral("points"), points);
        const QByteArray payload = bytes(chunk);
        if (payload.size() != chunkBytes || !within(payload, maxBatchBytes)) return false;
        addChunkDigest(&digest, payload);
        encoded.chunks.push_back(payload);
        points = {};
        chunk = emptyChunk();
        chunkBytes = bytes(chunk).size();
        return true;
    };
    for (const QString &pointId : pointIds) {
        const QJsonObject &point = *projected.constFind(pointId);
        // Compact JSON has no array whitespace. Count each point and separator
        // once instead of serializing the growing chunk on every observation.
        const qsizetype pointBytes = bytes(point).size();
        if (points.size() == MaximumPointsPerChunk
            || chunkBytes + pointBytes + !points.isEmpty() > maxBatchBytes) {
            if (!flushChunk())
                return fail(error, QStringLiteral("SNAPSHOT_CHUNK_TOO_LARGE"));
            if (chunkBytes + pointBytes > maxBatchBytes)
                return fail(error, QStringLiteral("SNAPSHOT_POINT_TOO_LARGE"));
        }
        chunkBytes += pointBytes + !points.isEmpty();
        points.append(point);
    }
    if (!flushChunk())
        return fail(error, QStringLiteral("SNAPSHOT_CHUNK_TOO_LARGE"));
    if (encoded.chunks.size() > (compactCursor ? MaximumPoints : 256))
        return fail(error, QStringLiteral("SNAPSHOT_TOO_MANY_CHUNKS"));

    const QString sequence = QString::number(nextSequence);
    QJsonObject begin = commonFields(identity, QStringLiteral("BeginPointSnapshot"));
    if (compactCursor) begin.insert(QStringLiteral("schemaVersion"), coverage ? 3 : 2);
    begin.insert(QStringLiteral("pointCount"), projected.size());
    begin.insert(QStringLiteral("chunkCount"), encoded.chunks.size());
    begin.insert(QStringLiteral("nextSequence"), sequence);
    if (recoveryDisplayOnly) begin.insert(QStringLiteral("recoveryDisplayOnly"), true);
    if (coverage) begin.insert(QStringLiteral("catalogSha256"), QString::fromLatin1(catalogDigest.toHex()));
    encoded.begin = bytes(begin);

    QJsonArray sourceGenerations;
    if (!compactCursor) {
        QStringList bindingIds = generations.keys();
        std::sort(bindingIds.begin(), bindingIds.end());
        for (const QString &bindingId : bindingIds) {
            sourceGenerations.append(QJsonObject{
                {QStringLiteral("bindingId"), bindingId},
                {QStringLiteral("generation"), QString::number(generations.value(bindingId))}});
        }
    }
    QJsonObject cursor = commonFields(identity, QStringLiteral("PointSnapshotCursor"));
    if (compactCursor) cursor.insert(QStringLiteral("schemaVersion"), 2);
    cursor.insert(QStringLiteral("nextSequence"), sequence);
    cursor.insert(QStringLiteral("sourceGenerations"), sourceGenerations);
    encoded.cursor = bytes(cursor);

    QJsonObject end = commonFields(identity, QStringLiteral("EndPointSnapshot"));
    if (compactCursor) end.insert(QStringLiteral("schemaVersion"), coverage ? 3 : 2);
    end.insert(QStringLiteral("pointCount"), projected.size());
    end.insert(QStringLiteral("chunkCount"), encoded.chunks.size());
    end.insert(QStringLiteral("nextSequence"), sequence);
    end.insert(QStringLiteral("chunksSha256"),
               QString::fromLatin1(digest.result().toHex()));
    if (coverage) end.insert(QStringLiteral("catalogSha256"), QString::fromLatin1(catalogDigest.toHex()));
    encoded.end = bytes(end);
    if (!within(encoded.begin, maxBatchBytes)
        || !within(encoded.cursor, maxBatchBytes)
        || !within(encoded.end, maxBatchBytes))
        return fail(error, QStringLiteral("SNAPSHOT_BOUNDARY_TOO_LARGE"));

    *result = std::move(encoded);
    if (error) error->clear();
    return true;
}

} // namespace PowerCommForwarder::Scada
