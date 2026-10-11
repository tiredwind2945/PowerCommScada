#pragma once

#include <powercomm/app/runtime/projectruntime.h>

#include <QHash>
#include <QObject>
#include <QPointer>

namespace PowerCommForwarder::Scada {

// Preserves binding provenance before a managed runtime starts. All callbacks
// are delivered on this object's thread, in PointRuntimeStore sequence order.
class ManagedPointSource final : public QObject
{
    Q_OBJECT
public:
    explicit ManagedPointSource(QObject *parent = nullptr) : QObject(parent) {}
    ~ManagedPointSource() override;

    bool attach(PowerComm::App::ProjectRuntime *runtime);
    void detach();
    bool canStream() const noexcept { return m_supported && m_valid; }
    bool needsResubscribe() const noexcept { return m_supported && !m_valid; }
    quint64 lastStoreSequence() const noexcept { return m_lastStoreSequence; }
    const QHash<QString, PowerComm::App::PointBinding> &bindings() const noexcept
    { return m_bindings; }
    const QHash<QString, PowerComm::App::PointStoreEvent> &latest() const noexcept
    { return m_latest; }

signals:
    void observed(const PowerComm::App::PointStoreEvent &event);
    void invalidated();

private:
    QPointer<PowerComm::App::PointRuntimeStore> m_store;
    PowerComm::App::PointStoreSubscriptionId m_subscriptionId = 0;
    QHash<QString, PowerComm::App::PointBinding> m_bindings;
    QHash<QString, PowerComm::App::PointStoreEvent> m_latest;
    quint64 m_lastStoreSequence = 0;
    bool m_supported = false;
    bool m_valid = false;
};

} // namespace PowerCommForwarder::Scada
