#include "durableprotocolqueue.h"
#include <powercomm/forwardwire/ProtocolEvents.h>
#include <QThread>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QFileInfo>
#include <QFile>
#include <QDir>
namespace PowerCommForwarder {
namespace P=PowerComm::ForwardWire::ProtocolEvents;
class DurableProtocolQueue::Impl {
public:
    DurableProtocolQueue *q;QThread thread;QObject *worker=new QObject;QSqlDatabase db;bool available=false,opened=false;
    explicit Impl(DurableProtocolQueue *owner):q(owner){worker->moveToThread(&thread);QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);thread.start();}
    ~Impl(){QMetaObject::invokeMethod(worker,[this]{const auto name=db.connectionName();db.close();db={};if(!name.isEmpty())QSqlDatabase::removeDatabase(name);},Qt::BlockingQueuedConnection);thread.quit();thread.wait();}
    bool sql(const QString &s){QSqlQuery query(db);return query.exec(s);}
    void publish(bool failure=false){
        QSqlQuery query(db);qint64 count=0,bytes=0;
        if(available&&(!query.exec("SELECT COUNT(*),COALESCE(SUM(length(payload)),0) FROM protocol_events")||!query.next())){available=false;failure=true;}
        else if(available){count=query.value(0).toLongLong();bytes=query.value(1).toLongLong();}
        {QMutexLocker lock(&q->mutex);q->state["ready"]=available;q->state["count"]=QString::number(count);q->state["bytes"]=QString::number(bytes);if(failure)q->state["failures"]=QString::number(q->state["failures"].toString().toULongLong()+1);}
        if(failure)emit q->failed();
    }
    void open(const QString &path){
        if(opened){emit q->ready(false);return;}opened=true;const QFileInfo file(path);
        if(!file.isAbsolute()||file.isSymLink()||(file.exists()&&(!file.isFile()||file.size()>32*1024*1024))||!QDir().mkpath(file.absolutePath())){publish(true);emit q->ready(false);return;}
        db=QSqlDatabase::addDatabase("QSQLITE","forward-protocol-"+P::uuid());db.setDatabaseName(path);db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=50");
        bool ok=db.open();
        QSqlQuery version(db);ok=ok&&version.exec("PRAGMA user_version")&&version.next();const int v=ok?version.value(0).toInt():-1;version.finish();
        // Inspect format before changing an existing database's journal mode.
        ok=ok&&(v==0||v==1);QSqlQuery pageSize(db);
        ok=ok&&pageSize.exec("PRAGMA page_size")&&pageSize.next()&&pageSize.value(0).toInt()==4096;pageSize.finish();
        QSqlQuery inventory(db);ok=ok&&inventory.exec("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'")&&inventory.next()&&inventory.value(0).toInt()==(v==0?0:1);inventory.finish();
        if(ok&&v==1){QSqlQuery shape(db);ok=shape.exec("SELECT id,event_id,project_id,node_id,payload,sha256 FROM protocol_events LIMIT 0");}
        ok=ok&&QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            &&sql("PRAGMA journal_mode=WAL")&&sql("PRAGMA synchronous=FULL")&&sql("PRAGMA max_page_count=8192");
        if(ok&&v==0){
            QSqlQuery inventory(db);ok=inventory.exec("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'")&&inventory.next()&&inventory.value(0).toInt()==0;inventory.finish();
            ok=ok&&db.transaction()&&sql("CREATE TABLE protocol_events(id INTEGER PRIMARY KEY AUTOINCREMENT,event_id TEXT NOT NULL UNIQUE,project_id TEXT NOT NULL,node_id TEXT NOT NULL,payload BLOB NOT NULL,sha256 TEXT NOT NULL)")
                &&sql("CREATE INDEX protocol_scope ON protocol_events(project_id,node_id,id)")&&sql("PRAGMA user_version=1")&&db.commit();
            if(!ok)db.rollback();
        }else if(v!=1)ok=false;
        QSqlQuery check(db);ok=ok&&check.exec("PRAGMA quick_check")&&check.next()&&check.value(0).toString()=="ok";check.finish();
        // Verify retained records before declaring a restored queue available.
        QSqlQuery rows(db);ok=ok&&rows.exec("SELECT event_id,project_id,node_id,payload,sha256 FROM protocol_events ORDER BY id");int count=0;qint64 bytes=0;
        while(ok&&rows.next()){
            const auto raw=rows.value(3).toByteArray();const auto event=QJsonDocument::fromJson(raw).object();bytes+=raw.size();
            ok=++count<=MaximumRows&&bytes<=MaximumBytes&&P::event(event)&&P::bytes(event)==raw&&event["eventId"]==QJsonValue(rows.value(0).toString())
                &&event["projectId"]==QJsonValue(rows.value(1).toString())&&event["nodeId"]==QJsonValue(rows.value(2).toString())&&P::digest(event)==rows.value(4).toString();
        }
        rows.finish();available=ok;publish(!ok);emit q->ready(ok);
    }
    void append(const QJsonObject &event){
        bool ok=available&&db.transaction();QSqlQuery count(db);
        ok=ok&&count.exec("SELECT COUNT(*),COALESCE(SUM(length(payload)),0) FROM protocol_events")&&count.next();
        const auto raw=P::bytes(event);ok=ok&&count.value(0).toInt()<MaximumRows&&count.value(1).toLongLong()+raw.size()<=MaximumBytes;count.finish();
        QSqlQuery insert(db);insert.prepare("INSERT INTO protocol_events(event_id,project_id,node_id,payload,sha256) VALUES(?,?,?,?,?)");
        for(const auto &v:{event["eventId"].toString(),event["projectId"].toString(),event["nodeId"].toString()})insert.addBindValue(v);
        insert.addBindValue(raw);insert.addBindValue(P::digest(event));ok=ok&&insert.exec()&&db.commit();if(!ok)db.rollback();
        --q->pending;publish(!ok);if(ok)emit q->stored();else emit q->writeRejected(event["lostRecords"].toString().toULongLong());
    }
    void page(const QString &project,const QString &node,const QString &requestId){
        QJsonArray result;bool ok=available;QSqlQuery rows(db);rows.prepare("SELECT payload,sha256 FROM protocol_events WHERE project_id=? AND node_id=? ORDER BY id LIMIT 16");rows.addBindValue(project);rows.addBindValue(node);ok=ok&&rows.exec();
        while(ok&&rows.next()){const auto raw=rows.value(0).toByteArray();const auto e=QJsonDocument::fromJson(raw).object();ok=P::event(e)&&P::bytes(e)==raw&&P::digest(e)==rows.value(1).toString();if(ok)result.append(e);}
        --q->pending;if(!ok){available=false;publish(true);result={};}emit q->pageReady(result,requestId);
    }
    void ack(const QJsonArray &events,const QString &requestId){
        bool ok=available&&db.transaction();
        for(const auto &v:events){const auto e=v.toObject();QSqlQuery remove(db);remove.prepare("DELETE FROM protocol_events WHERE event_id=? AND sha256=?");remove.addBindValue(e["eventId"].toString());remove.addBindValue(P::digest(e));ok=ok&&remove.exec()&&remove.numRowsAffected()==1;}
        ok=ok&&db.commit();if(!ok)db.rollback();--q->pending;publish(!ok);emit q->acknowledged(ok,requestId);
    }
};
DurableProtocolQueue::DurableProtocolQueue(QObject *parent):QObject(parent),d(std::make_unique<Impl>(this)){
    state={{"ready",false},{"schemaVersion",1},{"count","0"},{"bytes","0"},{"failures","0"},{"maximumRows",MaximumRows},{"maximumBytes",QString::number(MaximumBytes)},{"maximumDatabaseBytes",QString::number(32*1024*1024)}};
}
bool DurableProtocolQueue::closeForMaintenance()
{
    bool ok=false;
    QMetaObject::invokeMethod(d->worker,[&]{
        const auto saved=status();
        ok=d->available && !pending.load() && saved["failures"].toString().toULongLong()==0;
        d->available=false;d->db.close();
    },Qt::BlockingQueuedConnection);
    return ok;
}

