#pragma once

#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {

struct DefaultAdministratorBootstrapReport
{
    bool created = false;
    QString userId;
    QString projectId;
};

/// 安装引导：默认工程、管理员角色、用户、密码摘要与范围绑定在一个 MySQL
/// 事务内写入；已有 admin 时不修改任何身份或权限数据。
class MySqlDefaultAdministratorBootstrap final
{
public:
    static DbResult<DefaultAdministratorBootstrapReport> ensure(
        const MySqlProbeConfig &config, QStringView databasePassword,
        const identity::StoredPasswordHash &passwordHash);
};

}  // namespace powercommscada::persistence::mysql
