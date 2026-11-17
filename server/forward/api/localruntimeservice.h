#pragma once

#include "../runtime/forwardruntimehost.h"
#include "../integration/scada/managedpointsource.h"
#include "localpointjournal.h"
#include <powercomm/forwardwire/LocalRuntimeConnection.h>
#include <powercomm/forwardwire/LocalRuntimeModelTransfer.h>
#include <QTimer>
#include <QElapsedTimer>
#include <optional>

namespace PowerCommForwarder {
class LocalRuntimeService final : public QObject {
public:
    explicit LocalRuntimeService(QObject *parent = nullptr);
    bool listen(const QString &path, QString *error);
    void shutdown();
private:
    void handle(PowerComm::ForwardWire::LocalRuntimeConnection *,const QJsonObject &);
    QString state() const;
    PowerComm::ForwardWire::LocalRuntimeListener m_listener;
    PowerComm::ForwardWire::LocalRuntimeModelTransfer m_transfer;
    std::optional<PowerComm::ForwardWire::LocalRuntimeModelTransfer::Prepared> m_candidate;
    std::unique_ptr<ForwardRuntimeHost> m_runtime;
    QTimer m_transferDeadline;
    QElapsedTimer m_transferElapsed;
    QString m_instanceId, m_activeHash, m_lastError;
    qint64 m_activeGeneration = 0;
    bool m_outputFailure = false;
    Scada::ManagedPointSource m_pointSource;
    LocalPointJournal m_journal;
    LocalPointJournal m_soeJournal;
    quint64 m_soeRejected=0;
    void resetPointStream();
};
}
