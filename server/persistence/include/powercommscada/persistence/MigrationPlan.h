#pragma once

#include "powercommscada/persistence/DbContracts.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace powercommscada::persistence {

enum class MigrationPhase
{
    Expand,
    Backfill,
    Validate,
    Contract,
};

/// SQL 由各数据库目录提供；statement 按给定顺序执行，不在运行时拆分 SQL 文件。
struct MigrationDefinition
{
    quint64 logicalVersion = 0;
    QString migrationId;
    MigrationPhase phase = MigrationPhase::Expand;
    QStringList statements;
    QString recoveryAction;
    bool requiresBackup = true;

    QByteArray checksum() const;
};

/// 仅表示已经成功完成并写入版本表的迁移。
struct AppliedMigration
{
    quint64 logicalVersion = 0;
    QString migrationId;
    QByteArray checksum;
};

struct MigrationPlan
{
    quint64 currentVersion = 0;
    quint64 targetVersion = 0;
    QVector<MigrationDefinition> pending;
};

class MigrationPlanner
{
public:
    /// 拒绝版本缺口、重复版本、数据库超前以及已应用脚本摘要变化。
    static DbResult<MigrationPlan> build(QVector<MigrationDefinition> available,
                                         QVector<AppliedMigration> applied);
};

QString migrationPhaseName(MigrationPhase phase);

}  // namespace powercommscada::persistence
