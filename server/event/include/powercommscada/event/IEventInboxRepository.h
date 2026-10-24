#pragma once
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonArray>
namespace powercommscada::event {
struct EventInputBatch { QString projectId, nodeId, streamId; QJsonArray events; };
struct EventReceipt { QString checkpointId; quint64 nextSequence = 0; };
// Exact event_input_streams row. Revisions and source generations belong to
// individual raw events; this archival watermark carries no live session trust.
struct EventInputStreamCheckpoint {
    QString projectId, nodeId, streamId;
    quint64 nextSequence = 1;
    QString checkpointId;
    quint64 retainedFrom = 1;
};
// Stores recoverable raw input and deduplication atomically. No alarm, history,
// notification or control consumer is claimed by a local persistence receipt.
class IEventInboxRepository {
public:
    virtual ~IEventInboxRepository() = default;
    virtual persistence::DbResult<EventReceipt> persist(const EventInputBatch &) = 0;
    virtual persistence::DbResult<QJsonArray> read(QStringView project, QStringView node,
        QStringView stream, quint64 after, int limit) = 0;
};
}
