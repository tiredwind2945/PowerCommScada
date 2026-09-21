#include "powercommscada/persistence/MigrationPlan.h"

#include <QCryptographicHash>

#include <algorithm>

namespace powercommscada::persistence {
namespace {

void addField(QCryptographicHash &hash, QByteArrayView field)
{
    hash.addData(QByteArray::number(field.size()));
    hash.addData(":", 1);
    hash.addData(field);
    hash.addData("\n", 1);
}

DbError invalidCatalog(QString message, QString code)
{
    return DbError{DbErrorCode::InvalidData, std::move(message), std::move(code), false};
}

DbError catalogConflict(QString message, QString code)
{
    return DbError{DbErrorCode::Conflict, std::move(message), std::move(code), false};
}

}  // namespace

QString migrationPhaseName(MigrationPhase phase)
{
    switch (phase) {
    case MigrationPhase::Expand:
        return QStringLiteral("expand");
    case MigrationPhase::Backfill:
        return QStringLiteral("backfill");
    case MigrationPhase::Validate:
        return QStringLiteral("validate");
    case MigrationPhase::Contract:
        return QStringLiteral("contract");
    }
    return {};
}

QByteArray MigrationDefinition::checksum() const
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    addField(hash, QByteArray::number(logicalVersion));
    addField(hash, migrationId.toUtf8());
    addField(hash, migrationPhaseName(phase).toUtf8());
    addField(hash, requiresBackup ? QByteArrayView("backup-required")
                                  : QByteArrayView("backup-not-required"));
    for (const QString &statement : statements)
        addField(hash, statement.toUtf8());
    addField(hash, recoveryAction.toUtf8());
    return hash.result().toHex();
}

DbResult<MigrationPlan> MigrationPlanner::build(QVector<MigrationDefinition> available,
                                                QVector<AppliedMigration> applied)
{
    std::sort(available.begin(), available.end(), [](const auto &left, const auto &right) {
        return left.logicalVersion < right.logicalVersion;
    });
    std::sort(applied.begin(), applied.end(), [](const auto &left, const auto &right) {
        return left.logicalVersion < right.logicalVersion;
    });

    quint64 expectedVersion = 1;
    for (const MigrationDefinition &migration : available) {
        if (migration.logicalVersion != expectedVersion) {
            return DbResult<MigrationPlan>::failure(invalidCatalog(
                QStringLiteral("迁移目录必须从版本 1 连续递增"),
                QStringLiteral("MIGRATION_CATALOG_VERSION_GAP")));
        }
        if (migration.migrationId.trimmed().isEmpty() || migration.statements.isEmpty()
            || migration.recoveryAction.trimmed().isEmpty()) {
            return DbResult<MigrationPlan>::failure(invalidCatalog(
                QStringLiteral("迁移定义缺少标识、语句或恢复说明"),
                QStringLiteral("MIGRATION_CATALOG_INCOMPLETE")));
        }
        for (const QString &statement : migration.statements) {
            if (statement.trimmed().isEmpty()) {
                return DbResult<MigrationPlan>::failure(invalidCatalog(
                    QStringLiteral("迁移定义包含空语句"),
                    QStringLiteral("MIGRATION_CATALOG_EMPTY_STATEMENT")));
            }
        }
        ++expectedVersion;
    }

    expectedVersion = 1;
    for (const AppliedMigration &migration : applied) {
        if (migration.logicalVersion != expectedVersion) {
            return DbResult<MigrationPlan>::failure(catalogConflict(
                QStringLiteral("数据库迁移记录不是连续前缀"),
                QStringLiteral("MIGRATION_HISTORY_VERSION_GAP")));
        }
        if (migration.logicalVersion > static_cast<quint64>(available.size())) {
            return DbResult<MigrationPlan>::failure(catalogConflict(
                QStringLiteral("数据库 schema 版本高于当前程序可识别版本"),
                QStringLiteral("MIGRATION_DATABASE_AHEAD")));
        }

        const MigrationDefinition &definition =
            available.at(static_cast<qsizetype>(migration.logicalVersion - 1));
        if (migration.migrationId != definition.migrationId
            || migration.checksum.toLower() != definition.checksum()) {
            return DbResult<MigrationPlan>::failure(catalogConflict(
                QStringLiteral("已应用迁移与当前程序摘要不一致"),
                QStringLiteral("MIGRATION_CHECKSUM_MISMATCH")));
        }
        ++expectedVersion;
    }

    MigrationPlan plan;
    plan.currentVersion = static_cast<quint64>(applied.size());
    plan.targetVersion = static_cast<quint64>(available.size());
    plan.pending.reserve(available.size() - applied.size());
    for (qsizetype index = applied.size(); index < available.size(); ++index)
        plan.pending.push_back(available.at(index));
    return DbResult<MigrationPlan>::success(std::move(plan));
}

}  // namespace powercommscada::persistence
