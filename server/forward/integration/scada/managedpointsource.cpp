#include "managedpointsource.h"

#include "pointobservationprojector.h"

#include <QSet>

#include <limits>

namespace PowerCommForwarder::Scada {

using namespace PowerComm::App;

ManagedPointSource::~ManagedPointSource()
{
    detach();
}

bool ManagedPointSource::attach(ProjectRuntime *runtime)
{
    detach();
    if (!runtime) return false;
    const ProjectModel &project = runtime->project();
    if (project.points.isEmpty()) return true;
    QSet<QString> pointIds;
    QSet<QString> bindingIds;
    for (const PointDefinition &point : project.points) {
        if (point.id.isEmpty() || pointIds.contains(point.id.value)) return true;
        pointIds.insert(point.id.value);
    }
    QHash<QString, ChannelDefinition> channels;
    for (const ChannelDefinition &channel : project.channels)
        channels.insert(channel.id.value, channel);
    for (const PointBinding &binding : project.bindings) {
        // A managed model may include outgoing bindings and derived points.
        // They are executed by this same runtime, but do not establish another
        // SCADA input identity or belong to the point snapshot/upstream stream.
        if (!binding.enabled || binding.mode == BindingMode::DataOutput) continue;
        if (binding.mode != BindingMode::DataInput
            || !pointIds.contains(binding.pointId.value)
            || bindingIds.contains(binding.id.value)
            || m_bindings.contains(binding.pointId.value)
            || (!std::holds_alternative<Iec104Address>(binding.address)
                && !std::holds_alternative<Iec61850Address>(binding.address))) {
            m_bindings.clear();
            return true;
        }
        const auto channel = channels.constFind(binding.channelId.value);
        if (channel == channels.cend() || !channel->enabled
            || (channel->protocol != ProtocolKind::Iec104
                && channel->protocol != ProtocolKind::Iec61850)
            || channel->role != ChannelRole::Client) {
            m_bindings.clear();
            return true;
        }
        bindingIds.insert(binding.id.value);
        m_bindings.insert(binding.pointId.value, binding);
    }
    // Every enabled input must be supported; output-only definitions and
    // disabled input intent do not count toward the upstream input set.
    if (m_bindings.isEmpty() || m_bindings.size() > 4096) {
        m_bindings.clear();
        return true;
    }
    m_store = runtime->pointStore();
    const auto subscription = m_store->subscribeAll(this,
        [this](PointStoreEventKind, const PointStoreEvent &event) {
            if (!m_valid) return;
            if (m_lastStoreSequence == std::numeric_limits<quint64>::max()
                || event.sequence != m_lastStoreSequence + 1) {
                m_valid = false;
                emit invalidated();
                return;
            }
            m_lastStoreSequence = event.sequence;
            if (event.propagation.hopCount == 0
                && m_bindings.contains(event.current.pointId.value))
                emit rawObserved(event);
            // An SOE also carries the latest point state. Project a copy for the
            // current-value stream; the independent SOE subscriber retains the
            // original event and its durable identity.
            PointStoreEvent current = event;
            if (current.current.eventKind == PointEventKind::SequenceOfEvents)
                current.current.eventKind = PointEventKind::CurrentValue;
            const auto binding = m_bindings.constFind(current.current.pointId.value);
            if (binding != m_bindings.cend()) {
                QJsonObject update;
                if (!PointObservationProjector::projectUpdate(
                        current, *binding, 1, &update)) {
                    // The subscription is still contiguous. Drop the affected
                    // current value and invalidate the wire stream, but keep
                    // observing: a device can recover before TLS reconnects.
                    // Clearing/re-subscribing here would lose that fresh value.
                    m_latest.remove(current.current.pointId.value);
                    emit invalidated();
                    return;
                }
                m_latest.insert(current.current.pointId.value, current);
            }
            // Keep every store event for the journal's global sequence check.
            // The journal advances the store cursor before ignoring points
            // outside m_bindings; only original inputs get a wire sequence.
            emit observed(current);
        });
    if (!subscription) {
        detach();
        return false;
    }
    m_subscriptionId = subscription.value();
    m_lastStoreSequence = m_store->sequence();
    m_supported = true;
    m_valid = true;
    return true;
}

void ManagedPointSource::detach()
{
    if (m_store && m_subscriptionId) m_store->unsubscribe(m_subscriptionId);
    m_subscriptionId = 0;
    m_store.clear();
    m_bindings.clear();
    m_latest.clear();
    m_lastStoreSequence = 0;
    m_supported = false;
    m_valid = false;
}

} // namespace PowerCommForwarder::Scada
