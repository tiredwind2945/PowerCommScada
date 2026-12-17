#include "localsoejournal.h"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <algorithm>
#include <limits>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace PowerCommForwarder {
namespace {
constexpr int Batch = 128;
constexpr int MaxPending = 16384;
constexpr qint64 PendingBytes = 16 * 1024 * 1024;
constexpr int MaxEvent = 8192;
constexpr qsizetype PageBytes = 384 * 1024;
constexpr quint64 CounterMax = std::numeric_limits<qint64>::max();

QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
quint64 boundedAdd(quint64 a, quint64 b) { return a + qMin(b,CounterMax-a); }
bool privateDatabaseFile(const QString &path) {
    const QFileInfo f(path);
    return !f.isSymLink() && (!f.exists() || (f.isFile()
        && !(f.permissions() & (QFile::ReadGroup|QFile::WriteGroup|QFile::ExeGroup
            |QFile::ReadOther|QFile::WriteOther|QFile::ExeOther))
#ifdef Q_OS_UNIX
        && f.ownerId()==uint(geteuid())
#endif
    ));
}
}

class LocalSoeJournal::Storage {
public:
    Storage(Limits limits, std::function<qint64()> clock) : limits(limits), clock(std::move(clock)) {
        view.epoch=uuid();
    }
    ~Storage() {
        const auto name=db.connectionName();
        db.close(); db={};
        if (!name.isEmpty()) QSqlDatabase::removeDatabase(name);
    }
    bool sql(const QString &s) { QSqlQuery q(db); return q.exec(s); }
    QVariant scalar(const QString &s) {
        QSqlQuery q(db);
        return q.exec(s) && q.next() ? q.value(0) : QVariant{};
    }
    void open(const QString &path) {
        const QFileInfo f(path);
        for (const QString &suffix : {QString(),QString("-journal"),QString("-wal"),QString("-shm")})
            if (!privateDatabaseFile(path+suffix)) return;
        const auto pageLimit=qBound(4,limits.databasePages,int(DatabaseBytes/4096));
        if (!f.isAbsolute() || f.size()>qint64(pageLimit)*4096) return;
        db=QSqlDatabase::addDatabase("QSQLITE","local-soe-"+uuid());
        db.setDatabaseName(path);
        db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=50");
        if (!db.open() || !QFile::setPermissions(path,QFile::ReadOwner|QFile::WriteOwner)
            || !sql("PRAGMA page_size=4096") || scalar("PRAGMA page_size").toInt()!=4096
            || scalar("PRAGMA journal_mode=DELETE").toString().compare("delete",Qt::CaseInsensitive)!=0
            || !sql("PRAGMA synchronous=FULL")
            || scalar(QStringLiteral("PRAGMA max_page_count=%1").arg(pageLimit)).toInt()!=pageLimit) return;
        const auto schema=scalar("PRAGMA user_version");
        if (!schema.isValid() || (schema.toInt()!=0 && schema.toInt()!=1)) return;
        if (schema.toInt()==0) {
            if (scalar("SELECT COUNT(*) FROM sqlite_master WHERE name NOT LIKE 'sqlite_%'").toString()!="0"
                || !db.transaction()) return;
            QSqlQuery insert(db);
            if (!sql("CREATE TABLE state(id INTEGER PRIMARY KEY CHECK(id=1), epoch TEXT NOT NULL, "
                     "first_seq INTEGER NOT NULL, next_seq INTEGER NOT NULL, bytes INTEGER NOT NULL, "
                     "dropped INTEGER NOT NULL, rejected INTEGER NOT NULL, last_ms INTEGER NOT NULL, "
                     "dirty INTEGER NOT NULL, interrupted INTEGER NOT NULL)")
                || !sql("CREATE TABLE events(seq INTEGER PRIMARY KEY, received_ms INTEGER NOT NULL, point_id TEXT NOT NULL, payload BLOB NOT NULL, bytes INTEGER NOT NULL)")
                || !insert.prepare("INSERT INTO state VALUES(1,?,1,1,0,0,0,0,0,0)")) { db.rollback(); return; }
            insert.addBindValue(view.epoch);
            if (!insert.exec() || !sql("PRAGMA user_version=1") || !db.commit()) { db.rollback(); return; }
        }
        QSqlQuery q(db);
        if (!q.exec("SELECT epoch,first_seq,next_seq,bytes,dropped,rejected,last_ms,dirty,interrupted FROM state WHERE id=1") || !q.next()) return;
        const auto epoch=q.value(0).toString();
        if (epoch.isEmpty() || QUuid(epoch).isNull() || q.value(1).toLongLong()<1
            || q.value(2).toLongLong()<q.value(1).toLongLong() || q.value(3).toLongLong()<0
            || q.value(4).toLongLong()<0 || q.value(5).toLongLong()<0) return;
        Status persisted;
        persisted.epoch=epoch; persisted.first=q.value(1).toULongLong(); persisted.next=q.value(2).toULongLong();
        const auto persistedBytes=q.value(3).toLongLong();
        persisted.dropped=q.value(4).toULongLong(); persisted.rejected=q.value(5).toULongLong();
        const auto persistedTime=q.value(6).toLongLong();
        persisted.pastUncleanShutdown=q.value(7).toBool()||q.value(8).toBool();
        q.finish();
        if (persisted.retained()>MaximumRecords || persistedBytes>DatabaseBytes
            || !q.exec("SELECT COUNT(*),COALESCE(MIN(seq),0),COALESCE(MAX(seq),0),COALESCE(SUM(bytes),0) FROM events")
            || !q.next() || q.value(0).toULongLong()!=persisted.retained()
            || q.value(3).toLongLong()!=persistedBytes
            || (persisted.retained() && (q.value(1).toULongLong()!=persisted.first || q.value(2).toULongLong()!=persisted.next-1))) return;
        q.finish();
        if (persisted.retained()) {
            persisted.oldestRetainedMs=scalar("SELECT received_ms FROM events ORDER BY seq LIMIT 1").toLongLong();
            persisted.newestRetainedMs=scalar("SELECT received_ms FROM events ORDER BY seq DESC LIMIT 1").toLongLong();
            if (persisted.oldestRetainedMs<=0 || persisted.newestRetainedMs<persisted.oldestRetainedMs) return;
        }
        view=persisted; bytes=persistedBytes; last=persistedTime;
        if (!sql(view.pastUncleanShutdown ? "UPDATE state SET dirty=1,interrupted=1 WHERE id=1"
                                         : "UPDATE state SET dirty=1 WHERE id=1")) return;
        view.ready=true;
        write({},0);
    }

