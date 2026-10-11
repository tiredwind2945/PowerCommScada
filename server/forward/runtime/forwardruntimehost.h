#pragma once

#include <powercomm/app/powercommapp.h>
#include "forwardreplay.h"
#include <QTemporaryDir>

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
    DurableForwardQueue::Protection forwardQueueProtection() const;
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
};

} // namespace PowerCommForwarder
