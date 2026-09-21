#pragma once

#include "powercommscada/persistence/DbContracts.h"

namespace powercommscada::persistence::mysql {

struct MySqlProbeConfig
{
    QString host = QStringLiteral("127.0.0.1");
    quint16 port = 3306;
    QString databaseName;
    QString username;
    QString connectOptions = QStringLiteral(
        "MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5");
};

struct MySqlProbeReport
{
    DbRuntimeIdentity runtime;
    DbCapabilities capabilities;
    QString transactionIsolation;
};

/// 只读连接探针：验证 QMYSQL 加载、登录和基础元数据，不建表、不迁移、不修改数据。
class MySqlConnectionProbe
{
public:
    static bool isDriverAvailable();
    static DbResult<MySqlProbeReport> run(const MySqlProbeConfig &config,
                                         QStringView password);
};

}  // namespace powercommscada::persistence::mysql
