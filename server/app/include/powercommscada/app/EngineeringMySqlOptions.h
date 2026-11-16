#pragma once

#include "powercommscada/app/AppConfig.h"

namespace powercommscada::app {

// The engineering repository can write a very large setup in a single query.
// Preserve explicitly configured options exactly; do not modify the options
// used by identity or any other database connection.
inline QString engineeringMySqlConnectOptions(
    const AppConfig::IdentitySettings::MySqlSettings &mysql)
{
    // Preserve legacy programmatic custom options even when the setter was not
    // used. Call setConnectOptions() when explicitly setting the default value.
    if (mysql.connectOptionsExplicit
        || mysql.connectOptions != AppConfig::IdentitySettings::MySqlSettings{}.connectOptions)
        return mysql.connectOptions;
    return QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60");
}

} // namespace powercommscada::app
