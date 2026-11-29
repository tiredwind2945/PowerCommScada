#pragma once

#include "MySqlConnectionParameters.h"

namespace powercommscada::app {

inline persistence::DbError historyConnectionError(MySqlConnectionParameters::Status status)
{
    if (status == MySqlConnectionParameters::Status::SecretUnavailable)
        return {persistence::DbErrorCode::Unavailable,
            QStringLiteral("无法解析历史数据库口令引用"),
            QStringLiteral("HISTORY_SECRET_UNAVAILABLE"), true};
    return {persistence::DbErrorCode::Unavailable,
        QStringLiteral("历史样本需要身份数据库连接"),
        QStringLiteral("HISTORY_DATABASE_UNCONFIGURED"), false};
}

}  // namespace powercommscada::app
