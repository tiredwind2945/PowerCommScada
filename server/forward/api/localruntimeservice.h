#pragma once

#include "../runtime/forwardruntimehost.h"
#include "../integration/scada/managedpointsource.h"
#include "localpointjournal.h"
#include "localsoejournal.h"
#include <powercomm/forwardwire/LocalRuntimeConnection.h>
#include <powercomm/forwardwire/LocalRuntimeModelTransfer.h>
#include <QTimer>
#include <QElapsedTimer>
#include <optional>
#include <functional>

namespace PowerCommForwarder {
class LocalRuntimeService final : public QObject {
public:
    explicit LocalRuntimeService(QObject *parent = nullptr);
    // Optional owner is constructed only after a configuration was activated;
    // destroyed before stopping or replacing the one true protocol runtime.
    using ActivationHook=std::function<std::unique_ptr<QObject>(
        PowerComm::App::ProjectRuntime &,qint64,const QByteArray &)>;
    void setActivationHook(ActivationHook hook) { m_activationHook=std::move(hook); }
    using ControlReloadHook=std::function<QString(PowerComm::App::ProjectRuntime &,qint64,
        const QByteArray &,qint64,std::unique_ptr<QObject> &)>;
    void setControlReloadHook(ControlReloadHook hook){m_controlReloadHook=std::move(hook);}
    bool listen(const QString &path, QString *error);
    void shutdown();
private:
    void handle(PowerComm::ForwardWire::LocalRuntimeConnection *,const QJsonObject &);
    QString state() const;
    PowerComm::ForwardWire::LocalRuntimeListener m_listener;
    PowerComm::ForwardWire::LocalRuntimeModelTransfer m_transfer;
    std::optional<PowerComm::ForwardWire::LocalRuntimeModelTransfer::Prepared> m_candidate;
    std::unique_ptr<ForwardRuntimeHost> m_runtime;
    std::unique_ptr<QObject> m_activationOwner;
    ActivationHook m_activationHook;
    ControlReloadHook m_controlReloadHook;
    QTimer m_transferDeadline;
    QElapsedTimer m_transferElapsed;
    QString m_instanceId, m_activeHash, m_lastError;
    qint64 m_activeGeneration = 0;
    qint64 m_appliedControlGeneration = 0;
    QString m_controlApplyCode;
    bool m_outputFailure = false;
    Scada::ManagedPointSource m_pointSource;
    LocalPointJournal m_journal;
    LocalSoeJournal m_soeJournal;
    QHash<QString,QString> m_soeSources, m_soeDestinations;
    QSet<QString> m_soeOnlineSources;
    QHash<QString,QSet<quint64>> m_soeActiveReceivers;
    struct SoeIncident { QString name; QDateTime interruptedAt, resumedAt; };
    QHash<QString,SoeIncident> m_soeSourceIncidents, m_soeReceiverIncidents;
    QString m_soeSourceGap, m_soeReceiverGap;
    QJsonObject soeContinuity() const;
    void attachSoeContinuity(ForwardRuntimeHost *);
    QString statusDetail() const;
    void resetPointStream();
};
}
