#pragma once

#include "powercommscada/persistence/MigrationPlan.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {

struct MySqlMigrationOptions
{
    MySqlProbeConfig connection;
    QString actor;
    int lockTimeoutSeconds = 10;
    /// 由上层在完成并核验升级前备份后设置；迁移器不会自行伪造备份成功。
    bool backupConfirmed = false;
};

struct MySqlMigrationReport
{
    quint64 versionBefore = 0;
    quint64 versionAfter = 0;
    qsizetype appliedCount = 0;
};

/// MySQL 专用迁移执行器。DDL 不包装成虚假的可回滚事务；每步结果写入审计表。
class MySqlMigrationRunner
{
public:
    static DbResult<MySqlMigrationReport> apply(
        const MySqlMigrationOptions &options, QStringView password,
        QVector<MigrationDefinition> migrations);
};

}  // namespace powercommscada::persistence::mysql
