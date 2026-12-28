#include "powercommscada/integration/forward/PointSnapshotTransfer.h"

#include "ForwardWireFields_p.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace powercommscada::integration::forward_ {
namespace {
using namespace wire;

bool parse(QByteArrayView payload, QJsonObject *object, QString *error)
{
    if (payload.isEmpty() || payload.size() > PointSnapshotTransferCodec::MaximumPayloadBytes)
        return fail(u"快照消息大小超限", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"快照消息不是有效 JSON 对象", error);
    *object = document.object();
    return true;
}

bool version(const QJsonObject &object, QStringView messageType)
{
    return object.value(QStringLiteral("protocolVersion")) == QStringLiteral("1")
        && (object.value(QStringLiteral("schemaVersion")) == QJsonValue(1)
            || object.value(QStringLiteral("schemaVersion")) == QJsonValue(2)
            || object.value(QStringLiteral("schemaVersion")) == QJsonValue(3))
        && object.value(QStringLiteral("messageType")).toString() == messageType;
}

bool identity(const QJsonObject &object, PointStreamIdentity *out)
{
    return id(object.value(QStringLiteral("projectId")), &out->projectId)
        && id(object.value(QStringLiteral("nodeId")), &out->nodeId)
        && id(object.value(QStringLiteral("instanceId")), &out->instanceId)
        && id(object.value(QStringLiteral("configRevision")), &out->configRevision)
        && id(object.value(QStringLiteral("streamId")), &out->streamId);
}

bool same(const PointStreamIdentity &a, const PointStreamIdentity &b)
{
    return a.projectId == b.projectId && a.nodeId == b.nodeId
        && a.instanceId == b.instanceId && a.configRevision == b.configRevision
        && a.streamId == b.streamId;
}

bool count(const QJsonValue &value, int max, int *out)
{
    if (!value.isDouble()) return false;
    const int parsed = value.toInt(-1);
    if (parsed < 0 || parsed > max) return false;
    *out = parsed;
    return true;
}

bool boundary(const QJsonObject &object, PointSnapshotBoundary *out)
{
    out->schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
    const bool compact = out->schemaVersion >= 2;
    if (out->schemaVersion == 3) {
        const auto digest = object.value(QStringLiteral("catalogSha256")).toString().toLatin1();
        if (digest.size() != 64 || QByteArray::fromHex(digest).toHex() != digest) return false;
        out->catalogDigest = QByteArray::fromHex(digest);
    }
    if (!identity(object, &out->identity)
        || !id(object.value(QStringLiteral("snapshotId")), &out->snapshotId)
        || !count(object.value(QStringLiteral("pointCount")),
                  compact ? PointSnapshotTransferCodec::MaximumPoints : 4096, &out->pointCount)
        || !count(object.value(QStringLiteral("chunkCount")),
                  compact ? PointSnapshotTransferCodec::MaximumChunks : 256, &out->chunkCount)
        || !unsigned64(object.value(QStringLiteral("nextSequence")), &out->nextSequence))
        return false;
    if (out->pointCount == 0) return out->chunkCount == 0;
    return out->chunkCount > 0 && out->chunkCount <= out->pointCount
        && out->pointCount <= out->chunkCount
               * PointSnapshotTransferCodec::MaximumPointsPerChunk;
}

bool snapshotPoint(const QJsonObject &input, PointSnapshotValue *out)
{
    if (!exactFields(input, {QStringLiteral("pointId"), QStringLiteral("bindingId"),
                             QStringLiteral("channelId"), QStringLiteral("sourceGeneration"),
                             QStringLiteral("value"), QStringLiteral("quality"),
                             QStringLiteral("sourceTime"), QStringLiteral("receivedTime")})
        || !id(input.value(QStringLiteral("pointId")), &out->pointId)
        || !id(input.value(QStringLiteral("bindingId")), &out->bindingId)
        || !id(input.value(QStringLiteral("channelId")), &out->channelId)
        || !unsigned64(input.value(QStringLiteral("sourceGeneration")),
                       &out->sourceGeneration)
        || !input.value(QStringLiteral("value")).isObject()
        || !value(input.value(QStringLiteral("value")).toObject(), &out->value)
        || !input.value(QStringLiteral("quality")).isObject()
        || !quality(input.value(QStringLiteral("quality")).toObject(), &out->quality)
        || !input.value(QStringLiteral("receivedTime")).isObject()
        || !instant(input.value(QStringLiteral("receivedTime")).toObject(),
                    &out->receivedTime))
        return false;
    const QJsonValue source = input.value(QStringLiteral("sourceTime"));
    if (source.isNull()) out->sourceTime.reset();
    else if (source.isObject()) {
        SourceInstant parsed;
        if (!sourceInstant(source.toObject(), &parsed)) return false;
        out->sourceTime = parsed;
    } else return false;
    return true;
}

bool validId(const QString &input)
{
    QString result;
    return id(QJsonValue(input), &result);
}

}  // namespace

