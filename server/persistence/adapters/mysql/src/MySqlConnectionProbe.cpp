#include "MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

#include <QSqlDatabase>
#include <QSqlDriver>
#include <QSqlError>
#include <QSqlQuery>
#include <QSysInfo>
#include <QUuid>

namespace powercommscada::persistence::mysql {
namespace {

const QString kDriverName = QStringLiteral("QMYSQL");

class ConnectionRegistration
{
public:
    explicit ConnectionRegistration(QString connectionName)
        : m_connectionName(std::move(connectionName))
    {
    }

    ~ConnectionRegistration() { removeMySqlDatabase(m_connectionName); }

private:
    QString m_connectionName;
};

DbError sqlError(DbErrorCode code, const QString &message, const QSqlError &error,
                 bool retryable)
{
    QString diagnosticCode = error.nativeErrorCode().trimmed();
    if (diagnosticCode.isEmpty())
        diagnosticCode = QStringLiteral("QMYSQL_ERROR_%1").arg(static_cast<int>(error.type()));
    else
        diagnosticCode.prepend(QStringLiteral("QMYSQL:"));

    return DbError{code, message, diagnosticCode, retryable};
}

}  // namespace

bool MySqlConnectionProbe::isDriverAvailable()
{
    return QSqlDatabase::isDriverAvailable(kDriverName);
}

DbResult<MySqlProbeReport> MySqlConnectionProbe::run(const MySqlProbeConfig &config,
                                                     QStringView password)
{
    if (!isDriverAvailable()) {
        return DbResult<MySqlProbeReport>::failure(DbError{
            DbErrorCode::Unavailable,
            QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING"),
            false,
        });
    }
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty()) {
        return DbResult<MySqlProbeReport>::failure(DbError{
            DbErrorCode::InvalidData,
            QStringLiteral("MySQL 连接参数不完整"),
            QStringLiteral("MYSQL_CONFIG_INCOMPLETE"),
            false,
        });
    }

    const QString connectionName =
        QStringLiteral("powercommscada-probe-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    ConnectionRegistration registration(connectionName);
    QSqlDatabase database = registerMySqlDatabase(connectionName);
    database.setHostName(config.host);
    database.setPort(config.port);
    database.setDatabaseName(config.databaseName);
    database.setConnectOptions(config.connectOptions);

    if (!database.open(config.username, password.toString())) {
        return DbResult<MySqlProbeReport>::failure(
            sqlError(DbErrorCode::Unavailable, QStringLiteral("无法连接 MySQL"),
                     database.lastError(), true));
    }

    QSqlQuery query(database);
    if (!query.exec(QStringLiteral(
            "SELECT VERSION(), @@character_set_server, @@collation_server, "
            "@@transaction_isolation"))
        || !query.next()) {
        return DbResult<MySqlProbeReport>::failure(
            sqlError(DbErrorCode::Unavailable, QStringLiteral("无法读取 MySQL 运行信息"),
                     query.lastError(), true));
    }

    MySqlProbeReport report;
    report.runtime.engine = DatabaseEngine::MySql;
    report.runtime.serverVersion = query.value(0).toString();
    report.runtime.compatibilityMode = QStringLiteral("native");
    report.runtime.charset =
        QStringLiteral("%1/%2").arg(query.value(1).toString(), query.value(2).toString());
    report.runtime.driverName = kDriverName;
    report.runtime.driverVersion = QStringLiteral("由 Qt 插件加载；客户端库版本待打包记录");
    report.runtime.qtVersion = QString::fromLatin1(qVersion());
    report.runtime.operatingSystem = QSysInfo::prettyProductName();
    report.runtime.cpuArchitecture = QSysInfo::currentCpuArchitecture();
    report.transactionIsolation = query.value(3).toString();

    const QSqlDriver *driver = database.driver();
    report.capabilities.preparedStatements =
        driver && driver->hasFeature(QSqlDriver::PreparedQueries);
    report.capabilities.transactions = driver && driver->hasFeature(QSqlDriver::Transactions);
    report.capabilities.nativeBatch = driver && driver->hasFeature(QSqlDriver::BatchOperations);
    report.capabilities.largeObjects = driver && driver->hasFeature(QSqlDriver::BLOB);

    // 其余能力必须由后续真实语义测试提升，连接成功不能自动声明支持。
    database.close();
    return DbResult<MySqlProbeReport>::success(std::move(report));
}

}  // namespace powercommscada::persistence::mysql
