#pragma once
#include "powercommscada/history/HistoryRetention.h"
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QStringList>
namespace powercommscada::persistence::mysql::history_retention {
inline DbError error(DbErrorCode code, const char *reason) {
    return {code,QStringLiteral("历史保留操作未完成，请核查原操作"),QString::fromLatin1(reason),false};
}
inline DbResult<QStringList> captureLockNames(QSqlDatabase &db) {
    QSqlQuery q(db);
    if(!q.exec(QStringLiteral("SELECT DATABASE(),@@lower_case_table_names"))||!q.next()||q.value(0).toString().isEmpty())
        return DbResult<QStringList>::failure(error(DbErrorCode::Unavailable,"RETENTION_CAPTURE_LOCK_ID_UNAVAILABLE"));
    auto database=q.value(0).toString();if(q.value(1).toInt()!=0)database=database.toLower();
    const auto hash=QString::fromLatin1(QCryptographicHash::hash(database.toUtf8(),QCryptographicHash::Sha256).toHex().first(32));
    return DbResult<QStringList>::success({QStringLiteral("powercomm.retention.mutex.")+hash,QStringLiteral("powercomm.retention.backup.")+hash});
}
// SELECT-only coordination, independent of business/retention table existence.
// Acquire before any row locks. Capture takes mutex+marker, deletion mutex only.
// The marker makes inspection distinguish a backup from another cleanup chunk.
class CaptureLease final {
public:
    explicit CaptureLease(QSqlDatabase &database):db(database){}
    CaptureLease(const CaptureLease &)=delete;
    CaptureLease &operator=(const CaptureLease &)=delete;
    ~CaptureLease(){
        for(auto it=owned.crbegin();it!=owned.crend()&&db.isOpen();++it){QSqlQuery q(db);q.prepare(QStringLiteral("SELECT RELEASE_LOCK(?)"));q.addBindValue(*it);
            if(!q.exec()||!q.next()||q.value(0).isNull()||q.value(0).toInt()!=1)db.close();}
    }
    DbResult<void> acquire(bool capture,int waitSeconds=0){
        if(!owned.isEmpty()||waitSeconds<0||waitSeconds>5)return DbResult<void>::failure(error(DbErrorCode::InvalidData,"RETENTION_CAPTURE_LOCK_INVALID"));
        auto names=captureLockNames(db);if(!names){db.close();return DbResult<void>::failure(names.error());}
        QSqlQuery identity(db);if(!identity.exec(QStringLiteral("SELECT CONNECTION_ID()"))||!identity.next()){db.close();return DbResult<void>::failure(error(DbErrorCode::Unavailable,"RETENTION_CAPTURE_LOCK_UNAVAILABLE"));}
        connection=identity.value(0).toULongLong();
        for(int i=0;i<(capture?2:1);++i){QSqlQuery q(db);q.prepare(QStringLiteral("SELECT GET_LOCK(?,?)"));q.addBindValue(names.value()[i]);q.addBindValue(i?0:waitSeconds);
            if(!q.exec()||!q.next()||q.value(0).isNull()){db.close();return DbResult<void>::failure(error(DbErrorCode::Unavailable,"RETENTION_CAPTURE_LOCK_UNAVAILABLE"));}
            if(q.value(0).toInt()!=1)return DbResult<void>::failure(error(DbErrorCode::Conflict,"RETENTION_CAPTURE_LOCK_BUSY"));
            owned.append(names.value()[i]);}
        return verify();
    }
    DbResult<void> verify()const{
        if(owned.isEmpty()||!db.isOpen())return DbResult<void>::failure(error(DbErrorCode::Unavailable,"RETENTION_CAPTURE_LOCK_LOST"));
        for(const auto &name:owned){QSqlQuery q(db);q.prepare(QStringLiteral("SELECT CONNECTION_ID(),IS_USED_LOCK(?)"));q.addBindValue(name);
            if(!q.exec()||!q.next()||q.value(0).toULongLong()!=connection||q.value(1).isNull()||q.value(1).toULongLong()!=connection){
                db.close();return DbResult<void>::failure(error(DbErrorCode::Unavailable,"RETENTION_CAPTURE_LOCK_LOST"));}}
        return DbResult<void>::success();
    }
private:
    QSqlDatabase &db;QStringList owned;quint64 connection=0;
};
inline DbResult<bool> backupCaptureActive(QSqlDatabase &db){
    auto names=captureLockNames(db);if(!names)return DbResult<bool>::failure(names.error());QSqlQuery q(db);q.prepare(QStringLiteral("SELECT IS_USED_LOCK(?)"));q.addBindValue(names.value()[1]);
    if(!q.exec()||!q.next())return DbResult<bool>::failure(error(DbErrorCode::Unavailable,"RETENTION_CAPTURE_LOCK_UNAVAILABLE"));
    return DbResult<bool>::success(!q.value(0).isNull());
}
inline DbResult<void> guardUnavailable(const QSqlQuery &query,const char *stage) {
    auto failure=error(DbErrorCode::Unavailable,stage);
    bool numeric=false;
    const auto native=query.lastError().nativeErrorCode().toUInt(&numeric);
    if(numeric)failure.diagnosticCode+=QStringLiteral("_MYSQL_%1").arg(native);
    failure.retryable=true;
    return DbResult<void>::failure(std::move(failure));
}
inline DbResult<void> insertGuard(QSqlDatabase &db) {
    const history::HistoryRetentionRecord guard{"head",{},{},"guard",{},
        history::historyRetentionHeadJson({{{},{},"guard"},false,1095,1,{}})};
    // INSERT IGNORE can first take a shared lock on an existing unique key.
    // Concurrent writers would then both upgrade S to X in SELECT FOR UPDATE.
    // Take the exclusive duplicate-key lock immediately without replacing the
    // persisted guard record or its row version; validate those bytes below.
    QSqlQuery insert(db);insert.prepare(QStringLiteral("INSERT INTO history_retention_heads(project_id,point_id,kind,row_version,record_bytes) VALUES ('instance-retention-guard','retention-guard','guard',1,?) ON DUPLICATE KEY UPDATE project_id=project_id"));
    insert.addBindValue(history::encodeHistoryRetentionRecord(guard));
    if(!insert.exec())return guardUnavailable(insert,"HISTORY_RETENTION_GUARD_INSERT");
    return DbResult<void>::success();
}
enum class GuardMode { SharedAppend, Exclusive };
inline DbResult<void> lockExistingGuard(QSqlDatabase &db,GuardMode mode) {
    QSqlQuery lock(db);
    const QString sql=QStringLiteral("SELECT row_version,record_bytes FROM history_retention_heads "
        "WHERE project_id='instance-retention-guard' AND point_id='retention-guard' AND kind='guard'");
    if(!lock.exec(sql+(mode==GuardMode::SharedAppend?QStringLiteral(" FOR SHARE"):QStringLiteral(" FOR UPDATE"))))
        return guardUnavailable(lock,"HISTORY_RETENTION_GUARD_LOCK");
    if(!lock.next()){
        if(lock.lastError().isValid())return guardUnavailable(lock,"HISTORY_RETENTION_GUARD_LOCK");
        return DbResult<void>::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_GUARD_MISSING"));
    }
    history::HistoryRetentionRecord decoded;
    if(!history::decodeHistoryRetentionRecord(lock.value(1).toByteArray(),&decoded)
       ||decoded.tableKind!=u"head"||!decoded.projectId.isEmpty()||decoded.kind!=u"guard"
       ||decoded.payload["rowVersion"].toString().toULongLong()!=lock.value(0).toULongLong())
        return DbResult<void>::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_GUARD_INVALID"));
    return DbResult<void>::success();
}
// Retention changes, cleanup, and non-append operations keep their exclusive
// lock. Never call this after taking shared protection in the same transaction.
inline DbResult<void> lockGuard(QSqlDatabase &db) {
    auto inserted=insertGuard(db);
    if(!inserted)return inserted;
    return lockExistingGuard(db,GuardMode::Exclusive);
}
// Called before BEGIN on the repository's own autocommit connection. A new
// database may have no guard yet. The one-time existence probe is not a lease:
// every append has to lock and validate the row again inside its transaction.
inline DbResult<void> prepareAppendGuard(QSqlDatabase &db) {
    QSqlQuery probe(db);
    if(!probe.exec(QStringLiteral("SELECT 1 FROM history_retention_heads "
        "WHERE project_id='instance-retention-guard' AND point_id='retention-guard' AND kind='guard'")))
        return guardUnavailable(probe,"HISTORY_RETENTION_GUARD_PROBE");
    if(probe.next())return DbResult<void>::success();
    if(probe.lastError().isValid())return guardUnavailable(probe,"HISTORY_RETENTION_GUARD_PROBE");
    probe.finish();
    return insertGuard(db);
}
// One scope per transaction. Elapsed time includes the client/server round
// trip. Log no SQL, data, or identifiers. A failed lock has no hold interval.
class AppendGuardTiming final {
public:
    explicit AppendGuardTiming(const char *event):m_event(event){}
    DbResult<void> acquire(QSqlDatabase &db){
        if(category().isDebugEnabled())m_timer.start();
        auto result=lockExistingGuard(db,GuardMode::SharedAppend);
        if(m_timer.isValid()&&result)m_wait=m_timer.nsecsElapsed();
        return result;
    }
    ~AppendGuardTiming(){
        if(m_wait<0)return;
        const auto held=m_timer.nsecsElapsed()-m_wait;
        qCDebug(category)<<m_event<<"guard_wait_us"<<m_wait/1000<<"guard_hold_us"<<held/1000;
    }
private:
    static const QLoggingCategory &category(){
        static const QLoggingCategory log("powercommscada.recovery.inboxTiming",QtWarningMsg);
        return log;
    }
    const char *m_event;
    QElapsedTimer m_timer;
    qint64 m_wait=-1;
};
inline DbResult<void> checkAppendHead(const QByteArray &bytes,const history::HistoryRetentionKey &key,realtime::UtcInstant received) {
    history::HistoryRetentionRecord record;
    if(!history::decodeHistoryRetentionRecord(bytes,&record)||record.tableKind!=u"head"||record.projectId!=key.projectId||record.pointId!=key.pointId||record.kind!=key.kind)
        return DbResult<void>::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_HEAD_INVALID"));
    const auto lower=record.payload.value("retainedFrom");
    if(lower.isObject()) {
        const auto at=lower.toObject();const auto seconds=at.value("seconds").toString().toLongLong();const auto nanos=quint32(at.value("nanos").toInt());
        if(received.seconds<seconds||(received.seconds==seconds&&received.nanos<nanos))
            return DbResult<void>::failure(error(DbErrorCode::Conflict,"HISTORY_RETAINED_INPUT_GAP"));
    }
    return DbResult<void>::success();
}
inline DbResult<void> allowAppend(QSqlDatabase &db,const history::HistoryRetentionKey &key,realtime::UtcInstant received) {
    QSqlQuery q(db);q.prepare(QStringLiteral("SELECT record_bytes FROM history_retention_heads WHERE project_id=? AND point_id=? AND kind=?"));
    q.addBindValue(key.projectId);q.addBindValue(key.pointId);q.addBindValue(key.kind);
    if(!q.exec())return DbResult<void>::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_HEAD_UNAVAILABLE"));
    if(q.next())return checkAppendHead(q.value(0).toByteArray(),key,received);
    if(q.lastError().isValid())return DbResult<void>::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_HEAD_UNAVAILABLE"));
    return DbResult<void>::success();
}
}
