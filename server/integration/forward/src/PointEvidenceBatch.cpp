#include "ParsedFrame_p.h"
#include "powercommscada/integration/forward/PointEvidenceBatch.h"
#include "ForwardWireFields_p.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace powercommscada::integration::forward_ {
namespace {
bool observation(const QJsonValue &value, realtime::PointState *point)
{
    if (!value.isObject()) return false;
    const auto object = value.toObject();
    if (!wire::exactFields(object, {"pointId", "bindingId", "channelId", "sourceGeneration",
            "value", "quality", "sourceTime", "receivedTime"})
        || !wire::id(object["pointId"], &point->pointId)
        || !wire::id(object["bindingId"], &point->bindingId)
        || !wire::id(object["channelId"], &point->channelId)
        || !wire::unsigned64(object["sourceGeneration"], &point->sourceGeneration)
        || !point->sourceGeneration || !object["value"].isObject() || !object["quality"].isObject()
        || !object["receivedTime"].isObject()
        || !wire::value(object["value"].toObject(), &point->value)
        || !wire::quality(object["quality"].toObject(), &point->quality)
        || !wire::instant(object["receivedTime"].toObject(), &point->receivedTime)) return false;
    if (object["sourceTime"].isNull()) return true;
    SourceInstant source;
    if (!object["sourceTime"].isObject() || !wire::sourceInstant(object["sourceTime"].toObject(), &source)) return false;
    point->sourceTime = source;
    return true;
}
}
bool PointEvidenceBatchCodec::decode(QByteArrayView payload, realtime::PointEvidenceBatch *output,
                                   QString *error)
{
    using namespace realtime;
    if (!output || payload.isEmpty() || payload.size() > MaximumPayloadBytes)
        return wire::fail(u"点覆盖批次长度无效", error);
    return wire::ParsedFrame(payload).decodeEvidence(output, error);
}

bool wire::ParsedFrame::decodeEvidence(realtime::PointEvidenceBatch *output, QString *error) const
{
    using namespace realtime;
    if (payload.size() > PointEvidenceBatchCodec::MaximumPayloadBytes || !document.isObject())
        return wire::fail(u"点覆盖批次 JSON 无效", error);
    const auto object = document.object();
    PointEvidenceBatch result;
    if (!wire::exactFields(object, {"protocolVersion", "schemaVersion", "messageType", "projectId",
            "nodeId", "instanceId", "configRevision", "streamId", "catalogSha256", "changes"})
        || object["protocolVersion"] != "1" || object["schemaVersion"] != QJsonValue(1)
        || object["messageType"] != "PointDependencyEvidenceBatch"
        || !wire::id(object["projectId"], &result.identity.projectId)
        || !wire::id(object["nodeId"], &result.identity.nodeId)
        || !wire::id(object["instanceId"], &result.identity.instanceId)
        || !wire::id(object["configRevision"], &result.identity.configRevision)
        || !wire::id(object["streamId"], &result.identity.streamId) || !object["changes"].isArray())
        return wire::fail(u"点覆盖批次字段无效", error);
    const auto digest = object["catalogSha256"].toString().toLatin1();
    if (digest.size() != 64 || QByteArray::fromHex(digest).toHex() != digest)
        return wire::fail(u"点覆盖目录摘要无效", error);
    result.catalogDigest = QByteArray::fromHex(digest);
    const auto changes = object["changes"].toArray();
    if (changes.isEmpty() || changes.size() > 1024) return wire::fail(u"点覆盖批次条数无效", error);
    result.changes.reserve(changes.size());
    for (const auto &raw : changes) {
        if (!raw.isObject()) return wire::fail(u"点覆盖记录无效", error);
        const auto item = raw.toObject();
        PointEvidenceChange change;
        if (!wire::unsigned64(item["sequence"], &change.sequence) || !wire::id(item["scopeId"], &change.scopeId))
            return wire::fail(u"点覆盖记录序号或范围无效", error);
        const auto kind = item["kind"].toString();
        if (kind == "observation" || kind == "baseline") {
            PointState point;
            if (!wire::exactFields(item, {"sequence", "kind", "scopeId", "observation"})
                || !observation(item["observation"], &point) || point.pointId != change.scopeId)
                return wire::fail(u"点覆盖观测无效", error);
            change.kind = kind == "baseline" ? PointEvidenceKind::Baseline : PointEvidenceKind::Observation;
            change.observation = std::move(point);
        } else if (kind == "pointUnavailable" || kind == "channelUnavailable") {
            if (!wire::exactFields(item, {"sequence", "kind", "scopeId", "reason"}))
                return wire::fail(u"点覆盖状态不能携带采样字段", error);
            change.kind = kind == "pointUnavailable" ? PointEvidenceKind::PointUnavailable : PointEvidenceKind::ChannelUnavailable;
            const auto reason = item["reason"].toString();
            if (reason == "sourceUnavailable") change.reason = PointAvailability::SourceUnavailable;
            else if (reason == "channelDisconnected") change.reason = PointAvailability::ChannelDisconnected;
            else if (reason == "awaitingBaseline") change.reason = PointAvailability::AwaitingBaseline;
            else return wire::fail(u"点覆盖失效原因无效", error);
            if (change.kind == PointEvidenceKind::ChannelUnavailable && change.reason != PointAvailability::ChannelDisconnected)
                return wire::fail(u"通道覆盖失效原因无效", error);
        } else return wire::fail(u"点覆盖记录类型无效", error);
        result.changes.append(std::move(change));
    }
    *output = std::move(result);
    if (error) error->clear();
    return true;
}
} // namespace powercommscada::integration::forward_
