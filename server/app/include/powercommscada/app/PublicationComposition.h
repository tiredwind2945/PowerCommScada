#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/project/PublicationPreparationWorker.h"

#include <memory>

namespace powercommscada::app {

std::unique_ptr<project::BoundedPublicationPreparationWorker>
createMySqlPublicationPreparationWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets,
    QString *error = nullptr);

} // namespace powercommscada::app
