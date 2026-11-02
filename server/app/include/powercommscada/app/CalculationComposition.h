#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/CalculationRuntime.h"
namespace powercommscada::app {
CalculationRuntime::Loader createMySqlCalculationLoader(AppConfig::IdentitySettings,
    std::shared_ptr<const ISecretProvider>);
}
