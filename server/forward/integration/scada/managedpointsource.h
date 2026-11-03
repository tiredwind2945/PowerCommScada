#pragma once

#include <powercomm/app/runtime/projectruntime.h>

#include <QHash>
#include <QObject>
#include <QPointer>
#include "pointobservationprojector.h"
#include <powercomm/forwardwire/RuntimePartitionPlan.h>

namespace PowerCommForwarder::Scada {

// Preserves enabled input binding provenance before a managed runtime starts.
// Derived output points are excluded from bindings/latest and wire snapshots.
// observed still delivers all global store events on this object's thread, in
// PointRuntimeStore sequence order, so a journal never sees artificial gaps.
class ManagedPointSource final : public QObject
{
    Q_OBJECT
public:
    explicit ManagedPointSource(QObject *parent = nullptr) : QObject(parent) {}
    ~ManagedPointSource() override;

    bool attach(PowerComm::App::ProjectRuntime *runtime,
                const PowerComm::ForwardWire::RuntimePartitionPlan *publishedPlan = nullptr);
    void detach();
    bool canStream() const noexcept { return m_supported && m_valid; }
    bool needsResubscribe() const noexcept { return m_supported && !m_valid; }
    // Valid only during synchronous invalidated delivery. A local Framework
    // channel invalidation cannot be encoded as an original protocol value;
    // its already captured channel/source fence preserves capture continuity.
    bool isChannelValidityInvalidation() const noexcept { return m_channelValidityInvalidation; }
    quint64 lastStoreSequence() const noexcept { return m_lastStoreSequence; }
    QJsonObject deliveryStatus() const {
        return {{"mode",!m_supported?QStringLiteral("inactive"):(m_storeConnections.isEmpty()?QStringLiteral("framework_subscription"):QStringLiteral("store_owner_notification"))},
            {"storePendingLimit",PowerComm::App::PointRuntimeStore::MaximumPendingEvents},
            {"subscriptionPendingLimit",m_subscriptionId?PowerComm::App::PointRuntimeStore::MaximumPendingSubscriptionEvents:0}};
    }
    const QHash<QString, PowerComm::App::PointBinding> &bindings() const noexcept
    { return m_bindings; }
    const QHash<QString, PowerComm::App::PointStoreEvent> &latest() const noexcept
    { return m_latest; }

signals:
    // Original source observation, before SOE is projected as a current value.
    // Direct owner-thread consumers may enqueue a durable capture before the
    // corresponding current-value journal observes this same Store sequence.
    void rawObserved(const PowerComm::App::PointStoreEvent &event);
    void projectedObserved(const PowerCommForwarder::Scada::ProjectedPointObservation &observation);
    void observed(const PowerComm::App::PointStoreEvent &event);
    void invalidated();

private:
    QPointer<PowerComm::App::PointRuntimeStore> m_store;
    PowerComm::App::PointStoreSubscriptionId m_subscriptionId = 0;
    QVector<QMetaObject::Connection> m_storeConnections;
    quint64 m_attachmentGeneration = 0;
    QHash<QString, PowerComm::App::PointBinding> m_bindings;
    QHash<QString, PowerComm::App::PointStoreEvent> m_latest;
    quint64 m_lastStoreSequence = 0;
    bool m_supported = false;
    bool m_valid = false;
    bool m_channelValidityInvalidation = false;
    bool m_partitioned = false;
};

} // namespace PowerCommForwarder::Scada
