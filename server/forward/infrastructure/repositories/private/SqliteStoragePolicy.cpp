#include "SqliteStoragePolicy.h"

#include <QFileInfo>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QHash>
#include <QSqlQuery>
#include <QStorageInfo>
#include <QVariant>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <limits>

namespace PowerCommForwarder {
namespace {
using Result = StoragePolicy::Result;
constexpr qint64 MinimumFreeBytes = 64 * 1024 * 1024;
struct Field { const char *name; int value, minimum, maximum; };
const Field Fields[] = {
    {"revisionCount", 20, 2, 1000},
    {"operationsDays", 30, 1, 3650}, {"operationsCount", 2000, 1, 100000},
    {"auditDays", 90, 1, 3650}, {"auditCount", 10000, 1, 1000000},
    {"importHistoryDays", 90, 1, 3650}, {"importHistoryCount", 2000, 1, 100000},
    {"logsDays", 7, 1, 3650}, {"logsCount", 2000, 1, 2000},
    {"autoMaintenanceIntervalMinutes", 60, 5, 1440},
    {"autoMaintenanceBatchRows", 200, 10, 1000},
    {"lowSpaceWarningMiB", 256, 64, 8192},
};
const QString Terminal = "COALESCE(state,'') IN ('succeeded','failed','cancelled')";
QString timestamp(const QDateTime &at) { return at.toUTC().toString(Qt::ISODateWithMs); }
Result rejected(int status, const QString &code, const QString &message) { return {status, code, message, {}}; }
Result unavailable() { return rejected(503, "STORAGE_UNAVAILABLE", "存储维护数据不可用；请检查数据库和磁盘。"); }
bool execute(QSqlDatabase db, const QString &sql) { QSqlQuery q(db); return q.exec(sql); }
QJsonValue nullable(const QString &value) { return value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(value); }
struct Column { const char *name; const char *type; bool notNull; int primaryKey = 0; };
bool columns(QSqlDatabase db, const QString &table, std::initializer_list<Column> required) {
    QSqlQuery kind(db); kind.prepare("SELECT type FROM sqlite_master WHERE name=?"); kind.addBindValue(table);
    if (!kind.exec() || !kind.next() || kind.value(0) != "table") return false;
    QSqlQuery q(db);
    if (!q.exec("PRAGMA table_info(" + table + ")")) return false;
    QHash<QString, QList<QVariant>> present;
    while (q.next()) present.insert(q.value(1).toString(), {q.value(2), q.value(3), q.value(5)});
    // INTEGER PRIMARY KEY and TEXT PRIMARY KEY report notnull=0 in historical v1.
    for (const auto &column : required) {
        const auto actual = present.value(column.name);
        if (actual.size() != 3 || actual.at(0).toString().trimmed().toUpper() != column.type
            || actual.at(1).toBool() != column.notNull || actual.at(2).toInt() != column.primaryKey) return false;
    }
    return true;
}
bool coreSchema(QSqlDatabase db) {
    return columns(db, "metadata", {{"key", "TEXT", false, 1}, {"value", "TEXT", true}})
        && columns(db, "revisions", {{"id", "INTEGER", false, 1}, {"project", "BLOB", true},
            {"sha256", "TEXT", true}, {"status", "TEXT", true}, {"created_at", "TEXT", true}})
        && columns(db, "operations", {{"id", "TEXT", false, 1}, {"revision", "TEXT", true},
            {"state", "TEXT", true}, {"error", "TEXT", true}, {"created_at", "TEXT", true}})
        && columns(db, "audit", {{"id", "INTEGER", false, 1}, {"time", "TEXT", true},
            {"action", "TEXT", true}, {"resource", "TEXT", true}, {"result", "TEXT", true}, {"trace_id", "TEXT", true}})
        && columns(db, "runtime_logs", {{"id", "INTEGER", false, 1}, {"time", "TEXT", true},
            {"level", "TEXT", true}, {"resource", "TEXT", true}, {"message", "TEXT", true}});
}
bool historySchema(QSqlDatabase db) {
    return columns(db, "import_history", {{"id", "INTEGER", false, 1}, {"job_id", "TEXT", true},
        {"revision", "INTEGER", true}, {"provenance", "BLOB", true}, {"created_at", "TEXT", true}});
}
bool policySchema(QSqlDatabase db) {
    return columns(db, "storage_policy", {{"id", "INTEGER", false, 1}, {"revision", "INTEGER", true},
        {"policy", "BLOB", true}, {"updated_at", "TEXT", true}, {"last_maintenance", "BLOB", false}});
}
struct State { QJsonObject policy; QString revision, updatedAt; QJsonValue lastMaintenance; };
bool validateLegacy(const QJsonObject &policy) {
    if (policy.size() != 9) return false;
    for (int i = 0; i < 9; ++i) {
        const auto &field = Fields[i]; const auto value = policy.value(field.name); const auto number = value.toDouble(-1);
        if (!value.isDouble() || number < field.minimum || number > field.maximum || number != std::floor(number)) return false;
    }
    return true;
}
bool state(QSqlDatabase db, State *result, bool legacy = false) {
    QSqlQuery q(db);
    if (!q.exec("SELECT CAST(revision AS TEXT),policy,updated_at,last_maintenance FROM storage_policy WHERE id=1") || !q.next()) return false;
    result->revision = q.value(0).toString();
    bool numberOk = false;
    if (result->revision.toLongLong(&numberOk) < 1 || !numberOk) return false;
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(q.value(1).toByteArray(), &parse);
    QString error;
    if (parse.error != QJsonParseError::NoError || !document.isObject()
        || !(legacy ? validateLegacy(document.object()) : StoragePolicy::validate(document.object(), &error))) return false;
    result->policy = document.object(); result->updatedAt = q.value(2).toString();
    if (!QDateTime::fromString(result->updatedAt, Qt::ISODateWithMs).isValid()) return false;
    result->lastMaintenance = QJsonValue(QJsonValue::Null);
    if (!q.value(3).isNull()) {
        const auto last = QJsonDocument::fromJson(q.value(3).toByteArray(), &parse);
        if (parse.error != QJsonParseError::NoError || !last.isObject()) return false;
        result->lastMaintenance = last.object();
    }
    return true;
}
bool draft(QSqlDatabase db, QString *value) {
    QSqlQuery q(db); q.prepare("SELECT value FROM metadata WHERE key='draft'");
    if (!q.exec() || !q.next()) return false;
    *value = q.value(0).toString(); return true;
}
Result compare(QSqlDatabase db, const State &current, const QString &expectedDraft, const QString &expectedPolicy) {
    QString revision;
    if (!draft(db, &revision)) return unavailable();
    if (expectedDraft.isEmpty() || revision != expectedDraft)
        return rejected(409, "REVISION_CONFLICT", "工程草稿已变化，请重新读取存储预览。");
    if (expectedPolicy.isEmpty() || current.revision != expectedPolicy)
        return rejected(409, "POLICY_REVISION_CONFLICT", "存储策略已变化，请重新读取策略和维护预览。");
    return {};
}
struct Removal { QString key, table, where; QVariantList values; };
Removal bounded(const QString &key, const QString &table, const QString &timeColumn,
                int days, int count, const QDateTime &at, bool operations = false) {
    const QString eligible = operations ? Terminal : "1=1";
    const QString order = operations ? "created_at DESC,id DESC" : "id DESC";
    return {key, table, eligible + " AND (COALESCE(julianday(" + timeColumn + ")<julianday(?),0) OR id NOT IN (SELECT id FROM "
        + table + " WHERE " + eligible + " ORDER BY " + order + " LIMIT ?))", {timestamp(at.addDays(-days)), count}};
}
bool protectedRevisionSql(const QStringList &ids, QString *sql) {
    if (ids.size() > 10000) return false;
    QStringList canonical;
    for (const auto &id : ids) {
        bool ok = false; const auto number = id.toLongLong(&ok);
        if (!ok || number < 1 || QString::number(number) != id) return false;
        canonical.append(id);
    }
    canonical.removeDuplicates();
    *sql = canonical.isEmpty() ? "0" : canonical.join(',');
    return true;
}
QList<Removal> removals(const QJsonObject &policy, const QDateTime &at, const QString &extraIds) {
    QList<Removal> rows{
        bounded("operations", "operations", "created_at", policy.value("operationsDays").toInt(), policy.value("operationsCount").toInt(), at, true),
        bounded("importHistory", "import_history", "created_at", policy.value("importHistoryDays").toInt(), policy.value("importHistoryCount").toInt(), at),
        bounded("audit", "audit", "time", policy.value("auditDays").toInt(), policy.value("auditCount").toInt(), at),
        bounded("logs", "runtime_logs", "time", policy.value("logsDays").toInt(), policy.value("logsCount").toInt(), at),
    };
    const Removal history = rows.at(1);
    // Provenance still within its retention window keeps its referenced revision.
    const QString protectedIds = "SELECT value FROM metadata WHERE key IN ('draft','active','previous','validated') AND value<>'' "
        "UNION SELECT revision FROM operations WHERE NOT (" + Terminal + ") "
        "UNION SELECT revision FROM import_history WHERE NOT (" + history.where + ")";
    rows.append({"revisions", "revisions", "id NOT IN (SELECT id FROM revisions ORDER BY id DESC LIMIT ?) AND id NOT IN ("
        + protectedIds + ") AND id NOT IN (" + extraIds + ")", {policy.value("revisionCount").toInt(), history.values.at(0), history.values.at(1)}});
    return rows;
}
bool queryCount(QSqlDatabase db, const QString &table, const QString &where, const QVariantList &values, qint64 *number) {
    QSqlQuery q(db); q.prepare("SELECT COUNT(*) FROM " + table + " WHERE " + where);
    for (const auto &value : values) q.addBindValue(value);
    if (!q.exec() || !q.next()) return false;
    *number = q.value(0).toLongLong(); return true;
}
bool preview(QSqlDatabase db, const QJsonObject &policy, const QDateTime &at, const QString &extraIds, QJsonObject *counts, QJsonObject *result) {
    const auto plan = removals(policy, at, extraIds);
    QJsonObject remove;
    for (const auto &item : plan) {
        qint64 total = 0, eligible = 0;
        if (!queryCount(db, item.table, "1=1", {}, &total) || !queryCount(db, item.table, item.where, item.values, &eligible)) return false;
        counts->insert(item.key, total); remove.insert(item.key, eligible);
    }
    qint64 nonterminal = 0, retainedHistory = 0, protectedCount = 0;
    const auto history = plan.at(1);
    if (!queryCount(db, "operations", "NOT (" + Terminal + ")", {}, &nonterminal)
        || !queryCount(db, "import_history", "NOT (" + history.where + ")", history.values, &retainedHistory)) return false;
    QSqlQuery protectedQuery(db);
    protectedQuery.prepare("SELECT COUNT(*) FROM revisions WHERE id IN (SELECT value FROM metadata WHERE key IN ('draft','active','previous','validated') AND value<>'' "
        "UNION SELECT revision FROM operations WHERE NOT (" + Terminal + ") UNION SELECT revision FROM import_history WHERE NOT (" + history.where + ")) OR id IN (" + extraIds + ")");
    for (const auto &value : history.values) protectedQuery.addBindValue(value);
    if (!protectedQuery.exec() || !protectedQuery.next()) return false;
    protectedCount = protectedQuery.value(0).toLongLong();
    qint64 queueSourceCount = 0;
    if (!queryCount(db, "revisions", "id IN (" + extraIds + ")", {}, &queueSourceCount)) return false;
    QJsonObject references{{"nonterminalOperations", nonterminal}, {"retainedImportHistory", retainedHistory},
        {"queueSourceRevisionCount", queueSourceCount}};
    for (const auto &key : {"draft", "active", "previous", "validated"}) {
        QSqlQuery q(db); q.prepare("SELECT value FROM metadata WHERE key=?"); q.addBindValue(key);
        if (!q.exec()) return false;
        references.insert(key, nullable(q.next() ? q.value(0).toString() : QString{}));
    }
    *result = {{"asOf", timestamp(at)}, {"delete", remove}, {"protectedRevisionCount", protectedCount},
               {"protectedRevisions", references}, {"nonterminalOperations", nonterminal}};
    return true;
}
bool pragma(QSqlDatabase db, const QString &name, qint64 *value) {
    QSqlQuery q(db); if (!q.exec("PRAGMA " + name) || !q.next()) return false;
    *value = q.value(0).toLongLong(); return true;
}
QJsonObject fileUsage(const QString &directory, const QString &name) {
    const QString path = QDir(directory).filePath(name);
    return {{"file", name}, {"databaseBytes", QString::number(QFileInfo(path).size())},
            {"walBytes", QString::number(QFileInfo(path + "-wal").size())}, {"shmBytes", QString::number(QFileInfo(path + "-shm").size())}};
}
bool diagnostics(QSqlDatabase db, const QString &directory, const QStringList &queueFiles, const QJsonObject &policy, QJsonObject *result) {
    qint64 size = 0, pages = 0, free = 0, maximum = 0;
    if (!pragma(db, "page_size", &size) || !pragma(db, "page_count", &pages) || !pragma(db, "freelist_count", &free)
        || !pragma(db, "max_page_count", &maximum)) return false;
    QJsonObject database = fileUsage(directory, "forwarder.db");
    database.insert("pageSizeBytes", QString::number(size)); database.insert("pageCount", QString::number(pages));
    database.insert("freePages", QString::number(free)); database.insert("maximumPages", QString::number(maximum));
    database.insert("maximumDatabaseBytes", QString::number(maximum * size));
    QJsonArray queues;
    auto names = queueFiles; names.removeDuplicates(); names.sort();
    for (const auto &name : names)
        if (!name.isEmpty() && QFileInfo(name).fileName() == name && !name.contains('\\') && !QFileInfo(QDir(directory).filePath(name)).isSymLink())
            queues.append(fileUsage(directory, name));
    QStorageInfo disk(directory);
    const bool available = disk.isValid() && disk.isReady() && disk.bytesAvailable() >= 0;
    const qint64 warning = qint64(policy.value("lowSpaceWarningMiB").toInt()) * 1024 * 1024;
    *result = {{"availableDiskBytes", available ? QJsonValue(QString::number(disk.bytesAvailable())) : QJsonValue(QJsonValue::Null)},
               {"lowDiskSpace", available && disk.bytesAvailable() < MinimumFreeBytes}, {"minimumFreeBytes", QString::number(MinimumFreeBytes)},
               {"warningDiskSpace", available && disk.bytesAvailable() < warning}, {"warningFreeBytes", QString::number(warning)},
               {"database", database}, {"queues", queues}, {"queuesExcludedFromMaintenance", true}};
    return true;
}
bool audit(QSqlDatabase db, const QString &action, const QString &trace, const QDateTime &at) {
    QSqlQuery q(db); q.prepare("INSERT INTO audit(time,action,resource,result,trace_id) VALUES(?,?,'storage','succeeded',?)");
    q.addBindValue(timestamp(at)); q.addBindValue(action); q.addBindValue(trace); return q.exec();
}
Result maintenance(QSqlDatabase db, const QString &expectedDraft, const QString &expectedPolicy,
                   const QString &trace, const QString &directory, const QStringList &queueFiles,
                   const QDateTime &at, bool automatic, const QStringList &extraProtectedRevisionIds) {
    QString extraIds;
    if (!protectedRevisionSql(extraProtectedRevisionIds, &extraIds)) return unavailable();
    State current;
    if (!state(db, &current)) return unavailable();
    const auto compared = compare(db, current, expectedDraft, expectedPolicy);
    if (!compared.ok()) return compared;
    if (automatic && !current.policy.value("autoMaintenanceEnabled").toBool())
        return rejected(409, "AUTO_MAINTENANCE_DISABLED", "自动维护已关闭。");
    QJsonObject checkpoint{{"mode", "PASSIVE"}, {"stage", "beforeMaintenance"}};
    QSqlQuery check(db);
    if (!check.exec("PRAGMA wal_checkpoint(PASSIVE)") || !check.next()) return unavailable();
    checkpoint.insert("busy", check.value(0).toInt()); checkpoint.insert("logFrames", check.value(1).toInt()); checkpoint.insert("checkpointedFrames", check.value(2).toInt());
    check.finish();
    if (!db.transaction()) return unavailable();
    if (!state(db, &current)) { db.rollback(); return unavailable(); }
    const auto inside = compare(db, current, expectedDraft, expectedPolicy);
    if (!inside.ok()) { db.rollback(); return inside; }
    if (automatic && !current.policy.value("autoMaintenanceEnabled").toBool()) { db.rollback(); return rejected(409, "AUTO_MAINTENANCE_DISABLED", "自动维护已关闭。"); }
    const int batch = automatic ? current.policy.value("autoMaintenanceBatchRows").toInt() : 0;
    int remaining = batch;
    QJsonObject removed;
    // The revision pass protects all provenance that actually remains after
    // earlier bounded passes, including expired history outside this batch.
    auto plan = removals(current.policy, at, extraIds);
    if (automatic) {
        const auto history = plan.at(1);
        plan.last().where.replace("UNION SELECT revision FROM import_history WHERE NOT (" + history.where + ")", "UNION SELECT revision FROM import_history");
        plan.last().values = {current.policy.value("revisionCount").toInt()};
    }
    for (const auto &item : plan) {
        if (automatic && remaining == 0) { removed.insert(item.key, 0); continue; }
        QSqlQuery q(db);
        q.prepare(automatic ? "DELETE FROM " + item.table + " WHERE id IN (SELECT id FROM " + item.table + " WHERE " + item.where + " ORDER BY id LIMIT ?)"
                            : "DELETE FROM " + item.table + " WHERE " + item.where);
        for (const auto &value : item.values) q.addBindValue(value);
        if (automatic) q.addBindValue(remaining);
        if (!q.exec()) { db.rollback(); return unavailable(); }
        const int number = q.numRowsAffected(); removed.insert(item.key, number);
        if (automatic) remaining -= number;
    }
    QJsonObject last{{"executedAt", timestamp(at)}, {"policyRevision", current.revision}, {"draftRevision", expectedDraft},
        {"removed", removed}, {"checkpoint", checkpoint}, {"mode", automatic ? "automatic" : "manual"}};
    if (automatic) { last.insert("batchRows", batch); last.insert("limited", remaining == 0); }
    QSqlQuery save(db); save.prepare("UPDATE storage_policy SET last_maintenance=? WHERE id=1");
    save.addBindValue(QJsonDocument(last).toJson(QJsonDocument::Compact));
    if (!save.exec() || save.numRowsAffected() != 1 || !audit(db, automatic ? "storage.auto-maintenance" : "storage.maintenance", trace, at)
        || !db.commit()) { db.rollback(); return unavailable(); }
    return SqliteStoragePolicy::inspect(db, directory, queueFiles, at, extraProtectedRevisionIds);
}
}

bool SqliteStoragePolicy::migrate(QSqlDatabase db, QString *error) {
    qint64 version = -1;
    if (!pragma(db, "user_version", &version) || (version != 0 && version != 1 && version != 2 && version != 3)) {
        *error = "数据库版本不受当前服务支持"; return false;
    }
    if (version == 3) {
        State current;
        if (!coreSchema(db) || !historySchema(db) || !policySchema(db) || !state(db, &current)) {
            *error = "存储策略或数据库结构损坏；请从备份恢复"; return false;
        }
        return true;
    }
    if (!db.transaction()) { *error = "无法开始数据库迁移事务"; return false; }
    const auto failed = [&] { db.rollback(); *error = "数据库逐版迁移失败，旧数据和版本未覆盖"; return false; };
    if (version == 0) {
        if (!execute(db, "CREATE TABLE IF NOT EXISTS metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL)")
            || !execute(db, "CREATE TABLE IF NOT EXISTS revisions(id INTEGER PRIMARY KEY AUTOINCREMENT,project BLOB NOT NULL,sha256 TEXT NOT NULL,status TEXT NOT NULL,created_at TEXT NOT NULL)")
            || !execute(db, "CREATE TABLE IF NOT EXISTS operations(id TEXT PRIMARY KEY,revision TEXT NOT NULL,state TEXT NOT NULL,error TEXT NOT NULL,created_at TEXT NOT NULL)")
            || !execute(db, "CREATE TABLE IF NOT EXISTS audit(id INTEGER PRIMARY KEY AUTOINCREMENT,time TEXT NOT NULL,action TEXT NOT NULL,resource TEXT NOT NULL,result TEXT NOT NULL,trace_id TEXT NOT NULL)")
            || !execute(db, "CREATE TABLE IF NOT EXISTS runtime_logs(id INTEGER PRIMARY KEY AUTOINCREMENT,time TEXT NOT NULL,level TEXT NOT NULL,resource TEXT NOT NULL,message TEXT NOT NULL)")
            || !execute(db, "PRAGMA user_version=1")) return failed();
    }
    if (version <= 1 && (!coreSchema(db)
        || !execute(db, "CREATE TABLE IF NOT EXISTS import_history(id INTEGER PRIMARY KEY AUTOINCREMENT,job_id TEXT NOT NULL UNIQUE,revision INTEGER NOT NULL REFERENCES revisions(id),provenance BLOB NOT NULL,created_at TEXT NOT NULL)")
        || !historySchema(db)
        || !execute(db, "CREATE TABLE storage_policy(id INTEGER PRIMARY KEY CHECK(id=1),revision INTEGER NOT NULL CHECK(revision>0),policy BLOB NOT NULL,updated_at TEXT NOT NULL,last_maintenance BLOB)"))) return failed();
    if (version <= 1) {
        QJsonObject legacy; for (int i = 0; i < 9; ++i) legacy.insert(Fields[i].name, Fields[i].value);
        QSqlQuery initial(db); initial.prepare("INSERT INTO storage_policy(id,revision,policy,updated_at) VALUES(1,1,?,?)");
        initial.addBindValue(QJsonDocument(legacy).toJson(QJsonDocument::Compact)); initial.addBindValue(timestamp(QDateTime::currentDateTimeUtc()));
        if (!initial.exec() || !execute(db, "PRAGMA user_version=2")) return failed();
    }
    State previous;
    if (!coreSchema(db) || !historySchema(db) || !policySchema(db) || !state(db, &previous, true)) return failed();
    const auto added = StoragePolicy::defaults();
    for (auto it = added.constBegin(); it != added.constEnd(); ++it)
        if (!previous.policy.contains(it.key())) previous.policy.insert(it.key(), it.value());
    QSqlQuery upgrade(db); upgrade.prepare("UPDATE storage_policy SET policy=? WHERE id=1");
    upgrade.addBindValue(QJsonDocument(previous.policy).toJson(QJsonDocument::Compact));
    if (!upgrade.exec() || upgrade.numRowsAffected() != 1 || !execute(db, "PRAGMA user_version=3") || !db.commit()) return failed();
    return true;
}
StoragePolicy::Result SqliteStoragePolicy::inspect(QSqlDatabase db, const QString &directory, const QStringList &queueFiles, const QDateTime &at,
                                          const QStringList &extraProtectedRevisionIds) {
    QString extraIds;
    if (!protectedRevisionSql(extraProtectedRevisionIds, &extraIds)) return unavailable();
    State current; QJsonObject counts, plan, usage;
    if (!state(db, &current) || !preview(db, current.policy, at, extraIds, &counts, &plan) || !diagnostics(db, directory, queueFiles, current.policy, &usage)) return unavailable();
    return {200, {}, {}, {{"schemaVersion", 3}, {"policyRevision", current.revision}, {"policy", current.policy},
        {"policyUpdatedAt", current.updatedAt}, {"usage", usage}, {"counts", counts}, {"preview", plan}, {"lastMaintenance", current.lastMaintenance}}};
}
StoragePolicy::Result SqliteStoragePolicy::update(QSqlDatabase db, const QJsonObject &policy, const QString &expectedDraft,
                                           const QString &expectedPolicy, const QString &trace, const QString &directory,
                                           const QStringList &queueFiles, const QDateTime &at, const QStringList &extraProtectedRevisionIds) {
    QString error;
    if (!StoragePolicy::validate(policy, &error)) return rejected(400, "INVALID_REQUEST", error);
    QString extraIds;
    if (!protectedRevisionSql(extraProtectedRevisionIds, &extraIds)) return unavailable();
    if (!db.transaction()) return unavailable();
    State current;
    if (!state(db, &current)) { db.rollback(); return unavailable(); }
    const auto compared = compare(db, current, expectedDraft, expectedPolicy);
    if (!compared.ok()) { db.rollback(); return compared; }
    if (current.revision.toLongLong() == std::numeric_limits<qint64>::max()) {
        db.rollback(); return rejected(409, "POLICY_REVISION_EXHAUSTED", "存储策略版本已耗尽。");
    }
    QSqlQuery q(db); q.prepare("UPDATE storage_policy SET revision=revision+1,policy=?,updated_at=? WHERE id=1 AND CAST(revision AS TEXT)=?");
    q.addBindValue(QJsonDocument(policy).toJson(QJsonDocument::Compact)); q.addBindValue(timestamp(at)); q.addBindValue(expectedPolicy);
    if (!q.exec() || q.numRowsAffected() != 1 || !audit(db, "storage.policy", trace, at) || !db.commit()) { db.rollback(); return unavailable(); }
    return inspect(db, directory, queueFiles, at, extraProtectedRevisionIds);
}
StoragePolicy::Result SqliteStoragePolicy::maintain(QSqlDatabase db, const QString &expectedDraft, const QString &expectedPolicy,
                                             const QString &trace, const QString &directory, const QStringList &queueFiles, const QDateTime &at,
                                             const QStringList &extraProtectedRevisionIds) {
    return maintenance(db, expectedDraft, expectedPolicy, trace, directory, queueFiles, at, false, extraProtectedRevisionIds);
}
StoragePolicy::Result SqliteStoragePolicy::automaticConfiguration(QSqlDatabase db) {
    State current; QString revision;
    if (!state(db, &current) || !draft(db, &revision)) return unavailable();
    return {200, {}, {}, {{"policy", current.policy}, {"policyRevision", current.revision}, {"draftRevision", revision}}};
}
StoragePolicy::Result SqliteStoragePolicy::maintainAutomatic(QSqlDatabase db, const QString &expectedDraft, const QString &expectedPolicy,
                                                     const QString &trace, const QString &directory, const QStringList &queueFiles, const QDateTime &at,
                                                     const QStringList &extraProtectedRevisionIds) {
    return maintenance(db, expectedDraft, expectedPolicy, trace, directory, queueFiles, at, true, extraProtectedRevisionIds);
}
} // namespace PowerCommForwarder