bool PointSnapshotTransferCodec::decodeBegin(QByteArrayView payload,
                                              PointSnapshotBoundary *begin,
                                              QString *error, PointSnapshotScope scope)
{
    if (!begin) return fail(u"快照起始输出不能为空", error);
    QJsonObject object;
    if (!parse(payload, &object, error)) return false;
    PointSnapshotBoundary result;
    auto fields = object;
    // Never accept a display marker by default, including in partitioned
    // streams. The authenticated receiver must opt in for this exact Begin.
    if (scope == PointSnapshotScope::RecoveryDisplay
        && (fields.take(QStringLiteral("recoveryDisplayOnly")) != QJsonValue(true)
            || object.value(QStringLiteral("schemaVersion")) == QJsonValue(3)))
        return fail(u"恢复显示标志或快照版本无效", error);
    if (object.value(QStringLiteral("schemaVersion")) == QJsonValue(3)) fields.remove(QStringLiteral("catalogSha256"));
    if (!exactFields(fields, {QStringLiteral("protocolVersion"), QStringLiteral("schemaVersion"),
                              QStringLiteral("messageType"), QStringLiteral("projectId"),
                              QStringLiteral("nodeId"), QStringLiteral("instanceId"),
                              QStringLiteral("configRevision"), QStringLiteral("streamId"),
                              QStringLiteral("snapshotId"), QStringLiteral("pointCount"),
                              QStringLiteral("chunkCount"), QStringLiteral("nextSequence")})
        || !version(object, u"BeginPointSnapshot") || !boundary(object, &result))
        return fail(u"快照起始字段或计数无效", error);
    *begin = std::move(result);
    if (error) error->clear();
    return true;
}

