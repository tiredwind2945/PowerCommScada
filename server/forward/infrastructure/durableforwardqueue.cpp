#include "durableforwardqueue.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStorageInfo>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace PowerCommForwarder {
namespace {
QString utc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
bool validScope(const QString &scope) {
    static const QRegularExpression pattern("^[a-f0-9]{64}$");
    return pattern.match(scope).hasMatch();
}
bool identifier(const QString &value) {
    return !value.isEmpty() && value.size() <= 128
        && std::none_of(value.cbegin(), value.cend(), [](QChar c) { return c.category() == QChar::Other_Control; });
}
using QueueResult = DurableForwardQueue::Result;
QueueResult reject(int status, const QString &code, const QString &message) { return {status, code, message, {}}; }
QueueResult unavailable() { return reject(503, "FORWARD_QUEUE_UNAVAILABLE", "普通转发队列不可用，原记录仍保留。"); }
bool cursor(const QString &value) {
    bool ok = false; const auto number = value.toLongLong(&ok);
    return ok && number >= 0 && QString::number(number) == value;
}
bool pagination(int offset, int limit) { return offset >= 0 && limit >= 1 && limit <= 100; }
bool minimumEnvelope(const QJsonObject &payload) {
    if (payload.value("schemaVersion") != 1 || !payload.value("bindingId").isString()
        || payload.value("bindingId").toString().trimmed().isEmpty() || !payload.value("forwardRuleId").isString()
        || payload.value("forwardRuleId").toString().trimmed().isEmpty() || !payload.value("data").isString()
        || !(payload.value("mappingId").isString() || payload.value("mappingId").isNull())) return false;
    const auto encoded = payload.value("data").toString().toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.isEmpty() || decoded.decoded.size() > 24576 || decoded.decoded.toBase64() != encoded) return false;
    QDataStream stream(decoded.decoded); stream.setVersion(QDataStream::Qt_6_0);
    quint32 version = 0; qint32 type = -1; stream >> version >> type;
    if (version != 1 || type < 0 || type > 2) return false;
    if (type == 0) { bool value = false; stream >> value; }
    else if (type == 1) { qint64 value = 0; stream >> value; }
    else { double value = 0; stream >> value; if (!std::isfinite(value)) return false; }
    qint32 validity = -1; stream >> validity;
    bool flag = false;
    for (int index = 0; index < 11; ++index) stream >> flag;
    QByteArray raw; stream >> raw;
    if (validity < 0 || validity > 2) return false;
    bool present = false; stream >> present;
    if (present) {
        qint32 kind = -1, precision = -1, accuracy = -2;
        QDate date; QTime time; QDateTime absolute;
        stream >> kind >> date >> time >> absolute >> precision;
        for (int index = 0; index < 5; ++index) stream >> flag;
        stream >> accuracy >> raw;
        if (kind < 0 || kind > 1 || precision < 0 || precision > 64 || accuracy < -1 || accuracy > 31) return false;
    }
    quint64 propagation = 0, generation = 0; quint32 hops = 0;
    QString originChannel, originBinding;
    stream >> propagation >> hops >> originChannel >> originBinding >> generation;
    return stream.status() == QDataStream::Ok && stream.atEnd() && hops <= 64;
}
bool fail(QString *error, const QString &message) { if (error) *error=message; return false; }
bool schema(QSqlDatabase db,const QString &table,const QMap<QString,QString> &expected,const QString &primary) {
    QSqlQuery type(db);type.prepare("SELECT type FROM sqlite_master WHERE name=?");type.addBindValue(table);
    if(!type.exec() || !type.next() || type.value(0)!="table")return false;
    QSqlQuery q(db);if(!q.exec("PRAGMA table_info("+table+")"))return false;
    QSet<QString> found;
    while(q.next()) {
        const auto name=q.value(1).toString();
        if(q.value(5).toInt()!=(name==primary?1:0))return false;
        if(!expected.contains(name))continue;
        if(q.value(2).toString().toUpper()!=expected.value(name)
            || (name!=primary && q.value(3).toInt()!=1))return false;
        found.insert(name);
    }
    return !q.lastError().isValid() && found.size()==expected.size();
}
}