DurableProtocolQueue::~DurableProtocolQueue(){
    // Jobs access d through the owner. Drain their FIFO before reset clears
    // that pointer; all status/mutex members are still alive in this body.
    QMetaObject::invokeMethod(d->worker,[]{},Qt::BlockingQueuedConnection);
    d.reset();
}
void DurableProtocolQueue::open(QString path){QMetaObject::invokeMethod(d->worker,[this,path=std::move(path)]{d->open(path);},Qt::QueuedConnection);}
bool DurableProtocolQueue::enqueue(QJsonObject event){
    if(QThread::currentThread()!=thread()||!P::event(event))return false;
    if(pending.fetch_add(1)>=MaximumPending){--pending;return false;}
    QMetaObject::invokeMethod(d->worker,[this,event=std::move(event)]{d->append(event);},Qt::QueuedConnection);return true;
}
bool DurableProtocolQueue::requestPage(QString project,QString node,QString requestId){
    if(QThread::currentThread()!=thread())return false;
    if(pending.fetch_add(1)>=MaximumPending){--pending;return false;}
    QMetaObject::invokeMethod(d->worker,[this,project=std::move(project),node=std::move(node),requestId=std::move(requestId)]{d->page(project,node,requestId);},Qt::QueuedConnection);return true;
}
bool DurableProtocolQueue::acknowledge(QJsonArray events,QString requestId){
    if(QThread::currentThread()!=thread()||events.isEmpty()||events.size()>P::MaximumEvents)return false;
    for(const auto &v:events)if(!P::event(v.toObject()))return false;
    if(pending.fetch_add(1)>=MaximumPending){--pending;return false;}
    QMetaObject::invokeMethod(d->worker,[this,events=std::move(events),requestId=std::move(requestId)]{d->ack(events,requestId);},Qt::QueuedConnection);return true;
}
bool DurableProtocolQueue::backup(QString path){
    if(QThread::currentThread()!=thread()||!QFileInfo(path).isAbsolute()||QFileInfo::exists(path)||QFileInfo(path).isSymLink())return false;
    if(pending.fetch_add(1)>=MaximumPending){--pending;return false;}
    QMetaObject::invokeMethod(d->worker,[this,path=std::move(path)]{
        QSqlQuery query(d->db);query.prepare("VACUUM INTO ?");query.addBindValue(path);const bool ok=d->available&&query.exec()&&QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::WriteOwner);--pending;emit backedUp(ok);
    },Qt::QueuedConnection);return true;
}
QJsonObject DurableProtocolQueue::status()const{QMutexLocker lock(&mutex);auto result=state;result["pending"]=pending.load();return result;}
}
