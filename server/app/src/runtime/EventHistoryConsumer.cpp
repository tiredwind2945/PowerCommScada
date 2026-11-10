#include "powercommscada/app/EventHistoryConsumer.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/integration/forward/EventHistoryCheckpoint.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <limits>

namespace powercommscada::app {
namespace {
using Result = persistence::DbResult<EventHistoryBatchResult>;
Result invalid()
{
    return Result::failure({persistence::DbErrorCode::InvalidData,
        QStringLiteral("事件历史输入、策略或恢复基线无效"),
        QStringLiteral("EVENT_HISTORY_RECOVERY_INVALID"), false});
}
}
EventHistoryConsumer::EventHistoryConsumer(event::IEventConsumerRepository &checkpoints,
    history::IEventHistorySampleRepository &history, PolicyLoader policies)
    : EventHistoryConsumer(checkpoints, history, SelectedPolicyLoader{[policies=std::move(policies)](QStringView p,QStringView r,QStringView n,const QStringList &){return policies?policies(p,r,n):std::nullopt;}}) {}
EventHistoryConsumer::EventHistoryConsumer(event::IEventConsumerRepository &checkpoints,
    history::IEventHistorySampleRepository &history, SelectedPolicyLoader policies)
    : m_checkpoints(checkpoints), m_history(history), m_policies(std::move(policies)) {}

Result EventHistoryConsumer::process(const event::EventStreamId &stream)
{
    const auto loaded = m_checkpoints.loadPage(consumerId(), stream, 100);
    if (!loaded) return Result::failure(loaded.error());
    const auto &page = loaded.value();
    const auto &checkpoint = page.checkpoint;
    if (checkpoint.consumerId != consumerId() || checkpoint.nextSequence == 0
        || checkpoint.stream.projectId != stream.projectId
        || checkpoint.stream.nodeId != stream.nodeId
        || checkpoint.stream.streamId != stream.streamId
        || page.events.size() > 100 || !m_policies) return invalid();
    if (page.events.isEmpty()) return Result::success({});

    if (checkpoint.stateBytes.size() > 8 * 1024 * 1024
        || !integration::forward_::validEventHistoryCheckpoint(checkpoint.nextSequence, checkpoint.stateBytes)) return invalid();

    QHash<QString, QStringList> selectedPoints;
    for (const auto &value : page.events) {
        integration::forward_::ForwardEvent event;
        if (!value.isObject() || !integration::forward_::EventBatchCodec::decodeEvent(value.toObject(), &event)
            || !event.pointId || !event.bindingId || !event.value) return invalid();
        auto &ids=selectedPoints[event.effectiveConfigRevision];
        if(!ids.contains(*event.pointId))ids.append(*event.pointId);
    }
    QHash<QString, QHash<QString, history::HistoryRecordPolicy>> revisions;
    QVector<history::EventHistorySample> selected;
    quint64 next = checkpoint.nextSequence;
    for (const auto &value : page.events) {
        integration::forward_::ForwardEvent event;
        if (!value.isObject()
            || !integration::forward_::EventBatchCodec::decodeEvent(value.toObject(), &event)
            || event.kind != integration::forward_::ForwardEventKind::PointTransition
            || event.sequence != next || next == std::numeric_limits<quint64>::max())
            return invalid();
        ++next;
        if (!revisions.contains(event.effectiveConfigRevision)) {
            auto policies = m_policies(stream.projectId, event.effectiveConfigRevision, stream.nodeId, selectedPoints.value(event.effectiveConfigRevision));
            if (!policies) return invalid();
            revisions.insert(event.effectiveConfigRevision, std::move(*policies));
        }
        const auto &policies = revisions.constFind(event.effectiveConfigRevision).value();
        const auto policy = policies.constFind(*event.pointId);
        if (policy == policies.cend() || policy->inputSource != history::HistoryInputSource::Events) continue;
        if (!history::validateHistoryRecordPolicy(*policy)) return invalid();
        // Distinct durable source events remain distinct SOE records, even if
        // their values match. Sequence and the target's stable keys make retry idempotent.
        selected.push_back({stream, value.toObject()});
    }
    const auto state = integration::forward_::eventHistoryCheckpoint();
    // A crash after target commit repeats the exact stable event keys. The
    // persisted stream position advances only after that target confirms.
    const auto appended = m_history.appendBatch(selected);
    if (!appended) return Result::failure(appended.error());
    const auto committed = m_checkpoints.commit(checkpoint, next, state);
    if (!committed) return Result::failure(committed.error());
    return Result::success({page.events.size(), selected.size()});
}
}