class DurableForwardQueue::Impl {
public:
    Impl(DurableForwardQueue *owner, Limits limits) : owner(owner), limits(limits) {
        worker=new QObject;
        worker->moveToThread(&thread);
        QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);
        thread.start();
    }
    ~Impl() {
        call([this] { const auto name=db.connectionName(); db.close(); db={};
            if (!name.isEmpty()) QSqlDatabase::removeDatabase(name); });
        thread.quit();thread.wait();
    }
    template<class F> void call(F &&function) {
        QMetaObject::invokeMethod(worker,std::forward<F>(function),Qt::BlockingQueuedConnection);
    }
    bool exec(const QString &sql) { QSqlQuery q(db);return q.exec(sql); }
    bool open(const QString &path, QString *error) {
        const QFileInfo file(path);
        if (available || path.isEmpty() || file.isSymLink() || !QDir().mkpath(file.absolutePath()))
            return fail(error,"持久转发队列路径不可用");
        db=QSqlDatabase::addDatabase("QSQLITE","forward-outbox-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
        db.setDatabaseName(file.absoluteFilePath());db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=50");
        if (!db.open() || !QFile::setPermissions(file.absoluteFilePath(),QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            || !exec("PRAGMA journal_mode=WAL") || !exec("PRAGMA synchronous=FULL")
            || !exec(QString("PRAGMA max_page_count=%1").arg(limits.maximumBytes/4096+8192)))
            return fail(error,"无法打开持久转发队列");
        QSqlQuery version(db);
        if (!version.exec("PRAGMA user_version") || !version.next() || (version.value(0).toInt()!=0 && version.value(0).toInt()!=1 && version.value(0).toInt()!=2))
            return fail(error,"持久转发队列版本不兼容");
        const int schemaVersion = version.value(0).toInt(); version.finish();
        QMap<QString,QString> requestColumns{{"id","INTEGER"},{"scope","TEXT"},{"channel","TEXT"},{"payload","TEXT"},
            {"sha256","TEXT"},{"bytes","INTEGER"},{"stored_at","TEXT"},{"attempts","INTEGER"},{"last_error","TEXT"}};
        const QMap<QString,QString> metaColumns{{"key","TEXT"},{"value","TEXT"}};
        const QMap<QString,QString> auditColumns{{"id","INTEGER"},{"time","TEXT"},{"action","TEXT"},{"scope","TEXT"},
            {"channel","TEXT"},{"watermark","TEXT"},{"reason","TEXT"},{"trace","TEXT"},{"actor","TEXT"},
            {"records","INTEGER"},{"bytes","INTEGER"},{"first_id","TEXT"},{"last_id","TEXT"}};
        if (schemaVersion == 2) requestColumns.insert("isolated", "INTEGER");
        if(schemaVersion>0 && (!schema(db,"requests",requestColumns,"id") || !schema(db,"meta",metaColumns,"key")
            || (schemaVersion == 2 && !schema(db,"dispositions",auditColumns,"id"))))
            return fail(error,"持久转发队列表结构不兼容，保留原数据库");
        QSqlQuery check(db);
        if (!check.exec("PRAGMA quick_check") || !check.next() || check.value(0).toString()!="ok")
            return fail(error,"持久转发队列完整性检查失败");
        if (!db.transaction() || !exec("CREATE TABLE IF NOT EXISTS requests(id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "scope TEXT NOT NULL,channel TEXT NOT NULL,payload TEXT NOT NULL,sha256 TEXT NOT NULL,"
                "bytes INTEGER NOT NULL,stored_at TEXT NOT NULL,attempts INTEGER NOT NULL DEFAULT 0,last_error TEXT NOT NULL DEFAULT '')")
            || !exec("CREATE INDEX IF NOT EXISTS target_heads ON requests(scope,channel,id)")
            || !exec("CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY,value TEXT NOT NULL)")
            || !schema(db,"requests",requestColumns,"id")
            || !schema(db,"meta",metaColumns,"key")) {
            db.rollback();return fail(error,"持久转发队列初始化事务失败");
        }
        if ((schemaVersion < 2 && !exec("ALTER TABLE requests ADD COLUMN isolated INTEGER NOT NULL DEFAULT 0 CHECK(isolated IN (0,1))"))
            || !exec("CREATE TABLE IF NOT EXISTS dispositions(id INTEGER PRIMARY KEY AUTOINCREMENT,time TEXT NOT NULL,action TEXT NOT NULL,"
                "scope TEXT NOT NULL,channel TEXT NOT NULL,watermark TEXT NOT NULL,reason TEXT NOT NULL,trace TEXT NOT NULL,actor TEXT NOT NULL,"
                "records INTEGER NOT NULL,bytes INTEGER NOT NULL,first_id TEXT NOT NULL,last_id TEXT NOT NULL)")) {
            db.rollback(); return fail(error,"持久转发队列 v1→v2 迁移失败，旧正文与版本未覆盖");
        }
        requestColumns.insert("isolated", "INTEGER");
        if (!schema(db,"requests",requestColumns,"id") || !schema(db,"dispositions",auditColumns,"id")
            || !exec("PRAGMA user_version=2") || !db.commit()) {
            db.rollback(); return fail(error,"持久转发队列迁移事务失败，旧正文仍保留");
        }
        directory=file.absolutePath();available=true;return true;
    }
    bool append(const QString &scope,const QString &channel,const QJsonObject &payload,QString *error) {
        const auto bytes=QJsonDocument(payload).toJson(QJsonDocument::Compact);
        if (!available) return fail(error,"持久转发队列未就绪");
        if (!validScope(scope) || !identifier(channel) || payload.isEmpty() || bytes.size()>32768)
            return fail(error,"持久转发记录无效或超过32KiB");
        QStorageInfo disk(directory);
        if (disk.isValid() && disk.bytesAvailable()<64*1024*1024) {
            ++rejected;return fail(error,"数据盘空间不足，持久转发新记录未提交");
        }
        if (!db.transaction()) return fail(error,"无法开始持久转发事务");
        QSqlQuery capacity(db);capacity.prepare("SELECT COUNT(*),COALESCE(SUM(MAX(bytes,length(CAST(payload AS BLOB)))),0),COALESCE(SUM(CASE WHEN scope=? AND channel=? THEN 1 ELSE 0 END),0) FROM requests");
        capacity.addBindValue(scope);capacity.addBindValue(channel);
        if (!capacity.exec() || !capacity.next()) {db.rollback();return fail(error,"持久转发容量查询失败");}
        if (capacity.value(0).toLongLong()>=limits.maximumRequests || capacity.value(1).toLongLong()+bytes.size()>limits.maximumBytes
            || capacity.value(2).toLongLong()>=limits.maximumPerTarget) {
            db.rollback();++rejected;return fail(error,"持久转发队列已满，保留旧记录并拒绝新记录");
        }
        QSqlQuery insert(db);insert.prepare("INSERT INTO requests(scope,channel,payload,sha256,bytes,stored_at) VALUES(?,?,?,?,?,?)");
        insert.addBindValue(scope);insert.addBindValue(channel);insert.addBindValue(QString::fromUtf8(bytes));
        insert.addBindValue(QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()));
        insert.addBindValue(bytes.size());insert.addBindValue(utc());
        if (!insert.exec() || !db.commit()) {db.rollback();++rejected;return fail(error,"持久转发事务提交失败");}
        emit owner->changed();return true;
    }
    QJsonArray heads(const QString &scope) {
        QJsonArray result;if (!available || !validScope(scope)) return result;
        QSqlQuery q(db);q.prepare("SELECT r.id,r.channel,r.payload,r.sha256,r.attempts,r.stored_at,r.last_error FROM requests r "
            "JOIN (SELECT MIN(id) id FROM requests WHERE scope=? AND isolated=0 GROUP BY channel) h ON r.id=h.id ORDER BY r.id LIMIT 256");
        q.addBindValue(scope);
        if (!q.exec()) {lastError="持久转发读取失败";return result;}
        while(q.next()) {
            const auto bytes=q.value(2).toString().toUtf8();QJsonParseError error;
            const auto document=QJsonDocument::fromJson(bytes,&error);
            const bool valid=error.error==QJsonParseError::NoError && document.isObject()
                && QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())==q.value(3).toString();
            result.append(QJsonObject{{"id",q.value(0).toString()},{"channelId",q.value(1).toString()},
                {"payload",valid?document.object():QJsonObject{}},{"valid",valid},{"attempts",q.value(4).toInt()},
                {"storedAt",q.value(5).toString()},{"lastError",q.value(6).toString()}});
        }
        if (q.lastError().isValid()) { lastError="持久转发读取失败，未返回部分队首"; return {}; }
        return result;
    }
    bool complete(const QString &scope,const QString &channel,const QString &id,const QString &evidence,QString *error) {
        if (!available || !validScope(scope) || !identifier(channel)
            || !QRegularExpression("^[1-9][0-9]{0,18}$").match(id).hasMatch()
            || !QStringList{"localModelUpdated","protocolSubmitted","protocolConfirmed"}.contains(evidence))
            return fail(error,"持久转发完成证据无效");
        if (!db.transaction()) return fail(error,"无法开始转发确认事务");
        QSqlQuery q(db);q.prepare("DELETE FROM requests WHERE scope=? AND channel=? AND id=? AND isolated=0 AND id=(SELECT MIN(id) FROM requests WHERE scope=? AND channel=? AND isolated=0)");
        q.addBindValue(scope);q.addBindValue(channel);q.addBindValue(id);q.addBindValue(scope);q.addBindValue(channel);
        QSqlQuery receipt(db);receipt.prepare("INSERT OR REPLACE INTO meta(key,value) VALUES('lastCompletion',?)");
        receipt.addBindValue(QString::fromUtf8(QJsonDocument(QJsonObject{{"id",id},{"scope",scope},{"channelId",channel},
            {"evidence",evidence},{"time",utc()}}).toJson(QJsonDocument::Compact)));
        if (!q.exec() || q.numRowsAffected()!=1 || !receipt.exec() || !db.commit()) {
            db.rollback();return fail(error,"持久转发确认失败，记录仍保留");
        }
        emit owner->changed();return true;
    }
    void failed(const QString &id,const QString &message) {
        if (!available) return;
        QSqlQuery q(db);q.prepare("UPDATE requests SET attempts=MIN(attempts+1,2147483647),last_error=? WHERE id=?");
        q.addBindValue(message.left(2048));q.addBindValue(id);if(q.exec())emit owner->changed();
        lastError=message.left(2048);
    }
    QJsonObject status(const QString &scope) {
        QJsonObject result{{"ready",available},{"maximumRequests",limits.maximumRequests},{"maximumPerTarget",limits.maximumPerTarget},
            {"maximumBytes",QString::number(limits.maximumBytes)},{"rejectedThisProcess",QString::number(rejected)},
            {"lastError",lastError.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(lastError)},
            {"activeScope",scope.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(scope)},
            {"count","0"},{"bytes","0"},{"activeCount","0"},{"quarantinedCount","0"},{"isolatedCount","0"},
            {"lastCompletion",QJsonValue(QJsonValue::Null)},{"lastDisposition",QJsonValue(QJsonValue::Null)}};
        if (!available) return result;
        QSqlQuery q(db);q.prepare("SELECT COUNT(*),COALESCE(SUM(MAX(bytes,length(CAST(payload AS BLOB)))),0),COALESCE(SUM(CASE WHEN scope=? THEN 1 ELSE 0 END),0) FROM requests");q.addBindValue(scope);
        const auto failedStatus = [&] {
            result.insert("ready", false); result.insert("lastError", "持久转发状态读取失败，未报告部分统计"); return result;
        };
        if (q.exec() && q.next()) {
            result.insert("count",q.value(0).toString());result.insert("bytes",q.value(1).toString());
            result.insert("activeCount",q.value(2).toString());result.insert("quarantinedCount",QString::number(q.value(0).toLongLong()-q.value(2).toLongLong()));
        } else return failedStatus();
        QSqlQuery receipt(db); if (!receipt.exec("SELECT value FROM meta WHERE key='lastCompletion'")) return failedStatus();
        if(receipt.next())
            result.insert("lastCompletion",QJsonDocument::fromJson(receipt.value(0).toString().toUtf8()).object());
        if (receipt.lastError().isValid()) return failedStatus();
        QSqlQuery isolated(db); if (isolated.exec("SELECT COUNT(*) FROM requests WHERE isolated<>0") && isolated.next())
            result.insert("isolatedCount", isolated.value(0).toString());
        else return failedStatus();
        QSqlQuery disposition(db); if (!disposition.exec("SELECT value FROM meta WHERE key='lastDisposition'")) return failedStatus();
        if (disposition.next())
            result.insert("lastDisposition", QJsonDocument::fromJson(disposition.value(0).toString().toUtf8()).object());
        else result.insert("lastDisposition", QJsonValue(QJsonValue::Null));
        if (disposition.lastError().isValid()) return failedStatus();
        return result;
    }
    struct Snapshot {
        qint64 count = 0, bytes = 0, isolated = 0;
        QString first, last, oldest, newest;
        QJsonValue watermark = QJsonValue(QJsonValue::Null);
    };
    bool snapshot(const QString &scope, Snapshot *result) {
        QSqlQuery q(db); q.prepare("SELECT id,channel,substr(CAST(payload AS BLOB),1,32769),length(CAST(payload AS BLOB)),"
            "sha256,bytes,stored_at,isolated FROM requests WHERE scope=? ORDER BY id LIMIT 10001"); q.addBindValue(scope);
        if (!q.exec()) return false;
        QCryptographicHash hash(QCryptographicHash::Sha256); hash.addData(scope.toUtf8());
        bool complete = true;
        while (q.next()) {
            if (++result->count > 10000) { complete = false; break; }
            const auto raw = q.value(2).toByteArray(); const auto actualBytes = q.value(3).toLongLong();
            if (actualBytes > 32768) complete = false;
            const auto bytes = qMax(actualBytes, q.value(5).toLongLong());
            if (bytes > std::numeric_limits<qint64>::max() - result->bytes) return false;
            result->bytes += bytes; result->isolated += q.value(7).toLongLong() != 0;
            if (result->first.isEmpty()) { result->first = q.value(0).toString(); result->oldest = q.value(6).toString(); }
            result->last = q.value(0).toString(); result->newest = q.value(6).toString();
            QByteArray framed; QDataStream frame(&framed, QIODevice::WriteOnly); frame.setVersion(QDataStream::Qt_6_0);
            frame << q.value(0).toLongLong() << q.value(1).toString() << raw << actualBytes << q.value(4).toString()
                  << q.value(5).toLongLong() << q.value(6).toString() << q.value(7).toLongLong();
            hash.addData(framed);
        }
        if (q.lastError().isValid()) return false;
        if (complete) result->watermark = QString::fromLatin1(hash.result().toHex());
        return true;
    }
    QueueResult scopeIds() {
        if (!available) return unavailable();
        QSqlQuery q(db);
        if (!q.exec("SELECT DISTINCT scope FROM requests ORDER BY scope LIMIT 10001")) return unavailable();
        QJsonArray scopes;
        while (q.next()) {
            const auto scope = q.value(0).toString();
            if (!validScope(scope) || scopes.size() >= 10000) return unavailable();
            scopes.append(scope);
        }
        if (q.lastError().isValid()) return unavailable();
        return {200, {}, {}, {{"scopes", scopes}}};
    }
    QueueResult scopes(const QString &activeScope, int offset, int limit) {
        if (!pagination(offset, limit) || (!activeScope.isEmpty() && !validScope(activeScope)))
            return reject(400, "INVALID_PAGINATION", "分页或活动 scope 无效。");
        if (!available || !db.transaction()) return unavailable();
        QSqlQuery count(db); if (!count.exec("SELECT COUNT(DISTINCT scope) FROM requests") || !count.next()) { db.rollback(); return unavailable(); }
        const int total = count.value(0).toInt(); count.finish();
        QSqlQuery q(db); q.prepare("SELECT scope FROM requests GROUP BY scope ORDER BY MIN(id),scope LIMIT ? OFFSET ?");
        q.addBindValue(limit); q.addBindValue(offset);
        if (!q.exec()) { db.rollback(); return unavailable(); }
        QStringList selected; while (q.next()) selected.append(q.value(0).toString());
        if (q.lastError().isValid()) { db.rollback(); return unavailable(); } q.finish();
        QJsonArray items;
        for (const auto &scope : selected) {
            Snapshot current;
            if (!validScope(scope) || !snapshot(scope, &current)) { db.rollback(); return unavailable(); }
            items.append(QJsonObject{{"scope", scope}, {"active", scope == activeScope}, {"count", QString::number(current.count)},
                {"bytes", QString::number(current.bytes)}, {"isolatedCount", QString::number(current.isolated)},
                {"firstId", current.first}, {"lastId", current.last}, {"oldestAt", current.oldest}, {"newestAt", current.newest},
                {"contentWatermark", current.watermark}});
        }
        if (!db.commit()) { db.rollback(); return unavailable(); }
        return {200, {}, {}, {{"items", items}, {"offset", offset}, {"limit", limit}, {"total", total},
            {"activeScope", activeScope.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(activeScope)}}};
    }
    QueueResult records(const QString &scope, const QString &after, int limit) {
        if (!validScope(scope) || !cursor(after) || !pagination(0, limit)) return reject(400, "INVALID_QUERY", "scope、游标或分页无效。");
        if (!available || !db.transaction()) return unavailable();
        Snapshot current; if (!snapshot(scope, &current)) { db.rollback(); return unavailable(); }
        QSqlQuery q(db); q.prepare("SELECT id,channel,substr(CAST(payload AS BLOB),1,32768),length(CAST(payload AS BLOB)),sha256,"
            "stored_at,attempts,last_error,isolated,id=(SELECT MIN(h.id) FROM requests h WHERE h.scope=r.scope AND h.channel=r.channel AND h.isolated=0) "
            "FROM requests r WHERE scope=? AND id>? ORDER BY id LIMIT ?");
        q.addBindValue(scope); q.addBindValue(after); q.addBindValue(limit + 1);
        if (!q.exec()) { db.rollback(); return unavailable(); }
        QJsonArray items; QString next; int exportBytes = 0;
        while (q.next()) {
            const auto raw = q.value(2).toByteArray();
            if (items.size() >= limit || exportBytes + raw.size() > 1024 * 1024) {
                if (!items.isEmpty()) next = items.last().toObject().value("id").toString(); break;
            }
            const bool truncated = q.value(3).toLongLong() > raw.size();
            const QString actual = truncated ? QString{} : QString::fromLatin1(QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex());
            QJsonParseError error; const auto payload = QJsonDocument::fromJson(raw, &error);
            const bool valid = !truncated && actual == q.value(4).toString() && error.error == QJsonParseError::NoError
                && payload.isObject() && minimumEnvelope(payload.object());
            exportBytes += raw.size();
            items.append(QJsonObject{{"id", q.value(0).toString()}, {"channelId", q.value(1).toString()},
                {"payloadBase64", QString::fromLatin1(raw.toBase64())}, {"sha256", q.value(4).toString()},
                {"actualSha256", actual.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(actual)},
                {"bytes", q.value(3).toString()}, {"storedAt", q.value(5).toString()}, {"attempts", q.value(6).toInt()},
                {"lastError", q.value(7).toString()}, {"isolated", q.value(8).toLongLong() != 0}, {"valid", valid},
                {"head", q.value(9).toBool() && q.value(8).toLongLong() == 0}, {"exportTruncated", truncated}});
        }
        if (q.lastError().isValid()) { db.rollback(); return unavailable(); }
        q.finish(); if (!db.commit()) { db.rollback(); return unavailable(); }
        return {200, {}, {}, {{"scope", scope}, {"after", after}, {"limit", limit}, {"items", items},
            {"nextAfter", next.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(next)},
            {"contentWatermark", current.watermark}, {"exportBytes", exportBytes}, {"consistentSnapshot", false}}};
    }
    QJsonObject disposition(QSqlQuery &q) {
        return {{"id", q.value(0).toString()}, {"time", q.value(1).toString()}, {"action", q.value(2).toString()},
            {"scope", q.value(3).toString()}, {"channelId", q.value(4).toString().isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(q.value(4).toString())},
            {"watermark", q.value(5).toString()}, {"reason", q.value(6).toString()}, {"traceId", q.value(7).toString()},
            {"actor", q.value(8).toString()}, {"records", q.value(9).toString()}, {"bytes", q.value(10).toString()},
            {"firstId", q.value(11).toString()}, {"lastId", q.value(12).toString()}};
    }
    QueueResult dispositions(int offset, int limit) {
        if (!pagination(offset, limit)) return reject(400, "INVALID_PAGINATION", "分页无效。");
        if (!available || !db.transaction()) return unavailable();
        QSqlQuery count(db); if (!count.exec("SELECT COUNT(*) FROM dispositions") || !count.next()) { db.rollback(); return unavailable(); }
        const int total = count.value(0).toInt(); count.finish();
        QSqlQuery q(db); q.prepare("SELECT id,time,action,scope,channel,watermark,reason,trace,actor,records,bytes,first_id,last_id FROM dispositions ORDER BY id DESC LIMIT ? OFFSET ?");
        q.addBindValue(limit); q.addBindValue(offset); if (!q.exec()) { db.rollback(); return unavailable(); }
        QJsonArray items; while (q.next()) items.append(disposition(q));
        if (q.lastError().isValid()) { db.rollback(); return unavailable(); } q.finish();
        if (!db.commit()) { db.rollback(); return unavailable(); }
        return {200, {}, {}, {{"items", items}, {"offset", offset}, {"limit", limit}, {"total", total}}};
    }
    QueueResult dispose(const QString &action, const QString &scope, const QString &channel, const QString &watermark,
                        const QString &reason, const QString &trace, const Protection &protection) {
        if (!QStringList{"discardScope", "quarantineHead"}.contains(action) || !validScope(scope) || !validScope(watermark)
            || reason.trimmed().isEmpty() || reason.size() > 256 || trace.isEmpty() || trace.size() > 128
            || (action == "quarantineHead" ? !identifier(channel) : !channel.isEmpty())
            || (!protection.activeScope.isEmpty() && !validScope(protection.activeScope)))
            return reject(400, "INVALID_REQUEST", "处置动作、scope、内容水位、原因或追踪标识无效。");
        if (action == "discardScope" && scope == protection.activeScope)
            return reject(409, "ACTIVE_SCOPE_PROTECTED", "活动配置 scope 不能丢弃。请先恢复或应用其他配置。");
        if (!available || !db.transaction()) return unavailable();
        Snapshot current; if (!snapshot(scope, &current)) { db.rollback(); return unavailable(); }
        if (current.watermark.isNull()) { db.rollback(); return reject(409, "QUEUE_EXPORT_INCOMPLETE", "scope 含超限正文，不能安全比较完整内容；请保留原库离线核查。"); }
        if (current.watermark.toString() != watermark) { db.rollback(); return reject(409, "QUEUE_CONTENT_CONFLICT", "队列内容已变化，请重新导出并核对内容水位。"); }
        if (current.count == 0) { db.rollback(); return reject(404, "QUEUE_SCOPE_NOT_FOUND", "scope 已无记录。"); }
        QString first = current.first, last = current.last; qint64 affected = current.count, bytes = current.bytes;
        if (action == "quarantineHead") {
            QSqlQuery head(db); head.prepare("SELECT id,CAST(payload AS BLOB),sha256,MAX(bytes,length(CAST(payload AS BLOB))) FROM requests WHERE scope=? AND channel=? AND isolated=0 ORDER BY id LIMIT 1");
            head.addBindValue(scope); head.addBindValue(channel);
            if (!head.exec()) { db.rollback(); return unavailable(); }
            if (!head.next()) { db.rollback(); return head.lastError().isValid() ? unavailable() : reject(404, "QUEUE_HEAD_NOT_FOUND", "目标已无待重放队首。"); }
            first = last = head.value(0).toString(); bytes = head.value(3).toLongLong(); affected = 1;
            const auto raw = head.value(1).toByteArray(); QJsonParseError error;
            const auto payload = QJsonDocument::fromJson(raw, &error);
            const bool valid = QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()) == head.value(2).toString()
                && error.error == QJsonParseError::NoError && payload.isObject() && minimumEnvelope(payload.object());
            if (valid) { db.rollback(); return reject(409, "QUEUE_HEAD_VALID", "队首摘要和最低封装有效，不能按坏队首隔离。引用问题须恢复精确配置后核查。"); }
            head.finish();
        }
        for (const auto &id : protection.inFlightIds) {
            QSqlQuery inFlight(db); inFlight.prepare("SELECT 1 FROM requests WHERE scope=? AND id=?");
            inFlight.addBindValue(scope); inFlight.addBindValue(id);
            if (!inFlight.exec()) { db.rollback(); return unavailable(); }
            if (inFlight.next() && (action == "discardScope" || id == first)) {
                db.rollback(); return reject(409, "QUEUE_IN_FLIGHT", "目标请求正在执行，原记录不能处置。");
            }
            if (inFlight.lastError().isValid()) { db.rollback(); return unavailable(); }
        }
        QSqlQuery change(db);
        if (action == "discardScope") { change.prepare("DELETE FROM requests WHERE scope=?"); change.addBindValue(scope); }
        else { change.prepare("UPDATE requests SET isolated=1 WHERE scope=? AND channel=? AND id=? AND isolated=0");
            change.addBindValue(scope); change.addBindValue(channel); change.addBindValue(first); }
        if (!change.exec() || change.numRowsAffected() != affected) { db.rollback(); return unavailable(); }
        const QString time = utc();
        QSqlQuery audit(db); audit.prepare("INSERT INTO dispositions(time,action,scope,channel,watermark,reason,trace,actor,records,bytes,first_id,last_id) VALUES(?,?,?,?,?,?,?,'single-admin-token',?,?,?,?)");
        const QString auditChannel = channel.isNull() ? QStringLiteral("") : channel;
        for (const auto &value : {time, action, scope, auditChannel, watermark, reason, trace}) audit.addBindValue(value);
        audit.addBindValue(affected); audit.addBindValue(bytes); audit.addBindValue(first); audit.addBindValue(last);
        if (!audit.exec()) { db.rollback(); return unavailable(); }
        QJsonObject receipt{{"id", audit.lastInsertId().toString()}, {"time", time}, {"action", action}, {"scope", scope},
            {"channelId", channel.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(channel)}, {"watermark", watermark},
            {"reason", reason}, {"traceId", trace}, {"actor", "single-admin-token"}, {"records", QString::number(affected)},
            {"bytes", QString::number(bytes)}, {"firstId", first}, {"lastId", last}};
        QSqlQuery save(db); save.prepare("INSERT OR REPLACE INTO meta(key,value) VALUES('lastDisposition',?)");
        save.addBindValue(QString::fromUtf8(QJsonDocument(receipt).toJson(QJsonDocument::Compact)));
        Snapshot remaining;
        if (!save.exec() || !exec("DELETE FROM dispositions WHERE id NOT IN (SELECT id FROM dispositions ORDER BY id DESC LIMIT 1000)")
            || !snapshot(scope, &remaining) || !db.commit()) {
            db.rollback(); return unavailable();
        }
        emit owner->changed();
        return {200, {}, {}, {{"disposition", receipt}, {"scope", scope}, {"contentWatermark", remaining.watermark},
            {"remainingCount", QString::number(remaining.count)}, {"remainingBytes", QString::number(remaining.bytes)}}};
    }
    DurableForwardQueue *owner;Limits limits;QObject *worker;QThread thread;QSqlDatabase db;
    bool available=false;QString directory,lastError;quint64 rejected=0;
};

