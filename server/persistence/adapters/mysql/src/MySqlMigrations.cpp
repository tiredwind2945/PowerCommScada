#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QFile>
#include <QResource>

void initializePowerCommScadaMySqlMigrationResources()
{
    Q_INIT_RESOURCE(powercommscada_mysql_migrations);
}

namespace powercommscada::persistence::mysql {

DbResult<QVector<MigrationDefinition>> loadMySqlMigrations()
{
    initializePowerCommScadaMySqlMigrationResources();
    QFile projectMigration(
        QStringLiteral(":/powercommscada/migrations/mysql/0001_project.sql"));
    if (!projectMigration.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return DbResult<QVector<MigrationDefinition>>::failure(DbError{
            DbErrorCode::Internal,
            QStringLiteral("无法读取内置 MySQL 迁移 0001_project.sql"),
            QStringLiteral("MYSQL_MIGRATION_RESOURCE_MISSING"),
            false,
        });
    }

    const QString statement = QString::fromUtf8(projectMigration.readAll()).trimmed();
    if (statement.isEmpty()) {
        return DbResult<QVector<MigrationDefinition>>::failure(DbError{
            DbErrorCode::Internal,
            QStringLiteral("内置 MySQL 迁移内容为空"),
            QStringLiteral("MYSQL_MIGRATION_RESOURCE_EMPTY"),
            false,
        });
    }

    QVector<MigrationDefinition> migrations;
    migrations.push_back(MigrationDefinition{
        1,
        QStringLiteral("0001-project-metadata"),
        MigrationPhase::Expand,
        {statement},
        QStringLiteral("保留已创建的 projects 表，核对结构后重试；若确认从未写入业务数据，可人工删除空表"),
        true,
    });
    return DbResult<QVector<MigrationDefinition>>::success(std::move(migrations));
}

}  // namespace powercommscada::persistence::mysql
