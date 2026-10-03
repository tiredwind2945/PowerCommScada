#pragma once

#include "powercommscada/event/IEventInboxRepository.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"

#include <QHash>
#include <functional>
#include <optional>

namespace powercommscada::app {

/// Runs after authenticated TLS session validation, in the ingress worker.
/// Validates event ownership against its original published revision before
/// handing the entire unchanged batch to the transactional inbox repository.
class ForwardEventInputService final
{
public:
    using PublishedBindings = QHash<QString, integration::forward_::PublishedInputBinding>;
    using BindingsLoader = std::function<std::optional<PublishedBindings>(
        QStringView projectId, QStringView revisionId, QStringView nodeId)>;

    ForwardEventInputService(event::IEventInboxRepository &inbox,
                             BindingsLoader bindings);
    std::optional<event::EventReceipt> persist(const QByteArray &payload);

private:
    event::IEventInboxRepository &m_inbox;
    BindingsLoader m_bindings;
};

} // namespace powercommscada::app
