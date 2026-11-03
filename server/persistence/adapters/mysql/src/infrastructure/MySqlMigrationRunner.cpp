#include "../package/InstanceStoragePrivate.h"
#include "MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace powercommscada::persistence::mysql {
namespace {

class RegisteredConnection
{
public:
    explicit RegisteredConnection(QString name)
        : m_name(std::move(name))
    {
    }

    ~RegisteredConnection() { removeMySqlDatabase(m_name); }

private:
    QString m_name;
};

DbError migrationError(const QString &message, const QSqlError &error,
                       QString fallbackCode)
{
    const QString nativeCode = error.nativeErrorCode().trimmed();
    bool ok = false;
    const int number = nativeCode.toInt(&ok);
    DbErrorCode code = DbErrorCode::Internal;
    bool retryable = false;
    if (ok && (number == 1044 || number == 1045 || number == 1142)) {
        code = DbErrorCode::PermissionDenied;
    } else if (ok && (number == 1205 || number == 1213)) {
        code = DbErrorCode::Timeout;
        retryable = true;
    } else if (error.type() == QSqlError::ConnectionError) {
        code = DbErrorCode::Unavailable;
        retryable = true;
    }

    const QString diagnostic =
        nativeCode.isEmpty() ? std::move(fallbackCode)
                             : QStringLiteral("QMYSQL:%1").arg(nativeCode);
    return DbError{code, message, diagnostic, retryable};
}

DbError fixedError(DbErrorCode code, QString message, QString diagnostic,
                   bool retryable = false)
{
    return DbError{code, std::move(message), std::move(diagnostic), retryable};
}

DbResult<void> executeFixed(QSqlDatabase &database, const QString &statement,
                            const QString &message, const QString &diagnostic)
{
    QSqlQuery query(database);
    if (!query.exec(statement))
        return DbResult<void>::failure(
            migrationError(message, query.lastError(), diagnostic));
    return DbResult<void>::success();
}

DbResult<void> ensureJournal(QSqlDatabase &database)
{
    const auto versions = executeFixed(
        database,
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS powercommscada_schema_migrations ("
            "logical_version BIGINT UNSIGNED NOT NULL PRIMARY KEY,"
            "migration_id VARCHAR(160) NOT NULL,"
            "checksum CHAR(64) CHARACTER SET ascii NOT NULL,"
            "phase VARCHAR(16) CHARACTER SET ascii NOT NULL,"
            "applied_at DATETIME(6) NOT NULL,"
            "applied_by VARCHAR(160) NOT NULL,"
            "duration_ms BIGINT UNSIGNED NOT NULL,"
            "recovery_action TEXT NOT NULL"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_ai_ci"),
        QStringLiteral("无法创建 MySQL schema 版本表"),
        QStringLiteral("MYSQL_MIGRATION_VERSION_TABLE_FAILED"));
    if (!versions)
        return versions;

    return executeFixed(
        database,
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS powercommscada_schema_migration_runs ("
            "run_id CHAR(36) CHARACTER SET ascii NOT NULL PRIMARY KEY,"
            "logical_version BIGINT UNSIGNED NOT NULL,"
            "migration_id VARCHAR(160) NOT NULL,"
            "checksum CHAR(64) CHARACTER SET ascii NOT NULL,"
            "started_at DATETIME(6) NOT NULL,"
            "finished_at DATETIME(6) NULL,"
            "started_by VARCHAR(160) NOT NULL,"
            "run_status VARCHAR(16) CHARACTER SET ascii NOT NULL,"
            "failed_step INT UNSIGNED NULL,"
            "diagnostic_code VARCHAR(160) CHARACTER SET ascii NULL,"
            "recovery_action TEXT NOT NULL,"
            "INDEX ix_schema_migration_runs_version(logical_version)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_ai_ci"),
        QStringLiteral("无法创建 MySQL schema 迁移审计表"),
        QStringLiteral("MYSQL_MIGRATION_RUN_TABLE_FAILED"));
}

DbResult<bool> versionJournalExists(QSqlDatabase &database)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM information_schema.tables "
        "WHERE table_schema=DATABASE() "
        "AND table_name='powercommscada_schema_migrations'"));
    if (!query.exec() || !query.next()) {
        return DbResult<bool>::failure(migrationError(
            QStringLiteral("无法检查 MySQL schema 版本表"), query.lastError(),
            QStringLiteral("MYSQL_MIGRATION_VERSION_TABLE_CHECK_FAILED")));
    }
    return DbResult<bool>::success(query.value(0).toInt() == 1);
}

