#include "powercommscada/integration/forward/DataAck.h"

#include "ForwardWireFields_p.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include <algorithm>
#include <utility>

namespace powercommscada::integration::forward_ {
namespace {

bool sameIdentity(const PointStreamIdentity &left,
                  const PointStreamIdentity &right)
{
    return left.projectId == right.projectId && left.nodeId == right.nodeId
        && left.instanceId == right.instanceId
        && left.configRevision == right.configRevision
        && left.streamId == right.streamId;
}

bool validIdentity(const PointStreamIdentity &identity)
{
    QString parsed;
    return wire::id(identity.projectId, &parsed)
        && wire::id(identity.nodeId, &parsed)
        && wire::id(identity.instanceId, &parsed)
        && wire::id(identity.configRevision, &parsed)
        && wire::id(identity.streamId, &parsed);
}

bool validConsumers(const QSet<QString> &consumers)
{
    if (consumers.size() > DataAckCodec::MaximumConsumers) return false;
    QString parsed;
    for (const QString &consumer : consumers)
        if (!wire::id(consumer, &parsed)) return false;
    return true;
}

bool validAck(const DataAck &ack)
{
    if (!validIdentity(ack.identity) || ack.sessionEpoch == 0
        || !validConsumers(ack.committedConsumers)
        || (ack.streamKind != AckStreamKind::Point
            && ack.streamKind != AckStreamKind::Event)) {
        return false;
    }
    QString parsed;
    switch (ack.level) {
    case DataAckLevel::Received:
        return !ack.checkpointId && ack.committedConsumers.isEmpty();
    case DataAckLevel::LocallyPersisted:
        return ack.checkpointId && wire::id(*ack.checkpointId, &parsed)
            && ack.committedConsumers.isEmpty();
    case DataAckLevel::TargetCommitted:
        return ack.checkpointId && wire::id(*ack.checkpointId, &parsed)
            && !ack.committedConsumers.isEmpty();
    }
    return false;
}

bool validState(const SentStreamAckState &state)
{
    return validIdentity(state.identity) && state.sessionEpoch > 0
        && (state.streamKind == AckStreamKind::Point
            || state.streamKind == AckStreamKind::Event)
        && state.sentContiguous && validConsumers(state.requiredConsumers)
        && state.nextTargetCommitted <= state.nextPersisted
        && state.nextPersisted <= state.nextReceived
        && state.nextReceived <= state.nextSentSequence;
}

}  // namespace

bool DataAckCodec::decode(QByteArrayView payload, DataAck *ack,
                          QString *error)
{
    if (!ack || payload.isEmpty() || payload.size() > MaximumPayloadBytes)
        return wire::fail(u"DataAck 输出或长度无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(),
                                                            &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return wire::fail(u"DataAck 不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    if (!wire::exactFields(object, {QStringLiteral("protocolVersion"),
                                    QStringLiteral("schemaVersion"),
                                    QStringLiteral("messageType"),
                                    QStringLiteral("projectId"),
                                    QStringLiteral("nodeId"),
                                    QStringLiteral("instanceId"),
                                    QStringLiteral("configRevision"),
                                    QStringLiteral("streamId"),
                                    QStringLiteral("streamKind"),
                                    QStringLiteral("sessionEpoch"),
                                    QStringLiteral("nextSequence"),
                                    QStringLiteral("level"),
                                    QStringLiteral("checkpointId"),
                                    QStringLiteral("committedConsumers")})
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("DataAck")) {
        return wire::fail(u"DataAck 版本、类型或字段无效", error);
    }
    DataAck result;
    if (!wire::id(object.value(QStringLiteral("projectId")),
                  &result.identity.projectId)
        || !wire::id(object.value(QStringLiteral("nodeId")),
                     &result.identity.nodeId)
        || !wire::id(object.value(QStringLiteral("instanceId")),
                     &result.identity.instanceId)
        || !wire::id(object.value(QStringLiteral("configRevision")),
                     &result.identity.configRevision)
        || !wire::id(object.value(QStringLiteral("streamId")),
                     &result.identity.streamId)
        || !wire::unsigned64(object.value(QStringLiteral("sessionEpoch")),
                             &result.sessionEpoch)
        || result.sessionEpoch == 0
        || !wire::unsigned64(object.value(QStringLiteral("nextSequence")),
                             &result.nextSequence)) {
        return wire::fail(u"DataAck 上下文或水位无效", error);
    }
    const QString kind = object.value(QStringLiteral("streamKind")).toString();
    if (kind == QStringLiteral("point")) result.streamKind = AckStreamKind::Point;
    else if (kind == QStringLiteral("event")) result.streamKind = AckStreamKind::Event;
    else return wire::fail(u"DataAck 流类型无效", error);

    const QString level = object.value(QStringLiteral("level")).toString();
    if (level == QStringLiteral("received")) result.level = DataAckLevel::Received;
    else if (level == QStringLiteral("locallyPersisted"))
        result.level = DataAckLevel::LocallyPersisted;
    else if (level == QStringLiteral("targetCommitted"))
        result.level = DataAckLevel::TargetCommitted;
    else return wire::fail(u"DataAck 确认等级无效", error);

