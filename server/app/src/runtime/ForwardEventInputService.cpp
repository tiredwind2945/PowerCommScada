#include "powercommscada/app/ForwardEventInputService.h"

#include "powercommscada/integration/forward/EventBatch.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <utility>
#include <QSet>

namespace powercommscada::app {

ForwardEventInputService::ForwardEventInputService(
    event::IEventInboxRepository &inbox, BindingsLoader bindings)
    : m_inbox(inbox), m_bindings([bindings=std::move(bindings)](QStringView p,QStringView r,QStringView n,const QStringList &) {
        return bindings?bindings(p,r,n):std::nullopt;
    })
{
}

ForwardEventInputService::ForwardEventInputService(event::IEventInboxRepository &inbox, SelectedBindingsLoader bindings)
    : m_inbox(inbox),m_bindings(std::move(bindings)) {}

std::optional<event::EventReceipt> ForwardEventInputService::persist(
    const QByteArray &payload)
{
    integration::forward_::EventBatch batch;
    if (!m_bindings || !integration::forward_::EventBatchCodec::decode(payload, &batch))
        return std::nullopt;

    QHash<QString, QSet<QString>> selected;
    for(const auto &event:batch.events) {
        if(!event.pointId)return std::nullopt;
        selected[event.effectiveConfigRevision].insert(*event.pointId);
    }
    QHash<QString, PublishedBindings> revisions;
    for (const auto &event : batch.events) {
        if (event.kind != integration::forward_::ForwardEventKind::PointTransition
            || !event.pointId || !event.bindingId || !event.value)
            return std::nullopt;
        if (!revisions.contains(event.effectiveConfigRevision)) {
            auto bindings = m_bindings(batch.projectId,
                event.effectiveConfigRevision, batch.nodeId, selected.value(event.effectiveConfigRevision).values());
            if (!bindings) return std::nullopt;
            revisions.insert(event.effectiveConfigRevision, std::move(*bindings));
        }
        const auto &bindings = revisions.constFind(event.effectiveConfigRevision).value();
        const auto binding = bindings.constFind(*event.pointId);
        if (binding == bindings.cend() || binding->bindingId != *event.bindingId
            || binding->channelId != event.channelId)
            return std::nullopt;
        if (event.quality.raw && event.quality.raw->protocol != binding->sourceProtocol)
            return std::nullopt;
        if (binding->sourceProtocol=="iec61850") {
            if ((event.quality.raw && event.quality.raw->bits>8191)
                || (!event.quality.raw && event.quality.validity==realtime::Validity::Good))
                return std::nullopt;
            const bool typed=(binding->valueKind=="doublePoint" && std::holds_alternative<realtime::DoublePointState>(*event.value))
                || (binding->valueKind=="singlePoint" && std::holds_alternative<bool>(*event.value))
                || (binding->valueKind=="int64" && std::holds_alternative<qint64>(*event.value))
                || (binding->valueKind=="float64" && std::holds_alternative<double>(*event.value));
            if (!typed) return std::nullopt;
            continue;
        }
        if (binding->sourceProtocol!="iec104") return std::nullopt;
        const int type = binding->typeId;
        const bool typed = ((type == 1 || type == 30)
                && std::holds_alternative<bool>(*event.value))
            || ((type == 3 || type == 31)
                && std::holds_alternative<realtime::DoublePointState>(*event.value))
            || ((type == 11 || type == 35)
                && std::holds_alternative<qint64>(*event.value))
            || ((type == 9 || type == 13 || type == 34 || type == 36)
                && std::holds_alternative<double>(*event.value));
        if (!typed) return std::nullopt;
    }

    // Preserve original quality, timestamps, identity and origin. Persistence
    // does not imply that any alarm/history/notification consumer has run.
    const auto receipt = m_inbox.persist({batch.projectId, batch.nodeId, batch.streamId,
        QJsonDocument::fromJson(payload).object().value(QStringLiteral("events")).toArray()});
    return receipt ? std::optional{receipt.value()} : std::nullopt;
}

} // namespace powercommscada::app
