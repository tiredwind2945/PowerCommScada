#include "durableobservationqueue.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMutex>
#include <QMutexLocker>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>
#include <QUuid>
#include <atomic>
#include <limits>

namespace PowerCommForwarder {
namespace R=PowerComm::ForwardWire::Recovery;
namespace W=PowerComm::ForwardWire;
class DurableObservationQueue::Impl {
public:
    DurableObservationQueue *owner;Limits limits;QThread thread;QObject *worker;
    QSqlDatabase db;QString connection,active;QJsonObject context,sourcePositions;bool available=false;
    quint64 next=1,lastStore=0,lastMono=0,lastFenceSequence=0,lastFenceMono=0;int recordSchema=1;std::atomic_int pending{0},requests{0};std::atomic_bool poisoned{false},invalidationQueued{false},openRequested{false};
    qint64 retainedCount=0,retainedBytes=0,maximumDatabaseBytes=0;quint64 committedBatches=0;
    std::atomic<qint64> pendingBytes{0};std::atomic_int peakPending{0};std::atomic<quint64> pendingRejections{0};
    struct Receipt { QString stream,checkpoint;quint64 end=0; };
    QVector<Receipt> pendingReceipts;QTimer *receiptTimer=nullptr;
    quint64 receiptCommits=0,combinedReceiptCommits=0,lastWriteMicros=0,maximumWriteMicros=0;
    mutable QMutex mutex;QJsonObject snapshot{{"ready",false},{"captureActive",false}};
    Impl(DurableObservationQueue *q,Limits l):owner(q),limits(l),worker(new QObject){worker->moveToThread(&thread);QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);thread.start();
        QMetaObject::invokeMethod(worker,[this]{receiptTimer=new QTimer(worker);receiptTimer->setSingleShot(true);receiptTimer->setInterval(ReceiptFlushMilliseconds);
            QObject::connect(receiptTimer,&QTimer::timeout,worker,[this]{flushReceipts();});},Qt::BlockingQueuedConnection);}
    ~Impl(){QMetaObject::invokeMethod(worker,[this]{flushReceipts();gap("captureStopped");const auto name=db.connectionName();db.close();db={};if(!name.isEmpty())QSqlDatabase::removeDatabase(name);},Qt::BlockingQueuedConnection);thread.quit();thread.wait();}
    bool exec(const QString &sql){QSqlQuery q(db);return q.exec(sql);}
    void publish(){QMutexLocker lock(&mutex);snapshot={{"ready",available},{"captureActive",!active.isEmpty()&&!poisoned.load()},{"streamId",active},{"nextSequence",QString::number(next)},{"pendingWrites",pending.load()},{"recordSchemaVersion",recordSchema},{"committedBatches",QString::number(committedBatches)},{"retainedCount",retainedCount},{"retainedBytes",QString::number(retainedBytes)},
        {"pendingReceipts",pendingReceipts.size()},{"receiptCommits",QString::number(receiptCommits)},{"combinedReceiptCommits",QString::number(combinedReceiptCommits)},
        {"lastWriteMicros",QString::number(lastWriteMicros)},{"maximumWriteMicros",QString::number(maximumWriteMicros)},
        {"maximumDatabaseBytes",QString::number(maximumDatabaseBytes)},
        {"retentionOverBudget",retainedCount>limits.maximumObservations||retainedBytes>limits.maximumBytes}};}
    bool reserve(int count,qint64 bytes){
        if(pending.fetch_add(count)>limits.maximumPendingWrites-count){pending-=count;++pendingRejections;return false;}
        if(pendingBytes.fetch_add(bytes)>MaximumPendingBytes-bytes){pendingBytes-=bytes;pending-=count;++pendingRejections;return false;}
        const int now=pending.load();int peak=peakPending.load();while(now>peak&&!peakPending.compare_exchange_weak(peak,now)){}
        return true;
    }
    void release(int count,qint64 bytes){pending-=count;pendingBytes-=bytes;}
    quint64 maintenanceFailures=0;
    void fail(const QString &code){++maintenanceFailures;emit owner->failed(code);publish();}
    template<class F> bool request(F &&f){if(requests.fetch_add(1)>=64){requests--;emit owner->failed("OBSERVATION_REQUEST_LIMIT");return false;}
        QMetaObject::invokeMethod(worker,[this,fn=std::forward<F>(f)]{fn();requests--;});return true;}
    void invalidate(const QString &reason){poisoned=true;if(invalidationQueued.exchange(true))return;
        QMetaObject::invokeMethod(worker,[this,reason]{gap(reason);invalidationQueued=false;});}
    QJsonObject record(const QString &kind,const QJsonValue &point,const QString &reason,quint64 store,quint64 mono){QJsonObject r{{"schemaVersion",recordSchema},{"streamId",active},{"sequence",QString::number(next)},{"context",context},{"kind",kind},{"storeSequence",QString::number(store)},{"monotonicNanos",QString::number(mono)},{"point",point},{"reason",reason}};if(recordSchema==2)r["fence"]=QJsonValue::Null;return r;}
    bool append(const QJsonObject &record,bool close){
        if(!R::record(record)||next>=quint64(std::numeric_limits<qint64>::max())||!db.transaction())return false;
        QSqlQuery q(db);q.prepare("INSERT INTO recovery_observations(stream_id,sequence,record_bytes,record_sha256,payload_bytes) VALUES(?,?,?,?,?)");
        const auto bytes=R::encode(record);q.addBindValue(active);q.addBindValue(qint64(next));q.addBindValue(bytes);q.addBindValue(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());q.addBindValue(bytes.size());
        bool ok=q.exec();q.finish();const bool isFence=record["kind"]==QJsonValue("clockFence")||record["kind"]==QJsonValue("sourceValidity");auto positions=sourcePositions;
        if(recordSchema==2&&record["kind"]==QJsonValue("observation")){const auto p=record["point"].toObject();positions[p["pointId"].toString()]=QJsonObject{{"sequence",QString::number(next)},{"storeSequence",record["storeSequence"]},{"monotonicNanos",record["monotonicNanos"]},{"sourceGeneration",p["sourceGeneration"]}};if(positions.size()>128){db.rollback();return false;}}
        q.prepare("UPDATE recovery_observation_streams SET next_sequence=?,last_store_sequence=?,last_monotonic_nanos=?,unclean=?,last_fence_sequence=?,last_fence_monotonic_nanos=?,source_positions_bytes=? WHERE stream_id=? AND next_sequence=?");
        q.addBindValue(qint64(next+1));q.addBindValue(record["storeSequence"].toString());q.addBindValue(record["monotonicNanos"].toString());q.addBindValue(close?0:1);q.addBindValue(QString::number(isFence?next:lastFenceSequence));q.addBindValue(isFence?record["monotonicNanos"].toString():QString::number(lastFenceMono));q.addBindValue(R::encode(positions));q.addBindValue(active);q.addBindValue(qint64(next));
        ok=ok&&q.exec()&&q.numRowsAffected()==1;q.finish();
        if(!ok){if(!db.rollback()){db.close();available=false;poisoned=true;}return false;}
        if(!db.commit()){db.close();available=false;poisoned=true;return false;}
        const auto emitted=next++;lastStore=record["storeSequence"].toString().toULongLong();lastMono=record["monotonicNanos"].toString().toULongLong();sourcePositions=std::move(positions);if(isFence){lastFenceSequence=emitted;lastFenceMono=lastMono;}if(record["kind"]!=QJsonValue("gap")){++retainedCount;retainedBytes+=bytes.size();}emit owner->stored(active,emitted);emit owner->recordsCommitted();return true;
    }
    bool gap(const QString &reason){
        if(active.isEmpty())return true;const auto id=active;
        if(!append(record("gap",QJsonValue::Null,reason,lastStore,lastMono),true)){available=false;poisoned=true;fail("OBSERVATION_GAP_NOT_DURABLE");return false;}
        active.clear();context={};poisoned=false;publish();Q_UNUSED(id);return true;
    }
    void open(const QString &path){
        if(db.isValid()){fail("OBSERVATION_ALREADY_OPEN");return;}
        if(!DurableObservationQueue::validLimits(limits)){fail("OBSERVATION_LIMITS_INVALID");emit owner->ready(false);return;}
        const QFileInfo f(path);if(path.isEmpty()||f.isSymLink()||!QDir().mkpath(f.absolutePath())){fail("OBSERVATION_PATH_INVALID");emit owner->ready(false);return;}
        connection="forward-observations-"+QUuid::createUuid().toString(QUuid::WithoutBraces);db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(f.absoluteFilePath());db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=50");
        if(!db.open()||!QFile::setPermissions(f.absoluteFilePath(),QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            ||!exec("PRAGMA journal_mode=WAL")||!exec("PRAGMA synchronous=FULL")||!exec("PRAGMA foreign_keys=ON")){
            fail("OBSERVATION_STORAGE_UNAVAILABLE");emit owner->ready(false);return;}
        // Logical payload retention excludes SQLite indexes, page slack and
        // gap evidence. Bound the main database separately; WAL/SHM and the
        // filesystem still require deployment headroom. On a smaller budget,
        // preserve old rows and reserve space to durably close their captures.
        QSqlQuery pages(db);qint64 pageSize=0,pageCount=0;
        if(!pages.exec("PRAGMA page_size")||!pages.next()||(pageSize=pages.value(0).toLongLong())<512
            ||pageSize>65536||(pageSize&(pageSize-1))!=0){
            fail("OBSERVATION_STORAGE_UNAVAILABLE");emit owner->ready(false);return;}pages.finish();
        if(!pages.exec("PRAGMA page_count")||!pages.next()||(pageCount=pages.value(0).toLongLong())<0){
            fail("OBSERVATION_STORAGE_UNAVAILABLE");emit owner->ready(false);return;}pages.finish();
        constexpr qint64 reservedBytes=32LL*1024*1024;
        const auto reservedPages=(reservedBytes+pageSize-1)/pageSize;
        const auto maximumSafePages=std::numeric_limits<qint64>::max()/pageSize;
        if(pageCount>maximumSafePages-reservedPages){fail("OBSERVATION_STORAGE_UNAVAILABLE");emit owner->ready(false);return;}
        const auto requestedPages=qMax((limits.maximumBytes*2+reservedBytes+pageSize-1)/pageSize,
                                      pageCount+reservedPages);
        if(!pages.exec(QStringLiteral("PRAGMA max_page_count=%1").arg(requestedPages))||!pages.next()
            ||pages.value(0).toLongLong()<requestedPages||pages.value(0).toLongLong()>maximumSafePages){
            fail("OBSERVATION_STORAGE_UNAVAILABLE");emit owner->ready(false);return;}
        maximumDatabaseBytes=pages.value(0).toLongLong()*pageSize;pages.finish();
        QSqlQuery version(db);if(!version.exec("PRAGMA user_version")||!version.next()||version.value(0).toInt()>2){fail("OBSERVATION_SCHEMA_UNSUPPORTED");emit owner->ready(false);return;}const auto oldVersion=version.value(0).toInt();version.finish();
        if(!db.transaction()||!exec("CREATE TABLE IF NOT EXISTS recovery_observation_streams(stream_id TEXT PRIMARY KEY,context_bytes BLOB NOT NULL,next_sequence INTEGER NOT NULL CHECK(next_sequence>0),ack_next_sequence INTEGER NOT NULL DEFAULT 1,checkpoint_id TEXT,last_store_sequence TEXT NOT NULL,last_monotonic_nanos TEXT NOT NULL,unclean INTEGER NOT NULL CHECK(unclean IN(0,1)),record_schema_version INTEGER NOT NULL DEFAULT 1,last_fence_sequence TEXT NOT NULL DEFAULT '0',last_fence_monotonic_nanos TEXT NOT NULL DEFAULT '0',source_positions_bytes BLOB NOT NULL DEFAULT '{}')")
            ||!exec("CREATE TABLE IF NOT EXISTS recovery_observations(stream_id TEXT NOT NULL REFERENCES recovery_observation_streams(stream_id),sequence INTEGER NOT NULL,record_bytes BLOB NOT NULL,record_sha256 TEXT NOT NULL,payload_bytes INTEGER NOT NULL,PRIMARY KEY(stream_id,sequence))")
            ||(oldVersion==1&&(!exec("ALTER TABLE recovery_observation_streams ADD COLUMN record_schema_version INTEGER NOT NULL DEFAULT 1")||!exec("ALTER TABLE recovery_observation_streams ADD COLUMN last_fence_sequence TEXT NOT NULL DEFAULT '0'")||!exec("ALTER TABLE recovery_observation_streams ADD COLUMN last_fence_monotonic_nanos TEXT NOT NULL DEFAULT '0'")||!exec("ALTER TABLE recovery_observation_streams ADD COLUMN source_positions_bytes BLOB NOT NULL DEFAULT '{}'")))
            ||!exec("PRAGMA user_version=2")||!db.commit()){db.rollback();fail("OBSERVATION_SCHEMA_FAILED");emit owner->ready(false);return;}
        QSqlQuery inventory(db);
        if(!inventory.exec("SELECT COUNT(*),COALESCE(SUM(payload_bytes),0) FROM recovery_observations WHERE json_extract(record_bytes,'$.kind')<>'gap'")||!inventory.next()){
            fail("OBSERVATION_RECOVERY_FAILED");emit owner->ready(false);return;}
        retainedCount=inventory.value(0).toLongLong();retainedBytes=inventory.value(1).toLongLong();inventory.finish();
        struct Interrupted{QString id;QJsonObject ctx;quint64 next,store,mono,fenceSeq,fenceMono;int schema;QJsonObject positions;};QList<Interrupted> interrupted;
        QSqlQuery old(db);if(!old.exec("SELECT stream_id,context_bytes,next_sequence,last_store_sequence,last_monotonic_nanos,last_fence_sequence,last_fence_monotonic_nanos,record_schema_version,source_positions_bytes FROM recovery_observation_streams WHERE unclean=1 LIMIT 65")){fail("OBSERVATION_RECOVERY_FAILED");emit owner->ready(false);return;}
        while(old.next()){if(interrupted.size()>=64){fail("OBSERVATION_CAPTURE_LIMIT");emit owner->ready(false);return;}interrupted.append({old.value(0).toString(),QJsonDocument::fromJson(old.value(1).toByteArray()).object(),old.value(2).toULongLong(),old.value(3).toULongLong(),old.value(4).toULongLong(),old.value(5).toULongLong(),old.value(6).toULongLong(),old.value(7).toInt(),QJsonDocument::fromJson(old.value(8).toByteArray()).object()});}old.finish();
        available=true;for(const auto &i:interrupted){active=i.id;context=i.ctx;next=i.next;lastStore=i.store;lastMono=i.mono;lastFenceSequence=i.fenceSeq;lastFenceMono=i.fenceMono;recordSchema=i.schema;sourcePositions=i.positions;if((recordSchema!=1&&recordSchema!=2)||!R::context(context)||!gap("processInterrupted")){available=false;emit owner->ready(false);return;}}
        publish();emit owner->ready(true);
    }
    void begin(const QJsonObject &ctx,int schema){
        if(!available||!R::context(ctx)||(!active.isEmpty()&&!gap("captureStopped"))){fail("OBSERVATION_CAPTURE_UNAVAILABLE");return;}
        QSqlQuery capacity(db);if(!capacity.exec("SELECT COUNT(*) FROM recovery_observation_streams")||!capacity.next()||capacity.value(0).toLongLong()>=64){fail("OBSERVATION_CAPTURE_LIMIT");return;}capacity.finish();
        active=QUuid::createUuid().toString(QUuid::WithoutBraces);context=ctx;sourcePositions={};next=1;lastStore=lastMono=lastFenceSequence=lastFenceMono=0;recordSchema=schema;poisoned=false;
        if(!db.transaction()){active.clear();fail("OBSERVATION_CAPTURE_FAILED");return;}
        QSqlQuery q(db);q.prepare("INSERT INTO recovery_observation_streams(stream_id,context_bytes,next_sequence,last_store_sequence,last_monotonic_nanos,unclean,record_schema_version) VALUES(?,?,2,'0','0',1,?)");q.addBindValue(active);q.addBindValue(R::encode(context));q.addBindValue(recordSchema);
        bool created=q.exec();q.finish();const auto first=record("gap",QJsonValue::Null,"captureStarted",0,0);const auto bytes=R::encode(first);
        q.prepare("INSERT INTO recovery_observations(stream_id,sequence,record_bytes,record_sha256,payload_bytes) VALUES(?,1,?,?,?)");q.addBindValue(active);q.addBindValue(bytes);q.addBindValue(R::digest(first));q.addBindValue(bytes.size());
        // Header and initial unknown-prefix evidence commit atomically. A kill
        // between them must not leave an unuploadable stream starting at a gap
        // that claims to describe an earlier capture.
        if(!created||!q.exec()){db.rollback();active.clear();fail("OBSERVATION_CAPTURE_FAILED");return;}if(!db.commit()){db.close();available=false;poisoned=true;active.clear();fail("OBSERVATION_CAPTURE_RESULT_UNKNOWN");return;}q.finish();next=2;emit owner->stored(active,1);emit owner->recordsCommitted();
        emit owner->captureStarted(active);publish();
    }
    void observeBatch(const QVector<Observation> &observations){
        QElapsedTimer timing;timing.start();
        if(!available||active.isEmpty()){fail("OBSERVATION_CAPTURE_UNAVAILABLE");return;}
        if(poisoned.load()){gap("capacityExceeded");return;}
        QVector<QByteArray> bytes;bytes.reserve(observations.size());
        qint64 totalBytes=0;auto positions=sourcePositions;quint64 store=lastStore,mono=lastMono;
        for(const auto &observation:observations){
            if(!observation.storeSequence||observation.storeSequence<=store
                ||observation.monotonicNanos<mono||(recordSchema==2&&lastFenceSequence
                    &&observation.monotonicNanos-lastFenceMono>1000000000ULL)){
                gap("sourceDiscontinuity");fail("OBSERVATION_INPUT_INVALID");return;}
            const auto sequence=next+quint64(bytes.size());
            if(sequence>=quint64(std::numeric_limits<qint64>::max())){gap("sourceDiscontinuity");fail("OBSERVATION_INPUT_INVALID");return;}
            auto r=record("observation",observation.point,"",observation.storeSequence,observation.monotonicNanos);
            r["sequence"]=QString::number(sequence);
            if(!R::record(r)){gap("sourceDiscontinuity");fail("OBSERVATION_INPUT_INVALID");return;}
            auto encoded=R::encode(r);totalBytes+=encoded.size();
            if(totalBytes>MaximumBatchBytes){gap("capacityExceeded");fail("OBSERVATION_BATCH_LIMIT");return;}
            if(recordSchema==2){const auto &point=observation.point;
                positions[point["pointId"].toString()]=QJsonObject{{"sequence",QString::number(sequence)},
                    {"storeSequence",QString::number(observation.storeSequence)},
                    {"monotonicNanos",QString::number(observation.monotonicNanos)},
                    {"sourceGeneration",point["sourceGeneration"]}};
                if(positions.size()>128){gap("sourceDiscontinuity");fail("OBSERVATION_INPUT_INVALID");return;}}
            bytes.append(std::move(encoded));store=observation.storeSequence;mono=observation.monotonicNanos;
        }
        if((retainedCount+bytes.size()>limits.maximumObservations||retainedBytes+totalBytes>limits.maximumBytes)
            &&!pendingReceipts.isEmpty()&&!flushReceipts())return;
        if(retainedCount+bytes.size()>limits.maximumObservations||retainedBytes+totalBytes>limits.maximumBytes){
            gap("capacityExceeded");fail("OBSERVATION_CAPACITY_EXCEEDED");return;}
        if(!db.transaction()){gap("storageFailure");fail("OBSERVATION_WRITE_FAILED");return;}
        // Both operations are already authorized: the centre committed each
        // receipt, and every new member was validated above. One local commit
        // avoids separate durable prune/write flushes. Neither capacity nor
        // notifications may advance when any insert or receipt rolls back.
        auto receipts=std::move(pendingReceipts);pendingReceipts.clear();receiptTimer->stop();
        qint64 removedRows=0,removedPayload=0;QString receiptError;bool receiptsOk=true;
        for(const auto &receipt:receipts)if(!ackInTransaction(receipt.stream,receipt.end,receipt.checkpoint,&removedRows,&removedPayload,&receiptError)){receiptsOk=false;break;}
        QSqlQuery insert(db);bool ok=insert.prepare("INSERT INTO recovery_observations(stream_id,sequence,record_bytes,record_sha256,payload_bytes) VALUES(?,?,?,?,?)");
        ok=ok&&receiptsOk;
        for(qsizetype i=0;ok&&i<bytes.size();++i){
            insert.bindValue(0,active);insert.bindValue(1,qint64(next+quint64(i)));insert.bindValue(2,bytes[i]);
            insert.bindValue(3,QCryptographicHash::hash(bytes[i],QCryptographicHash::Sha256).toHex());insert.bindValue(4,bytes[i].size());ok=insert.exec();insert.finish();}
        QSqlQuery header(db);header.prepare("UPDATE recovery_observation_streams SET next_sequence=?,last_store_sequence=?,last_monotonic_nanos=?,source_positions_bytes=? WHERE stream_id=? AND next_sequence=?");
        header.addBindValue(qint64(next+quint64(bytes.size())));header.addBindValue(QString::number(store));
        header.addBindValue(QString::number(mono));header.addBindValue(R::encode(positions));header.addBindValue(active);header.addBindValue(qint64(next));
        ok=ok&&header.exec()&&header.numRowsAffected()==1;header.finish();
        if(!ok){if(!db.rollback()){db.close();available=false;poisoned=true;}
            gap("storageFailure");fail(receiptError.isEmpty()?QStringLiteral("OBSERVATION_WRITE_FAILED"):receiptError);return;}
        if(!db.commit()){db.close();available=false;poisoned=true;fail("OBSERVATION_COMMIT_UNKNOWN");return;}
        const auto first=next;next+=quint64(bytes.size());lastStore=store;lastMono=mono;
        sourcePositions=std::move(positions);retainedCount+=bytes.size()-removedRows;retainedBytes+=totalBytes-removedPayload;++committedBatches;
        if(!receipts.isEmpty()){++receiptCommits;++combinedReceiptCommits;}
        lastWriteMicros=quint64(timing.nsecsElapsed()/1000);maximumWriteMicros=qMax(maximumWriteMicros,lastWriteMicros);
        publish();
        for(const auto &receipt:receipts)emit owner->acknowledged(receipt.stream,receipt.end);
        // No stored receipt or cursor can cover an uncommitted member.
        for(quint64 sequence=first;sequence<next;++sequence)emit owner->stored(active,sequence);
        emit owner->recordsCommitted();
    }
    bool fence(QJsonObject proof,quint64 store,quint64 mono,bool changed){
        if(!available||active.isEmpty()||poisoned.load()||recordSchema!=2||store<lastStore||mono<lastMono)return false;
        if(lastFenceSequence&&mono-lastFenceMono>1000000000ULL){gap("sourceDiscontinuity");fail("OBSERVATION_CLOCK_GAP");return false;}
        proof["previousSequence"]=QString::number(lastFenceSequence);proof["previousMonotonicNanos"]=QString::number(lastFenceMono);
        auto sources=proof["sources"].toArray();for(qsizetype i=0;i<sources.size();++i){auto s=sources[i].toObject();const auto p=sourcePositions[s["pointId"].toString()].toObject();
            const bool exact=!p.isEmpty()&&p["storeSequence"]==s["lastStoreSequence"]&&p["monotonicNanos"]==s["lastMonotonicNanos"]&&p["sourceGeneration"]==s["sourceGeneration"];
            s["lastRawSequence"]=exact?p["sequence"]:QJsonValue("0");if(!exact&&!(p.isEmpty()&&s["validity"]==QJsonValue("baseline")))s["validity"]="unknown";sources[i]=s;}proof["sources"]=sources;
        auto r=record(changed?"sourceValidity":"clockFence",QJsonValue::Null,"",store,mono);r["fence"]=proof;
        if(!R::record(r)){gap("sourceDiscontinuity");fail("OBSERVATION_FENCE_INVALID");return false;}

        const auto bytes=R::encode(r).size();
        if((retainedCount>=limits.maximumObservations||retainedBytes+bytes>limits.maximumBytes)
            &&!pendingReceipts.isEmpty()&&!flushReceipts())return false;
        const bool full=retainedCount>=limits.maximumObservations||retainedBytes+bytes>limits.maximumBytes;
        if(full){gap("capacityExceeded");fail("OBSERVATION_CAPACITY_EXCEEDED");return false;}if(!append(r,false)){poisoned=true;gap("storageFailure");fail("OBSERVATION_WRITE_FAILED");return false;}publish();return true;
    }
    void page(const QString &request,const QString &stream,quint64 after,int limit){
        if(!available||!W::identifier(stream)||!W::identifier(request)||limit<1||limit>R::MaximumBatchRecords||after>=quint64(std::numeric_limits<qint64>::max())){fail("OBSERVATION_PAGE_INVALID");return;}
        QSqlQuery q(db);q.prepare("SELECT record_bytes,record_sha256 FROM recovery_observations WHERE stream_id=? AND sequence>? ORDER BY sequence LIMIT ?");q.addBindValue(stream);q.addBindValue(qint64(after));q.addBindValue(limit);
        if(!q.exec()){fail("OBSERVATION_READ_FAILED");return;}
        QJsonArray rows, sizes;
        qsizetype bytes=0;
        while(q.next()){
            const auto raw=q.value(0).toByteArray();
            const auto r=QJsonDocument::fromJson(raw).object();
            if(!R::record(r)||R::encode(r)!=raw
                ||QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=q.value(1).toByteArray()){
                fail("OBSERVATION_RECORD_CORRUPTED");return;
            }
            if(bytes+raw.size()>R::MaximumBatchBytes)break;
            rows.append(r);sizes.append(raw.size());bytes+=raw.size();
        }
        // Internal page metadata only. The sender adds its negotiated envelope.
        emit owner->pageReady(request,{{"schemaVersion",1},{"streamId",stream},{"records",rows},{"recordSizes",sizes}});
    }
    bool ackInTransaction(const QString &stream,quint64 end,const QString &checkpoint,
                          qint64 *removedRows,qint64 *removedPayload,QString *code){
        const auto rejected=[&](const char *reason){*code=QString::fromLatin1(reason);return false;};
        QSqlQuery q(db);q.prepare("SELECT next_sequence,ack_next_sequence FROM recovery_observation_streams WHERE stream_id=?");q.addBindValue(stream);
        if(!q.exec()||!q.next()||end>q.value(0).toULongLong()||end<q.value(1).toULongLong()){q.finish();return rejected("OBSERVATION_ACK_OUT_OF_RANGE");}q.finish();
        q.prepare("SELECT COUNT(*),COALESCE(SUM(payload_bytes),0) FROM recovery_observations WHERE stream_id=? AND sequence<? AND json_extract(record_bytes,'$.kind')<>'gap'");
        q.addBindValue(stream);q.addBindValue(qint64(end));
        if(!q.exec()||!q.next()){q.finish();return rejected("OBSERVATION_ACK_FAILED");}
        const auto removedCount=q.value(0).toLongLong(),removedBytes=q.value(1).toLongLong();q.finish();
        q.prepare("UPDATE recovery_observation_streams SET ack_next_sequence=?,checkpoint_id=? WHERE stream_id=?");q.addBindValue(qint64(end));q.addBindValue(checkpoint);q.addBindValue(stream);const bool updated=q.exec();q.finish();
        q.prepare("DELETE FROM recovery_observations WHERE stream_id=? AND sequence<?");q.addBindValue(stream);q.addBindValue(qint64(end));
        const bool removed=updated&&q.exec();q.finish();
        q.prepare("DELETE FROM recovery_observation_streams WHERE stream_id=? AND unclean=0 AND ack_next_sequence=next_sequence AND NOT EXISTS(SELECT 1 FROM recovery_observations WHERE recovery_observations.stream_id=recovery_observation_streams.stream_id)");q.addBindValue(stream);
        if(!removed||!q.exec())return rejected("OBSERVATION_ACK_FAILED");q.finish();
        *removedRows+=removedCount;*removedPayload+=removedBytes;return true;
    }
    bool flushReceipts(){
        receiptTimer->stop();if(pendingReceipts.isEmpty())return true;
        auto receipts=std::move(pendingReceipts);pendingReceipts.clear();
        if(!available||!db.transaction()){fail("OBSERVATION_ACK_INVALID");return false;}
        qint64 removedRows=0,removedPayload=0;QString code;
        for(const auto &receipt:receipts)if(!ackInTransaction(receipt.stream,receipt.end,receipt.checkpoint,&removedRows,&removedPayload,&code)){
            if(!db.rollback()){db.close();available=false;poisoned=true;}fail(code);return false;}
        if(!db.commit()){db.close();available=false;poisoned=true;fail("OBSERVATION_ACK_UNKNOWN");return false;}
        retainedCount-=removedRows;retainedBytes-=removedPayload;++receiptCommits;publish();
        for(const auto &receipt:receipts)emit owner->acknowledged(receipt.stream,receipt.end);
        return true;
    }
    void ack(const QString &stream,quint64 end,const QString &checkpoint){
        if(!available||!W::identifier(stream)||!W::identifier(checkpoint)||!end||end>quint64(std::numeric_limits<qint64>::max())){fail("OBSERVATION_ACK_INVALID");return;}
        pendingReceipts.append({stream,checkpoint,end});publish();
        if(pendingReceipts.size()>=MaximumPendingReceipts)flushReceipts();else if(!receiptTimer->isActive())receiptTimer->start();
    }
    void nextPage(const QString &id,int limit,const QStringList &excluded){
        if(excluded.size()>R::MaximumDeferredStreams){fail("OBSERVATION_DEFERRED_STREAM_BUDGET");return;}
        for(const auto &stream:excluded)if(!W::identifier(stream)){fail("OBSERVATION_EXCLUDED_STREAM_INVALID");return;}
        // A new sender must see every previous session's accepted receipt
        // before selecting the oldest stream. Specific-stream reads may pass
        // already confirmed rows while their local pruning is still pending.
        if(!flushReceipts())return;
        QString sql=QStringLiteral("SELECT stream_id FROM recovery_observations");
        if(!excluded.isEmpty()){QStringList markers;for(qsizetype i=0;i<excluded.size();++i)markers.append("?");sql+=QStringLiteral(" WHERE stream_id NOT IN (")+markers.join(',')+')';}
        sql+=QStringLiteral(" ORDER BY rowid LIMIT 1");
        QSqlQuery q(db);if(!available||!q.prepare(sql)){fail("OBSERVATION_READ_FAILED");return;}
        for(const auto &stream:excluded)q.addBindValue(stream);
        if(!q.exec()){fail("OBSERVATION_READ_FAILED");return;}
        if(!q.next()){emit owner->pageReady(id,{{"schemaVersion",1},{"streamId",""},{"records",QJsonArray{}}});return;}
        const auto stream=q.value(0).toString();q.finish();page(id,stream,0,limit);}
    void cursor(const QString &id,quint64 through,quint64 mono,const QJsonObject &proof){
        if(!available||active.isEmpty()||poisoned.load()||through<lastStore||mono<lastMono){emit owner->cursorReady(id,{{"errorCode","OBSERVATION_FENCE_UNAVAILABLE"}});return;}
        if(recordSchema==2&&!fence(proof,through,mono,false)){emit owner->cursorReady(id,{{"errorCode","OBSERVATION_FENCE_UNAVAILABLE"}});return;}
        emit owner->cursorReady(id,{{"streamId",active},{"context",context},{"nextSequence",QString::number(next)},
            {"lastStoreSequence",QString::number(lastStore)},{"storeThroughSequence",QString::number(through)},{"monotonicNanos",QString::number(mono)}});
    }
};
bool DurableObservationQueue::validLimits(const Limits &limits){
    return limits.maximumObservations>=1&&limits.maximumObservations<=MaximumRetainedObservations
        &&limits.maximumBytes>=MinimumRetainedBytes&&limits.maximumBytes<=MaximumRetainedBytes
        &&limits.maximumPendingWrites>=1&&limits.maximumPendingWrites<=MaximumPendingObservations;
}
DurableObservationQueue::DurableObservationQueue(QObject *p):DurableObservationQueue(Limits{},p){}
DurableObservationQueue::DurableObservationQueue(Limits l,QObject *p):QObject(p),m_impl(std::make_unique<Impl>(this,l)){}
bool DurableObservationQueue::closeForMaintenance()
{
    bool ok=false;
    QMetaObject::invokeMethod(m_impl->worker,[&]{
        const bool wasHealthy=m_impl->available && !m_impl->poisoned.load();
        const bool receipts=m_impl->flushReceipts();
        const bool closed=m_impl->gap("captureStopped");
        ok=wasHealthy && receipts && closed && !m_impl->maintenanceFailures
            && !m_impl->pending.load() && !m_impl->requests.load() && !m_impl->pendingRejections.load();
        m_impl->available=false;m_impl->db.close();
    },Qt::BlockingQueuedConnection);
    return ok;
}

DurableObservationQueue::~DurableObservationQueue()=default;
void DurableObservationQueue::open(const QString &p){if(m_impl->openRequested.exchange(true)){emit failed("OBSERVATION_ALREADY_OPEN");return;}m_impl->request([this,p]{m_impl->open(p);});}
bool DurableObservationQueue::beginCapture(const QJsonObject &c,int schema){return R::context(c)&&(schema==1||schema==2)&&m_impl->request([this,c,schema]{m_impl->begin(c,schema);});}
bool DurableObservationQueue::observe(const QJsonObject &p,quint64 store,quint64 mono){
    return observeBatch({Observation{p,store,mono}});
}
bool DurableObservationQueue::observeBatch(QVector<Observation> observations){
    if(observations.isEmpty()||observations.size()>MaximumBatchObservations){emit failed("OBSERVATION_BATCH_INVALID");return false;}
    qint64 bytes=0;for(const auto &observation:observations){bytes+=R::encode(observation.point).size();
        if(bytes>MaximumBatchBytes){m_impl->invalidate("capacityExceeded");emit failed("OBSERVATION_BATCH_LIMIT");return false;}}
    const int count=int(observations.size());
    const qint64 charge=bytes+qint64(count)*1024;
    if(!m_impl->reserve(count,charge)){m_impl->invalidate("capacityExceeded");emit failed("OBSERVATION_PENDING_LIMIT");return false;}
    QMetaObject::invokeMethod(m_impl->worker,[this,observations=std::move(observations),count,charge]{
        m_impl->observeBatch(observations);m_impl->release(count,charge);m_impl->publish();});return true;
}
void DurableObservationQueue::invalidate(const QString &r){m_impl->invalidate(r);}
bool DurableObservationQueue::finishCapture(){return m_impl->request([this]{m_impl->gap("captureStopped");});}
bool DurableObservationQueue::fence(QJsonObject proof,quint64 store,quint64 mono,bool changed){
    const qint64 charge=R::encode(proof).size()+1024;
    if(!m_impl->reserve(1,charge)){m_impl->invalidate("capacityExceeded");emit failed("OBSERVATION_PENDING_LIMIT");return false;}
    QMetaObject::invokeMethod(m_impl->worker,[this,proof=std::move(proof),store,mono,changed,charge]{if(!m_impl->fence(proof,store,mono,changed))m_impl->invalidate("sourceDiscontinuity");m_impl->release(1,charge);m_impl->publish();});return true;
}
void DurableObservationQueue::requestPage(const QString &id,const QString &s,quint64 a,int l){m_impl->request([this,id,s,a,l]{m_impl->page(id,s,a,l);});}
void DurableObservationQueue::requestNextPage(const QString &id,int l,QStringList excluded){m_impl->request([this,id,l,excluded=std::move(excluded)]{m_impl->nextPage(id,l,excluded);});}
bool DurableObservationQueue::requestCursor(const QString &id,quint64 through,quint64 mono,QJsonObject proof){return m_impl->request([this,id,through,mono,proof=std::move(proof)]{m_impl->cursor(id,through,mono,proof);});}
void DurableObservationQueue::acknowledge(const QString &s,quint64 n,const QString &c){m_impl->request([this,s,n,c]{m_impl->ack(s,n,c);});}
QJsonObject DurableObservationQueue::status()const{QMutexLocker lock(&m_impl->mutex);auto result=m_impl->snapshot;
    result["pendingWrites"]=m_impl->pending.load();result["pendingBytes"]=QString::number(m_impl->pendingBytes.load());
    result["peakPendingWrites"]=m_impl->peakPending.load();result["pendingRejections"]=QString::number(m_impl->pendingRejections.load());
    result["maximumPendingWrites"]=m_impl->limits.maximumPendingWrites;result["maximumPendingBytes"]=QString::number(MaximumPendingBytes);
    result["maximumRetainedObservations"]=m_impl->limits.maximumObservations;result["maximumRetainedBytes"]=QString::number(m_impl->limits.maximumBytes);return result;}
}
