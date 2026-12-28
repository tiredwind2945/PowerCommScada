#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/HistoryRetentionPrivate.h"
#include "../infrastructure/RecoveryObservationStoragePrivate.h"
#include "../infrastructure/ObservationRecoveryEvidenceSqlPrivate.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include <QDateTime>
#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/alarm/AlarmRecoveryCheckpointRecord.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QSqlQuery>
#include <QSqlError>
#include <QSqlDatabase>
#include <QUuid>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <limits>
#include <optional>
namespace powercommscada::persistence::mysql {
namespace R=PowerComm::ForwardWire::Recovery;
namespace W=PowerComm::ForwardWire;
namespace {
Q_LOGGING_CATEGORY(inboxTiming, "powercommscada.recovery.inboxTiming", QtWarningMsg)
DbError error(DbErrorCode c=DbErrorCode::Unavailable,const char *reason="RECOVERY_OBSERVATION_INBOX_FAILED"){return {c,QStringLiteral("告警观测持久输入未确认"),QString::fromLatin1(reason),c==DbErrorCode::Unavailable||c==DbErrorCode::Timeout||c==DbErrorCode::CommitResultUnknown};}
alarm::RecoveryObservationStream row(QSqlQuery &q){return {q.value(0).toString(),QJsonDocument::fromJson(q.value(1).toByteArray()).object(),q.value(2).toULongLong(),q.value(3).toULongLong(),q.value(4).toULongLong(),q.value(5).toULongLong(),q.value(6).toString(),q.value(7).toInt()==1,q.value(8).toULongLong(),q.value(9).toULongLong(),q.value(10).toULongLong(),q.value(11).toString(),q.value(12).toInt(),q.value(13).toULongLong(),q.value(14).toULongLong(),q.value(15).isNull()?QJsonObject{}:QJsonDocument::fromJson(q.value(15).toByteArray()).object()};}
bool valid(const alarm::RecoveryObservationStream &s){return W::identifier(s.streamId)&&R::context(s.context)&&s.nextSequence&&s.rowVersion&&W::identifier(s.checkpointId)&&((s.recordSchemaVersion==1&&!s.lastFenceSequence&&!s.lastFenceMonotonicNanos&&s.sourcePositions.isEmpty())||(s.recordSchemaVersion==2&&s.lastFenceSequence<s.nextSequence&&s.lastFenceMonotonicNanos<=s.lastMonotonicNanos&&(s.lastFenceSequence||!s.lastFenceMonotonicNanos)&&R::sourcePositions(s.sourcePositions,s.nextSequence,s.lastStoreSequence,s.lastMonotonicNanos))) && ((!s.consumerRetainedFrom&&!s.consumerNextSequence&&!s.consumerRowVersion&&s.consumerInstallationId.isEmpty())||(s.consumerRetainedFrom>1&&s.consumerNextSequence>=s.consumerRetainedFrom&&s.consumerNextSequence<=s.nextSequence&&s.consumerRowVersion&&W::identifier(s.consumerInstallationId)));}
}
class MySqlRecoveryObservationRepository::Impl {
public:ThreadBoundResource owner;QString name="recovery-observations-"+QUuid::createUuid().toString(QUuid::WithoutBraces);QSqlDatabase db;
    bool appendGuardPrepared=false;
    // One inactive fixed-size statement per writer connection. Never retain
    // a query per stream, per tail size, or across a reconnect.
    std::optional<QSqlQuery> fullInsert;
    void close() { fullInsert.reset(); db.close(); }
    ~Impl(){close();db={};removeMySqlDatabase(name);}
};
MySqlRecoveryObservationRepository::MySqlRecoveryObservationRepository(std::unique_ptr<Impl> p):m_impl(std::move(p)){}
MySqlRecoveryObservationRepository::~MySqlRecoveryObservationRepository()=default;
DbResult<std::unique_ptr<MySqlRecoveryObservationRepository>> MySqlRecoveryObservationRepository::connect(const MySqlProbeConfig &c,QStringView password){
    using Out=DbResult<std::unique_ptr<MySqlRecoveryObservationRepository>>;
    QElapsedTimer connectionTimer;if(inboxTiming().isDebugEnabled())connectionTimer.start();
    if(c.host.trimmed().isEmpty()||!c.port||c.databaseName.trimmed().isEmpty()||c.username.trimmed().isEmpty())return Out::failure(error(DbErrorCode::InvalidData));
    auto p=std::make_unique<Impl>();p->db=registerMySqlDatabase(p->name);p->db.setHostName(c.host);p->db.setPort(c.port);p->db.setDatabaseName(c.databaseName);
    p->db.setConnectOptions(c.connectOptions+QStringLiteral(";MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5;MYSQL_OPT_RECONNECT=FALSE"));
    if(!p->db.open(c.username,password.toString()))return Out::failure(error());QSqlQuery setup(p->db);
    if(!setup.exec(QStringLiteral("SET time_zone = '+00:00'"))||!setup.exec(QStringLiteral("SET SESSION innodb_lock_wait_timeout=5")))return Out::failure(error());
    if(connectionTimer.isValid())qCDebug(inboxTiming)<<"RECOVERY_CONNECTION_TIMING"<<"connect_us"<<connectionTimer.nsecsElapsed()/1000;
    return Out::success(std::unique_ptr<MySqlRecoveryObservationRepository>(new MySqlRecoveryObservationRepository(std::move(p))));
}
DbResult<alarm::RecoveryObservationReceipt> MySqlRecoveryObservationRepository::persist(const QString &stream,const QJsonArray &records){
    return persistRecords(stream,records,nullptr);
}
DbResult<alarm::RecoveryObservationReceipt> MySqlRecoveryObservationRepository::persistGroup(const R::ValidatedGroup &group){
    return persistRecords(group.streamId(),group.records(),&group);
}
DbResult<alarm::RecoveryObservationReceipt> MySqlRecoveryObservationRepository::persistRecords(
    const QString &stream,const QJsonArray &records,const R::ValidatedGroup *group){
    QElapsedTimer timing;
    timing.start();
    const bool timed=inboxTiming().isDebugEnabled();
    using Out=DbResult<alarm::RecoveryObservationReceipt>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());
    const bool grouped=group!=nullptr;
    if(grouped && group->canonicalRecords().size()!=records.size())
        return Out::failure(error(DbErrorCode::InvalidData,"RECOVERY_OBSERVATION_BATCH_INVALID"));
    const auto maximumRecords=grouped?R::MaximumGroupRecords:R::MaximumBatchRecords;
    const auto maximumBytes=grouped?R::MaximumGroupBytes:R::MaximumBatchBytes;
    if(!W::identifier(stream)||records.isEmpty()||records.size()>maximumRecords)
        return Out::failure(error(DbErrorCode::InvalidData,"RECOVERY_OBSERVATION_BATCH_INVALID"));

