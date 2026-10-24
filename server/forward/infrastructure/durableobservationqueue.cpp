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
    mutable QMutex mutex;QJsonObject snapshot{{"ready",false},{"captureActive",false}};
    Impl(DurableObservationQueue *q,Limits l):owner(q),limits(l),worker(new QObject){worker->moveToThread(&thread);QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);thread.start();}
    ~Impl(){QMetaObject::invokeMethod(worker,[this]{gap("captureStopped");const auto name=db.connectionName();db.close();db={};if(!name.isEmpty())QSqlDatabase::removeDatabase(name);},Qt::BlockingQueuedConnection);thread.quit();thread.wait();}
    bool exec(const QString &sql){QSqlQuery q(db);return q.exec(sql);}
    void publish(){QMutexLocker lock(&mutex);snapshot={{"ready",available},{"captureActive",!active.isEmpty()&&!poisoned.load()},{"streamId",active},{"nextSequence",QString::number(next)},{"pendingWrites",pending.load()},{"recordSchemaVersion",recordSchema}};}
    void fail(const QString &code){emit owner->failed(code);publish();}
    template<class F> bool request(F &&f){if(requests.fetch_add(1)>=64){requests--;emit owner->failed("OBSERVATION_REQUEST_LIMIT");return false;}
        QMetaObject::invokeMethod(worker,[this,fn=std::forward<F>(f)]{fn();requests--;});return true;}
    void invalidate(const QString &reason){poisoned=true;if(invalidationQueued.exchange(true))return;
        QMetaObject::invokeMethod(worker,[this,reason]{gap(reason);invalidationQueued=false;});}
    QJsonObject record(const QString &kind,const QJsonValue &point,const QString &reason,quint64 store,quint64 mono){QJsonObject r{{"schemaVersion",recordSchema},{"streamId",active},{"sequence",QString::number(next)},{"context",context},{"kind",kind},{"storeSequence",QString::number(store)},{"monotonicNanos",QString::number(mono)},{"point",point},{"reason",reason}};if(recordSchema==2)r["fence"]=QJsonValue::Null;return r;}
    bool append(const QJsonObject &record,bool close){
        if(!R::record(record)||next>=quint64(std::numeric_limits<qint64>::max())||!db.transaction())return false;
        QSqlQuery q(db);q.prepare("INSERT INTO recovery_observations(stream_id,sequence,record_bytes,record_sha256,payload_bytes) VALUES(?,?,?,?,?)");
        const auto bytes=R::encode(record);q.addBindValue(active);q.addBindValue(qint64(next));q.addBindValue(bytes);q.addBindValue(R::digest(record));q.addBindValue(bytes.size());
        bool ok=q.exec();q.finish();const bool isFence=record["kind"]==QJsonValue("clockFence")||record["kind"]==QJsonValue("sourceValidity");auto positions=sourcePositions;
        if(recordSchema==2&&record["kind"]==QJsonValue("observation")){const auto p=record["point"].toObject();positions[p["pointId"].toString()]=QJsonObject{{"sequence",QString::number(next)},{"storeSequence",record["storeSequence"]},{"monotonicNanos",record["monotonicNanos"]},{"sourceGeneration",p["sourceGeneration"]}};if(positions.size()>128){db.rollback();return false;}}
        q.prepare("UPDATE recovery_observation_streams SET next_sequence=?,last_store_sequence=?,last_monotonic_nanos=?,unclean=?,last_fence_sequence=?,last_fence_monotonic_nanos=?,source_positions_bytes=? WHERE stream_id=? AND next_sequence=?");
        q.addBindValue(qint64(next+1));q.addBindValue(record["storeSequence"].toString());q.addBindValue(record["monotonicNanos"].toString());q.addBindValue(close?0:1);q.addBindValue(QString::number(isFence?next:lastFenceSequence));q.addBindValue(isFence?record["monotonicNanos"].toString():QString::number(lastFenceMono));q.addBindValue(R::encode(positions));q.addBindValue(active);q.addBindValue(qint64(next));
        ok=ok&&q.exec()&&q.numRowsAffected()==1;q.finish();
        if(!ok){if(!db.rollback()){db.close();available=false;poisoned=true;}return false;}
        if(!db.commit()){db.close();available=false;poisoned=true;return false;}
        const auto emitted=next++;lastStore=record["storeSequence"].toString().toULongLong();lastMono=record["monotonicNanos"].toString().toULongLong();sourcePositions=std::move(positions);if(isFence){lastFenceSequence=emitted;lastFenceMono=lastMono;}emit owner->stored(active,emitted);return true;
    }
    bool gap(const QString &reason){
        if(active.isEmpty())return true;const auto id=active;
        if(!append(record("gap",QJsonValue::Null,reason,lastStore,lastMono),true)){available=false;poisoned=true;fail("OBSERVATION_GAP_NOT_DURABLE");return false;}
        active.clear();context={};poisoned=false;publish();Q_UNUSED(id);return true;
    }
    void open(const QString &path){
        if(db.isValid()){fail("OBSERVATION_ALREADY_OPEN");return;}
        if(limits.maximumObservations<1||limits.maximumObservations>1000000||limits.maximumBytes<R::MaximumRecordBytes||limits.maximumBytes>1024LL*1024*1024||limits.maximumPendingWrites<1||limits.maximumPendingWrites>256){fail("OBSERVATION_LIMITS_INVALID");emit owner->ready(false);return;}
        const QFileInfo f(path);if(path.isEmpty()||f.isSymLink()||!QDir().mkpath(f.absolutePath())){fail("OBSERVATION_PATH_INVALID");emit owner->ready(false);return;}
        connection="forward-observations-"+QUuid::createUuid().toString(QUuid::WithoutBraces);db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(f.absoluteFilePath());db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=50");
        if(!db.open()||!QFile::setPermissions(f.absoluteFilePath(),QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            ||!exec("PRAGMA journal_mode=WAL")||!exec("PRAGMA synchronous=FULL")||!exec("PRAGMA foreign_keys=ON")
            ||!exec(QStringLiteral("PRAGMA max_page_count=%1").arg(limits.maximumBytes/4096+8192))){fail("OBSERVATION_STORAGE_UNAVAILABLE");emit owner->ready(false);return;}
        QSqlQuery version(db);if(!version.exec("PRAGMA user_version")||!version.next()||version.value(0).toInt()>2){fail("OBSERVATION_SCHEMA_UNSUPPORTED");emit owner->ready(false);return;}const auto oldVersion=version.value(0).toInt();version.finish();
        if(!db.transaction()||!exec("CREATE TABLE IF NOT EXISTS recovery_observation_streams(stream_id TEXT PRIMARY KEY,context_bytes BLOB NOT NULL,next_sequence INTEGER NOT NULL CHECK(next_sequence>0),ack_next_sequence INTEGER NOT NULL DEFAULT 1,checkpoint_id TEXT,last_store_sequence TEXT NOT NULL,last_monotonic_nanos TEXT NOT NULL,unclean INTEGER NOT NULL CHECK(unclean IN(0,1)),record_schema_version INTEGER NOT NULL DEFAULT 1,last_fence_sequence TEXT NOT NULL DEFAULT '0',last_fence_monotonic_nanos TEXT NOT NULL DEFAULT '0',source_positions_bytes BLOB NOT NULL DEFAULT '{}')")
            ||!exec("CREATE TABLE IF NOT EXISTS recovery_observations(stream_id TEXT NOT NULL REFERENCES recovery_observation_streams(stream_id),sequence INTEGER NOT NULL,record_bytes BLOB NOT NULL,record_sha256 TEXT NOT NULL,payload_bytes INTEGER NOT NULL,PRIMARY KEY(stream_id,sequence))")
            ||(oldVersion==1&&(!exec("ALTER TABLE recovery_observation_streams ADD COLUMN record_schema_version INTEGER NOT NULL DEFAULT 1")||!exec("ALTER TABLE recovery_observation_streams ADD COLUMN last_fence_sequence TEXT NOT NULL DEFAULT '0'")||!exec("ALTER TABLE recovery_observation_streams ADD COLUMN last_fence_monotonic_nanos TEXT NOT NULL DEFAULT '0'")||!exec("ALTER TABLE recovery_observation_streams ADD COLUMN source_positions_bytes BLOB NOT NULL DEFAULT '{}'")))
            ||!exec("PRAGMA user_version=2")||!db.commit()){db.rollback();fail("OBSERVATION_SCHEMA_FAILED");emit owner->ready(false);return;}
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
        if(!created||!q.exec()){db.rollback();active.clear();fail("OBSERVATION_CAPTURE_FAILED");return;}if(!db.commit()){db.close();available=false;poisoned=true;active.clear();fail("OBSERVATION_CAPTURE_RESULT_UNKNOWN");return;}q.finish();next=2;emit owner->stored(active,1);
        emit owner->captureStarted(active);publish();
    }
    void observe(const QJsonObject &point,quint64 store,quint64 mono){
        if(!available||active.isEmpty()){fail("OBSERVATION_CAPTURE_UNAVAILABLE");return;}
        if(poisoned.load()){gap("capacityExceeded");return;}
        if(!R::point(point)||!store||store<=lastStore||mono<lastMono||(recordSchema==2&&lastFenceSequence&&mono-lastFenceMono>1000000000ULL)){gap("sourceDiscontinuity");fail("OBSERVATION_INPUT_INVALID");return;}
        QSqlQuery capacity(db);if(!capacity.exec("SELECT COUNT(*),COALESCE(SUM(payload_bytes),0) FROM recovery_observations WHERE json_extract(record_bytes,'$.kind')<>'gap'")||!capacity.next()){gap("storageFailure");return;}
        const auto r=record("observation",point,"",store,mono);const auto bytes=R::encode(r).size();
        const bool full=capacity.value(0).toLongLong()>=limits.maximumObservations||capacity.value(1).toLongLong()+bytes>limits.maximumBytes;capacity.finish();
        if(full){gap("capacityExceeded");fail("OBSERVATION_CAPACITY_EXCEEDED");return;}
        if(!append(r,false)){poisoned=true;gap("storageFailure");fail("OBSERVATION_WRITE_FAILED");return;}publish();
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
        QSqlQuery capacity(db);if(!capacity.exec("SELECT COUNT(*),COALESCE(SUM(payload_bytes),0) FROM recovery_observations WHERE json_extract(record_bytes,'$.kind')<>'gap'")||!capacity.next()){gap("storageFailure");return false;}
        const bool full=capacity.value(0).toLongLong()>=limits.maximumObservations||capacity.value(1).toLongLong()+R::encode(r).size()>limits.maximumBytes;capacity.finish();
        if(full){gap("capacityExceeded");fail("OBSERVATION_CAPACITY_EXCEEDED");return false;}if(!append(r,false)){poisoned=true;gap("storageFailure");fail("OBSERVATION_WRITE_FAILED");return false;}publish();return true;
    }
    void page(const QString &request,const QString &stream,quint64 after,int limit){
        if(!available||!W::identifier(stream)||!W::identifier(request)||limit<1||limit>100||after>=quint64(std::numeric_limits<qint64>::max())){fail("OBSERVATION_PAGE_INVALID");return;}
        QSqlQuery q(db);q.prepare("SELECT record_bytes,record_sha256 FROM recovery_observations WHERE stream_id=? AND sequence>? ORDER BY sequence LIMIT ?");q.addBindValue(stream);q.addBindValue(qint64(after));q.addBindValue(limit);
        if(!q.exec()){fail("OBSERVATION_READ_FAILED");return;}QJsonArray rows;qsizetype bytes=0;
        while(q.next()){const auto raw=q.value(0).toByteArray();const auto r=QJsonDocument::fromJson(raw).object();if(!R::record(r)||R::encode(r)!=raw||R::digest(r)!=q.value(1).toByteArray()){fail("OBSERVATION_RECORD_CORRUPTED");return;}
            if(bytes+raw.size()>R::MaximumBatchBytes)break;rows.append(r);bytes+=raw.size();}
        emit owner->pageReady(request,{{"schemaVersion",1},{"streamId",stream},{"records",rows}});
    }
    void ack(const QString &stream,quint64 end,const QString &checkpoint){
        if(!available||!W::identifier(stream)||!W::identifier(checkpoint)||!end||end>quint64(std::numeric_limits<qint64>::max())||!db.transaction()){fail("OBSERVATION_ACK_INVALID");return;}
        QSqlQuery q(db);q.prepare("SELECT next_sequence,ack_next_sequence FROM recovery_observation_streams WHERE stream_id=?");q.addBindValue(stream);
        if(!q.exec()||!q.next()||end>q.value(0).toULongLong()||end<q.value(1).toULongLong()){q.finish();db.rollback();fail("OBSERVATION_ACK_OUT_OF_RANGE");return;}q.finish();
        q.prepare("UPDATE recovery_observation_streams SET ack_next_sequence=?,checkpoint_id=? WHERE stream_id=?");q.addBindValue(qint64(end));q.addBindValue(checkpoint);q.addBindValue(stream);const bool updated=q.exec();q.finish();
        q.prepare("DELETE FROM recovery_observations WHERE stream_id=? AND sequence<?");q.addBindValue(stream);q.addBindValue(qint64(end));
        const bool removed=updated&&q.exec();q.finish();
        q.prepare("DELETE FROM recovery_observation_streams WHERE stream_id=? AND unclean=0 AND ack_next_sequence=next_sequence AND NOT EXISTS(SELECT 1 FROM recovery_observations WHERE recovery_observations.stream_id=recovery_observation_streams.stream_id)");q.addBindValue(stream);
        if(!removed||!q.exec()){if(!db.rollback()){db.close();available=false;}fail("OBSERVATION_ACK_FAILED");return;}q.finish();
        if(!db.commit()){db.close();available=false;poisoned=true;fail("OBSERVATION_ACK_UNKNOWN");return;}emit owner->acknowledged(stream,end);publish();
    }
    void nextPage(const QString &id,int limit){QSqlQuery q(db);if(!available||!q.exec("SELECT stream_id FROM recovery_observations ORDER BY rowid LIMIT 1")){fail("OBSERVATION_READ_FAILED");return;}
        if(!q.next()){emit owner->pageReady(id,{{"schemaVersion",1},{"streamId",""},{"records",QJsonArray{}}});return;}
        const auto stream=q.value(0).toString();q.finish();page(id,stream,0,limit);}
    void cursor(const QString &id,quint64 through,quint64 mono,const QJsonObject &proof){
        if(!available||active.isEmpty()||poisoned.load()||through<lastStore||mono<lastMono){emit owner->cursorReady(id,{{"errorCode","OBSERVATION_FENCE_UNAVAILABLE"}});return;}
        if(recordSchema==2&&!fence(proof,through,mono,false)){emit owner->cursorReady(id,{{"errorCode","OBSERVATION_FENCE_UNAVAILABLE"}});return;}
        emit owner->cursorReady(id,{{"streamId",active},{"context",context},{"nextSequence",QString::number(next)},
            {"lastStoreSequence",QString::number(lastStore)},{"storeThroughSequence",QString::number(through)},{"monotonicNanos",QString::number(mono)}});
    }
};
DurableObservationQueue::DurableObservationQueue(QObject *p):DurableObservationQueue(Limits{},p){}
DurableObservationQueue::DurableObservationQueue(Limits l,QObject *p):QObject(p),m_impl(std::make_unique<Impl>(this,l)){}
DurableObservationQueue::~DurableObservationQueue()=default;
void DurableObservationQueue::open(const QString &p){if(m_impl->openRequested.exchange(true)){emit failed("OBSERVATION_ALREADY_OPEN");return;}m_impl->request([this,p]{m_impl->open(p);});}
bool DurableObservationQueue::beginCapture(const QJsonObject &c,int schema){return R::context(c)&&(schema==1||schema==2)&&m_impl->request([this,c,schema]{m_impl->begin(c,schema);});}
bool DurableObservationQueue::observe(const QJsonObject &p,quint64 store,quint64 mono){
    if(m_impl->pending.fetch_add(1)>=m_impl->limits.maximumPendingWrites){m_impl->pending--;m_impl->invalidate("capacityExceeded");emit failed("OBSERVATION_PENDING_LIMIT");return false;}
    QMetaObject::invokeMethod(m_impl->worker,[this,p,store,mono]{m_impl->observe(p,store,mono);m_impl->pending--;});return true;
}
void DurableObservationQueue::invalidate(const QString &r){m_impl->invalidate(r);}
bool DurableObservationQueue::fence(QJsonObject proof,quint64 store,quint64 mono,bool changed){
    if(m_impl->pending.fetch_add(1)>=m_impl->limits.maximumPendingWrites){m_impl->pending--;m_impl->invalidate("capacityExceeded");emit failed("OBSERVATION_PENDING_LIMIT");return false;}
    QMetaObject::invokeMethod(m_impl->worker,[this,proof=std::move(proof),store,mono,changed]{if(!m_impl->fence(proof,store,mono,changed))m_impl->invalidate("sourceDiscontinuity");m_impl->pending--;});return true;
}
void DurableObservationQueue::requestPage(const QString &id,const QString &s,quint64 a,int l){m_impl->request([this,id,s,a,l]{m_impl->page(id,s,a,l);});}
void DurableObservationQueue::requestNextPage(const QString &id,int l){m_impl->request([this,id,l]{m_impl->nextPage(id,l);});}
bool DurableObservationQueue::requestCursor(const QString &id,quint64 through,quint64 mono,QJsonObject proof){return m_impl->request([this,id,through,mono,proof=std::move(proof)]{m_impl->cursor(id,through,mono,proof);});}
void DurableObservationQueue::acknowledge(const QString &s,quint64 n,const QString &c){m_impl->request([this,s,n,c]{m_impl->ack(s,n,c);});}
QJsonObject DurableObservationQueue::status()const{QMutexLocker lock(&m_impl->mutex);return m_impl->snapshot;}
}
