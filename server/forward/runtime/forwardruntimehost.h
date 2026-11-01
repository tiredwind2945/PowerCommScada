#pragma once

#include <powercomm/app/powercommapp.h>
#include "forwardreplay.h"
#include "ev8000pointendpoint.h"
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QSet>

namespace PowerCommForwarder {

// The local bootstrap owns one App runtime. Managed configuration and durable
// version switching will enter through a separate application service.
class ForwardRuntimeHost final
{
public:
    PowerComm::App::AppStatus load(
        const QByteArray &projectJson,
        std::shared_ptr<PowerComm::App::EndpointFactory> factory = {},
        bool validationOnly = false);
    void setForwardQueue(std::shared_ptr<DurableForwardQueue> queue) { m_queue = std::move(queue); }
    QJsonObject forwardQueueStatus() const;
    QJsonArray runtimeStatistics();
    DurableForwardQueue::Protection forwardQueueProtection() const;
    static bool externalInputsAvailable();
    QJsonObject acceptDerivedInput(const QJsonObject &input);
    void invalidateDerivedInputs(bool resetSession=false);
    PowerComm::App::AppStatus start();
    PowerComm::App::AppStatus stop();
    PowerComm::App::ProjectRuntime &runtime() noexcept { return m_runtime; }
    const PowerComm::App::ProjectRuntime &runtime() const noexcept { return m_runtime; }

private:
    std::shared_ptr<QTemporaryDir> m_resourceDirectory;
    PowerComm::App::ProjectRuntime m_runtime;
    std::shared_ptr<DurableForwardQueue> m_queue;
    std::unique_ptr<ForwardReplay> m_replay;
    bool m_validationOnly = false;
    QHash<QString,std::shared_ptr<Ev8000SendStatistics>> m_sendStatistics;
    struct DerivedLease {
        QString pointId, definitionSha256, executionId;
        quint64 generation=0, sequence=0;
        qint64 expiresAt=-1;
        bool open=false;
        QSet<QString> usedExecutions;
    };
    QHash<QString,DerivedLease> m_derivedLeases;
    QElapsedTimer m_derivedClock;
};

} // namespace PowerCommForwarder
