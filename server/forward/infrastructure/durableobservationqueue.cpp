#include "durableobservationqueue.h"
#include "observationwalcheckpoint_p.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QDir>
#include <QDebug>
#include <QScopeGuard>
#include <chrono>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMutex>
#include <QMutexLocker>
#include <QSqlDatabase>
#include <QSqlError>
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
DurableObservationQueue::Observation::Observation(QJsonObject point, quint64 sequence, quint64 nanos)
    : storeSequence(sequence), monotonicNanos(nanos), m_point(std::move(point)),
      m_pointBytes(R::encode(m_point).size()) {}

class DurableObservationQueue::Impl {
public:
    DurableObservationQueue *owner;Limits limits;QThread thread;QObject *worker;
    QSqlDatabase db;QString connection,active;QJsonObject context,sourcePositions;bool available=false;
    ObservationWalCheckpoint checkpointWorker;
    quint64 next=1,lastStore=0,lastMono=0,lastFenceSequence=0,lastFenceMono=0;int recordSchema=1;std::atomic_int pending{0},requests{0};std::atomic_bool poisoned{false},openRequested{false};
    qint64 retainedCount=0,retainedBytes=0,maximumDatabaseBytes=0;quint64 committedBatches=0;
    // Outstanding and peak charges, rejection evidence and the worker phase
    // are protected by dispatchMutex. Never hold it across SQL or signals.
    qint64 pendingBytes=0,peakPendingBytes=0;
    int peakPending=0;
    std::atomic<quint64> pendingRejections{0};
    bool admissionSealed=false;
    std::atomic_int capacityClosures{0};
    QJsonObject firstRejection;
    using Clock=std::chrono::steady_clock;
    const char *writerPhase="idle";
    Clock::time_point phaseStart=Clock::now();
    quint64 lastQueueWaitMicros=0,maximumQueueWaitMicros=0,groupedCommits=0;
    quint64 backlogCommits=0;
    qsizetype peakCommitRows=0;
    quint64 lastCommitMicros=0,maximumCommitMicros=0;
    quint64 lastInsertMicros=0,lastReceiptMicros=0,lastReadMicros=0;
    struct Receipt { QString stream,checkpoint;quint64 end=0; };
    struct PendingBatch { QVector<Observation> observations; qint64 charge; Clock::time_point queued=Clock::now(); };
    using AppendGroup=QVector<PendingBatch>;
    static constexpr qsizetype MaximumGroupRows=4*MaximumBatchObservations;
    static constexpr qint64 MaximumGroupBytes=4*MaximumBatchBytes;
    static constexpr qsizetype MaximumGroupBatches=6;
    static constexpr qsizetype BacklogThreshold=3*MaximumGroupRows;
    static constexpr qsizetype BacklogGroupRows=2*MaximumGroupRows;
    static constexpr qsizetype BacklogGroupBatches=2*MaximumGroupBatches;
    static constexpr qint64 BacklogGroupBytes=2*MaximumGroupBytes;
    QMutex dispatchMutex;
    std::shared_ptr<AppendGroup> appendTail;
    bool backlogTail=false;
    QVector<Receipt> pendingReceipts;QTimer *receiptTimer=nullptr;
    quint64 receiptCommits=0,combinedReceiptCommits=0,lastWriteMicros=0,maximumWriteMicros=0;
    mutable QMutex mutex;QJsonObject snapshot{{"ready",false},{"captureActive",false}};
    Impl(DurableObservationQueue *q,Limits l):owner(q),limits(l),worker(new QObject){worker->moveToThread(&thread);QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);thread.start();
        QMetaObject::invokeMethod(worker,[this]{receiptTimer=new QTimer(worker);receiptTimer->setSingleShot(true);receiptTimer->setInterval(ReceiptFlushMilliseconds);
            QObject::connect(receiptTimer,&QTimer::timeout,worker,[this]{flushReceipts();});},Qt::BlockingQueuedConnection);}
    ~Impl(){seal();QMetaObject::invokeMethod(worker,[this]{flushReceipts();gap("captureStopped");checkpointWorker.close();const auto name=db.connectionName();db.close();db={};if(!name.isEmpty())QSqlDatabase::removeDatabase(name);},Qt::BlockingQueuedConnection);thread.quit();thread.wait();}
    bool exec(const QString &sql){QSqlQuery q(db);return q.exec(sql);}
    void publish(){QMutexLocker lock(&mutex);snapshot={{"ready",available},{"captureActive",!active.isEmpty()&&!poisoned.load()},{"streamId",active},{"nextSequence",QString::number(next)},{"pendingWrites",pending.load()},{"recordSchemaVersion",recordSchema},{"committedBatches",QString::number(committedBatches)},{"retainedCount",retainedCount},{"retainedBytes",QString::number(retainedBytes)},
        {"pendingReceipts",pendingReceipts.size()},{"receiptCommits",QString::number(receiptCommits)},{"combinedReceiptCommits",QString::number(combinedReceiptCommits)},
        {"lastWriteMicros",QString::number(lastWriteMicros)},{"maximumWriteMicros",QString::number(maximumWriteMicros)},
        {"lastQueueWaitMicros",QString::number(lastQueueWaitMicros)},{"maximumQueueWaitMicros",QString::number(maximumQueueWaitMicros)},
        {"lastCommitMicros",QString::number(lastCommitMicros)},{"maximumCommitMicros",QString::number(maximumCommitMicros)},
        {"lastInsertMicros",QString::number(lastInsertMicros)},{"lastReceiptMicros",QString::number(lastReceiptMicros)},
        {"lastReadMicros",QString::number(lastReadMicros)},{"groupedCommits",QString::number(groupedCommits)},
        {"backlogCommits",QString::number(backlogCommits)},{"peakCommitRows",peakCommitRows},
        {"maximumDatabaseBytes",QString::number(maximumDatabaseBytes)},
        {"retentionOverBudget",retainedCount>limits.maximumObservations||retainedBytes>limits.maximumBytes}};}
    static quint64 elapsedMicros(Clock::time_point start){
        return quint64(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count());
    }
    Clock::time_point phase(const char *name){
        QMutexLocker lock(&dispatchMutex);
        writerPhase=name;
        return phaseStart=Clock::now();
    }
    bool commit(qint64 payloadChurn=0){
        const auto started=phase("commit");
        const bool ok=db.commit();
        lastCommitMicros=elapsedMicros(started);
        maximumCommitMicros=qMax(maximumCommitMicros,lastCommitMicros);
        phase("idle");
        if(ok)checkpointWorker.committed(payloadChurn);
        return ok;
    }
    template<class F> bool admit(int count,qint64 bytes,F postLocked){
        QJsonObject evidence;
        {
            QMutexLocker lock(&dispatchMutex);
            if(admissionSealed)return false;
            const int writes=pending.load();
            const bool rowsFull=count>limits.maximumPendingWrites-writes;
            const bool bytesFull=bytes>limits.maximumPendingBytes-pendingBytes;
            if(!rowsFull&&!bytesFull){
                pending+=count;
                pendingBytes+=bytes;
                peakPending=qMax(peakPending,writes+count);
                peakPendingBytes=qMax(peakPendingBytes,pendingBytes);
                postLocked();
                return true;
            }
            ++pendingRejections;
            evidence={{"schemaVersion",1},{"limit",rowsFull?(bytesFull?"both":"writes"):"bytes"},
                {"pendingWrites",writes},{"pendingBytes",QString::number(pendingBytes)},
                {"incomingWrites",count},{"incomingBytes",QString::number(bytes)},
                {"maximumPendingWrites",limits.maximumPendingWrites},{"maximumPendingBytes",QString::number(limits.maximumPendingBytes)},
                {"writerPhase",QString::fromLatin1(writerPhase)},{"writerPhaseMicros",QString::number(elapsedMicros(phaseStart))}};
            if(firstRejection.isEmpty())firstRejection=evidence;
            // The refused batch was never enqueued. Seal the accepted FIFO
            // and close it after its last valid record. Poisoning it here
            // would discard the already admitted, not-yet-written prefix.
            admissionSealed=true;
            ++capacityClosures;
            appendTail.reset();
            QMetaObject::invokeMethod(worker,[this]{
                if(available)gap("capacityExceeded");
                --capacityClosures;
            },Qt::QueuedConnection);
        }
        qWarning().noquote()<<"OBSERVATION_PENDING_REJECTED"<<R::encode(evidence);
        emit owner->failed("OBSERVATION_PENDING_LIMIT");
        return false;
    }
    void release(int count,qint64 bytes){
        QMutexLocker lock(&dispatchMutex);
        pending-=count;
        pendingBytes-=bytes;
    }
    // The producer may extend only the last, still queued append. A cursor,
    // receipt, page, fence or lifecycle operation closes that exact prefix.
    void seal(){QMutexLocker lock(&dispatchMutex);appendTail.reset();}
    template<class F> void postBarrier(F &&fn,bool newCapture){
        QMutexLocker lock(&dispatchMutex);
        appendTail.reset();
        // An explicit new capture is ordered after every prior close. Its
        // admission still shares the outstanding count and byte budgets.
        if(newCapture)admissionSealed=false;
        QMetaObject::invokeMethod(worker,std::forward<F>(fn),Qt::QueuedConnection);
    }
    void postAppendLocked(PendingBatch batch){
        if(appendTail){
            auto rows=batch.observations.size();
            for(const auto &member:*appendTail)rows+=member.observations.size();
            // Freeze the budget at group creation. Only coalesce work already
            // queued before the next barrier. Never wait to fill a transaction.
            const auto rowLimit=backlogTail?BacklogGroupRows:MaximumGroupRows;
            const auto batchLimit=backlogTail?BacklogGroupBatches:MaximumGroupBatches;
            if(rows<=rowLimit&&(appendTail->size()<4||backlogTail||pending.load()>=MaximumGroupRows)){
                appendTail->append(std::move(batch));
                if(appendTail->size()==batchLimit||rows==rowLimit)appendTail.reset();
                return;
            }
            appendTail.reset();
        }
        auto group=std::make_shared<AppendGroup>();
        group->append(std::move(batch));
        // Never wait for another producer. Small queues keep one transaction
        // per batch; only batches already in the FIFO can be combined.
        const auto queued=pending.load();
        backlogTail=queued>=BacklogThreshold;
        if(queued>=MaximumBatchObservations)appendTail=group;
        QMetaObject::invokeMethod(worker,[this,group]{
            {QMutexLocker take(&dispatchMutex);if(appendTail==group)appendTail.reset();}
            drainAppends(*group);
        },Qt::QueuedConnection);
    }
    quint64 maintenanceFailures=0;
    void fail(const QString &code){++maintenanceFailures;emit owner->failed(code);publish();}
    template<class F> bool request(F &&f,bool newCapture=false){if(requests.fetch_add(1)>=64){requests--;emit owner->failed("OBSERVATION_REQUEST_LIMIT");return false;}
        postBarrier([this,fn=std::forward<F>(f)]{fn();requests--;},newCapture);return true;}
    void invalidate(const QString &reason){
        QMutexLocker lock(&dispatchMutex);
        appendTail.reset();
        // The synchronous failure observer also invalidates on a rejected
        // admission. Its second notification cannot cancel the sealed prefix.
        if(admissionSealed)return;
        admissionSealed=true;
        if(!capacityClosures.load())poisoned=true;
        QMetaObject::invokeMethod(worker,[this,reason]{gap(reason);},Qt::QueuedConnection);
    }
    QJsonObject record(const QString &kind,const QJsonValue &point,const QString &reason,quint64 store,quint64 mono){QJsonObject r{{"schemaVersion",recordSchema},{"streamId",active},{"sequence",QString::number(next)},{"context",context},{"kind",kind},{"storeSequence",QString::number(store)},{"monotonicNanos",QString::number(mono)},{"point",point},{"reason",reason}};if(recordSchema==2)r["fence"]=QJsonValue::Null;return r;}
    bool append(const QJsonObject &record,bool close){
        QByteArray bytes;
        if(!R::recordWithBytes(record,&bytes)||next>=quint64(std::numeric_limits<qint64>::max())||!db.transaction())return false;
        QSqlQuery q(db);q.prepare("INSERT INTO recovery_observations(stream_id,sequence,record_bytes,record_sha256,payload_bytes) VALUES(?,?,?,?,?)");
        q.addBindValue(active);q.addBindValue(qint64(next));q.addBindValue(bytes);q.addBindValue(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());q.addBindValue(bytes.size());
        bool ok=q.exec()&&q.numRowsAffected()==1;q.finish();const bool isFence=record["kind"]==QJsonValue("clockFence")||record["kind"]==QJsonValue("sourceValidity");auto positions=sourcePositions;
        if(recordSchema==2&&record["kind"]==QJsonValue("observation")){const auto p=record["point"].toObject();positions[p["pointId"].toString()]=QJsonObject{{"sequence",QString::number(next)},{"storeSequence",record["storeSequence"]},{"monotonicNanos",record["monotonicNanos"]},{"sourceGeneration",p["sourceGeneration"]}};if(positions.size()>128){db.rollback();return false;}}
        q.prepare("UPDATE recovery_observation_streams SET next_sequence=?,last_store_sequence=?,last_monotonic_nanos=?,unclean=?,last_fence_sequence=?,last_fence_monotonic_nanos=?,source_positions_bytes=? WHERE stream_id=? AND next_sequence=?");
        q.addBindValue(qint64(next+1));q.addBindValue(record["storeSequence"].toString());q.addBindValue(record["monotonicNanos"].toString());q.addBindValue(close?0:1);q.addBindValue(QString::number(isFence?next:lastFenceSequence));q.addBindValue(isFence?record["monotonicNanos"].toString():QString::number(lastFenceMono));q.addBindValue(R::encode(positions));q.addBindValue(active);q.addBindValue(qint64(next));
        ok=ok&&q.exec()&&q.numRowsAffected()==1;q.finish();
        if(!ok){if(!db.rollback()){db.close();available=false;poisoned=true;}return false;}
        if(!commit()){db.close();available=false;poisoned=true;return false;}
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
        // Connection-local page cache for a backlog transaction and index
        // pages. Keep spilling enabled and sync every commit as before.
        if(!exec("PRAGMA cache_size=-12288")){available=false;fail("OBSERVATION_STORAGE_UNAVAILABLE");emit owner->ready(false);return;}
        // Leave the standard auto-checkpoint in place if the optional
        // connection cannot open. Otherwise keep a page-based fallback at
        // 16 MiB. This is a trigger, not a hard limit on a WAL pinned by readers.
        if(checkpointWorker.open(f.absoluteFilePath())){
            const auto fallbackPages=16*1024*1024/pageSize;
            if(!exec(QStringLiteral("PRAGMA wal_autocheckpoint=%1").arg(fallbackPages)))
                checkpointWorker.close();
        }
        publish();emit owner->ready(true);
    }
    void begin(const QJsonObject &ctx,int schema){
        if(!available||!R::context(ctx)||(!active.isEmpty()&&!gap("captureStopped"))){fail("OBSERVATION_CAPTURE_UNAVAILABLE");return;}
        QSqlQuery capacity(db);if(!capacity.exec("SELECT COUNT(*) FROM recovery_observation_streams")||!capacity.next()||capacity.value(0).toLongLong()>=64){fail("OBSERVATION_CAPTURE_LIMIT");return;}capacity.finish();
        active=QUuid::createUuid().toString(QUuid::WithoutBraces);context=ctx;sourcePositions={};next=1;lastStore=lastMono=lastFenceSequence=lastFenceMono=0;recordSchema=schema;poisoned=false;
        if(!db.transaction()){active.clear();fail("OBSERVATION_CAPTURE_FAILED");return;}
        QSqlQuery q(db);q.prepare("INSERT INTO recovery_observation_streams(stream_id,context_bytes,next_sequence,last_store_sequence,last_monotonic_nanos,unclean,record_schema_version) VALUES(?,?,2,'0','0',1,?)");q.addBindValue(active);q.addBindValue(R::encode(context));q.addBindValue(recordSchema);
        bool created=q.exec()&&q.numRowsAffected()==1;q.finish();const auto first=record("gap",QJsonValue::Null,"captureStarted",0,0);const auto bytes=R::encode(first);
        q.prepare("INSERT INTO recovery_observations(stream_id,sequence,record_bytes,record_sha256,payload_bytes) VALUES(?,1,?,?,?)");q.addBindValue(active);q.addBindValue(bytes);q.addBindValue(R::digest(first));q.addBindValue(bytes.size());
        // Header and initial unknown-prefix evidence commit atomically. A kill
        // between them must not leave an unuploadable stream starting at a gap
        // that claims to describe an earlier capture.
        if(!created||!q.exec()||q.numRowsAffected()!=1){db.rollback();active.clear();fail("OBSERVATION_CAPTURE_FAILED");return;}if(!commit()){db.close();available=false;poisoned=true;active.clear();fail("OBSERVATION_CAPTURE_RESULT_UNKNOWN");return;}q.finish();next=2;
        phase("notify");
        emit owner->stored(active,1);emit owner->recordsCommitted();
        phase("idle");
        emit owner->captureStarted(active);publish();
    }
    enum class AppendResult { Finished, Split };
    bool insertObservations(const QVector<QByteArray> &bytes,const QVector<QByteArray> &hashes){
        // Keep parameter count small and reuse the full-statement preparation.
        // Only the last partial chunk needs a different number of placeholders.
        constexpr qsizetype rowsPerStatement=64;
        QSqlQuery insert(db);
        for(qsizetype start=0;start<bytes.size();start+=rowsPerStatement){
            const auto count=qMin(rowsPerStatement,bytes.size()-start);
            if(!start||count<rowsPerStatement){
                const auto values=QStringLiteral("(?,?,?,?,?),").repeated(count).chopped(1);
                if(!insert.prepare(QStringLiteral("INSERT INTO recovery_observations"
                    "(stream_id,sequence,record_bytes,record_sha256,payload_bytes) VALUES ")+values))return false;
            }
            int param=0;
            for(qsizetype i=start;i<start+count;++i){
                insert.bindValue(param++,active);
                insert.bindValue(param++,qint64(next+quint64(i)));
                insert.bindValue(param++,bytes[i]);
                insert.bindValue(param++,hashes[i]);
                insert.bindValue(param++,bytes[i].size());
            }
            if(!insert.exec()||insert.numRowsAffected()!=count)return false;
            insert.finish();
        }
        return true;
    }
    void drainAppends(const AppendGroup &batches){
        const auto split=observeBatches(batches)==AppendResult::Split;
        for(const auto &batch:batches){
            if(split)observeBatches({batch});
            release(int(batch.observations.size()),batch.charge);
        }
        publish();
    }
    AppendResult observeBatches(const AppendGroup &batches){
        QElapsedTimer timing;timing.start();
        lastQueueWaitMicros=elapsedMicros(batches.first().queued);
        maximumQueueWaitMicros=qMax(maximumQueueWaitMicros,lastQueueWaitMicros);
        phase("prepare");
        const auto resetPhase=qScopeGuard([this]{phase("idle");});
        const bool grouped=batches.size()>1;
        if(grouped&&(recordSchema!=1||!available||active.isEmpty()||poisoned.load()))return AppendResult::Split;
        if(!available||active.isEmpty()){fail("OBSERVATION_CAPTURE_UNAVAILABLE");return AppendResult::Finished;}
        if(poisoned.load()){gap("capacityExceeded");return AppendResult::Finished;}
        // Check each original batch before BEGIN. If a later batch is bad or
        // exceeds the budget, the valid prefix still gets its own commit.
        const auto invalid=[&](const char *reason,const char *code){
            if(grouped)return AppendResult::Split;
            gap(QString::fromLatin1(reason));fail(QString::fromLatin1(code));return AppendResult::Finished;
        };
        QVector<QByteArray> bytes,hashes;
        qsizetype count=0;for(const auto &batch:batches)count+=batch.observations.size();
        const bool backlogGroup=count>MaximumGroupRows||batches.size()>MaximumGroupBatches;
        const auto groupBytes=backlogGroup?BacklogGroupBytes:MaximumGroupBytes;
        bytes.reserve(count);
        hashes.reserve(count);
        qint64 totalBytes=0;auto positions=sourcePositions;quint64 store=lastStore,mono=lastMono;
        for(const auto &batch:batches){
            const auto before=totalBytes;
            for(const auto &observation:batch.observations){
                if(!observation.storeSequence||observation.storeSequence<=store
                    ||observation.monotonicNanos<mono||(recordSchema==2&&lastFenceSequence
                        &&observation.monotonicNanos-lastFenceMono>1000000000ULL)){
                    return invalid("sourceDiscontinuity","OBSERVATION_INPUT_INVALID");}
                const auto sequence=next+quint64(bytes.size());
                if(sequence>=quint64(std::numeric_limits<qint64>::max())){return invalid("sourceDiscontinuity","OBSERVATION_INPUT_INVALID");}
                auto r=record("observation",observation.point(),"",observation.storeSequence,observation.monotonicNanos);
                r["sequence"]=QString::number(sequence);
                QByteArray encoded;
                if(!R::recordWithBytes(r,&encoded)){return invalid("sourceDiscontinuity","OBSERVATION_INPUT_INVALID");}
                totalBytes+=encoded.size();
                if(grouped&&totalBytes>groupBytes)return AppendResult::Split;
                if(totalBytes-before>MaximumBatchBytes){return invalid("capacityExceeded","OBSERVATION_BATCH_LIMIT");}
                if(recordSchema==2){const auto &point=observation.point();
                    positions[point["pointId"].toString()]=QJsonObject{{"sequence",QString::number(sequence)},
                        {"storeSequence",QString::number(observation.storeSequence)},
                        {"monotonicNanos",QString::number(observation.monotonicNanos)},
                        {"sourceGeneration",point["sourceGeneration"]}};
                    if(positions.size()>128){return invalid("sourceDiscontinuity","OBSERVATION_INPUT_INVALID");}}
                hashes.append(QCryptographicHash::hash(encoded,QCryptographicHash::Sha256).toHex());
                bytes.append(std::move(encoded));store=observation.storeSequence;mono=observation.monotonicNanos;
            }
        }
        if(retainedCount+bytes.size()>limits.maximumObservations||retainedBytes+totalBytes>limits.maximumBytes){
            if(grouped)return AppendResult::Split;
            if(!pendingReceipts.isEmpty()&&!flushReceipts()){
                if(available)gap("storageFailure");
                return AppendResult::Finished;
            }
            if(retainedCount+bytes.size()>limits.maximumObservations||retainedBytes+totalBytes>limits.maximumBytes)
                return invalid("capacityExceeded","OBSERVATION_CAPACITY_EXCEEDED");
        }
        if(!db.transaction()){gap("storageFailure");fail("OBSERVATION_WRITE_FAILED");return AppendResult::Finished;}
        // Both operations are already authorized: the centre committed each
        // receipt, and every new member was validated above. One local commit
        // avoids separate durable prune/write flushes. Neither capacity nor
        // notifications may advance when any insert or receipt rolls back.
        auto receipts=std::move(pendingReceipts);pendingReceipts.clear();receiptTimer->stop();
        qint64 removedRows=0,removedPayload=0;QString receiptError;bool receiptsOk=true;
        const auto pruning=phase("receipt");
        for(const auto &receipt:receipts)if(!ackInTransaction(receipt.stream,receipt.end,receipt.checkpoint,&removedRows,&removedPayload,&receiptError)){receiptsOk=false;break;}
        lastReceiptMicros=elapsedMicros(pruning);
        const auto inserting=phase("insert");
        bool ok=receiptsOk&&insertObservations(bytes,hashes);
        QSqlQuery header(db);header.prepare("UPDATE recovery_observation_streams SET next_sequence=?,last_store_sequence=?,last_monotonic_nanos=?,source_positions_bytes=? WHERE stream_id=? AND next_sequence=?");
        header.addBindValue(qint64(next+quint64(bytes.size())));header.addBindValue(QString::number(store));
        header.addBindValue(QString::number(mono));header.addBindValue(R::encode(positions));header.addBindValue(active);header.addBindValue(qint64(next));
        ok=ok&&header.exec()&&header.numRowsAffected()==1;header.finish();
        lastInsertMicros=elapsedMicros(inserting);
        if(!ok){
            if(!db.rollback()){db.close();available=false;poisoned=true;}
            else if(grouped&&receiptsOk){
                // Only a confirmed rollback permits a smaller retry. Restore
                // receipts before the first original batch attempts its write.
                pendingReceipts=std::move(receipts);
                if(!pendingReceipts.isEmpty())receiptTimer->start();
                return AppendResult::Split;
            }
            gap("storageFailure");fail(receiptError.isEmpty()?QStringLiteral("OBSERVATION_WRITE_FAILED"):receiptError);
            return AppendResult::Finished;
        }
        if(!commit(totalBytes+removedPayload)){db.close();available=false;poisoned=true;fail("OBSERVATION_COMMIT_UNKNOWN");return AppendResult::Finished;}
        const auto first=next;next+=quint64(bytes.size());lastStore=store;lastMono=mono;
        sourcePositions=std::move(positions);retainedCount+=bytes.size()-removedRows;retainedBytes+=totalBytes-removedPayload;committedBatches+=batches.size();
        if(!receipts.isEmpty()){++receiptCommits;++combinedReceiptCommits;}
        if(grouped)++groupedCommits;
        if(backlogGroup)++backlogCommits;
        peakCommitRows=qMax(peakCommitRows,count);
        phase("notify");
        lastWriteMicros=quint64(timing.nsecsElapsed()/1000);maximumWriteMicros=qMax(maximumWriteMicros,lastWriteMicros);
        publish();
        for(const auto &receipt:receipts)emit owner->acknowledged(receipt.stream,receipt.end);
        // No stored receipt or cursor can cover an uncommitted member.
        auto sequence=first;
        for(const auto &batch:batches){
            for(qsizetype i=0;i<batch.observations.size();++i)emit owner->stored(active,sequence++);
            emit owner->recordsCommitted();
        }
        return AppendResult::Finished;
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
            &&!pendingReceipts.isEmpty()&&!flushReceipts()){
            if(available)gap("storageFailure");
            return false;
        }
        const bool full=retainedCount>=limits.maximumObservations||retainedBytes+bytes>limits.maximumBytes;
        if(full){gap("capacityExceeded");fail("OBSERVATION_CAPACITY_EXCEEDED");return false;}if(!append(r,false)){poisoned=true;gap("storageFailure");fail("OBSERVATION_WRITE_FAILED");return false;}publish();return true;
    }
    void page(const QString &request,const QString &stream,quint64 after,int limit){
        if(!available||!W::identifier(stream)||!W::identifier(request)||limit<1||limit>R::MaximumBatchRecords||after>=quint64(std::numeric_limits<qint64>::max())){fail("OBSERVATION_PAGE_INVALID");return;}
        const auto started=phase("read");
        const auto resetPhase=qScopeGuard([this]{
            phase("idle");
        });
        QSqlQuery q(db);q.setForwardOnly(true);q.prepare("SELECT record_bytes,record_sha256 FROM recovery_observations WHERE stream_id=? AND sequence>? ORDER BY sequence LIMIT ?");q.addBindValue(stream);q.addBindValue(qint64(after));q.addBindValue(limit);
        if(!q.exec()){fail("OBSERVATION_READ_FAILED");return;}
        QJsonArray rows, sizes;
        qsizetype bytes=0;
        while(q.next()){
            const auto raw=q.value(0).toByteArray();
            const auto r=QJsonDocument::fromJson(raw).object();
            QByteArray canonical;
            if(!R::recordWithBytes(r,&canonical)||canonical!=raw
                ||QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=q.value(1).toByteArray()){
                fail("OBSERVATION_RECORD_CORRUPTED");return;
            }
            if(bytes+raw.size()>R::MaximumBatchBytes)break;
            rows.append(r);sizes.append(raw.size());bytes+=raw.size();
        }
        if(q.lastError().isValid()){fail("OBSERVATION_READ_FAILED");return;}
        q.finish();
        lastReadMicros=elapsedMicros(started);
        phase("notify");
        // Internal page metadata only. The sender adds its negotiated envelope.
        emit owner->pageReady(request,{{"schemaVersion",1},{"streamId",stream},{"records",rows},{"recordSizes",sizes}});
    }
    bool ackInTransaction(const QString &stream,quint64 end,const QString &checkpoint,
                          qint64 *removedRows,qint64 *removedPayload,QString *code){
        const auto rejected=[&](const char *reason){*code=QString::fromLatin1(reason);return false;};
        QSqlQuery q(db);q.prepare("SELECT next_sequence,ack_next_sequence FROM recovery_observation_streams WHERE stream_id=?");q.addBindValue(stream);
        if(!q.exec()||!q.next()||end>q.value(0).toULongLong()||end<q.value(1).toULongLong()){q.finish();return rejected("OBSERVATION_ACK_OUT_OF_RANGE");}q.finish();
        // An open stream has exactly one gap, its initial record. A later
        // gap closes it. Avoid parsing every acknowledged payload here.
        // Older/closed streams keep the general accounting path.
        if(!active.isEmpty()&&stream==active)
            q.prepare("SELECT COUNT(*),COALESCE(SUM(payload_bytes),0) FROM recovery_observations WHERE stream_id=? AND sequence<? AND sequence>1");
        else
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
        const auto pruning=phase("receipt");
        const auto resetPhase=qScopeGuard([this]{phase("idle");});
        qint64 removedRows=0,removedPayload=0;QString code;
        for(const auto &receipt:receipts)if(!ackInTransaction(receipt.stream,receipt.end,receipt.checkpoint,&removedRows,&removedPayload,&code)){
            if(!db.rollback()){db.close();available=false;poisoned=true;}fail(code);return false;}
        lastReceiptMicros=elapsedMicros(pruning);
        if(!commit(removedPayload)){db.close();available=false;poisoned=true;fail("OBSERVATION_ACK_UNKNOWN");return false;}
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
        if(!available||active.isEmpty()||poisoned.load()||capacityClosures.load()||through<lastStore||mono<lastMono){emit owner->cursorReady(id,{{"errorCode","OBSERVATION_FENCE_UNAVAILABLE"}});return;}
        if(recordSchema==2&&!fence(proof,through,mono,false)){emit owner->cursorReady(id,{{"errorCode","OBSERVATION_FENCE_UNAVAILABLE"}});return;}
        emit owner->cursorReady(id,{{"streamId",active},{"context",context},{"nextSequence",QString::number(next)},
            {"lastStoreSequence",QString::number(lastStore)},{"storeThroughSequence",QString::number(through)},{"monotonicNanos",QString::number(mono)}});
    }
};
bool DurableObservationQueue::validLimits(const Limits &limits){
    return limits.maximumObservations>=1&&limits.maximumObservations<=MaximumRetainedObservations
        &&limits.maximumBytes>=MinimumRetainedBytes&&limits.maximumBytes<=MaximumRetainedBytes
        &&limits.maximumPendingWrites>=1&&limits.maximumPendingWrites<=MaximumPendingObservations
        &&limits.maximumPendingBytes>=1&&limits.maximumPendingBytes<=MaximumPendingBytes;
}
DurableObservationQueue::DurableObservationQueue(QObject *p):DurableObservationQueue(Limits{},p){}
DurableObservationQueue::DurableObservationQueue(Limits l,QObject *p):QObject(p),m_impl(std::make_unique<Impl>(this,l)){}
bool DurableObservationQueue::closeForMaintenance()
{
    bool ok=false;
    m_impl->seal();
    QMetaObject::invokeMethod(m_impl->worker,[&]{
        const bool wasHealthy=m_impl->available && !m_impl->poisoned.load();
        const bool receipts=m_impl->flushReceipts();
        const bool closed=m_impl->gap("captureStopped");
        ok=wasHealthy && receipts && closed && !m_impl->maintenanceFailures
            && !m_impl->pending.load() && !m_impl->requests.load() && !m_impl->pendingRejections.load();
        m_impl->available=false;m_impl->checkpointWorker.close();m_impl->db.close();m_impl->publish();
    },Qt::BlockingQueuedConnection);
    return ok;
}

