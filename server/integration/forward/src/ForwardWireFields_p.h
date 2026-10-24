#pragma once

#include "powercommscada/integration/forward/PointUpdateBatch.h"

#include <QJsonObject>
#include <QJsonValue>

#include <initializer_list>

namespace powercommscada::integration::forward_::wire {

bool fail(QStringView reason, QString *error);
bool exactFields(const QJsonObject &object,
                 std::initializer_list<QString> required);
bool id(const QJsonValue &input, QString *output);
bool unsigned64(const QJsonValue &input, quint64 *output);
bool signed64(const QJsonValue &input, qint64 *output);
bool instant(const QJsonObject &input, UtcInstant *output);
bool sourceInstant(const QJsonObject &input, SourceInstant *output);
bool quality(const QJsonObject &input, Quality *output);
bool value(const QJsonObject &input, TypedValue *output);
bool sourceValue(QStringView protocol, QStringView kind, const TypedValue &value,
                 const Quality &quality, quint8 typeId,
                 const std::optional<SourceInstant> &sourceTime);

}  // namespace powercommscada::integration::forward_::wire
