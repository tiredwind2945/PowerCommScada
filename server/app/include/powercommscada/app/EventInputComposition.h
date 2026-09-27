#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/event/IEventInboxRepository.h"

#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::app {

using EventInputPersister = std::function<
    std::optional<event::EventReceipt>(const QByteArray &)>;

/// The returned operation creates, uses and destroys its repositories on the
/// calling ingress worker thread; no connection crosses an async boundary.
EventInputPersister createMySqlEventInputPersister(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets);

} // namespace powercommscada::app
