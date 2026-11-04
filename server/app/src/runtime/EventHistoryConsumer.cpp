#include "powercommscada/app/EventHistoryConsumer.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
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
realtime::PointState pointOf(const integration::forward_::ForwardEvent &event)
{
    realtime::PointState point;
    point.pointId = *event.pointId;
    point.bindingId = *event.bindingId;
    point.channelId = event.channelId;
    point.sourceGeneration = event.sourceGeneration;
    point.value = *event.value;
    point.quality = event.quality;
    point.sourceTime = event.sourceTime;
    point.receivedTime = event.receivedTime;
    return point;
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

    QMap<QString, QJsonObject> baseline;
    if (!checkpoint.stateBytes.isEmpty()) {
        if (checkpoint.stateBytes.size() > 8 * 1024 * 1024) return invalid();
        QJsonParseError parseError;
        const auto state = QJsonDocument::fromJson(checkpoint.stateBytes, &parseError).object();
        if (parseError.error != QJsonParseError::NoError || state.size() != 2
            || state.value("schemaVersion") != 1 || !state.value("points").isArray())
            return invalid();
        const auto points = state.value("points").toArray();
        if (points.size() > history::HistoryRecordSelector::MaximumTrackedPoints) return invalid();
        for (const auto &value : points) {
            integration::forward_::ForwardEvent event;
            if (!value.isObject()
                || !integration::forward_::EventBatchCodec::decodeEvent(value.toObject(), &event)
                || !event.pointId || !event.bindingId || !event.value
                || event.sequence == 0 || event.sequence >= checkpoint.nextSequence
                || baseline.contains(*event.pointId)) return invalid();
            baseline.insert(*event.pointId, value.toObject());
        }
    } else if (checkpoint.nextSequence != 1) return invalid();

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
        if (policy == policies.cend() || policy->inputSource != history::HistoryInputSource::Events) {
            baseline.remove(*event.pointId);
            continue;
        }
        if (!history::validateHistoryRecordPolicy(*policy)) return invalid();
        bool record = !baseline.contains(*event.pointId);
        if (!record) {
            integration::forward_::ForwardEvent previous;
            if (!integration::forward_::EventBatchCodec::decodeEvent(baseline.value(*event.pointId), &previous))
                return invalid();
            record = previous.effectiveConfigRevision != event.effectiveConfigRevision
                || previous.bindingId != event.bindingId || previous.channelId != event.channelId
                || history::historyRecordRequired(pointOf(previous), pointOf(event), *policy);
        }
        if (record) {
            baseline.insert(*event.pointId, value.toObject());
            selected.push_back({stream, value.toObject()});
        }
        if (baseline.size() > history::HistoryRecordSelector::MaximumTrackedPoints) return invalid();
    }
    QJsonArray points;
    for (auto it = baseline.cbegin(); it != baseline.cend(); ++it) points.append(it.value());
    const auto state = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"points", points}})
        .toJson(QJsonDocument::Compact);
    if (state.size() > 8 * 1024 * 1024) return invalid();
    // A crash after target commit repeats the exact stable event keys. The
    // persisted selection baseline advances only after that target confirms.
    const auto appended = m_history.appendBatch(selected);
    if (!appended) return Result::failure(appended.error());
    const auto committed = m_checkpoints.commit(checkpoint, next, state);
    if (!committed) return Result::failure(committed.error());
    return Result::success({page.events.size(), selected.size()});
}
}
