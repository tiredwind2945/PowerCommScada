#pragma once

#include "powercommscada/integration/forward/EventBatch.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::integration::forward_ {

// Version 2 needs only the durable stream sequence held by the repository.
// Version 1 is validated so an old checkpoint can safely advance to version 2.
inline bool validEventHistoryCheckpoint(quint64 next, const QByteArray &bytes)
{
    if (bytes.isEmpty()) return next == 1;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return false;
    const auto object = document.object();
    if (object.size() == 1 && object.value("schemaVersion") == QJsonValue(2)) return true;
    if (object.size() != 2 || object.value("schemaVersion") != QJsonValue(1)
        || !object.value("points").isArray() || object.value("points").toArray().size() > 4096) return false;
    QSet<QString> points;
    for (const auto &value : object.value("points").toArray()) {
        ForwardEvent event;
        if (!value.isObject() || !EventBatchCodec::decodeEvent(value.toObject(), &event)
            || !event.pointId || !event.bindingId || !event.value || !event.sequence
            || event.sequence >= next || points.contains(*event.pointId)) return false;
        points.insert(*event.pointId);
    }
    return true;
}

inline QByteArray eventHistoryCheckpoint()
{
    return QByteArrayLiteral("{\"schemaVersion\":2}");
}

} // namespace powercommscada::integration::forward_