DurableForwardQueue::DurableForwardQueue(QObject *parent):DurableForwardQueue(Limits{},parent){}
DurableForwardQueue::DurableForwardQueue(Limits limits,QObject *parent):QObject(parent),m_impl(std::make_unique<Impl>(this,limits)){}
DurableForwardQueue::~DurableForwardQueue()=default;
bool DurableForwardQueue::open(const QString &path,QString *error){bool result=false;m_impl->call([&]{result=m_impl->open(path,error);});return result;}
bool DurableForwardQueue::append(const QString &scope,const QString &channel,const QJsonObject &payload,QString *error){bool result=false;m_impl->call([&]{result=m_impl->append(scope,channel,payload,error);});return result;}
QJsonArray DurableForwardQueue::heads(const QString &scope){QJsonArray result;m_impl->call([&]{result=m_impl->heads(scope);});return result;}
bool DurableForwardQueue::complete(const QString &scope,const QString &channel,const QString &id,const QString &evidence,QString *error){bool result=false;m_impl->call([&]{result=m_impl->complete(scope,channel,id,evidence,error);});return result;}
void DurableForwardQueue::failed(const QString &id,const QString &message){m_impl->call([&]{m_impl->failed(id,message);});}
QJsonObject DurableForwardQueue::status(const QString &scope){QJsonObject result;m_impl->call([&]{result=m_impl->status(scope);});return result;}
DurableForwardQueue::Result DurableForwardQueue::scopeIds(){Result result;m_impl->call([&]{result=m_impl->scopeIds();});return result;}
DurableForwardQueue::Result DurableForwardQueue::scopes(const QString &activeScope,int offset,int limit){Result result;m_impl->call([&]{result=m_impl->scopes(activeScope,offset,limit);});return result;}
DurableForwardQueue::Result DurableForwardQueue::records(const QString &scope,const QString &after,int limit){Result result;m_impl->call([&]{result=m_impl->records(scope,after,limit);});return result;}
DurableForwardQueue::Result DurableForwardQueue::dispositions(int offset,int limit){Result result;m_impl->call([&]{result=m_impl->dispositions(offset,limit);});return result;}
DurableForwardQueue::Result DurableForwardQueue::dispose(const QString &action,const QString &scope,const QString &channel,const QString &watermark,const QString &reason,const QString &trace,const Protection &protection){Result result;m_impl->call([&]{result=m_impl->dispose(action,scope,channel,watermark,reason,trace,protection);});return result;}
} // namespace PowerCommForwarder
