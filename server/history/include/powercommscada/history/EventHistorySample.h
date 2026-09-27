#pragma once
#include "powercommscada/event/IEventConsumerRepository.h"
#include "powercommscada/realtime/PointPartitionStore.h"
#include <QJsonObject>
namespace powercommscada::history {
// Original event provenance; never a synthetic point-stream instance/session.
struct EventHistorySample { event::EventStreamId stream; QJsonObject event; };
struct EventHistoryCursor {
    realtime::UtcInstant receivedTime;
    QString nodeId, streamId;
    quint64 sequence = 0;
};
class IEventHistorySampleRepository {
public:
    virtual ~IEventHistorySampleRepository() = default;
    virtual persistence::DbResult<void> appendBatch(
        const QVector<EventHistorySample> &samples) = 0;
    virtual persistence::DbResult<QVector<EventHistorySample>> query(
        QStringView projectId, QStringView pointId,
        realtime::UtcInstant from, realtime::UtcInstant through, int limit,
        std::optional<EventHistoryCursor> after = std::nullopt) = 0;
};
}
