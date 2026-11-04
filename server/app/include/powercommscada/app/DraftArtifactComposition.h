#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/project/DraftArtifactWorker.h"

#include <memory>
#include <powercomm/forwardwire/RuntimeBundleBudget.h>

namespace powercommscada::app {

std::unique_ptr<project::BoundedDraftArtifactWorker> createMySqlDraftArtifactWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets,
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget = {});

} // namespace powercommscada::app
