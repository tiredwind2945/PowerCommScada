#pragma once
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonArray>
namespace powercommscada::event {
struct EventInputBatch { QString projectId, nodeId, streamId; QJsonArray events; };
struct EventReceipt { QString checkpointId; quint64 nextSequence = 0; };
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
