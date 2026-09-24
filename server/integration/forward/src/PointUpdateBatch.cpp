#include "powercommscada/integration/forward/PointUpdateBatch.h"

#include "ForwardWireFields_p.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include <utility>

namespace powercommscada::integration::forward_ {
namespace {
using namespace wire;

bool update(const QJsonObject &input, PointUpdate *output)
{
    if (!exactFields(input, {QStringLiteral("pointId"), QStringLiteral("bindingId"),
                             QStringLiteral("channelId"), QStringLiteral("sourceGeneration"),
                             QStringLiteral("sequence"), QStringLiteral("value"),
                             QStringLiteral("quality"), QStringLiteral("sourceTime"),
                             QStringLiteral("receivedTime")})
        || !id(input.value(QStringLiteral("pointId")), &output->pointId)
        || !id(input.value(QStringLiteral("bindingId")), &output->bindingId)
        || !id(input.value(QStringLiteral("channelId")), &output->channelId)
        || !unsigned64(input.value(QStringLiteral("sourceGeneration")),
                       &output->sourceGeneration)
        || !unsigned64(input.value(QStringLiteral("sequence")), &output->sequence)
        || !input.value(QStringLiteral("value")).isObject()
        || !value(input.value(QStringLiteral("value")).toObject(), &output->value)
        || !input.value(QStringLiteral("quality")).isObject()
        || !quality(input.value(QStringLiteral("quality")).toObject(), &output->quality)
        || !input.value(QStringLiteral("receivedTime")).isObject()
        || !instant(input.value(QStringLiteral("receivedTime")).toObject(),
                    &output->receivedTime)) {
        return false;
    }
    const QJsonValue source = input.value(QStringLiteral("sourceTime"));
    if (source.isNull()) {
        output->sourceTime.reset();
    } else if (source.isObject()) {
        SourceInstant parsed;
        if (!sourceInstant(source.toObject(), &parsed)) return false;
        output->sourceTime = parsed;
    } else {
        return false;
    }
    return true;
}

}  // namespace

bool PointUpdateBatchCodec::decode(QByteArrayView payload,
                                   PointUpdateBatch *batch, QString *error)
{
    if (!batch) return fail(u"点值批次输出不能为空", error);
    if (payload.isEmpty() || payload.size() > MaximumPayloadBytes)
        return fail(u"点值批次大小超限", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(),
                                                            &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"点值批次不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    if (!exactFields(object, {QStringLiteral("protocolVersion"),
                              QStringLiteral("schemaVersion"),
                              QStringLiteral("messageType"),
                              QStringLiteral("projectId"), QStringLiteral("nodeId"),
                              QStringLiteral("instanceId"),
                              QStringLiteral("configRevision"),
                              QStringLiteral("streamId"), QStringLiteral("updates")})
        || object.value(QStringLiteral("protocolVersion")).toString()
               != QStringLiteral("1")
        || !object.value(QStringLiteral("schemaVersion")).isDouble()
        || object.value(QStringLiteral("schemaVersion")).toInt(-1) != 1
        || object.value(QStringLiteral("messageType")).toString()
               != QStringLiteral("PointUpdateBatch")) {
        return fail(u"点值批次版本、类型或字段无效", error);
    }
    PointUpdateBatch result;
    if (!id(object.value(QStringLiteral("projectId")), &result.projectId)
        || !id(object.value(QStringLiteral("nodeId")), &result.nodeId)
        || !id(object.value(QStringLiteral("instanceId")), &result.instanceId)
        || !id(object.value(QStringLiteral("configRevision")), &result.configRevision)
        || !id(object.value(QStringLiteral("streamId")), &result.streamId)) {
        return fail(u"点值批次身份字段无效", error);
    }
    const QJsonValue updates = object.value(QStringLiteral("updates"));
    if (!updates.isArray() || updates.toArray().isEmpty()
        || updates.toArray().size() > MaximumUpdates) {
        return fail(u"点值批次更新数量无效", error);
    }
    result.updates.reserve(updates.toArray().size());
    bool hasPrevious = false;
    quint64 previousSequence = 0;
    for (const QJsonValue &item : updates.toArray()) {
        PointUpdate parsed;
        if (!item.isObject() || !update(item.toObject(), &parsed))
            return fail(u"点值更新字段无效", error);
        if (hasPrevious && parsed.sequence <= previousSequence)
            return fail(u"同一流内序号必须严格递增", error);
        previousSequence = parsed.sequence;
        hasPrevious = true;
        result.updates.push_back(std::move(parsed));
    }
    *batch = std::move(result);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::integration::forward_