DbResult<void> acquireLock(QSqlDatabase &database, const QString &name, int timeoutSeconds)
{
    QSqlQuery query(database);
    if (!query.prepare(QStringLiteral("SELECT GET_LOCK(?, ?)"))) {
        return DbResult<void>::failure(migrationError(
            QStringLiteral("无法准备 MySQL 迁移锁请求"), query.lastError(),
            QStringLiteral("MYSQL_MIGRATION_LOCK_PREPARE_FAILED")));
    }
    query.addBindValue(name);
    query.addBindValue(timeoutSeconds);
    if (!query.exec() || !query.next()) {
        return DbResult<void>::failure(migrationError(
            QStringLiteral("无法获取 MySQL 迁移锁"), query.lastError(),
            QStringLiteral("MYSQL_MIGRATION_LOCK_QUERY_FAILED")));
    }
    if (query.value(0).toInt() != 1) {
        return DbResult<void>::failure(fixedError(
            DbErrorCode::Timeout, QStringLiteral("等待 MySQL 迁移锁超时"),
            QStringLiteral("MYSQL_MIGRATION_LOCK_TIMEOUT"), true));
    }
    return DbResult<void>::success();
}

void releaseLock(QSqlDatabase &database, const QString &name)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral("SELECT RELEASE_LOCK(?)"));
    query.addBindValue(name);
    query.exec();
}

DbResult<QVector<AppliedMigration>> loadApplied(QSqlDatabase &database)
{
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral(
            "SELECT logical_version, migration_id, checksum "
            "FROM powercommscada_schema_migrations ORDER BY logical_version"))) {
        return DbResult<QVector<AppliedMigration>>::failure(migrationError(
            QStringLiteral("无法读取 MySQL schema 版本"), query.lastError(),
            QStringLiteral("MYSQL_MIGRATION_HISTORY_READ_FAILED")));
    }

    QVector<AppliedMigration> result;
    while (query.next()) {
        result.push_back(AppliedMigration{
            query.value(0).toULongLong(),
            query.value(1).toString(),
            query.value(2).toByteArray(),
        });
    }
    return DbResult<QVector<AppliedMigration>>::success(std::move(result));
}

DbResult<void> beginRun(QSqlDatabase &database, const QString &runId,
                        const MigrationDefinition &migration, const QString &actor)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "INSERT INTO powercommscada_schema_migration_runs "
        "(run_id, logical_version, migration_id, checksum, started_at, started_by, "
        "run_status, recovery_action) VALUES (?, ?, ?, ?, UTC_TIMESTAMP(6), ?, 'RUNNING', ?)"));
    query.addBindValue(runId);
    query.addBindValue(QVariant::fromValue(migration.logicalVersion));
    query.addBindValue(migration.migrationId);
    query.addBindValue(QString::fromLatin1(migration.checksum()));
    query.addBindValue(actor);
    query.addBindValue(migration.recoveryAction);
    if (!query.exec()) {
        return DbResult<void>::failure(migrationError(
            QStringLiteral("无法记录 MySQL 迁移开始状态"), query.lastError(),
            QStringLiteral("MYSQL_MIGRATION_RUN_START_FAILED")));
    }
    return DbResult<void>::success();
}

void markRunFailed(QSqlDatabase &database, const QString &runId, qsizetype failedStep,
                   const QString &diagnostic)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "UPDATE powercommscada_schema_migration_runs "
        "SET finished_at=UTC_TIMESTAMP(6), run_status='FAILED', failed_step=?, "
        "diagnostic_code=? WHERE run_id=?"));
    query.addBindValue(failedStep);
    query.addBindValue(diagnostic);
    query.addBindValue(runId);
    query.exec();
}