    bool write(const QVector<Entry> &batch, quint64 rejected) {
        if (!view.ready) return false;
        const auto fail=[this] { db.rollback(); view.ready=false; return false; };
        if (quint64(batch.size())>CounterMax-view.next || !db.transaction()) return fail();
        const qint64 now=qMax(last,clock());
        const qint64 cutoff=now-limits.retentionMs;
        auto future=view;
        future.rejected=boundedAdd(future.rejected,rejected);
        qint64 liveBytes=bytes;
        for (const auto &entry : batch) liveBytes+=entry.payload.size()+entry.pointId.toUtf8().size();
        const auto incoming=quint64(batch.size());
        // Trim a prefix before inserting, so mature file pages are reusable.
        QSqlQuery row(db);
        if (!row.exec("SELECT seq,received_ms,bytes FROM events ORDER BY seq")) return fail();
        while (row.next()) {
            if (row.value(1).toLongLong()>cutoff && view.next+incoming-future.first<=quint64(limits.records)
                && liveBytes<=limits.payloadBytes) break;
            if (row.value(0).toULongLong()!=future.first) return fail();
            ++future.first; liveBytes-=row.value(2).toLongLong();
        }
        if (row.lastError().isValid()) return fail();
        row.finish();
        if (incoming>quint64(limits.records) || liveBytes>limits.payloadBytes) return fail();
        if (future.first!=view.first) {
            future.dropped=boundedAdd(future.dropped,future.first-view.first);
            QSqlQuery trim(db); trim.prepare("DELETE FROM events WHERE seq < ?");
            trim.addBindValue(qint64(future.first));
            if (!trim.exec()) return fail();
        }
        QSqlQuery insert(db);
        if (!batch.isEmpty() && !insert.prepare("INSERT INTO events VALUES(?,?,?,?,?)")) return fail();
        for (const auto &item : batch) {
            insert.bindValue(0,qint64(future.next++)); insert.bindValue(1,now);
            insert.bindValue(2,item.pointId); insert.bindValue(3,item.payload);
            insert.bindValue(4,item.payload.size()+item.pointId.toUtf8().size());
            if (!insert.exec()) return fail();
        }
        insert.finish();
        if (!future.retained()) future.oldestRetainedMs=future.newestRetainedMs=0;
        else {
            if (!batch.isEmpty()) future.newestRetainedMs=now;
            if (!view.retained() || future.first!=view.first) {
                future.oldestRetainedMs=scalar("SELECT received_ms FROM events ORDER BY seq LIMIT 1").toLongLong();
                if (future.oldestRetainedMs<=0) return fail();
            }
        }
        const bool changed=!batch.isEmpty() || rejected || view.first!=future.first;
        if (changed) {
            QSqlQuery update(db);
            update.prepare("UPDATE state SET first_seq=?,next_seq=?,bytes=?,dropped=?,rejected=?,last_ms=? WHERE id=1");
            update.addBindValue(qint64(future.first)); update.addBindValue(qint64(future.next));
            update.addBindValue(liveBytes); update.addBindValue(qint64(future.dropped));
            update.addBindValue(qint64(future.rejected)); update.addBindValue(now);
            if (!update.exec()) return fail();
        }
        if (!db.commit()) return fail();
        view=future; bytes=liveBytes;
        if (changed) last=now;
        return true;
    }

