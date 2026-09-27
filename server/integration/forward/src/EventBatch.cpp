#include "powercommscada/integration/forward/EventBatch.h"

#include "ForwardWireFields_p.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

#include <utility>

namespace powercommscada::integration::forward_ {
namespace {

bool nullableId(const QJsonValue &input, std::optional<QString> *output)
{
    if (input.isNull()) {
        output->reset();
        return true;
    }
    QString parsed;
    if (!wire::id(input, &parsed)) return false;
    *output = std::move(parsed);
    return true;
}

bool nullableSequence(const QJsonValue &input, std::optional<quint64> *output)
{
    if (input.isNull()) {
        output->reset();
        return true;
    }
    quint64 parsed = 0;
    if (!wire::unsigned64(input, &parsed)) return false;
    *output = parsed;
    return true;
}

bool nullableSourceEventId(const QJsonValue &input,
                           std::optional<QString> *output)
{
    if (input.isNull()) {
        output->reset();
        return true;
    }
    if (!input.isString() || input.toString().isEmpty()
        || input.toString().toUcs4().size() > 256) {
        return false;
    }
    *output = input.toString();
    return true;
}

bool decodeEventFields(const QJsonObject &input, ForwardEvent *output)
{
    if (!wire::exactFields(
            input, {QStringLiteral("eventId"), QStringLiteral("eventKind"),
                    QStringLiteral("pointId"), QStringLiteral("bindingId"),
                    QStringLiteral("channelId"), QStringLiteral("sourceGeneration"),
                    QStringLiteral("sequence"), QStringLiteral("sourceEventId"),
                    QStringLiteral("sourceSequence"),
                    QStringLiteral("effectiveConfigRevision"),
                    QStringLiteral("origin"), QStringLiteral("value"),
                    QStringLiteral("quality"), QStringLiteral("sourceTime"),
                    QStringLiteral("receivedTime")})
        || !wire::id(input.value(QStringLiteral("eventId")), &output->eventId)
        || !nullableId(input.value(QStringLiteral("pointId")), &output->pointId)
        || !nullableId(input.value(QStringLiteral("bindingId")), &output->bindingId)
        || !wire::id(input.value(QStringLiteral("channelId")), &output->channelId)
        || !wire::unsigned64(input.value(QStringLiteral("sourceGeneration")),
                             &output->sourceGeneration)
        || !wire::unsigned64(input.value(QStringLiteral("sequence")),
                             &output->sequence)
        || !nullableSourceEventId(input.value(QStringLiteral("sourceEventId")),
                                  &output->sourceEventId)
        || !nullableSequence(input.value(QStringLiteral("sourceSequence")),
                             &output->sourceSequence)
        || !wire::id(input.value(QStringLiteral("effectiveConfigRevision")),
                     &output->effectiveConfigRevision)
        || !input.value(QStringLiteral("quality")).isObject()
        || !wire::quality(input.value(QStringLiteral("quality")).toObject(),
                          &output->quality)
        || !input.value(QStringLiteral("receivedTime")).isObject()
        || !wire::instant(input.value(QStringLiteral("receivedTime")).toObject(),
                          &output->receivedTime)) {
        return false;
    }
    const QString kind = input.value(QStringLiteral("eventKind")).toString();
    if (kind == QStringLiteral("pointTransition"))
        output->kind = ForwardEventKind::PointTransition;
    else if (kind == QStringLiteral("deviceEvent"))
        output->kind = ForwardEventKind::DeviceEvent;
    else if (kind == QStringLiteral("communication"))
        output->kind = ForwardEventKind::Communication;
    else
        return false;
    const QString origin = input.value(QStringLiteral("origin")).toString();
    if (origin == QStringLiteral("live")) output->origin = EventOrigin::Live;
    else if (origin == QStringLiteral("replay")) output->origin = EventOrigin::Replay;
    else return false;

    const QJsonValue eventValue = input.value(QStringLiteral("value"));
    if (eventValue.isNull()) output->value.reset();
    else if (eventValue.isObject()) {
        TypedValue parsed;
        if (!wire::value(eventValue.toObject(), &parsed)) return false;
        output->value = std::move(parsed);
    } else return false;
    if (output->kind == ForwardEventKind::PointTransition
        && (!output->pointId || !output->bindingId || !output->value)) {
        return false;
    }

    const QJsonValue source = input.value(QStringLiteral("sourceTime"));
    if (source.isNull()) output->sourceTime.reset();
    else if (source.isObject()) {
        SourceInstant parsed;
        if (!wire::sourceInstant(source.toObject(), &parsed)) return false;
        output->sourceTime = parsed;
    } else return false;
    return true;
}

}  // namespace

bool EventBatchCodec::decodeEvent(const QJsonObject &input, ForwardEvent *event)
{
    return event && decodeEventFields(input, event);
}

bool EventBatchCodec::decode(QByteArrayView payload, EventBatch *batch,
                             QString *error)
{
    if (!batch) return wire::fail(u"事件批次输出不能为空", error);
    if (payload.isEmpty() || payload.size() > MaximumPayloadBytes)
        return wire::fail(u"事件批次大小超限", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(),
                                                            &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return wire::fail(u"事件批次不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    if (!wire::exactFields(object, {QStringLiteral("protocolVersion"),
                                    QStringLiteral("schemaVersion"),
                                    QStringLiteral("messageType"),
                                    QStringLiteral("projectId"),
                                    QStringLiteral("nodeId"),
                                    QStringLiteral("instanceId"),
                                    QStringLiteral("configRevision"),
                                    QStringLiteral("streamId"),
                                    QStringLiteral("events")})
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("EventBatch")) {
        return wire::fail(u"事件批次版本、类型或字段无效", error);
    }
    EventBatch result;
    if (!wire::id(object.value(QStringLiteral("projectId")), &result.projectId)
        || !wire::id(object.value(QStringLiteral("nodeId")), &result.nodeId)
        || !wire::id(object.value(QStringLiteral("instanceId")), &result.instanceId)
        || !wire::id(object.value(QStringLiteral("configRevision")),
                     &result.configRevision)
        || !wire::id(object.value(QStringLiteral("streamId")), &result.streamId)) {
        return wire::fail(u"事件批次身份字段无效", error);
    }
    const QJsonValue events = object.value(QStringLiteral("events"));
    if (!events.isArray() || events.toArray().isEmpty()
        || events.toArray().size() > MaximumEvents) {
        return wire::fail(u"事件批次数量无效", error);
    }
    result.events.reserve(events.toArray().size());
    QSet<QString> eventIds;
    bool hasPrevious = false;
    quint64 previousSequence = 0;
    for (const QJsonValue &item : events.toArray()) {
        ForwardEvent parsed;
        if (!item.isObject() || !decodeEvent(item.toObject(), &parsed))
            return wire::fail(u"事件字段无效", error);
        if (eventIds.contains(parsed.eventId))
            return wire::fail(u"批次内事件 ID 重复", error);
        if (hasPrevious && parsed.sequence <= previousSequence)
            return wire::fail(u"批次内流序号必须严格递增", error);
        eventIds.insert(parsed.eventId);
        previousSequence = parsed.sequence;
        hasPrevious = true;
        result.events.push_back(std::move(parsed));
    }
    *batch = std::move(result);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::integration::forward_
