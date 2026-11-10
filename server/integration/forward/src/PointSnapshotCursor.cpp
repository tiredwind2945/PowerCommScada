#include "powercommscada/integration/forward/PointSnapshotCursor.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

namespace powercommscada::integration::forward_ {
namespace {

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool id(const QJsonValue &value, QString *output)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch())
        return false;
    *output = value.toString();
    return true;
}

bool unsigned64(const QJsonValue &value, quint64 *output)
{
    static const QRegularExpression pattern(QStringLiteral("^(0|[1-9][0-9]*)$"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch())
        return false;
    bool ok = false;
    const quint64 parsed = value.toString().toULongLong(&ok);
    if (!ok) return false;
    *output = parsed;
    return true;
}

}  // namespace

bool PointSnapshotCursorCodec::decode(QByteArrayView payload,
                                      PointSnapshotCursor *cursor,
                                      QString *error)
{
    if (!cursor || payload.isEmpty() || payload.size() > MaximumPayloadBytes)
        return fail(u"快照游标输出或长度无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"快照游标不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    const auto schema = object.value(QStringLiteral("schemaVersion"));
    if (object.size() != 11
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || (schema != QJsonValue(1) && schema != QJsonValue(2))
        || object.value(QStringLiteral("messageType"))
               != QStringLiteral("PointSnapshotCursor")
        || !object.value(QStringLiteral("sourceGenerations")).isArray()) {
        return fail(u"快照游标版本、消息类型或字段无效", error);
    }
    PointSnapshotCursor result;
    if (!id(object.value(QStringLiteral("projectId")), &result.identity.projectId)
        || !id(object.value(QStringLiteral("nodeId")), &result.identity.nodeId)
        || !id(object.value(QStringLiteral("instanceId")), &result.identity.instanceId)
        || !id(object.value(QStringLiteral("configRevision")),
               &result.identity.configRevision)
        || !id(object.value(QStringLiteral("streamId")), &result.identity.streamId)
        || !id(object.value(QStringLiteral("snapshotId")), &result.snapshotId)
        || !unsigned64(object.value(QStringLiteral("nextSequence")),
                       &result.nextSequence)) {
        return fail(u"快照游标身份或序号无效", error);
    }
    const QJsonArray generations = object.value(
        QStringLiteral("sourceGenerations")).toArray();
    result.generationsFromSnapshot = schema == QJsonValue(2);
    if (result.generationsFromSnapshot && !generations.isEmpty())
        return fail(u"紧凑快照游标不能包含来源代次", error);
    if (generations.size() > (result.generationsFromSnapshot ? 0 : 4096))
        return fail(u"快照游标来源数超限", error);
    for (const QJsonValue &entryValue : generations) {
        if (!entryValue.isObject())
            return fail(u"快照游标来源记录无效", error);
        const QJsonObject entry = entryValue.toObject();
        QString bindingId;
        quint64 generation = 0;
        if (entry.size() != 2
            || !id(entry.value(QStringLiteral("bindingId")), &bindingId)
            || !unsigned64(entry.value(QStringLiteral("generation")),
                           &generation)
            || result.sourceGenerations.contains(bindingId)) {
            return fail(u"快照游标来源身份、代次或重复记录无效", error);
        }
        result.sourceGenerations.insert(std::move(bindingId), generation);
    }
    *cursor = std::move(result);
    return true;
}

}  // namespace powercommscada::integration::forward_