DurableObservationQueue::~DurableObservationQueue()=default;
void DurableObservationQueue::open(const QString &p){if(m_impl->openRequested.exchange(true)){emit failed("OBSERVATION_ALREADY_OPEN");return;}m_impl->request([this,p]{m_impl->open(p);});}
bool DurableObservationQueue::beginCapture(const QJsonObject &c,int schema){return R::context(c)&&(schema==1||schema==2)&&m_impl->request([this,c,schema]{m_impl->begin(c,schema);},true);}
bool DurableObservationQueue::observe(const QJsonObject &p,quint64 store,quint64 mono){
    return observeBatch({Observation{p,store,mono}});
}
bool DurableObservationQueue::observeBatch(QVector<Observation> observations){
    if(observations.isEmpty()||observations.size()>MaximumBatchObservations){emit failed("OBSERVATION_BATCH_INVALID");return false;}
    qint64 bytes=0;for(const auto &observation:observations){bytes+=observation.pointBytes();
        if(bytes>MaximumBatchBytes){m_impl->invalidate("capacityExceeded");emit failed("OBSERVATION_BATCH_LIMIT");return false;}}
    const int count=int(observations.size());
    const qint64 charge=bytes+qint64(count)*1024;
    return m_impl->admit(count,charge,[&]{
        m_impl->postAppendLocked({std::move(observations),charge});
    });
}
void DurableObservationQueue::invalidate(const QString &r){m_impl->invalidate(r);}
bool DurableObservationQueue::finishCapture(){return m_impl->request([this]{m_impl->gap("captureStopped");});}
bool DurableObservationQueue::fence(QJsonObject proof,quint64 store,quint64 mono,bool changed){
    const qint64 charge=R::encode(proof).size()+1024;
    return m_impl->admit(1,charge,[&]{
        m_impl->appendTail.reset();
        QMetaObject::invokeMethod(m_impl->worker,[this,proof=std::move(proof),store,mono,changed,charge]{
            // A rejected fence must close this stream before the next
            // accepted batch runs, even if the producer already sealed it.
            if(!m_impl->fence(proof,store,mono,changed)&&m_impl->available&&!m_impl->active.isEmpty())
                m_impl->gap("sourceDiscontinuity");
            m_impl->release(1,charge);
            m_impl->publish();
        },Qt::QueuedConnection);
    });
}
void DurableObservationQueue::requestPage(const QString &id,const QString &s,quint64 a,int l){m_impl->request([this,id,s,a,l]{m_impl->page(id,s,a,l);});}
void DurableObservationQueue::requestNextPage(const QString &id,int l,QStringList excluded){m_impl->request([this,id,l,excluded=std::move(excluded)]{m_impl->nextPage(id,l,excluded);});}
bool DurableObservationQueue::requestCursor(const QString &id,quint64 through,quint64 mono,QJsonObject proof){return m_impl->request([this,id,through,mono,proof=std::move(proof)]{m_impl->cursor(id,through,mono,proof);});}
void DurableObservationQueue::acknowledge(const QString &s,quint64 n,const QString &c){m_impl->request([this,s,n,c]{m_impl->ack(s,n,c);});}
QJsonObject DurableObservationQueue::status()const{
    QJsonObject result;
    {QMutexLocker lock(&m_impl->mutex);result=m_impl->snapshot;}
    m_impl->checkpointWorker.addStatus(result);
    {
        QMutexLocker lock(&m_impl->dispatchMutex);
        result["pendingWrites"]=m_impl->pending.load();
        result["pendingBytes"]=QString::number(m_impl->pendingBytes);
        result["peakPendingWrites"]=m_impl->peakPending;
        result["peakPendingBytes"]=QString::number(m_impl->peakPendingBytes);
        result["pendingRejections"]=QString::number(m_impl->pendingRejections.load());
        result["firstPendingRejection"]=m_impl->firstRejection;
        if(m_impl->capacityClosures.load()||m_impl->admissionSealed||m_impl->poisoned.load())result["captureActive"]=false;
    }
    result["maximumPendingWrites"]=m_impl->limits.maximumPendingWrites;result["maximumPendingBytes"]=QString::number(m_impl->limits.maximumPendingBytes);
    result["maximumRetainedObservations"]=m_impl->limits.maximumObservations;result["maximumRetainedBytes"]=QString::number(m_impl->limits.maximumBytes);return result;}
}
