#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "ForwardWireFields_p.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QJsonDocument>
#include <QRegularExpression>
#include <limits>

namespace powercommscada::integration::forward_ {
bool AlarmRecoveryAnchorCodec::validate(const AlarmRecoveryAnchor &a)
{
    static const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    for (const auto &value : {a.anchorId, a.identity.projectId, a.identity.nodeId, a.identity.instanceId,
        a.identity.configRevision, a.identity.streamId, a.snapshotId, a.eventStreamId, a.captureId})
        if (!id.match(value).hasMatch()) return false;
    if(!a.observationCursor&&!a.observationBoundaryId.isEmpty())return false;
    if(a.observationCursor){if(!id.match(a.observationBoundaryId).hasMatch())return false;const auto &c=*a.observationCursor;const auto ctx=c["context"].toObject();if(!PowerComm::ForwardWire::Recovery::cursor(c)||ctx["projectId"]!=QJsonValue(a.identity.projectId)||ctx["nodeId"]!=QJsonValue(a.identity.nodeId)||ctx["configRevision"]!=QJsonValue(a.identity.configRevision)||ctx["captureId"]!=QJsonValue(a.captureId)||c["storeThroughSequence"]!=c["lastStoreSequence"])return false;}
    return a.sessionEpoch > 0 && a.pointNextSequence > 0
        && a.pointNextSequence != std::numeric_limits<quint64>::max()
        && a.eventReplayFrom > 0 && a.eventNextSequence >= a.eventReplayFrom
        && a.eventNextSequence != std::numeric_limits<quint64>::max()
        && a.eventNextSequence - a.eventReplayFrom <= MaximumReplayEvents
        && a.chunksSha256.size() == 32 && (a.catalogDigest.isEmpty() || a.catalogDigest.size() == 32);
}
QJsonObject AlarmRecoveryAnchorCodec::json(const AlarmRecoveryAnchor &a)
{
    if (!validate(a)) return {};
    QJsonObject result{{"protocolVersion","1"},{"schemaVersion",!a.catalogDigest.isEmpty()?3:a.observationCursor?2:1},{"messageType","AlarmRecoveryAnchor"},
        {"anchorId",a.anchorId},{"projectId",a.identity.projectId},{"nodeId",a.identity.nodeId},
        {"instanceId",a.identity.instanceId},{"configRevision",a.identity.configRevision},
        {"sessionEpoch",QString::number(a.sessionEpoch)},{"pointStreamId",a.identity.streamId},
        {"snapshotId",a.snapshotId},{"pointNextSequence",QString::number(a.pointNextSequence)},
        {"snapshotChunksSha256",QString::fromLatin1(a.chunksSha256.toHex())},
        {"eventStreamId",a.eventStreamId},{"eventReplayFrom",QString::number(a.eventReplayFrom)},
        {"eventNextSequence",QString::number(a.eventNextSequence)},{"captureId",a.captureId},
        {"coverage","soeOnly"}};
    if(a.observationCursor){result["observationCursor"]=*a.observationCursor;result["observationBoundaryId"]=a.observationBoundaryId;}
    if(!a.catalogDigest.isEmpty())result["catalogSha256"]=QString::fromLatin1(a.catalogDigest.toHex());
    return result;
}
bool AlarmRecoveryAnchorCodec::decode(QByteArrayView bytes, AlarmRecoveryAnchor *out, QString *error)
{
    if (!out || bytes.isEmpty() || bytes.size() > MaximumPayloadBytes)
        return wire::fail(u"告警恢复边界为空或超过容量",error);
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(bytes.toByteArray(),&parse);
    auto object = document.object(); AlarmRecoveryAnchor a;
    if(object["schemaVersion"]==QJsonValue(3)){
        const auto hex=object.take("catalogSha256").toString().toLatin1();
        a.catalogDigest=QByteArray::fromHex(hex);
        if(a.catalogDigest.size()!=32||a.catalogDigest.toHex()!=hex)return wire::fail(u"覆盖目录摘要无效",error);
        object["schemaVersion"]=object.contains("observationCursor")?2:1;
    }
    if(object["schemaVersion"]==QJsonValue(2)){if(!object["observationCursor"].isObject())return wire::fail(u"单调观测游标缺失",error);a.observationCursor=object.take("observationCursor").toObject();if(!wire::id(object.take("observationBoundaryId"),&a.observationBoundaryId))return wire::fail(u"单调观测边界标识缺失",error);object["schemaVersion"]=1;}
    if (parse.error != QJsonParseError::NoError || !document.isObject()
        || !wire::exactFields(object,{"protocolVersion","schemaVersion","messageType","anchorId",
            "projectId","nodeId","instanceId","configRevision","sessionEpoch","pointStreamId",
            "snapshotId","pointNextSequence","snapshotChunksSha256","eventStreamId","eventReplayFrom",
            "eventNextSequence","captureId","coverage"})
        || object["protocolVersion"] != "1" || object["schemaVersion"] != 1
        || object["messageType"] != "AlarmRecoveryAnchor" || object["coverage"] != "soeOnly"
        || !wire::id(object["anchorId"],&a.anchorId)
        || !wire::id(object["projectId"],&a.identity.projectId)
        || !wire::id(object["nodeId"],&a.identity.nodeId)
        || !wire::id(object["instanceId"],&a.identity.instanceId)
        || !wire::id(object["configRevision"],&a.identity.configRevision)
        || !wire::id(object["pointStreamId"],&a.identity.streamId)
        || !wire::id(object["snapshotId"],&a.snapshotId)
        || !wire::id(object["eventStreamId"],&a.eventStreamId)
        || !wire::id(object["captureId"],&a.captureId)
        || !wire::unsigned64(object["sessionEpoch"],&a.sessionEpoch)
        || !wire::unsigned64(object["pointNextSequence"],&a.pointNextSequence)
        || !wire::unsigned64(object["eventReplayFrom"],&a.eventReplayFrom)
        || !wire::unsigned64(object["eventNextSequence"],&a.eventNextSequence)
        || !object["snapshotChunksSha256"].isString())
        return wire::fail(u"告警恢复边界字段或版本无效",error);
    const auto hex = object["snapshotChunksSha256"].toString().toLatin1();
    a.chunksSha256 = QByteArray::fromHex(hex);
    if (hex != a.chunksSha256.toHex() || !validate(a))
        return wire::fail(u"告警恢复边界摘要或范围无效",error);
    *out = std::move(a); return true;
}
bool AlarmRecoveryAnchorCodec::matchesSnapshot(const AlarmRecoveryAnchor &a,
    const realtime::PointPartitionSnapshot &s, const QByteArray &hash)
{
    return validate(a) && a.identity.projectId == s.identity.projectId
        && a.identity.nodeId == s.identity.nodeId && a.identity.instanceId == s.identity.instanceId
        && a.identity.configRevision == s.identity.configRevision && a.identity.streamId == s.identity.streamId
        && a.sessionEpoch == s.sessionEpoch && a.snapshotId == s.snapshotId
        && a.pointNextSequence == s.nextSequence && !s.sequenceExhausted
        && s.availability == realtime::PartitionAvailability::Current && a.chunksSha256 == hash
        && (s.coverage ? a.catalogDigest == s.coverage->catalogDigest : a.catalogDigest.isEmpty());
}
QByteArray AlarmRecoveryAnchorCodec::acknowledgement(const AlarmRecoveryAnchor &a)
{
    if (!validate(a)) return {};
    QJsonObject result{{"protocolVersion","1"},{"schemaVersion",a.catalogDigest.isEmpty()?1:2},
        {"messageType","AlarmRecoveryAnchorAck"},{"anchorId",a.anchorId},
        {"projectId",a.identity.projectId},{"nodeId",a.identity.nodeId},
        {"instanceId",a.identity.instanceId},{"configRevision",a.identity.configRevision},
        {"sessionEpoch",QString::number(a.sessionEpoch)},{"status","locallyPersisted"}};
    if(!a.catalogDigest.isEmpty())result["catalogSha256"]=QString::fromLatin1(a.catalogDigest.toHex());
    return QJsonDocument(result).toJson(QJsonDocument::Compact);
}
} // namespace powercommscada::integration::forward_
