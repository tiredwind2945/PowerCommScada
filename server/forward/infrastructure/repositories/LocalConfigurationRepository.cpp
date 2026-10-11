#include "LocalConfigurationRepository.h"
#include "private/SqliteStoragePolicy.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>

namespace PowerCommForwarder {
namespace {
QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
QString digest(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
QString nonnull(const QString &text) { return text.isNull() ? QStringLiteral("") : text; }
}

struct LocalConfigurationRepository::Impl {
    explicit Impl(QString path) : directory(std::move(path)), name(QUuid::createUuid().toString(QUuid::WithoutBraces)) {}
    ~Impl() {
        if (db.isValid()) {
            Q_ASSERT(owner == QThread::currentThread());
            db.close(); db = {};
            QSqlDatabase::removeDatabase(name);
        }
    }
    QSqlDatabase &database() const { Q_ASSERT(owner == QThread::currentThread()); return db; }
    bool exec(const QString &sql) const { QSqlQuery q(database()); return q.exec(sql); }
    QString meta(const QString &key) const {
        QSqlQuery q(database()); q.prepare("SELECT value FROM metadata WHERE key=?"); q.addBindValue(key);
        return q.exec() && q.next() ? q.value(0).toString() : QString{};
    }
    bool setMeta(const QString &key, const QString &value) {
        QSqlQuery q(database()); q.prepare("INSERT INTO metadata(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
        q.addBindValue(key); q.addBindValue(nonnull(value)); return q.exec();
    }
    bool audit(const QString &action, const QString &resource, const QString &result, const QString &trace, const QString &time = now()) {
        QSqlQuery q(database()); q.prepare("INSERT INTO audit(time,action,resource,result,trace_id) VALUES(?,?,?,?,?)");
        q.addBindValue(time); q.addBindValue(action); q.addBindValue(nonnull(resource)); q.addBindValue(result); q.addBindValue(trace); return q.exec();
    }
    Mutation failure(const QString &message, bool auditFailed = false) {
        database().rollback(); return {message, {}, auditFailed};
    }
    QString insertDraft(const QByteArray &bytes, const QString &time) {
        QSqlQuery q(database()); q.prepare("INSERT INTO revisions(project,sha256,status,created_at) VALUES(?,?,'draft',?)");
        q.addBindValue(bytes); q.addBindValue(digest(bytes)); q.addBindValue(time);
        return q.exec() ? q.lastInsertId().toString() : QString{};
    }
    QString directory, name;
    QThread *owner = nullptr;
    mutable QSqlDatabase db;
};

LocalConfigurationRepository::LocalConfigurationRepository(QString directory) : m_impl(std::make_unique<Impl>(std::move(directory))) {}
LocalConfigurationRepository::~LocalConfigurationRepository() = default;

bool LocalConfigurationRepository::initialize(const ConfigAuthority &authority, const QByteArray &emptyProject, QString *error) {
    auto &d = *m_impl;
    d.owner = QThread::currentThread();
    d.db = QSqlDatabase::addDatabase("QSQLITE", d.name);
    const QString path = QDir(d.directory).filePath("forwarder.db");
    d.db.setDatabaseName(path);
    if (!d.db.open() || !d.exec("PRAGMA journal_mode=WAL") || !d.exec("PRAGMA synchronous=FULL")
        || !d.exec("PRAGMA max_page_count=65536") || !d.exec("PRAGMA journal_size_limit=8388608")
        || !d.exec("PRAGMA foreign_keys=ON") || !d.exec("PRAGMA busy_timeout=1000")) {
        *error = "无法打开运行数据库"; return false;
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    QSqlQuery check(d.db);
    if (!check.exec("PRAGMA quick_check") || !check.next() || check.value(0) != "ok") {
        *error = "数据库完整性校验失败；请从备份恢复"; return false;
    }
    check.finish();
    if (!SqliteStoragePolicy::migrate(d.db, error)) return false;
    if (!d.db.transaction()) { *error = "无法开始启动恢复事务"; return false; }
    const auto failed = [&](const QString &message) { d.db.rollback(); *error = message; return false; };
    const QString generation = QString::number(authority.generation);
    if (d.meta("authorityGeneration") != generation) {
        // Explicit release must not revive pre-enrollment local runtime state.
        if (authority.resetLocalConfig && (!d.setMeta("active", {}) || !d.setMeta("previous", {}) || !d.setMeta("validated", {})))
            return failed("Local authority reset could not be saved");
        if (!d.setMeta("authorityGeneration", generation)) return failed("Local authority generation could not be saved");
        if (!d.audit("authority.local-generation", generation, authority.resetLocalConfig ? "runtime-cleared" : "adopted",
                     QUuid::createUuid().toString(QUuid::WithoutBraces))) return failed("Local authority audit could not be saved");
    }
    if (d.meta("draft").isEmpty()) {
        const QString revision = d.insertDraft(emptyProject, now());
        if (revision.isEmpty() || !d.setMeta("draft", revision)) return failed("初始草稿保存失败");
    }
    if (!d.exec("UPDATE operations SET state='failed',error='服务重启中断操作；恢复上一已提交版本' WHERE state='running'") || !d.db.commit())
        return failed("数据库事务提交失败");
    if (d.meta("nodeId").isEmpty() && !d.setMeta("nodeId", QUuid::createUuid().toString(QUuid::WithoutBraces))) {
        *error = "无法保存本地节点身份"; return false;
    }
    return true;
}
QString LocalConfigurationRepository::metadata(const QString &key) const { return m_impl->meta(key); }
QByteArray LocalConfigurationRepository::project(const QString &revision) const {
    QSqlQuery q(m_impl->database()); q.prepare("SELECT project,sha256 FROM revisions WHERE id=?"); q.addBindValue(revision);
    if (!q.exec() || !q.next()) return {};
    const auto bytes = q.value(0).toByteArray(); return digest(bytes) == q.value(1).toString() ? bytes : QByteArray{};
}
LocalConfigurationRepository::Read<LocalConfigurationRepository::Revision> LocalConfigurationRepository::revision(const QString &id) const {
    QSqlQuery q(m_impl->database()); q.prepare("SELECT sha256,status,created_at FROM revisions WHERE id=?"); q.addBindValue(id);
    if (!q.exec()) return {false, {}};
    if (!q.next()) return {};
    return {true, Revision{id, q.value(0).toString(), q.value(1).toString(), q.value(2).toString()}};
}
LocalConfigurationRepository::Read<LocalConfigurationRepository::Operation> LocalConfigurationRepository::operation(const QString &id) const {
    QSqlQuery q(m_impl->database()); q.prepare("SELECT state,error FROM operations WHERE id=?"); q.addBindValue(id);
    if (!q.exec()) return {false, {}};
    if (!q.next()) return {};
    return {true, Operation{q.value(0).toString(), q.value(1).toString()}};
}
LocalConfigurationRepository::Read<LocalConfigurationRepository::Page<LocalConfigurationRepository::Revision>> LocalConfigurationRepository::revisions(int offset, int limit) const {
    Page<Revision> result;
    QSqlQuery count(m_impl->database()); if (!count.exec("SELECT COUNT(*) FROM revisions") || !count.next()) return {false, {}};
    result.total = count.value(0).toInt();
    QSqlQuery q(m_impl->database()); q.prepare("SELECT id,status,created_at,sha256 FROM revisions ORDER BY id DESC LIMIT ? OFFSET ?");
    q.addBindValue(limit); q.addBindValue(offset); if (!q.exec()) return {false, {}};
    while (q.next()) result.items.append({q.value(0).toString(), q.value(3).toString(), q.value(1).toString(), q.value(2).toString()});
    return {true, result};
}
LocalConfigurationRepository::Read<LocalConfigurationRepository::Page<LocalConfigurationRepository::ImportRecord>> LocalConfigurationRepository::imports(int offset, int limit) const {
    Page<ImportRecord> result;
    QSqlQuery count(m_impl->database()); if (!count.exec("SELECT COUNT(*) FROM import_history") || !count.next()) return {false, {}};
    result.total = count.value(0).toInt();
    QSqlQuery q(m_impl->database()); q.prepare("SELECT id,revision,provenance,created_at FROM import_history ORDER BY id DESC LIMIT ? OFFSET ?");
    q.addBindValue(limit); q.addBindValue(offset); if (!q.exec()) return {false, {}};
    while (q.next()) result.items.append({q.value(0).toString(), q.value(1).toString(), q.value(3).toString(), QJsonDocument::fromJson(q.value(2).toByteArray()).object()});
    return {true, result};
}
LocalConfigurationRepository::Read<LocalConfigurationRepository::Page<LocalConfigurationRepository::AuditRecord>> LocalConfigurationRepository::audits(int offset, int limit) const {
    Page<AuditRecord> result;
    QSqlQuery count(m_impl->database()); if (!count.exec("SELECT COUNT(*) FROM audit") || !count.next()) return {false, {}};
    result.total = count.value(0).toInt();
    QSqlQuery q(m_impl->database()); q.prepare("SELECT id,time,action,resource,result,trace_id FROM audit ORDER BY id DESC LIMIT ? OFFSET ?");
    q.addBindValue(limit); q.addBindValue(offset); if (!q.exec()) return {false, {}};
    while (q.next()) result.items.append({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), q.value(4).toString(), q.value(5).toString()});
    return {true, result};
}
LocalConfigurationRepository::Read<LocalConfigurationRepository::Page<LocalConfigurationRepository::LogRecord>> LocalConfigurationRepository::logs(const LogFilter &filter, int offset, int limit) const {
    QStringList conditions, values;
    const auto condition = [&](const QString &column, const std::optional<QString> &value) { if (value) { conditions.append(column); values.append(*value); } };
    condition("level = ?", filter.level); condition("resource = ?", filter.resource); condition("time >= ?", filter.from); condition("time < ?", filter.to);
    const QString order = filter.order == "asc" ? " ASC" : " DESC";
    const QString sort = filter.sort == "time" ? "time" : "id";
    const QString where = conditions.isEmpty() ? QString{} : " WHERE " + conditions.join(" AND ");
    QSqlQuery q(m_impl->database()); q.prepare("SELECT id,time,level,resource,message FROM runtime_logs" + where + " ORDER BY " + sort + order + (sort == "time" ? ",id" + order : QString{}));
    for (const auto &value : values) q.addBindValue(value);
    if (!q.exec()) return {false, {}};
    Page<LogRecord> result;
    // The bounded log table uses Qt matching to preserve literal Unicode search.
    while (q.next()) {
        const QString resource = q.value(3).toString(), message = q.value(4).toString();
        if (!filter.text.isEmpty() && !resource.contains(filter.text, Qt::CaseInsensitive) && !message.contains(filter.text, Qt::CaseInsensitive)) continue;
        if (result.total >= offset && result.total < offset + limit) result.items.append({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), resource, message});
        ++result.total;
    }
    return {true, result};
}
bool LocalConfigurationRepository::protectedRevisions(const QStringList &scopes, QStringList *ids, QString *error) const {
    QSet<QString> remaining(scopes.begin(), scopes.end());
    if (remaining.isEmpty()) return true;
    QSqlQuery rows(m_impl->database());
    if (!rows.exec("SELECT id,project,sha256 FROM revisions ORDER BY id DESC")) { *error = "无法核对补发队列来源配置，历史维护已停止。"; return false; }
    QHash<QString, QStringList> damaged;
    while (rows.next() && !remaining.isEmpty()) {
        const auto original = rows.value(1).toByteArray();
        QJsonParseError parse; const auto document = QJsonDocument::fromJson(original, &parse);
        if (parse.error != QJsonParseError::NoError || !document.isObject()) continue;
        const QString scope = digest(document.toJson(QJsonDocument::Compact));
        if (!remaining.contains(scope)) continue;
        if (digest(original) != rows.value(2).toString()) { damaged[scope].append(rows.value(0).toString()); continue; }
        remaining.remove(scope); ids->append(rows.value(0).toString());
    }
    if (rows.lastError().isValid()) { *error = "读取补发队列来源配置失败，历史维护已停止。"; return false; }
    for (const auto &scope : remaining) ids->append(damaged.value(scope));
    return true;
}
LocalConfigurationRepository::Mutation LocalConfigurationRepository::saveDraft(const QByteArray &bytes, const QString &trace, const QString &restoredFrom) {
    auto &d = *m_impl; if (!d.database().transaction()) return {"无法开始事务", {}, false};
    const QString revision = d.insertDraft(bytes, now());
    if (revision.isEmpty() || !d.setMeta("draft", revision) || !d.setMeta("validated", "")) return d.failure("草稿写入失败");
    const bool audited = d.audit(restoredFrom.isEmpty() ? "config.save" : "config.restore-draft", restoredFrom.isEmpty() ? revision : restoredFrom + "→" + revision, "succeeded", trace);
    if (!audited || !d.database().commit()) return d.failure("草稿提交失败", !audited);
    return {{}, revision, false};
}
LocalConfigurationRepository::Mutation LocalConfigurationRepository::saveImportedDraft(const QByteArray &bytes, const QString &jobId, const QJsonObject &provenance, const QString &trace) {
    auto &d = *m_impl; if (!d.database().transaction()) return {"无法开始导入提交事务", {}, false};
    const QString time = now(), revision = d.insertDraft(bytes, time);
    if (revision.isEmpty()) return d.failure("导入草稿写入失败");
    QSqlQuery q(d.database()); q.prepare("INSERT INTO import_history(job_id,revision,provenance,created_at) VALUES(?,?,?,?)");
    q.addBindValue(jobId); q.addBindValue(revision); q.addBindValue(QJsonDocument(provenance).toJson(QJsonDocument::Compact)); q.addBindValue(time);
    if (!q.exec() || !d.setMeta("draft", revision) || !d.setMeta("validated", "")) return d.failure("导入来源与草稿写入失败");
    if (!d.audit("config.point-import", revision, "succeeded", trace, time) || !d.database().commit()) return d.failure("导入草稿、来源和审计提交失败");
    return {{}, revision, false};
}
LocalConfigurationRepository::Mutation LocalConfigurationRepository::validateRevision(const QString &revision, const QString &trace) {
    auto &d = *m_impl; if (!d.database().transaction()) return {"无法开始事务", {}, false};
    QSqlQuery q(d.database()); q.prepare("UPDATE revisions SET status='validated' WHERE id=?"); q.addBindValue(revision);
    if (!q.exec() || !d.setMeta("validated", revision)) return d.failure("校验结果写入失败");
    const bool audited = d.audit("config.validate", revision, "succeeded", trace);
    if (!audited || !d.database().commit()) return d.failure("校验结果提交失败", !audited);
    return {};
}
LocalConfigurationRepository::Mutation LocalConfigurationRepository::beginApply(const QString &operationId, const QString &revision, const QString &trace, bool rollback) {
    auto &d = *m_impl; if (!d.database().transaction()) return {"无法创建应用事务", {}, false};
    QSqlQuery q(d.database()); q.prepare("INSERT INTO operations(id,revision,state,error,created_at) VALUES(?,?,'running','',?)");
    q.addBindValue(operationId); q.addBindValue(revision); q.addBindValue(now());
    if (!q.exec()) return d.failure("无法保存操作记录");
    const bool audited = d.audit(rollback ? "config.rollback" : "config.apply", revision, "accepted", trace);
    if (!audited || !d.database().commit()) return d.failure("操作审计无法提交", !audited);
    return {};
}
LocalConfigurationRepository::Mutation LocalConfigurationRepository::completeApply(const QString &operationId, const QString &revision, const QString &trace) {
    auto &d = *m_impl; if (!d.database().transaction()) return {"生效版本事务无法开始", {}, false};
    const QString previous = d.meta("active");
    QSqlQuery q(d.database()); q.prepare("UPDATE revisions SET status='applied' WHERE id=?"); q.addBindValue(revision);
    if (!q.exec() || !d.setMeta("previous", previous) || !d.setMeta("active", revision)) return d.failure("生效版本保存失败");
    QSqlQuery completed(d.database()); completed.prepare("UPDATE operations SET state='succeeded',error='' WHERE id=?"); completed.addBindValue(operationId);
    if (!completed.exec()) return d.failure("操作结果保存失败");
    const bool audited = d.audit("config.applied", revision, "succeeded", trace);
    if (!audited || !d.database().commit()) return d.failure("配置与审计提交失败", !audited);
    return {};
}
bool LocalConfigurationRepository::failOperation(const QString &operationId, const QString &message) {
    QSqlQuery q(m_impl->database()); q.prepare("UPDATE operations SET state='failed',error=? WHERE id=?");
    q.addBindValue(nonnull(message)); q.addBindValue(operationId); return q.exec();
}
bool LocalConfigurationRepository::appendAudit(const QString &action, const QString &resource, const QString &result, const QString &trace) { return m_impl->audit(action, resource, result, trace); }
bool LocalConfigurationRepository::appendLog(const QString &level, const QString &resource, const QString &message) {
    QSqlQuery q(m_impl->database()); q.prepare("INSERT INTO runtime_logs(time,level,resource,message) VALUES(?,?,?,?)");
    q.addBindValue(now()); q.addBindValue(level); q.addBindValue(nonnull(resource)); q.addBindValue(message.left(2048));
    return q.exec() && m_impl->exec("DELETE FROM runtime_logs WHERE id <= (SELECT MAX(id)-2000 FROM runtime_logs)");
}
StoragePolicy::Result LocalConfigurationRepository::storageStatus(const QStringList &queues, const QStringList &ids, const QDateTime &at) const { return SqliteStoragePolicy::inspect(m_impl->database(), m_impl->directory, queues, at, ids); }
StoragePolicy::Result LocalConfigurationRepository::updateStoragePolicy(const QJsonObject &policy, const QString &draft, const QString &revision, const QString &trace, const QStringList &queues, const QStringList &ids, const QDateTime &at) { return SqliteStoragePolicy::update(m_impl->database(), policy, draft, revision, trace, m_impl->directory, queues, at, ids); }
StoragePolicy::Result LocalConfigurationRepository::maintainStorage(const QString &draft, const QString &revision, const QString &trace, const QStringList &queues, const QStringList &ids, const QDateTime &at, bool automatic) {
    return automatic ? SqliteStoragePolicy::maintainAutomatic(m_impl->database(), draft, revision, trace, m_impl->directory, queues, at, ids)
                     : SqliteStoragePolicy::maintain(m_impl->database(), draft, revision, trace, m_impl->directory, queues, at, ids);
}
StoragePolicy::Result LocalConfigurationRepository::automaticStorageConfiguration() const { return SqliteStoragePolicy::automaticConfiguration(m_impl->database()); }
} // namespace PowerCommForwarder
