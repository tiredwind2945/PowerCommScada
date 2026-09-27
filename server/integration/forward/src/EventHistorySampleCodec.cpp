#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <limits>

namespace powercommscada::integration::forward_ {
namespace {
bool valid(const history::EventHistorySample &sample)
{
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    ForwardEvent event;
    return id.match(sample.stream.projectId).hasMatch()
        && id.match(sample.stream.nodeId).hasMatch()
        && id.match(sample.stream.streamId).hasMatch()
        && EventBatchCodec::decodeEvent(sample.event, &event)
        && event.kind == ForwardEventKind::PointTransition
        && event.sequence > 0 && event.sequence < std::numeric_limits<quint64>::max();
}
}
bool EventHistorySampleCodec::encode(const history::EventHistorySample &sample, QByteArray *bytes)
{
    if (!bytes || !valid(sample)) return false;
    auto encoded = QJsonDocument(QJsonObject{{"schemaVersion", 1},
        {"projectId", sample.stream.projectId}, {"nodeId", sample.stream.nodeId},
        {"streamId", sample.stream.streamId}, {"event", sample.event}}).toJson(QJsonDocument::Compact);
    if (encoded.size() > 64 * 1024) return false;
    *bytes = std::move(encoded);
    return true;
}
bool EventHistorySampleCodec::decode(QByteArrayView bytes, history::EventHistorySample *sample)
{
    if (!sample || bytes.isEmpty() || bytes.size() > 64 * 1024) return false;
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(bytes.toByteArray(), &error);
    const auto object = doc.object();
    if (error.error != QJsonParseError::NoError || !doc.isObject()
        || object.size() != 5 || object.value("schemaVersion") != 1
        || !object.value("event").isObject()) return false;
    history::EventHistorySample value{{object.value("projectId").toString(),
        object.value("nodeId").toString(), object.value("streamId").toString()},
        object.value("event").toObject()};
    if (!valid(value)) return false;
    *sample = std::move(value);
    return true;
}
}
