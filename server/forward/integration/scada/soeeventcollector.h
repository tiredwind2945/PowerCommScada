#pragma once

#include "../../infrastructure/durableeventqueue.h"

#include <powercomm/app/runtime/projectruntime.h>

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>

namespace PowerCommForwarder::Scada {

// Independently observes supported SOE bindings; current-value resynchronization
// and SCADA availability never unsubscribe the durable event collector.
class SoeEventCollector final : public QObject
{
    Q_OBJECT
public:
    explicit SoeEventCollector(QObject *parent = nullptr) : QObject(parent) {}
    ~SoeEventCollector() override;
    bool attach(PowerComm::App::ProjectRuntime *runtime, DurableEventQueue *queue,
                const QString &projectId, const QString &nodeId,
                const QString &effectiveConfigRevision, bool externallyFed = false);
    // External mode shares ManagedPointSource's ordered owner callback. It
    // never installs a second Store subscription or captures mapped outputs.
    void observe(const PowerComm::App::PointStoreEvent &event);
    void detach();
    QJsonObject status() const;

signals:
    void captureFailed(const QString &code, const QString &message);

private:
    QPointer<PowerComm::App::PointRuntimeStore> m_store;
    QPointer<DurableEventQueue> m_queue;
    PowerComm::App::PointStoreSubscriptionId m_subscription = 0;
    QHash<QString, PowerComm::App::PointBinding> m_bindings;
    QString m_projectId;
    QString m_nodeId;
    QString m_revision;
    int m_unsupportedBindings = 0;
    quint64 m_queuedEvents = 0;
    quint64 m_rejectedEvents = 0;
    bool m_externallyFed = false;
};

} // namespace PowerCommForwarder::Scada
