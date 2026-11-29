#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"

namespace powercommscada::app {

persistence::DbResult<std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository>>
connectHistoryRepository(const AppConfig::IdentitySettings &settings, QStringView password);

}  // namespace powercommscada::app
