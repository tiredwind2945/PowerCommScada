#pragma once

#include "powercommscada/persistence/MigrationPlan.h"

namespace powercommscada::persistence::mysql {

DbResult<QVector<MigrationDefinition>> loadMySqlMigrations();

}  // namespace powercommscada::persistence::mysql