bool PointSnapshotTransferCodec::decodeChunk(QByteArrayView payload,
                                              PointSnapshotChunk *chunk,
                                              QString *error)
{
    if (!chunk) return fail(u"快照分块输出不能为空", error);
    QJsonObject object;
    if (!parse(payload, &object, error)) return false;
    PointSnapshotChunk result;
    result.schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
    if (!exactFields(object, {QStringLiteral("protocolVersion"), QStringLiteral("schemaVersion"),
                              QStringLiteral("messageType"), QStringLiteral("projectId"),
                              QStringLiteral("nodeId"), QStringLiteral("instanceId"),
                              QStringLiteral("configRevision"), QStringLiteral("streamId"),
                              QStringLiteral("snapshotId"), QStringLiteral("chunkIndex"),
                              QStringLiteral("points")})
        || !version(object, u"PointSnapshotChunk")
        || !identity(object, &result.identity)
        || !id(object.value(QStringLiteral("snapshotId")), &result.snapshotId)
        || !count(object.value(QStringLiteral("chunkIndex")), (result.schemaVersion >= 2 ? MaximumChunks : 256) - 1,
                  &result.chunkIndex)
        || !object.value(QStringLiteral("points")).isArray())
        return fail(u"快照分块字段无效", error);
    const QJsonArray points = object.value(QStringLiteral("points")).toArray();
    if (points.isEmpty() || points.size() > MaximumPointsPerChunk)
        return fail(u"快照分块点数无效", error);
    result.points.reserve(points.size());
    for (const QJsonValue &item : points) {
        PointSnapshotValue point;
        if (!item.isObject()) return fail(u"快照点值字段无效", error);
        auto fields = item.toObject();
        if (result.schemaVersion == 3) {
            const auto availability = fields.take(QStringLiteral("availability"));
            if (availability == QStringLiteral("missingFirstValue")) {
                point.observed = false;
                if (!exactFields(fields, {QStringLiteral("pointId"), QStringLiteral("bindingId"), QStringLiteral("channelId")})
                    || !id(fields.value(QStringLiteral("pointId")), &point.pointId)
                    || !id(fields.value(QStringLiteral("bindingId")), &point.bindingId)
                    || !id(fields.value(QStringLiteral("channelId")), &point.channelId))
                    return fail(u"缺首值项不得携带观测字段", error);
            } else if (availability != QStringLiteral("current")) return fail(u"快照点覆盖状态无效", error);
        }
        if (point.observed && (!snapshotPoint(fields, &point)
            || (result.schemaVersion == 3 && point.sourceGeneration == 0)))
            return fail(u"快照点值字段无效", error);
        result.points.push_back(std::move(point));
    }
    *chunk = std::move(result);
    if (error) error->clear();
    return true;
}

bool PointSnapshotTransferCodec::decodeEnd(QByteArrayView payload,
                                            PointSnapshotEnd *end,
                                            QString *error)
{
    if (!end) return fail(u"快照结束输出不能为空", error);
    QJsonObject object;
    if (!parse(payload, &object, error)) return false;
    PointSnapshotEnd result;
    static const QRegularExpression digestPattern(QStringLiteral("^[0-9a-f]{64}$"));
    auto fields = object;
    if (object.value(QStringLiteral("schemaVersion")) == QJsonValue(3)) fields.remove(QStringLiteral("catalogSha256"));
    if (!exactFields(fields, {QStringLiteral("protocolVersion"), QStringLiteral("schemaVersion"),
                              QStringLiteral("messageType"), QStringLiteral("projectId"),
                              QStringLiteral("nodeId"), QStringLiteral("instanceId"),
                              QStringLiteral("configRevision"), QStringLiteral("streamId"),
                              QStringLiteral("snapshotId"), QStringLiteral("pointCount"),
                              QStringLiteral("chunkCount"), QStringLiteral("nextSequence"),
                              QStringLiteral("chunksSha256")})
        || !version(object, u"EndPointSnapshot") || !boundary(object, &result)
        || !digestPattern.match(object.value(QStringLiteral("chunksSha256")).toString())
                .hasMatch())
        return fail(u"快照结束字段或摘要无效", error);
    result.chunksSha256 = object.value(QStringLiteral("chunksSha256")).toString().toLatin1();
    *end = std::move(result);
    if (error) error->clear();
    return true;
}

bool PointSnapshotVerifier::reject(QStringView reason, QString *error)
{
    m_state = State::Failed;
    return fail(reason, error);
}

const QHash<QString, quint64> &PointSnapshotVerifier::verifiedGenerations() const
{
    static const QHash<QString, quint64> empty;
    return m_state == State::Complete ? m_bindingGenerations : empty;
}

void PointSnapshotVerifier::clear()
{
    m_state = State::Idle;
    m_begin = {};
    m_expectedPointIds.clear();
    m_seenPointIds.clear();
    m_bindingGenerations.clear();
    m_hash.reset();
    m_nextChunkIndex = 0;
    m_maxPayloadBytes = 0;
    m_allowSubset = false;
}