    const QJsonValue checkpoint = object.value(QStringLiteral("checkpointId"));
    if (checkpoint.isNull()) result.checkpointId.reset();
    else {
        QString parsed;
        if (!wire::id(checkpoint, &parsed))
            return wire::fail(u"DataAck 检查点无效", error);
        result.checkpointId = std::move(parsed);
    }
    const QJsonValue consumers = object.value(QStringLiteral("committedConsumers"));
    if (!consumers.isArray()
        || consumers.toArray().size() > MaximumConsumers) {
        return wire::fail(u"DataAck 消费者列表无效", error);
    }
    for (const QJsonValue &item : consumers.toArray()) {
        QString parsed;
        if (!wire::id(item, &parsed) || result.committedConsumers.contains(parsed))
            return wire::fail(u"DataAck 消费者重复或无效", error);
        result.committedConsumers.insert(std::move(parsed));
    }
    if (!validAck(result))
        return wire::fail(u"DataAck 等级与检查点不匹配", error);
    *ack = std::move(result);
    if (error) error->clear();
    return true;
}

bool DataAckCodec::encode(const DataAck &ack, QByteArray *payload,
                          QString *error)
{
    if (!payload || !validAck(ack))
        return wire::fail(u"DataAck 编码参数无效", error);
    QStringList consumers = ack.committedConsumers.values();
    std::sort(consumers.begin(), consumers.end());
    QJsonArray consumerArray;
    for (const QString &consumer : consumers) consumerArray.append(consumer);
    QString kind;
    switch (ack.streamKind) {
    case AckStreamKind::Point: kind = QStringLiteral("point"); break;
    case AckStreamKind::Event: kind = QStringLiteral("event"); break;
    }
    QString level;
    switch (ack.level) {
    case DataAckLevel::Received: level = QStringLiteral("received"); break;
    case DataAckLevel::LocallyPersisted:
        level = QStringLiteral("locallyPersisted"); break;
    case DataAckLevel::TargetCommitted:
        level = QStringLiteral("targetCommitted"); break;
    }
    const QByteArray encoded = QJsonDocument(QJsonObject{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("DataAck")},
        {QStringLiteral("projectId"), ack.identity.projectId},
        {QStringLiteral("nodeId"), ack.identity.nodeId},
        {QStringLiteral("instanceId"), ack.identity.instanceId},
        {QStringLiteral("configRevision"), ack.identity.configRevision},
        {QStringLiteral("streamId"), ack.identity.streamId},
        {QStringLiteral("streamKind"), kind},
        {QStringLiteral("sessionEpoch"), QString::number(ack.sessionEpoch)},
        {QStringLiteral("nextSequence"), QString::number(ack.nextSequence)},
        {QStringLiteral("level"), level},
        {QStringLiteral("checkpointId"),
         ack.checkpointId ? QJsonValue(*ack.checkpointId)
                          : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("committedConsumers"), consumerArray},
    }).toJson(QJsonDocument::Compact);
    if (encoded.size() > MaximumPayloadBytes)
        return wire::fail(u"DataAck 载荷超限", error);
    *payload = encoded;
    if (error) error->clear();
    return true;
}

DataAckDecision DataAckDecider::inspect(
    const DataAck &ack, const ForwardWelcome &welcome,
    const SentStreamAckState &trustedState)
{
    DataAckDecision decision;
    decision.updatedState = trustedState;
    if (!validState(trustedState)) {
        decision.outcome = DataAckOutcome::InvalidState;
        return decision;
    }
    if (!validAck(ack) || ack.sessionEpoch != welcome.sessionEpoch
        || ack.sessionEpoch != trustedState.sessionEpoch
        || ack.identity.nodeId != welcome.nodeId
        || ack.identity.instanceId != welcome.instanceId
        || ack.streamKind != trustedState.streamKind
        || !sameIdentity(ack.identity, trustedState.identity)) {
        return decision;
    }
    const auto revision = welcome.expectedConfigRevisions.constFind(
        ack.identity.projectId);
    if (revision == welcome.expectedConfigRevisions.cend()
        || revision->isEmpty() || *revision != ack.identity.configRevision) {
        return decision;
    }
    if (ack.nextSequence > trustedState.nextSentSequence) {
        decision.outcome = DataAckOutcome::AheadOfSent;
        return decision;
    }
    quint64 previous = 0;
    switch (ack.level) {
    case DataAckLevel::Received:
        previous = trustedState.nextReceived;
        decision.outcome = DataAckOutcome::ReceivedClaim;
        break;
    case DataAckLevel::LocallyPersisted:
        previous = trustedState.nextPersisted;
        decision.outcome = DataAckOutcome::PersistedClaim;
        break;
    case DataAckLevel::TargetCommitted:
        if (trustedState.requiredConsumers.isEmpty()
            || !std::all_of(trustedState.requiredConsumers.cbegin(),
                            trustedState.requiredConsumers.cend(),
                            [&ack](const QString &consumer) {
                                return ack.committedConsumers.contains(consumer);
                            })) {
            decision.outcome = DataAckOutcome::MissingConsumers;
            return decision;
        }
        previous = trustedState.nextTargetCommitted;
        decision.outcome = DataAckOutcome::TargetCommittedClaim;
        break;
    }
    if (ack.nextSequence <= previous) {
        decision.outcome = DataAckOutcome::Stale;
        return decision;
    }
    decision.updatedState.nextReceived = std::max(
        trustedState.nextReceived, ack.nextSequence);
    if (ack.level != DataAckLevel::Received) {
        decision.updatedState.nextPersisted = std::max(
            trustedState.nextPersisted, ack.nextSequence);
    }
    if (ack.level == DataAckLevel::TargetCommitted)
        decision.updatedState.nextTargetCommitted = ack.nextSequence;
    return decision;
}

}  // namespace powercommscada::integration::forward_