    Page read(const QString &epoch,quint64 after) {
        if (!view.ready) return {view,"SOE_STORAGE_UNAVAILABLE",{}};
        if (view.retained() && view.oldestRetainedMs<=qMax(last,clock())-limits.retentionMs && !write({},0))
            return {view,"SOE_STORAGE_UNAVAILABLE",{}};
        if (epoch!=view.epoch || after<view.first-1 || after>=view.next)
            return {view,"RESYNC_REQUIRED",{}};
        const auto unavailable=[this]() -> Page { view.ready=false; return {view,"SOE_STORAGE_UNAVAILABLE",{}}; };
        QSqlQuery q(db);
        if (!q.prepare("SELECT seq,point_id,payload FROM events WHERE seq>? ORDER BY seq LIMIT 256"))
            return unavailable();
        q.addBindValue(qint64(after));
        if (!q.exec()) return unavailable();
        Page page{view,"OK",{}};
        qsizetype used=0;
        auto expected=after;
        while (q.next()) {
            const auto data=q.value(2).toByteArray();
            const auto id=q.value(1).toString();
            const auto estimate=data.size()+id.toUtf8().size()+128;
            if (!page.events.isEmpty() && used+estimate>PageBytes) break;
            const auto doc=QJsonDocument::fromJson(data);
            if (q.value(0).toULongLong()!=++expected || !doc.isObject() || id.isEmpty())
                return unavailable();
            const auto sequence=QString::number(expected);
            auto current=doc.object(); current["sequence"]=sequence;
            page.events.append(QJsonObject{{"sequence",sequence},{"id",id},{"current",current}});
            used+=estimate;
        }
        if (q.lastError().isValid() || (page.events.isEmpty() && after!=view.next-1)) return unavailable();
        return page;
    }

    Limits limits;
    std::function<qint64()> clock;
    Status view;
    QSqlDatabase db;
    qint64 bytes=0,last=0;
};

LocalSoeJournal::LocalSoeJournal(QObject *parent)
    : LocalSoeJournal(Limits{},QDateTime::currentMSecsSinceEpoch,parent) {}