bool PointSnapshotVerifier::begin(QByteArrayView payload,
                                  const ForwardWelcome &trustedWelcome,
                                  const QSet<QString> &trustedPointIds,
                                  QString *error, PointSnapshotScope scope)
{
    clear();
    if (trustedWelcome.maxBatchBytes <= 0
        || payload.size() > trustedWelcome.maxBatchBytes)
        return reject(u"快照起始超过会话消息上限", error);
    PointSnapshotBoundary decoded;
    if (!PointSnapshotTransferCodec::decodeBegin(payload, &decoded, error, scope))
        return reject(u"快照起始消息无效", error);
    const bool allowSubset = scope == PointSnapshotScope::AllowSubset;
    if (scope == PointSnapshotScope::RecoveryDisplay
        && (!decoded.pointCount || !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("recoveryPointDisplayV1"))))
        return reject(u"恢复显示快照为空或未协商", error);
    if (trustedWelcome.sessionEpoch == 0 || trustedWelcome.maxBatchBytes <= 0
        || trustedWelcome.nodeId != decoded.identity.nodeId
        || trustedWelcome.instanceId != decoded.identity.instanceId
        || trustedWelcome.expectedConfigRevisions.value(decoded.identity.projectId)
               != decoded.identity.configRevision
        || (allowSubset ? decoded.pointCount > trustedPointIds.size()
                        : trustedPointIds.size() != decoded.pointCount)
        || (allowSubset && !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("pointSnapshotSubsetV1"))
            && !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("pointDisplaySubsetV1")))
        || (decoded.schemaVersion == 2 && !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("pointSnapshotCompactV2")))
        || (decoded.schemaVersion == 3 && (allowSubset
            || !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("pointDependencyIsolationV1")))))
        return reject(u"快照与可信会话或预期点集合不符", error);
    for (const QString &pointId : trustedPointIds)
        if (!validId(pointId)) return reject(u"可信点 ID 无效", error);
    m_begin = std::move(decoded);
    m_expectedPointIds = trustedPointIds;
    m_allowSubset = allowSubset;
    m_maxPayloadBytes = std::min(trustedWelcome.maxBatchBytes,
                                 static_cast<int>(PointSnapshotTransferCodec::MaximumPayloadBytes));
    m_state = State::Receiving;
    if (error) error->clear();
    return true;
}

bool PointSnapshotVerifier::acceptChunk(QByteArrayView payload,
                                         PointSnapshotChunk *stagingChunk,
                                         QString *error)
{
    if (m_state != State::Receiving || !stagingChunk)
        return fail(u"快照未开始或暂存输出为空", error);
    if (payload.size() > m_maxPayloadBytes)
        return reject(u"快照分块超过会话消息上限", error);
    PointSnapshotChunk decoded;
    if (!PointSnapshotTransferCodec::decodeChunk(payload, &decoded, error))
        return reject(u"快照分块消息无效", error);
    if (decoded.schemaVersion != m_begin.schemaVersion || !same(decoded.identity, m_begin.identity)
        || decoded.snapshotId != m_begin.snapshotId
        || decoded.chunkIndex != m_nextChunkIndex
        || m_nextChunkIndex >= m_begin.chunkCount)
        return reject(u"快照分块上下文或顺序无效", error);
    QSet<QString> chunkPointIds;
    QHash<QString, quint64> chunkGenerations;
    for (const PointSnapshotValue &point : decoded.points) {
        if (!m_expectedPointIds.contains(point.pointId)
            || chunkPointIds.contains(point.pointId)
            || m_seenPointIds.contains(point.pointId))
            return reject(u"快照点 ID 不属于可信配置或重复", error);
        chunkPointIds.insert(point.pointId);
        if (!point.observed) continue;
        const auto generation = m_bindingGenerations.constFind(point.bindingId);
        if (generation != m_bindingGenerations.cend()
            && *generation != point.sourceGeneration)
            return reject(u"同一绑定的来源代次不一致", error);
        const auto localGeneration = chunkGenerations.constFind(point.bindingId);
        if (localGeneration != chunkGenerations.cend()
            && *localGeneration != point.sourceGeneration)
            return reject(u"同一分块绑定的来源代次不一致", error);
        chunkGenerations.insert(point.bindingId, point.sourceGeneration);
        chunkPointIds.insert(point.pointId);
    }
    const int newCount = m_seenPointIds.size() + decoded.points.size();
    const int remainingChunks = m_begin.chunkCount - m_nextChunkIndex - 1;
    const int remainingPoints = m_begin.pointCount - newCount;
    if (remainingPoints < remainingChunks
        || remainingPoints > remainingChunks
               * PointSnapshotTransferCodec::MaximumPointsPerChunk)
        return reject(u"快照剩余块无法满足点数", error);
    for (const PointSnapshotValue &point : decoded.points) {
        m_seenPointIds.insert(point.pointId);
        if (point.observed) m_bindingGenerations.insert(point.bindingId, point.sourceGeneration);
    }
    const quint64 length = static_cast<quint64>(payload.size());
    char prefix[8];
    for (int i = 0; i < 8; ++i)
        prefix[i] = static_cast<char>((length >> (56 - i * 8)) & 0xff);
    m_hash.addData(QByteArrayView(prefix, 8));
    m_hash.addData(payload);
    ++m_nextChunkIndex;
    *stagingChunk = std::move(decoded);
    if (error) error->clear();
    return true;
}