    // Reuse the very bytes validated and charged at admission. An untrusted
    // single batch still goes through recordWithBytes before any SQL work.
    struct PreparedRecord {
        quint64 sequence,store,mono;
        QByteArray bytes,sha,stored;
    };
    QVector<PreparedRecord> prepared;
    prepared.reserve(records.size());
    qsizetype canonicalBytes=0,storedBytes=0;
    qsizetype remaining=maximumBytes-records.size()-1; // brackets and N-1 commas
    QDeadlineTimer budget(10000);
    QByteArray dictionary;
#ifndef POWERCOMMSCADA_TEST_PLAIN_OBSERVATIONS
    std::optional<observation_storage::GroupEncoder> encoder;
#endif
    QJsonObject context;quint64 first=0,end=0;int recordVersion=0;
    for(const auto &v:records){
        const auto r=v.toObject();
        QByteArray bytes;
        if(grouped)bytes=group->canonicalRecords().at(prepared.size());
        else if(!R::recordWithBytes(r,&bytes))return Out::failure(error(DbErrorCode::InvalidData,"RECOVERY_OBSERVATION_RECORD_INVALID"));
        const auto n=r["sequence"].toString().toULongLong();
        if(r["streamId"]!=QJsonValue(stream)||n==std::numeric_limits<quint64>::max()||(end&&n!=end))return Out::failure(error(DbErrorCode::InvalidData,"RECOVERY_OBSERVATION_BATCH_SEQUENCE_INVALID"));
        if(!first){
            first=n;context=r["context"].toObject();recordVersion=r["schemaVersion"].toInt();
            dictionary=observation_storage::streamDictionary(stream,R::encode(context));
        }
        else if(context!=r["context"].toObject()||recordVersion!=r["schemaVersion"].toInt())return Out::failure(error(DbErrorCode::InvalidData,"RECOVERY_OBSERVATION_BATCH_CONTEXT_MISMATCH"));
        end=n+1;
        if(bytes.size()>remaining)return Out::failure(error(DbErrorCode::InvalidData,"RECOVERY_OBSERVATION_BATCH_INVALID"));
        remaining-=bytes.size();
        auto sha=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
        // Only observations are compressed. Gaps and fences keep their
        // original JSON shape for offline boundary inspection.
        auto stored=bytes;
#ifndef POWERCOMMSCADA_TEST_PLAIN_OBSERVATIONS
        if (r["kind"]==QJsonValue("observation")) {
            if (!encoder) encoder.emplace(dictionary);
            stored=encoder->encode(bytes);
            if (stored.isEmpty())return Out::failure(error(DbErrorCode::InvalidData,"RECOVERY_OBSERVATION_RECORD_INVALID"));
        }
#endif
        canonicalBytes+=bytes.size();storedBytes+=stored.size();
        prepared.append({n,r["storeSequence"].toString().toULongLong(),r["monotonicNanos"].toString().toULongLong(),
                         std::move(bytes),std::move(sha),std::move(stored)});
    }
    if(budget.hasExpired())return Out::failure(error(DbErrorCode::Timeout,"RECOVERY_OBSERVATION_PERSIST_TIMEOUT"));
    const auto decodedNanos=timing.nsecsElapsed();
    auto &db=m_impl->db;
    if(!m_impl->appendGuardPrepared){
        auto ready=history_retention::prepareAppendGuard(db);
        if(!ready)return Out::failure(ready.error());
        m_impl->appendGuardPrepared=true;
    }
    const auto bootstrapNanos=timing.nsecsElapsed();
    if(!db.transaction()){
        m_impl->fullInsert.reset();
        return Out::failure(error(DbErrorCode::Unavailable,"RECOVERY_OBSERVATION_BEGIN_FAILED"));
    }
    const auto begunNanos=timing.nsecsElapsed();
    const auto failError=[&](DbError e){
        m_impl->fullInsert.reset();
        if(!db.rollback())m_impl->close();
        return Out::failure(std::move(e));
    };
    const auto fail=[&](DbErrorCode c,const char *reason){return failError(error(c,reason));};
    qsizetype completedInserts=0;
    const auto reportSqlFailure=[&](const char *stage,const QSqlError &failure){
        auto code=QString::fromLatin1(stage);
        bool numeric=false;
        const auto native=failure.nativeErrorCode().toUInt(&numeric);
        if(numeric)code+=QStringLiteral("_MYSQL_%1").arg(native);
        qCWarning(inboxTiming)<<"RECOVERY_INBOX_FAILURE"<<"stage"<<code
            <<"records"<<records.size()<<"completed_inserts"<<completedInserts
            <<"elapsed_ms"<<timing.elapsed();
        return code;
    };
    const auto failSql=[&](const char *stage,const QSqlQuery &query){
        auto e=error();
        e.diagnosticCode=reportSqlFailure(stage,query.lastError());
        return failError(std::move(e));
    };
    // Only a capture-start batch can create a stream. Choose exclusive
    // protection up front in that case, never upgrade a shared guard.
    const auto guard=history_retention::lockExistingGuard(db,first==1
        ?history_retention::GuardMode::Exclusive:history_retention::GuardMode::SharedAppend);
    const auto guardNanos=timing.nsecsElapsed();
    if (!guard) {
        qCWarning(inboxTiming) << "RECOVERY_GUARD_FAILURE" << "at_ms" << QDateTime::currentMSecsSinceEpoch()
            << "stage" << guard.error().diagnosticCode << "guard_wait_us" << (guardNanos-begunNanos)/1000;
        return failError(guard.error());
    }
    const history::RetentionTarget retainedTarget{"recoveryObservations",context["projectId"].toString(),{},context["nodeId"].toString(),stream};auto baseline=retention_task::verifiedRawBaseline(db,retainedTarget);if(!baseline)return failError(baseline.error());if(baseline.value()&&first<baseline.value()->payload["retainedFrom"].toString().toULongLong())return fail(DbErrorCode::Conflict,"OBSERVATION_RETAINED_INPUT_GAP");
    const auto baselineNanos=timing.nsecsElapsed();
    QSqlQuery q(db);q.prepare("SELECT stream_id,context_bytes,next_sequence,row_version,last_store_sequence,last_monotonic_nanos,checkpoint_id,capture_closed,consumer_retained_from,consumer_next_sequence,consumer_row_version,consumer_installation_id,record_schema_version,last_fence_sequence,last_fence_monotonic_nanos,source_positions_bytes FROM recovery_observation_streams WHERE stream_id=? FOR UPDATE");q.addBindValue(stream);
    if(!q.exec())return failSql("RECOVERY_OBSERVATION_STREAM_READ",q);const bool exists=q.next();alarm::RecoveryObservationStream head;
    const auto streamNanos=timing.nsecsElapsed();
    if(exists){head=row(q);if(!valid(head))return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_HEAD_INVALID");if(head.context!=context||head.recordSchemaVersion!=recordVersion)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_HEAD_CONTEXT_MISMATCH");}else{
        const auto start=records.first().toObject();if(first!=1||start["kind"]!=QJsonValue("gap")||start["reason"]!=QJsonValue("captureStarted")||start["storeSequence"]!=QJsonValue("0")||start["monotonicNanos"]!=QJsonValue("0"))return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_CAPTURE_START_REQUIRED");
        head={stream,context,1,1,0,0,QUuid::createUuid().toString(QUuid::WithoutBraces)};head.recordSchemaVersion=recordVersion;
    }q.finish();if(first>head.nextSequence)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_PREFIX_GAP");if(head.rowVersion==std::numeric_limits<quint64>::max())return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_HEAD_VERSION_EXHAUSTED");
    if(!exists){q.prepare("INSERT INTO recovery_observation_streams(stream_id,project_id,node_id,config_revision,capture_id,monotonic_epoch,context_bytes,next_sequence,row_version,last_store_sequence,last_monotonic_nanos,checkpoint_id,record_schema_version) VALUES(?,?,?,?,?,?,?,1,1,0,0,?,?)");
        q.addBindValue(stream);for(const auto k:{"projectId","nodeId","configRevision","captureId","monotonicEpoch"})q.addBindValue(context[k].toString());q.addBindValue(R::encode(context));q.addBindValue(head.checkpointId);q.addBindValue(recordVersion);if(!q.exec())return failSql("RECOVERY_OBSERVATION_STREAM_INSERT",q);q.finish();}
    const auto loadedNanos=timing.nsecsElapsed();
    // The replay is always a contiguous prefix. Use the stream primary key to
    // bound each read to at most one frame's worth of even maximum-size rows.
    const qsizetype replayed=qsizetype(qMin(end,head.nextSequence)-first);
    constexpr qsizetype pageRows=R::MaximumBatchBytes/R::MaximumRecordBytes;
    static_assert(pageRows>0);
    if(replayed && !q.prepare("SELECT sequence,record_bytes,record_sha256,payload_bytes FROM recovery_observation_inputs "
                              "WHERE stream_id=? AND sequence>=CAST(? AS UNSIGNED) "
                              "AND sequence<CAST(? AS UNSIGNED) ORDER BY sequence"))
        return failSql("RECOVERY_OBSERVATION_DUPLICATE_READ",q);
    for(qsizetype from=0;from<replayed;from+=pageRows){
        if(budget.hasExpired())return fail(DbErrorCode::Timeout,"RECOVERY_OBSERVATION_PERSIST_TIMEOUT");
        const auto to=qMin(replayed,from+pageRows);
        q.bindValue(0,stream);
        q.bindValue(1,QString::number(first+quint64(from)));
        q.bindValue(2,QString::number(first+quint64(to)));
        if(!q.exec())return failSql("RECOVERY_OBSERVATION_DUPLICATE_READ",q);
        for(qsizetype i=from;i<to;++i){
            const auto &item=prepared.at(i);
            if(!q.next()){
                if(q.lastError().isValid())return failSql("RECOVERY_OBSERVATION_DUPLICATE_READ",q);
                return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_DUPLICATE_MISSING");
            }
            if(q.value(0).toULongLong()!=item.sequence)
                return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_DUPLICATE_MISSING");
            const auto stored=q.value(1).toByteArray();
            if(q.value(3).toLongLong()!=stored.size()||observation_storage::decode(stored,dictionary)!=item.bytes
               ||q.value(2).toByteArray()!=item.sha)
                return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_DUPLICATE_MISMATCH");
        }
        q.finish();
    }
    const auto pending=prepared.size()-replayed;
    for(qsizetype i=replayed;i<prepared.size();++i){
        const auto &item=prepared.at(i);
        const auto r=records.at(i).toObject();
        const auto n=item.sequence,store=item.store,mono=item.mono;
        if(budget.hasExpired())return fail(DbErrorCode::Timeout,"RECOVERY_OBSERVATION_PERSIST_TIMEOUT");
        if(head.captureClosed)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_CAPTURE_CLOSED");
        if(n!=head.nextSequence)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_SEQUENCE_MISMATCH");
        if(mono<head.lastMonotonicNanos)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_MONOTONIC_REGRESSION");
        if(r["kind"]==QJsonValue("observation")?store<=head.lastStoreSequence:(r["kind"]==QJsonValue("clockFence")||r["kind"]==QJsonValue("sourceValidity"))?store<head.lastStoreSequence:store!=head.lastStoreSequence)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_STORE_ORDER_MISMATCH");
        const bool fence=r["kind"]==QJsonValue("clockFence")||r["kind"]==QJsonValue("sourceValidity");
        if(head.recordSchemaVersion==2){
            if(head.lastFenceSequence&&mono-head.lastFenceMonotonicNanos>1000000000ULL&&r["kind"]!=QJsonValue("gap"))return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_CLOCK_GAP");
            if(fence){const auto f=r["fence"].toObject();if(f["previousSequence"]!=QJsonValue(QString::number(head.lastFenceSequence))||f["previousMonotonicNanos"]!=QJsonValue(QString::number(head.lastFenceMonotonicNanos)))return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_FENCE_CHAIN_MISMATCH");
                QSet<QString> seen;for(const auto &sv:f["sources"].toArray()){const auto source=sv.toObject();const auto id=source["pointId"].toString();seen.insert(id);auto position=source;position.remove("validity");const auto existing=head.sourcePositions.value(id).toObject();if(existing.isEmpty()){if(source["lastRawSequence"]!=QJsonValue("0")||source["validity"]==QJsonValue("valid"))return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_FENCE_SOURCE_UNPROVEN");}else if(position!=existing)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_FENCE_SOURCE_MISMATCH");}
                for(auto it=head.sourcePositions.constBegin();it!=head.sourcePositions.constEnd();++it)if(!seen.contains(it.key()))return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_FENCE_SOURCE_MISSING");
                head.lastFenceSequence=n;head.lastFenceMonotonicNanos=mono;
            }else if(r["kind"]==QJsonValue("observation")){const auto p=r["point"].toObject();head.sourcePositions[p["pointId"].toString()]=QJsonObject{{"pointId",p["pointId"]},{"bindingId",p["bindingId"]},{"channelId",p["channelId"]},{"sourceGeneration",p["sourceGeneration"]},{"lastRawSequence",QString::number(n)},{"lastStoreSequence",QString::number(store)},{"lastMonotonicNanos",QString::number(mono)}};if(head.sourcePositions.size()>128)return fail(DbErrorCode::CapacityExceeded,"RECOVERY_OBSERVATION_SOURCE_BUDGET");}
        }
        if(r["kind"]==QJsonValue("gap")&&r["reason"]!=QJsonValue("captureStarted"))head.captureClosed=true;
        head.nextSequence=n+1;head.lastStoreSequence=store;head.lastMonotonicNanos=mono;
    }
    const auto stagedNanos=timing.nsecsElapsed();
    // Bound each wait for a server response without releasing the stream or
    // retention lock. Only the final COMMIT may acknowledge the whole group.
    constexpr qsizetype maxInsertRows=512;
    static_assert(R::MaximumRecordBytes<=R::MaximumBatchBytes);
    qsizetype preparedTail=0,insertPrepares=0,maxExecuteIndex=0,maxExecuteRows=0;
    qint64 executeNanos=0,maxExecuteNanos=0,maxExecuteAtMs=0;
    constexpr int columnsPerRow=5;
    bool usedFullPage=false;
    for(qsizetype from=replayed;from<prepared.size();){
        if(budget.hasExpired())return fail(DbErrorCode::Timeout,"RECOVERY_OBSERVATION_PERSIST_TIMEOUT");
        qsizetype to=from,bytes=0;
        while(to<prepared.size()&&to-from<maxInsertRows){
            const auto size=prepared.at(to).stored.size();
            if(size>R::MaximumBatchBytes-bytes)break;
            bytes+=size;
            ++to;
        }
        const auto rows=to-from;
        if(!rows)return fail(DbErrorCode::CapacityExceeded,"RECOVERY_OBSERVATION_INSERT_BUDGET");
        const bool full=rows==maxInsertRows;
        const bool prepare=full?!m_impl->fullInsert:preparedTail!=rows;
        if(full && prepare)m_impl->fullInsert.emplace(db);
        QSqlQuery &insert=full?*m_impl->fullInsert:q;
        if(prepare){
            const auto values=QStringLiteral("(?,?,?,?,?,UTC_TIMESTAMP(6)),").repeated(rows).chopped(1);
            if(!insert.prepare(QStringLiteral("INSERT INTO recovery_observation_inputs"
                    "(stream_id,sequence,record_bytes,record_sha256,payload_bytes,retention_received_at) VALUES ")+values))
                return failSql("RECOVERY_OBSERVATION_INPUT_PREPARE",insert);
            ++insertPrepares;
            if(!full)preparedTail=rows;
        }
        int index=0;
        for(qsizetype i=from;i<to;++i){
            const auto &record=prepared.at(i);
            insert.bindValue(index++,stream);
            insert.bindValue(index++,QString::number(record.sequence));
            insert.bindValue(index++,record.stored);
            insert.bindValue(index++,record.sha);
            insert.bindValue(index++,record.stored.size());
        }
        Q_ASSERT(index==columnsPerRow*rows);
        if(budget.hasExpired())return fail(DbErrorCode::Timeout,"RECOVERY_OBSERVATION_PERSIST_TIMEOUT");
        const auto boundNanos=timing.nsecsElapsed();
        if(!insert.exec())return failSql("RECOVERY_OBSERVATION_INPUT_INSERT",insert);
        if(insert.numRowsAffected()!=rows)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_INSERT_COUNT");
        insert.finish();
        usedFullPage|=full;
        ++completedInserts;
        const auto duration=timing.nsecsElapsed()-boundNanos;
        executeNanos+=duration;
        if(duration>maxExecuteNanos){
            maxExecuteNanos=duration;
            maxExecuteIndex=completedInserts;
            maxExecuteRows=rows;
            maxExecuteAtMs=QDateTime::currentMSecsSinceEpoch();
        }
        from=to;
    }
    // finish() leaves Qt's bindings alive. Release the last page's values,
    // including the payload and context, before retaining the statement.
    if(usedFullPage)
        for(int i=0;i<columnsPerRow*maxInsertRows;++i)m_impl->fullInsert->bindValue(i,QVariant{});
    const auto insertedNanos=timing.nsecsElapsed();
    if(budget.hasExpired())return fail(DbErrorCode::Timeout,"RECOVERY_OBSERVATION_PERSIST_TIMEOUT");
    if(pending){head.rowVersion++;head.checkpointId=QUuid::createUuid().toString(QUuid::WithoutBraces);q.prepare("UPDATE recovery_observation_streams SET next_sequence=?,row_version=?,last_store_sequence=?,last_monotonic_nanos=?,checkpoint_id=?,capture_closed=?,last_fence_sequence=?,last_fence_monotonic_nanos=?,source_positions_bytes=? WHERE stream_id=?");
        q.addBindValue(QString::number(head.nextSequence));q.addBindValue(QString::number(head.rowVersion));q.addBindValue(QString::number(head.lastStoreSequence));q.addBindValue(QString::number(head.lastMonotonicNanos));q.addBindValue(head.checkpointId);q.addBindValue(head.captureClosed?1:0);q.addBindValue(QString::number(head.lastFenceSequence));q.addBindValue(QString::number(head.lastFenceMonotonicNanos));q.addBindValue(head.recordSchemaVersion==2?QVariant(R::encode(head.sourcePositions)):QVariant(QMetaType::fromType<QByteArray>()));q.addBindValue(stream);if(!q.exec())return failSql("RECOVERY_OBSERVATION_STREAM_UPDATE",q);if(q.numRowsAffected()!=1)return fail(DbErrorCode::Conflict,"RECOVERY_OBSERVATION_HEAD_UPDATE_COUNT");q.finish();}
    if(budget.hasExpired())return fail(DbErrorCode::Timeout,"RECOVERY_OBSERVATION_PERSIST_TIMEOUT");
    const auto updatedNanos=timing.nsecsElapsed();
    // The original session may contain uncommitted rows if COMMIT was never
    // delivered. A rollback response cannot prove what reached the server.
    // Only a fresh explicitly authenticated connection may reconcile this.
    const bool committed = db.commit();
    const auto committedNanos=timing.nsecsElapsed();
    // Measure the actual waits even with detailed SQL diagnostics disabled.
    // Emit a single bounded summary for slow groups and uncertain commits.
    if (!committed || committedNanos >= 250000000) {
        qCWarning(inboxTiming) << "RECOVERY_INBOX_STALL" << "at_ms" << QDateTime::currentMSecsSinceEpoch()
            << "success" << int(committed) << "records" << records.size()
            << "before_guard_us" << begunNanos/1000 << "guard_wait_us" << (guardNanos-begunNanos)/1000
            << "decode_us" << decodedNanos/1000 << "bootstrap_us" << (bootstrapNanos-decodedNanos)/1000
            << "begin_us" << (begunNanos-bootstrapNanos)/1000
            << "baseline_us" << (baselineNanos-guardNanos)/1000 << "stream_wait_us" << (streamNanos-baselineNanos)/1000
            << "load_us" << (loadedNanos-guardNanos)/1000 << "stage_us" << (stagedNanos-loadedNanos)/1000
            << "prepare_bind_us" << (insertedNanos-stagedNanos-executeNanos)/1000
            << "insert_statements" << completedInserts << "insert_prepares" << insertPrepares
            << "execute_us" << executeNanos/1000 << "max_execute_us" << maxExecuteNanos/1000
            << "max_execute_index" << maxExecuteIndex << "max_execute_rows" << maxExecuteRows
            << "max_execute_at_ms" << maxExecuteAtMs << "head_us" << (updatedNanos-insertedNanos)/1000
            << "write_us" << (updatedNanos-guardNanos)/1000
            << "commit_us" << (committedNanos-updatedNanos)/1000 << "total_us" << committedNanos/1000;
    }
    if(!committed){
        reportSqlFailure("RECOVERY_OBSERVATION_COMMIT",db.lastError());
        m_impl->close();
        return Out::failure(error(DbErrorCode::CommitResultUnknown));
    }
    if(timed)qCDebug(inboxTiming)<<"RECOVERY_INBOX_TIMING"<<"records"<<records.size()
        <<"canonical_bytes"<<canonicalBytes<<"stored_bytes"<<storedBytes
        <<"decode_us"<<decodedNanos/1000<<"guard_us"<<(guardNanos-decodedNanos)/1000
        <<"bootstrap_us"<<(bootstrapNanos-decodedNanos)/1000<<"begin_us"<<(begunNanos-bootstrapNanos)/1000
        <<"guard_wait_us"<<(guardNanos-begunNanos)/1000<<"guard_hold_us"<<(committedNanos-guardNanos)/1000
        <<"baseline_us"<<(baselineNanos-guardNanos)/1000<<"stream_wait_us"<<(streamNanos-baselineNanos)/1000
        <<"stream_hold_us"<<(committedNanos-streamNanos)/1000
        <<"load_us"<<(loadedNanos-guardNanos)/1000<<"stage_us"<<(stagedNanos-loadedNanos)/1000
        <<"prepare_bind_us"<<(insertedNanos-stagedNanos-executeNanos)/1000<<"execute_us"<<executeNanos/1000
        <<"insert_statements"<<completedInserts<<"insert_prepares"<<insertPrepares<<"max_execute_us"<<maxExecuteNanos/1000
        <<"insert_us"<<(insertedNanos-stagedNanos)/1000<<"head_us"<<(updatedNanos-insertedNanos)/1000
        <<"commit_us"<<(committedNanos-updatedNanos)/1000;
    return Out::success({stream,head.checkpointId,end,head.rowVersion});
}
DbResult<std::optional<alarm::RecoveryObservationStream>> MySqlRecoveryObservationRepository::stream(QStringView id){
    using Out=DbResult<std::optional<alarm::RecoveryObservationStream>>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());if(!W::identifier(id.toString()))return Out::failure(error(DbErrorCode::InvalidData));
    QSqlQuery q(m_impl->db);q.prepare("SELECT stream_id,context_bytes,next_sequence,row_version,last_store_sequence,last_monotonic_nanos,checkpoint_id,capture_closed,consumer_retained_from,consumer_next_sequence,consumer_row_version,consumer_installation_id,record_schema_version,last_fence_sequence,last_fence_monotonic_nanos,source_positions_bytes FROM recovery_observation_streams WHERE stream_id=?");q.addBindValue(id.toString());if(!q.exec())return Out::failure(error());if(!q.next())return Out::success(std::nullopt);const auto s=row(q);if(!valid(s))return Out::failure(error(DbErrorCode::InvalidData));return Out::success(s);
}
DbResult<QJsonArray> MySqlRecoveryObservationRepository::read(QStringView id,quint64 after,int limit){
    using Out=DbResult<QJsonArray>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());if(!W::identifier(id.toString())||after==std::numeric_limits<quint64>::max()||limit<1||limit>100)return Out::failure(error(DbErrorCode::InvalidData));
    auto &db=m_impl->db;if(!db.transaction())return Out::failure(error());const auto fail=[&](DbError e=error()){if(!db.rollback())m_impl->close();return Out::failure(std::move(e));};if(!history_retention::lockGuard(db))return fail();
    QSqlQuery q(db);q.prepare("SELECT context_bytes FROM recovery_observation_streams WHERE stream_id=?");q.addBindValue(id.toString());if(!q.exec())return fail();if(!q.next()){q.finish();if(!db.rollback()){m_impl->close();return Out::failure(error());}return Out::success({});}const auto context=QJsonDocument::fromJson(q.value(0).toByteArray()).object();q.finish();if(!R::context(context))return fail(error(DbErrorCode::InvalidData));
    const history::RetentionTarget target{"recoveryObservations",context["projectId"].toString(),{},context["nodeId"].toString(),id.toString()};auto baseline=retention_task::verifiedRawBaseline(db,target);if(!baseline)return fail(baseline.error());if(baseline.value()&&after+1<baseline.value()->payload["retainedFrom"].toString().toULongLong())return fail(error(DbErrorCode::Conflict,"OBSERVATION_RETAINED_INPUT_GAP"));
    q.prepare("SELECT record_bytes,record_sha256,payload_bytes FROM recovery_observation_inputs WHERE stream_id=? AND sequence>? ORDER BY sequence LIMIT ?");q.addBindValue(id.toString());q.addBindValue(QString::number(after));q.addBindValue(limit);if(!q.exec())return fail();QJsonArray result;qsizetype bytes=0;quint64 next=after+1;
    const auto dictionary=observation_storage::streamDictionary(id,R::encode(context));
    while(q.next()){
        const auto stored=q.value(0).toByteArray();
        if(stored.size()!=q.value(2).toLongLong())return fail(error(DbErrorCode::InvalidData));
        const auto raw=observation_storage::decode(stored,dictionary);
        const auto r=QJsonDocument::fromJson(raw).object();
        if(raw.isEmpty()||!R::record(r)||R::encode(r)!=raw||R::digest(r)!=q.value(1).toByteArray()
           ||r["context"]!=QJsonValue(context)||r["streamId"]!=QJsonValue(id.toString())
           ||r["sequence"]!=QJsonValue(QString::number(next++)))return fail(error(DbErrorCode::InvalidData));
        if(bytes+raw.size()>R::MaximumBatchBytes)break;
        result.append(r);bytes+=raw.size();
    }
    if(q.lastError().isValid())return fail();q.finish();if(!db.rollback()){m_impl->close();return Out::failure(error());}return Out::success(std::move(result));
}
DbResult<bool> MySqlRecoveryObservationRepository::appendBoundary(const QJsonObject &b){
    using Out=DbResult<bool>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());
    if(!R::boundary(b))return Out::failure(error(DbErrorCode::InvalidData));const auto bytes=R::encode(b);const auto sha=R::digest(b);const auto cursor=b["cursor"].toObject(),ctx=cursor["context"].toObject();
    const auto streamId=cursor["streamId"].toString();const auto next=cursor["nextSequence"].toString().toULongLong();if(next<2)return Out::failure(error(DbErrorCode::InvalidData));
    auto &db=m_impl->db;QDeadlineTimer budget(10000);if(!db.transaction())return Out::failure(error());const auto fail=[&](DbErrorCode c=DbErrorCode::Unavailable){if(!db.rollback())m_impl->close();return Out::failure(error(c));};
    if(!history_retention::lockGuard(db))return fail();
    QSqlQuery q(db);q.prepare("SELECT boundary_json,boundary_sha256 FROM recovery_observation_boundaries WHERE boundary_id=? FOR UPDATE");q.addBindValue(b["boundaryId"].toString());
    if(!q.exec())return fail();if(q.next()){const bool same=q.value(0).toByteArray()==bytes&&q.value(1).toByteArray()==sha;q.finish();if(!same)return fail(DbErrorCode::Conflict);if(!db.rollback()){m_impl->close();return Out::failure(error());}return Out::success(true);}q.finish();
    // Pin the active revision through COMMIT while allowing concurrent
    // calculated-history inserts to check their FK to this project.
    q.prepare("SELECT active_revision_id,project_status FROM projects WHERE project_id=? FOR SHARE");q.addBindValue(b["projectId"].toString());
    if(!q.exec()||!q.next()||q.value(0).toString()!=b["configRevision"].toString()||q.value(1).toString()!="active")return fail(DbErrorCode::Conflict);q.finish();
    q.prepare("SELECT context_bytes,next_sequence FROM recovery_observation_streams WHERE stream_id=? FOR UPDATE");q.addBindValue(streamId);
    if(!q.exec())return fail();if(!q.next()||q.value(1).toULongLong()<next){q.finish();if(!db.rollback())m_impl->close();return Out::success(false);}
    if(QJsonDocument::fromJson(q.value(0).toByteArray()).object()!=ctx)return fail(DbErrorCode::Conflict);q.finish();
    q.prepare("SELECT record_bytes,record_sha256,payload_bytes FROM recovery_observation_inputs WHERE stream_id=? AND sequence=?");q.addBindValue(streamId);q.addBindValue(QString::number(next-1));
    if(!q.exec()||!q.next())return fail(DbErrorCode::Conflict);
    const auto stored=q.value(0).toByteArray();
    if(stored.size()!=q.value(2).toLongLong())return fail(DbErrorCode::Conflict);
    const auto raw=observation_storage::decode(stored,observation_storage::streamDictionary(streamId,R::encode(ctx)));
    const auto tail=QJsonDocument::fromJson(raw).object();
    if(raw.isEmpty()||tail["streamId"]!=QJsonValue(streamId)||tail["sequence"]!=QJsonValue(QString::number(next-1))
        ||!R::record(tail)||R::encode(tail)!=raw||R::digest(tail)!=q.value(1).toByteArray()||tail["context"]!=QJsonValue(ctx)||tail["storeSequence"]!=cursor["lastStoreSequence"]
        ||tail["monotonicNanos"].toString().toULongLong()>cursor["monotonicNanos"].toString().toULongLong()
        ||(tail["kind"]==QJsonValue("gap")&&tail["reason"]!=QJsonValue("captureStarted")))return fail(DbErrorCode::Conflict);q.finish();
    q.prepare("SELECT ordinal,record_bytes,record_sha256 FROM alarm_recovery_anchors WHERE project_id=? AND node_id=? AND anchor_id=?");
    q.addBindValue(b["projectId"].toString());q.addBindValue(b["nodeId"].toString());q.addBindValue(b["anchorId"].toString());
    if(!q.exec()||!q.next())return fail(DbErrorCode::Conflict);const auto ordinal=q.value(0).toULongLong();const auto anchorBytes=q.value(1).toByteArray();alarm::AlarmRecoveryAnchorRecord anchor;
    if(!ordinal||QCryptographicHash::hash(anchorBytes,QCryptographicHash::Sha256)!=q.value(2).toByteArray()||!alarm::decodeAlarmRecoveryAnchorRecord(anchorBytes,&anchor))return fail(DbErrorCode::InvalidData);q.finish();
    const auto &a=anchor.anchor;
    if(a.anchorId!=b["anchorId"].toString()||a.identity.projectId!=b["projectId"].toString()||a.identity.nodeId!=b["nodeId"].toString()||a.identity.instanceId!=b["instanceId"].toString()
        ||a.identity.configRevision!=b["configRevision"].toString()||a.identity.streamId!=b["pointStreamId"].toString()||a.snapshotId!=b["snapshotId"].toString()
        ||a.sessionEpoch!=b["sessionEpoch"].toString().toULongLong()||a.chunksSha256.toHex()!=b["snapshotChunksSha256"].toString().toLatin1()||a.captureId!=ctx["captureId"].toString())return fail(DbErrorCode::Conflict);
    QSet<QString> rules;for(const auto &rule:anchor.rules)rules.insert(rule.ruleId);q.prepare("SELECT record_json,record_sha256,rule_id FROM alarm_recovery_checkpoints WHERE anchor_ordinal=? ORDER BY rule_id");q.addBindValue(QString::number(ordinal));
    if(!q.exec())return fail();qsizetype count=0;
    while(q.next()){if(budget.hasExpired())return fail(DbErrorCode::Timeout);const auto raw=q.value(0).toByteArray();alarm::AlarmRecoveryCheckpointRecord checkpoint;
        if(QCryptographicHash::hash(raw,QCryptographicHash::Sha256)!=q.value(1).toByteArray()||!alarm::decodeAlarmRecoveryCheckpointRecord(raw,&checkpoint)||!rules.remove(q.value(2).toString())
            ||checkpoint.anchorOrdinal!=ordinal||checkpoint.anchor.anchorId!=a.anchorId)return fail(DbErrorCode::InvalidData);++count;}
    q.finish();if(!rules.isEmpty()||count!=anchor.rules.size())return fail(DbErrorCode::Conflict);
    q.prepare("INSERT INTO recovery_observation_boundaries(boundary_id,project_id,node_id,config_revision,stream_id,next_sequence,anchor_ordinal,boundary_json,boundary_sha256) VALUES(?,?,?,?,?,?,?,?,?)");
    for(const auto k:{"boundaryId","projectId","nodeId","configRevision"})q.addBindValue(b[k].toString());q.addBindValue(streamId);q.addBindValue(QString::number(next));q.addBindValue(QString::number(ordinal));q.addBindValue(bytes);q.addBindValue(sha);
    if(!q.exec())return fail();q.finish();
    if(a.observationCursor){
        if(*a.observationCursor!=cursor||a.observationBoundaryId!=b["boundaryId"].toString())return fail(DbErrorCode::Conflict);
        const auto definitions=observation_mono::rules(db,ctx,observation_mono::ProjectLock::Shared);if(!definitions){const auto reason=definitions.error();if(!db.rollback())m_impl->close();return Out::failure(reason);}
        if(!definitions.value().isEmpty()){const auto bound=observation_mono::bindBoundary(db,b);if(!bound){const auto reason=bound.error();if(!db.rollback())m_impl->close();return Out::failure(reason);}}
    }
    if(budget.hasExpired())return fail(DbErrorCode::Timeout);
    if(!db.commit()){m_impl->close();return Out::failure(error(DbErrorCode::CommitResultUnknown));}return Out::success(true);
}
DbResult<std::optional<alarm::RecoveryObservationBoundaryRecord>> MySqlRecoveryObservationRepository::boundary(QStringView id){
    using Out=DbResult<std::optional<alarm::RecoveryObservationBoundaryRecord>>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());if(!W::identifier(id.toString()))return Out::failure(error(DbErrorCode::InvalidData));
    QSqlQuery q(m_impl->db);q.prepare("SELECT boundary_json,boundary_sha256,anchor_ordinal FROM recovery_observation_boundaries WHERE boundary_id=?");q.addBindValue(id.toString());if(!q.exec())return Out::failure(error());if(!q.next())return Out::success(std::nullopt);
    const auto raw=q.value(0).toByteArray();auto b=QJsonDocument::fromJson(raw).object();const auto ordinal=q.value(2).toULongLong();if(!R::boundary(b)||R::encode(b)!=raw||R::digest(b)!=q.value(1).toByteArray()||!ordinal||b["boundaryId"]!=QJsonValue(id.toString()))return Out::failure(error(DbErrorCode::InvalidData));
    return Out::success(alarm::RecoveryObservationBoundaryRecord{b,ordinal});
}
#include "../infrastructure/RecoveryObservationIsolationMethods.inc"
#include "../infrastructure/RecoveryObservationInstallationMethods.inc"
DbResult<QJsonArray> MySqlRecoveryObservationRepository::boundaries(QStringView project,QStringView node,QStringView after,int limit){
    using Out=DbResult<QJsonArray>;const auto access=m_impl->owner.verifyAccess(u"recovery-observations");if(!access)return Out::failure(access.error());
    if(!W::identifier(project.toString())||!W::identifier(node.toString())||(!after.isEmpty()&&!W::identifier(after.toString()))||limit<1||limit>100)return Out::failure(error(DbErrorCode::InvalidData));
    QSqlQuery q(m_impl->db);q.prepare("SELECT b.boundary_json,b.boundary_sha256,b.anchor_ordinal,s.next_sequence,s.capture_closed,(SELECT COUNT(*) FROM alarm_recovery_checkpoints c WHERE c.anchor_ordinal=b.anchor_ordinal),m.bound_to_anchor,JSON_LENGTH(CONVERT(m.checkpoint_bytes USING utf8mb4),'$.states') FROM recovery_observation_boundaries b JOIN recovery_observation_streams s ON s.stream_id=b.stream_id LEFT JOIN observation_mono_boundaries m ON m.boundary_id=b.boundary_id WHERE b.project_id=? AND b.node_id=? AND b.boundary_id>? ORDER BY b.boundary_id LIMIT ?");q.addBindValue(project.toString());q.addBindValue(node.toString());q.addBindValue(after.isEmpty()?QStringLiteral(""):after.toString());q.addBindValue(limit);if(!q.exec())return Out::failure(error());QJsonArray records;
    while(q.next()){const auto raw=q.value(0).toByteArray();const auto b=QJsonDocument::fromJson(raw).object();if(!R::boundary(b)||R::encode(b)!=raw||R::digest(b)!=q.value(1).toByteArray()||b["projectId"]!=QJsonValue(project.toString())||b["nodeId"]!=QJsonValue(node.toString()))return Out::failure(error(DbErrorCode::InvalidData));
        const auto cursor=b["cursor"].toObject();records.append(QJsonObject{{"boundaryId",b["boundaryId"]},{"anchorId",b["anchorId"]},{"anchorOrdinal",q.value(2).toString()},{"projectId",b["projectId"]},{"nodeId",b["nodeId"]},{"configRevision",b["configRevision"]},{"snapshotId",b["snapshotId"]},
            {"streamId",cursor["streamId"]},{"captureId",cursor["context"].toObject()["captureId"]},{"monotonicEpoch",cursor["context"].toObject()["monotonicEpoch"]},{"nextSequence",cursor["nextSequence"]},{"receivedNextSequence",q.value(3).toString()},{"rawPrefixPersisted",q.value(3).toULongLong()>=cursor["nextSequence"].toString().toULongLong()},{"captureClosed",q.value(4).toInt()==1},{"checkpointCount",q.value(5).toInt()},{"timingPolicy",q.value(6).isNull()?QJsonValue(QJsonValue::Null):QJsonValue("observationMonoV1")},{"monoRuleCount",q.value(7).isNull()?0:q.value(7).toInt()},{"monoBound",!q.value(6).isNull()&&q.value(6).toInt()==1},{"installationRequiresCurrentFence",true}});
    }return Out::success(std::move(records));
}
}
