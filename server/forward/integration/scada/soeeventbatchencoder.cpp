#include "soeeventbatchencoder.h"

#include "pointobservationprojector.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <limits>

namespace PowerCommForwarder::Scada {
namespace {

bool fail(QString *error, const QString &reason)
{
    if (error) *error = reason;
    return false;
}

bool validId(const QString &id)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(id).hasMatch();
}

} // namespace

bool SoeEventBatchEncoder::encode(const SoeEventBatchIdentity &identity,
                                  const QVector<SoeEventInput> &events,
                                  int maxBatchBytes, QByteArray *payload,
                                  QString *error)
{
    if (!payload || maxBatchBytes <= 0
        || maxBatchBytes > MaximumMessageBytes
        || !validId(identity.projectId) || !validId(identity.nodeId)
        || !validId(identity.instanceId) || !validId(identity.configRevision)
        || !validId(identity.streamId))
        return fail(error, QStringLiteral("EVENT_BATCH_CONTEXT_INVALID"));
    if (events.isEmpty() || events.size() > MaximumEvents)
        return fail(error, QStringLiteral("EVENT_BATCH_COUNT_INVALID"));

    QJsonArray projected;
    QSet<QString> eventIds;
    quint64 previousSequence = 0;
    for (const auto &input : events) {
        if (eventIds.contains(input.eventId)
            || (previousSequence
                && (previousSequence == std::numeric_limits<quint64>::max()
                    || input.sequence != previousSequence + 1)))
            return fail(error, QStringLiteral("EVENT_BATCH_ORDER_INVALID"));
        QJsonObject event;
        if (!PointObservationProjector::projectSoe(
                input.event, input.binding, input.eventId,
                input.effectiveConfigRevision, input.sequence, &event, error))
            return false;
        eventIds.insert(input.eventId);
        previousSequence = input.sequence;
        projected.append(event);
    }

    const QJsonObject batch{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("EventBatch")},
        {QStringLiteral("projectId"), identity.projectId},
        {QStringLiteral("nodeId"), identity.nodeId},
        {QStringLiteral("instanceId"), identity.instanceId},
        {QStringLiteral("configRevision"), identity.configRevision},
        {QStringLiteral("streamId"), identity.streamId},
        {QStringLiteral("events"), projected}};
    const QByteArray encoded = QJsonDocument(batch).toJson(QJsonDocument::Compact);
    if (encoded.size() > maxBatchBytes)
        return fail(error, QStringLiteral("EVENT_BATCH_TOO_LARGE"));
    *payload = encoded;
    if (error) error->clear();
    return true;
}

} // namespace PowerCommForwarder::Scada