bool PointSnapshotVerifier::finish(QByteArrayView payload,
                                   const PointSnapshotCursor &cursor,
                                   QString *error)
{
    if (m_state != State::Receiving)
        return fail(u"快照未开始或已结束", error);
    if (payload.size() > m_maxPayloadBytes)
        return reject(u"快照结束超过会话消息上限", error);
    PointSnapshotEnd end;
    if (!PointSnapshotTransferCodec::decodeEnd(payload, &end, error))
        return reject(u"快照结束消息无效", error);
    if (end.schemaVersion != m_begin.schemaVersion
        || cursor.generationsFromSnapshot != (m_begin.schemaVersion >= 2)
        || !same(end.identity, m_begin.identity)
        || end.catalogDigest != m_begin.catalogDigest
        || end.snapshotId != m_begin.snapshotId
        || end.pointCount != m_begin.pointCount
        || end.chunkCount != m_begin.chunkCount
        || end.nextSequence != m_begin.nextSequence
        || m_nextChunkIndex != m_begin.chunkCount
        || m_seenPointIds.size() != m_begin.pointCount
        || (!m_allowSubset && m_seenPointIds != m_expectedPointIds))
        return reject(u"快照结束边界或完整性不符", error);
    if (m_hash.result().toHex() != end.chunksSha256)
        return reject(u"快照分块摘要不符", error);
    if (!same(cursor.identity, m_begin.identity)
        || cursor.snapshotId != m_begin.snapshotId
        || cursor.nextSequence != m_begin.nextSequence
        || cursor.sourceGenerations.size() > PointBatchSequenceGate::MaximumSourceBindings)
        return reject(u"快照游标边界不符", error);
    if (cursor.generationsFromSnapshot) {
        if (!cursor.sourceGenerations.isEmpty()) return reject(u"紧凑快照游标内容无效", error);
    } else {
        for (auto it = m_bindingGenerations.cbegin(); it != m_bindingGenerations.cend(); ++it)
            if (!cursor.sourceGenerations.contains(it.key())
                || cursor.sourceGenerations.value(it.key()) != it.value())
                return reject(u"快照游标来源代次不符", error);
        for (auto it = cursor.sourceGenerations.cbegin(); it != cursor.sourceGenerations.cend(); ++it)
            if (!validId(it.key())) return reject(u"快照游标绑定 ID 无效", error);
    }
    m_state = State::Complete;
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::integration::forward_
