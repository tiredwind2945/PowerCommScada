#pragma once
#include "powercommscada/history/HistoryRetention.h"
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QCryptographicHash>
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
inline DbResult<void> lockGuard(QSqlDatabase &db) {
    const history::HistoryRetentionRecord guard{"head",{},{},"guard",{},
        history::historyRetentionHeadJson({{{},{},"guard"},false,1095,1,{}})};
    const auto unavailable=[](const QSqlQuery &query,const char *stage){
        auto failure=error(DbErrorCode::Unavailable,stage);bool numeric=false;
        const auto native=query.lastError().nativeErrorCode().toUInt(&numeric);
        if(numeric)failure.diagnosticCode+=QStringLiteral("_MYSQL_%1").arg(native);
        return DbResult<void>::failure(std::move(failure));
    };
    // INSERT IGNORE can first take a shared lock on an existing unique key.
    // Concurrent writers would then both upgrade S to X in SELECT FOR UPDATE.
    // Take the exclusive duplicate-key lock immediately without replacing the
    // persisted guard record or its row version; validate those bytes below.
    QSqlQuery insert(db);insert.prepare(QStringLiteral("INSERT INTO history_retention_heads(project_id,point_id,kind,row_version,record_bytes) VALUES ('instance-retention-guard','retention-guard','guard',1,?) ON DUPLICATE KEY UPDATE project_id=project_id"));
    insert.addBindValue(history::encodeHistoryRetentionRecord(guard));
    if(!insert.exec())return unavailable(insert,"HISTORY_RETENTION_GUARD_INSERT");
    QSqlQuery lock(db);
    if(!lock.exec(QStringLiteral("SELECT record_bytes FROM history_retention_heads WHERE project_id='instance-retention-guard' AND point_id='retention-guard' AND kind='guard' FOR UPDATE"))||!lock.next())
        return unavailable(lock,"HISTORY_RETENTION_GUARD_LOCK");
    history::HistoryRetentionRecord decoded;
    if(!history::decodeHistoryRetentionRecord(lock.value(0).toByteArray(),&decoded)||decoded.tableKind!=u"head"||!decoded.projectId.isEmpty()||decoded.kind!=u"guard")
        return DbResult<void>::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_GUARD_INVALID"));
    return DbResult<void>::success();
}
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
