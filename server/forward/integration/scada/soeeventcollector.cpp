#include "soeeventcollector.h"

#include "pointobservationprojector.h"

#include <QDebug>
#include <QRegularExpression>

namespace PowerCommForwarder::Scada {
using namespace PowerComm::App;

SoeEventCollector::~SoeEventCollector() { detach(); }

bool SoeEventCollector::attach(ProjectRuntime *runtime, DurableEventQueue *queue,
    const QString &projectId, const QString &nodeId, const QString &revision,
    bool externallyFed)
{
    detach();
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!runtime || !queue || !id.match(projectId).hasMatch()
        || !id.match(nodeId).hasMatch() || !id.match(revision).hasMatch()) return false;
    m_queue = queue;
    m_projectId = projectId;
    m_nodeId = nodeId;
    m_revision = revision;
    QHash<QString, ChannelDefinition> channels;
    for (const auto &channel : runtime->project().channels)
        channels.insert(channel.id.value, channel);
    for (const auto &binding : runtime->project().bindings) {
        if (!binding.enabled || binding.mode != BindingMode::DataInput) continue;
        const auto channel = channels.constFind(binding.channelId.value);
        if (channel != channels.cend() && !channel->enabled) continue;
        const bool supported = channel != channels.cend()
            && channel->role == ChannelRole::Client
            && ((channel->protocol == ProtocolKind::Iec104
                 && std::holds_alternative<Iec104Address>(binding.address))
                || (channel->protocol == ProtocolKind::Iec61850
                    && std::holds_alternative<Iec61850Address>(binding.address)
                    && std::get<Iec61850Address>(binding.address).access == Iec61850Access::Observe));
        if (!supported) {
            ++m_unsupportedBindings;
            continue;
        }
        m_bindings.insert(binding.id.value, binding);
    }
    m_store = runtime->pointStore();
    m_externallyFed = externallyFed;
    if (externallyFed) return true;
    const auto subscription = m_store->subscribeAll(this,
        [this](PointStoreEventKind, const PointStoreEvent &event) {
            observe(event);
        });
    if (!subscription) { detach(); return false; }
    m_subscription = subscription.value();
    return true;
}

void SoeEventCollector::observe(const PointStoreEvent &event)
{
    if (!m_store || event.current.eventKind != PointEventKind::SequenceOfEvents) return;
    // Mapped outputs retain source provenance, but are not source SOE observations.
    if (event.propagation.hopCount > 0) return;
    const auto binding = m_bindings.constFind(event.propagation.originBindingId.value);
    if (binding == m_bindings.cend()) return;
    QJsonObject projected;
    QString error;
    if (!PointObservationProjector::projectSoe(event, *binding,
            QStringLiteral("pending"), m_revision, 1, &projected, &error)) {
        ++m_rejectedEvents;
        qWarning().noquote() << "SOE capture failed:" << error;
        emit captureFailed(error, QStringLiteral("SOE无法按已发布绑定投影，未持久化"));
        return;
    }
    projected.remove(QStringLiteral("eventId"));
    projected.remove(QStringLiteral("sequence"));
    // Local provenance survives missing q and configuration changes; wire encoders strip it.
    projected.insert(QStringLiteral("_sourceProtocol"),
        std::holds_alternative<Iec61850Address>(binding->address)
            ? QStringLiteral("iec61850") : QStringLiteral("iec104"));
    if (!m_queue || !m_queue->enqueue(m_projectId, m_nodeId, projected)) {
        ++m_rejectedEvents;
        emit captureFailed(QStringLiteral("SOE_ENQUEUE_REJECTED"),
                           QStringLiteral("SOE未进入持久写入队列，请检查队列状态"));
        return;
    }
    ++m_queuedEvents;
}

void SoeEventCollector::detach()
{
    if (m_store && m_subscription) m_store->unsubscribe(m_subscription);
    m_subscription = 0;
    m_externallyFed = false;
    m_store.clear();
    m_queue.clear();
    m_bindings.clear();
    m_unsupportedBindings = 0;
    m_projectId.clear();
    m_nodeId.clear();
    m_revision.clear();
}

QJsonObject SoeEventCollector::status() const
{
    return {{QStringLiteral("attached"), bool(m_subscription) || m_externallyFed},
        {QStringLiteral("externallyFed"), m_externallyFed},
        {QStringLiteral("supportedBindings"), m_bindings.size()},
        {QStringLiteral("unsupportedBindings"), m_unsupportedBindings},
        {QStringLiteral("queuedEvents"), QString::number(m_queuedEvents)},
        {QStringLiteral("rejectedEvents"), QString::number(m_rejectedEvents)},
        {QStringLiteral("effectiveConfigRevision"), m_revision}};
}

} // namespace PowerCommForwarder::Scada
