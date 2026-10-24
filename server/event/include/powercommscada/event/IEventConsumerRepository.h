#pragma once
#include "powercommscada/event/IEventInboxRepository.h"
#include <QByteArray>
#include <QVector>
#include <optional>
namespace powercommscada::event {
struct EventStreamId { QString projectId, nodeId, streamId; };
struct EventConsumerCheckpoint {
    EventStreamId stream;
    QString consumerId;
    quint64 nextSequence = 1;
    quint64 rowVersion = 0;
    QByteArray stateBytes;
    quint64 retainedFrom = 1; // Retained-input baseline, never a replay surrogate.
};
struct EventConsumerPage { EventConsumerCheckpoint checkpoint; QJsonArray events; };
class IEventConsumerRepository {
public:
    virtual ~IEventConsumerRepository() = default;
    virtual persistence::DbResult<QVector<EventStreamId>> pendingStreams(
        QStringView consumerId, std::optional<EventStreamId> after, int limit) = 0;
    virtual persistence::DbResult<EventConsumerPage> loadPage(
        QStringView consumerId, const EventStreamId &stream, int limit) = 0;
    // Target samples must commit first; crash retries use their stable keys.
    virtual persistence::DbResult<EventConsumerCheckpoint> commit(
        const EventConsumerCheckpoint &expected, quint64 nextSequence,
        const QByteArray &stateBytes) = 0;
};
}
