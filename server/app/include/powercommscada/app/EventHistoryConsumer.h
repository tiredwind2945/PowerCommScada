#pragma once
#include "powercommscada/event/IEventConsumerRepository.h"
#include "powercommscada/history/EventHistorySample.h"
#include "powercommscada/history/HistoryRecordSelector.h"
#include <functional>
namespace powercommscada::app {
struct EventHistoryBatchResult { qsizetype processed = 0; qsizetype recorded = 0; };
class EventHistoryConsumer final {
public:
    using PolicyLoader = std::function<std::optional<QHash<QString, history::HistoryRecordPolicy>>(
        QStringView projectId, QStringView revisionId, QStringView nodeId)>;
    using SelectedPolicyLoader = std::function<std::optional<QHash<QString, history::HistoryRecordPolicy>>(
        QStringView, QStringView, QStringView, const QStringList &)>;
    static QString consumerId() { return QStringLiteral("history-events-v1"); }
    EventHistoryConsumer(event::IEventConsumerRepository &checkpoints,
                         history::IEventHistorySampleRepository &history, PolicyLoader policies);
    EventHistoryConsumer(event::IEventConsumerRepository &, history::IEventHistorySampleRepository &, SelectedPolicyLoader);
    persistence::DbResult<EventHistoryBatchResult> process(const event::EventStreamId &stream);
private:
    event::IEventConsumerRepository &m_checkpoints;
    history::IEventHistorySampleRepository &m_history;
    SelectedPolicyLoader m_policies;
};
}