LocalSoeJournal::LocalSoeJournal(Limits limits,std::function<qint64()> clock,QObject *parent)
    : QObject(parent), m_storage(std::make_unique<Storage>(limits,std::move(clock))) {
    m_status.epoch=uuid();
    m_flush.setSingleShot(true);
    connect(&m_flush,&QTimer::timeout,this,&LocalSoeJournal::flush);
    m_expire.setInterval(60000);
    connect(&m_expire,&QTimer::timeout,this,[this] { m_prune=true; arrangeFlush(); });
}
LocalSoeJournal::~LocalSoeJournal() { close(); }
bool LocalSoeJournal::open(const QString &path) {
    if (m_worker || m_closing) return false;
    m_worker=new QObject; m_worker->moveToThread(&m_thread);
    connect(&m_thread,&QThread::finished,m_worker,&QObject::deleteLater);
    m_thread.start();
    QMetaObject::invokeMethod(m_worker,[this,path] { m_storage->open(path); m_status=m_storage->view; },
                              Qt::BlockingQueuedConnection);
    m_expire.start();
    return m_status.ready;
}
LocalSoeJournal::Status LocalSoeJournal::status() const {
    auto result=m_status;
    result.rejected=boundedAdd(result.rejected,boundedAdd(m_pendingRejected,m_inFlightRejected));
    return result;
}
void LocalSoeJournal::noteRejected(quint64 n) {
    m_pendingRejected=boundedAdd(m_pendingRejected,n);
    arrangeFlush();
}
void LocalSoeJournal::reject() { noteRejected(1); }
void LocalSoeJournal::append(const QString &pointId,const QJsonObject &event) {
    if (!m_status.ready || m_closing || m_pending.size()>=MaxPending) { reject(); return; }
    auto payload=QJsonDocument(event).toJson(QJsonDocument::Compact);
    const auto bytes=payload.size()+pointId.toUtf8().size();
    if (bytes>MaxEvent || bytes>PendingBytes-m_pendingBytes || pointId.isEmpty() || pointId.size()>64) {
        reject(); return;
    }
    m_pendingBytes+=bytes;
    m_pending.enqueue({pointId,std::move(payload)});
    arrangeFlush();
}
void LocalSoeJournal::arrangeFlush() {
    if (!m_busy && m_status.ready && !m_closing && !m_flush.isActive()
        && (!m_pending.isEmpty() || m_pendingRejected || m_prune))
        m_flush.start(m_pending.size()>=Batch?0:20);
}
void LocalSoeJournal::flush() {
    if (m_busy || !m_status.ready || m_closing) return;
    m_busy=true; m_prune=false;
    QVector<Entry> batch;
    const auto count=qMin<qsizetype>(Batch,m_pending.size());
    batch.reserve(count);
    for (qsizetype i=0;i<count;++i) {
        auto item=m_pending.dequeue();
        m_pendingBytes-=item.payload.size()+item.pointId.toUtf8().size();
        batch.append(std::move(item));
    }
    m_inFlightRejected=m_pendingRejected; m_pendingRejected=0;
    QMetaObject::invokeMethod(m_worker,[this,batch=std::move(batch),rejected=m_inFlightRejected] {
        const bool ok=m_storage->write(batch,rejected);
        QMetaObject::invokeMethod(this,[this,stats=m_storage->view,ok,lost=quint64(batch.size())+rejected] {
            if (m_closing) return;
            m_status=stats; m_busy=false; m_inFlightRejected=0;
            if (!ok) {
                noteRejected(boundedAdd(lost,quint64(m_pending.size())));
                m_pending.clear(); m_pendingBytes=0;
            }
            arrangeFlush();
        },Qt::QueuedConnection);
    },Qt::QueuedConnection);
}
void LocalSoeJournal::read(const QString &epoch,quint64 after,ReadCallback callback) {
    if (!m_status.ready || m_closing) { callback({status(),"SOE_STORAGE_UNAVAILABLE",{}}); return; }
    if (m_reading) { callback({status(),"WORKER_BUSY",{}}); return; }
    m_reading=true;
    QMetaObject::invokeMethod(m_worker,[this,epoch,after,callback=std::move(callback)] {
        auto page=m_storage->read(epoch,after);
        QMetaObject::invokeMethod(this,[this,page=std::move(page),callback=std::move(callback)]() mutable {
            if (m_closing) return;
            m_reading=false;
            m_status=page.status;
            if (!m_status.ready && !m_pending.isEmpty()) {
                noteRejected(quint64(m_pending.size()));
                m_pending.clear(); m_pendingBytes=0;
            }
            callback(std::move(page));
        },Qt::QueuedConnection);
    },Qt::QueuedConnection);
}
void LocalSoeJournal::close() {
    if (!m_worker || m_closing) return;
    m_closing=true; m_flush.stop(); m_expire.stop();
    // The worker has settled the earlier queued batch when this executes.
    QMetaObject::invokeMethod(m_worker,[this,pending=std::move(m_pending),rejected=m_pendingRejected]() mutable {
        while (m_storage->view.ready && !pending.isEmpty()) {
            QVector<Entry> batch;
            while (!pending.isEmpty() && batch.size()<Batch) batch.append(pending.dequeue());
            m_storage->write(batch,rejected); rejected=0;
        }
        if (m_storage->view.ready && (!rejected || m_storage->write({},rejected)))
            m_storage->sql("UPDATE state SET dirty=0 WHERE id=1");
        m_storage.reset();
    },Qt::BlockingQueuedConnection);
    m_thread.quit(); m_thread.wait(); m_worker=nullptr;
}
}