DbResult<void> recordVersion(QSqlDatabase &database,
                             const MigrationDefinition &migration,
                             const QString &actor, qint64 durationMs)
{
    QSqlQuery version(database);
    version.prepare(QStringLiteral(
        "INSERT INTO powercommscada_schema_migrations "
        "(logical_version, migration_id, checksum, phase, applied_at, applied_by, "
        "duration_ms, recovery_action) VALUES (?, ?, ?, ?, UTC_TIMESTAMP(6), ?, ?, ?)"));
    version.addBindValue(QVariant::fromValue(migration.logicalVersion));
    version.addBindValue(migration.migrationId);
    version.addBindValue(QString::fromLatin1(migration.checksum()));
    version.addBindValue(migrationPhaseName(migration.phase));
    version.addBindValue(actor);
    version.addBindValue(durationMs);
    version.addBindValue(migration.recoveryAction);
    if (!version.exec()) {
        return DbResult<void>::failure(migrationError(
            QStringLiteral("无法记录已完成的 MySQL schema 版本"), version.lastError(),
            QStringLiteral("MYSQL_MIGRATION_VERSION_WRITE_FAILED")));
    }

    return DbResult<void>::success();
}

DbResult<void> markRunSucceeded(QSqlDatabase &database, const QString &runId)
{
    QSqlQuery run(database);
    run.prepare(QStringLiteral(
        "UPDATE powercommscada_schema_migration_runs "
        "SET finished_at=UTC_TIMESTAMP(6), run_status='SUCCEEDED' WHERE run_id=?"));
    run.addBindValue(runId);
    if (!run.exec()) {
        return DbResult<void>::failure(migrationError(
            QStringLiteral("无法完成 MySQL 迁移审计记录"), run.lastError(),
            QStringLiteral("MYSQL_MIGRATION_RUN_FINISH_FAILED")));
    }
    return DbResult<void>::success();
}

}  // namespace

DbResult<MySqlMigrationReport> MySqlMigrationRunner::apply(
    const MySqlMigrationOptions &options, QStringView password,
    QVector<MigrationDefinition> migrations)
{
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        return DbResult<MySqlMigrationReport>::failure(fixedError(
            DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"),
            QStringLiteral("QMYSQL_DRIVER_MISSING")));
    }
    if (options.connection.host.trimmed().isEmpty() || options.connection.port == 0
        || options.connection.databaseName.trimmed().isEmpty()
        || options.connection.username.trimmed().isEmpty()
        || options.actor.trimmed().isEmpty() || options.lockTimeoutSeconds < 0) {
        return DbResult<MySqlMigrationReport>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("MySQL 迁移参数不完整"),
            QStringLiteral("MYSQL_MIGRATION_CONFIG_INCOMPLETE")));
    }

    const QString connectionName =
        QStringLiteral("powercommscada-migration-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    RegisteredConnection registration(connectionName);
    QSqlDatabase database = registerMySqlDatabase(connectionName);
    database.setHostName(options.connection.host);
    database.setPort(options.connection.port);
    database.setDatabaseName(options.connection.databaseName);
    database.setConnectOptions(options.connection.connectOptions);
    if (!database.open(options.connection.username, password.toString())) {
        return DbResult<MySqlMigrationReport>::failure(migrationError(
            QStringLiteral("无法连接 MySQL 迁移数据库"), database.lastError(),
            QStringLiteral("MYSQL_MIGRATION_CONNECT_FAILED")));
    }

    const QString migrationLock = instanceMigrationLockName(options.connection.databaseName);
    const auto locked = acquireLock(database, migrationLock, options.lockTimeoutSeconds);
    if (!locked)
        return DbResult<MySqlMigrationReport>::failure(locked.error());

    const auto journalExists = versionJournalExists(database);
    if (!journalExists) {
        releaseLock(database, migrationLock);
        return DbResult<MySqlMigrationReport>::failure(journalExists.error());
    }

    QVector<AppliedMigration> appliedMigrations;
    if (journalExists.value()) {
        const auto applied = loadApplied(database);
        if (!applied) {
            releaseLock(database, migrationLock);
            return DbResult<MySqlMigrationReport>::failure(applied.error());
        }
        appliedMigrations = applied.value();
    }
    const auto plan =
        MigrationPlanner::build(std::move(migrations), std::move(appliedMigrations));
    if (!plan) {
        releaseLock(database, migrationLock);
        return DbResult<MySqlMigrationReport>::failure(plan.error());
    }

    for (const MigrationDefinition &migration : plan.value().pending) {
        if (migration.requiresBackup && !options.backupConfirmed) {
            releaseLock(database, migrationLock);
            return DbResult<MySqlMigrationReport>::failure(fixedError(
                DbErrorCode::InvalidData,
                QStringLiteral("待执行迁移要求先完成并核验升级前备份"),
                QStringLiteral("MYSQL_MIGRATION_BACKUP_REQUIRED")));
        }
    }

    // 备份门禁通过后才允许创建或修复迁移基础表，避免以“初始化”为名先做 DDL。
    const auto journal = ensureJournal(database);
    if (!journal) {
        releaseLock(database, migrationLock);
        return DbResult<MySqlMigrationReport>::failure(journal.error());
    }

    MySqlMigrationReport report;
    report.versionBefore = plan.value().currentVersion;
    report.versionAfter = report.versionBefore;
    for (const MigrationDefinition &migration : plan.value().pending) {
        // Version 50 contains non-idempotent ALTER statements. MySQL commits
        // DDL independently; after an interrupted or failed attempt its exact
        // schema state must be inspected before any retry. The prior FK remains
        // in place until the single atomic FK replacement ALTER completes.
        if (migration.logicalVersion == 50) {
            QSqlQuery previous(database);
            previous.prepare(QStringLiteral("SELECT run_id FROM powercommscada_schema_migration_runs WHERE logical_version=? ORDER BY started_at DESC LIMIT 1"));
            previous.addBindValue(migration.logicalVersion);
            if (!previous.exec()) {
                const auto failure = migrationError(QStringLiteral("无法核查迁移恢复状态"), previous.lastError(), QStringLiteral("MYSQL_MIGRATION_RECOVERY_READ_FAILED"));
                releaseLock(database, migrationLock);
                return DbResult<MySqlMigrationReport>::failure(failure);
            }
            if (previous.next()) {
                releaseLock(database, migrationLock);
                return DbResult<MySqlMigrationReport>::failure(fixedError(DbErrorCode::Conflict,
                    QStringLiteral("schema 50 曾中断或失败，请先按迁移记录核验数据库并执行受控恢复"),
                    QStringLiteral("MYSQL_MIGRATION_50_RECOVERY_REQUIRED")));
            }
        }
        const QString runId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto started = beginRun(database, runId, migration, options.actor);
        if (!started) {
            releaseLock(database, migrationLock);
            return DbResult<MySqlMigrationReport>::failure(started.error());
        }

        QElapsedTimer timer;
        timer.start();
        for (qsizetype index = 0; index < migration.statements.size(); ++index) {
            QSqlQuery statement(database);
            if (!statement.exec(migration.statements.at(index))) {
                const DbError error = migrationError(
                    QStringLiteral("MySQL schema 迁移在第 %1 步失败").arg(index + 1),
                    statement.lastError(),
                    QStringLiteral("MYSQL_MIGRATION_STATEMENT_FAILED"));
                markRunFailed(database, runId, index + 1, error.diagnosticCode);
                releaseLock(database, migrationLock);
                return DbResult<MySqlMigrationReport>::failure(error);
            }
        }

        const auto recorded =
            recordVersion(database, migration, options.actor, timer.elapsed());
        if (!recorded) {
            markRunFailed(database, runId, migration.statements.size() + 1,
                          recorded.error().diagnosticCode);
            releaseLock(database, migrationLock);
            return DbResult<MySqlMigrationReport>::failure(recorded.error());
        }
        const auto finished = markRunSucceeded(database, runId);
        if (!finished) {
            // 版本已经落库，绝不把 DDL 当成未执行后自动重放。运行记录保留 RUNNING，
            // 由运维按版本表和恢复说明核验后修复审计状态。
            releaseLock(database, migrationLock);
            return DbResult<MySqlMigrationReport>::failure(finished.error());
        }
        report.versionAfter = migration.logicalVersion;
        ++report.appliedCount;
    }

    releaseLock(database, migrationLock);
    database.close();
    return DbResult<MySqlMigrationReport>::success(std::move(report));
}

}  // namespace powercommscada::persistence::mysql
