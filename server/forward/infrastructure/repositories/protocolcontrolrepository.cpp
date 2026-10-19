#include "protocolcontrolrepository.h"
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>
namespace PowerCommForwarder::Infrastructure {
namespace {
constexpr qint64 MaximumBytes=64*1024*1024;
bool id(QStringView value) {
    static const QRegularExpression re(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));
    return re.match(value.toString()).hasMatch();
}
QByteArray encode(const ProtocolControlIntent &i) {
    return QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId",i.projectId},{"commandId",i.commandId},
        {"targetKey",i.targetKey},{"deadline",i.deadline.toUTC().toString(Qt::ISODateWithMs)},{"command",i.command}}).toJson(QJsonDocument::Compact);
}
bool valid(const ProtocolControlIntent &i) {
    return id(i.projectId)&&id(i.commandId)&&!i.targetKey.isEmpty()&&i.targetKey.size()<=256
        &&!i.targetKey.contains(QChar::Null)&&i.deadline.isValid()&&!i.command.isEmpty()&&encode(i).size()<=32768;
}
QByteArray digest(const QByteArray &bytes) {return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256);}
ProtocolJournalResult result(ProtocolJournalOutcome outcome) {return {outcome,{},false};}
}
struct ProtocolControlRepository::Impl {
    QString path, connection;
    QSqlDatabase db;
    std::unique_ptr<QLockFile> lock;
    QThread *owner=QThread::currentThread();
    bool ready=false;
    bool usable() const {return ready&&owner==QThread::currentThread();}
    bool exec(const QString &sql,const QVariantList &args={}) {
        QSqlQuery q(db);if(!q.prepare(sql))return false;for(const auto &v:args)q.addBindValue(v);return q.exec();
    }
    bool changedOne() { QSqlQuery q(db);return q.exec("SELECT changes()")&&q.next()&&q.value(0).toLongLong()==1; }
    bool audit(const ProtocolControlRecord &r) {
        return exec("INSERT INTO protocol_audit(project_id,command_id,version,state,reason,recorded_at) VALUES(?,?,?,?,?,?)",
            {r.intent.projectId,r.intent.commandId,qulonglong(r.version),int(r.state),r.reason.isNull()?QStringLiteral(""):r.reason,QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)});
    }
    bool recover(const QString &where,const QVariantList &args,QString reason) {
        if(!db.transaction())return false;
        auto values=QVariantList{reason,QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)};values.append(args);
        if(!exec("INSERT INTO protocol_audit(project_id,command_id,version,state,reason,recorded_at) SELECT project_id,command_id,version+1,5,?,? FROM protocol_commands WHERE "+where,values)
            ||!exec("UPDATE protocol_commands SET state=5,version=version+1,reason=? WHERE "+where,QVariantList{reason}+args)) {db.rollback();return false;}
        if(!db.commit()){db.rollback();ready=false;return false;}return true;
    }
};
ProtocolControlRepository::ProtocolControlRepository(QString path):d(std::make_unique<Impl>()) {
    d->path=path.isEmpty()?QString{}:QFileInfo(path).absoluteFilePath();
}
ProtocolControlRepository::~ProtocolControlRepository() {
    if(d->db.isValid()){d->db.close();d->db=QSqlDatabase{};QSqlDatabase::removeDatabase(d->connection);}
}
bool ProtocolControlRepository::initializeAndRecover() {
    if(d->path.isEmpty()||d->owner!=QThread::currentThread()||d->db.isValid()||QFileInfo(d->path).isSymLink()||QFileInfo(d->path).size()>MaximumBytes)return false;
    d->lock=std::make_unique<QLockFile>(d->path+".owner.lock");d->lock->setStaleLockTime(0);
    if(!d->lock->tryLock())return false;
    d->connection="protocol-control-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->db=QSqlDatabase::addDatabase("QSQLITE",d->connection);d->db.setDatabaseName(d->path);d->db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1000");
    if(!d->db.open())return false;
    QSqlQuery q(d->db);if(!q.exec("PRAGMA user_version")||!q.next())return false;const int version=q.value(0).toInt();q.finish();
    if(version!=0&&version!=1)return false;
    if(version==0){
        if(!q.exec("SELECT COUNT(*) FROM sqlite_master WHERE name NOT GLOB 'sqlite_*'")||!q.next()||q.value(0).toInt()!=0)return false;q.finish();
    }
    if(!d->exec("PRAGMA synchronous=FULL")||!d->exec("PRAGMA journal_mode=DELETE"))return false;
    QSqlQuery limits(d->db);
    if(!limits.exec("PRAGMA page_size")||!limits.next())return false;
    const auto pageSize=limits.value(0).toLongLong();limits.finish();
    if(pageSize<512||pageSize>65536||!d->exec("PRAGMA max_page_count="+QString::number(MaximumBytes/pageSize)))return false;
    if(version==0){
        if(!d->db.transaction())return false;
        const bool okay=d->exec("CREATE TABLE protocol_commands(project_id TEXT NOT NULL,command_id TEXT NOT NULL,target_key TEXT NOT NULL,deadline TEXT NOT NULL,payload BLOB NOT NULL,digest BLOB NOT NULL,state INTEGER NOT NULL CHECK(state BETWEEN 0 AND 5),version INTEGER NOT NULL,selection_id TEXT NOT NULL,reason TEXT NOT NULL,PRIMARY KEY(project_id,command_id))")
            &&d->exec("CREATE UNIQUE INDEX protocol_target_lock ON protocol_commands(project_id,target_key) WHERE state IN (0,1,2,5)")
            &&d->exec("CREATE TABLE protocol_audit(project_id TEXT NOT NULL,command_id TEXT NOT NULL,version INTEGER NOT NULL,state INTEGER NOT NULL,reason TEXT NOT NULL,recorded_at TEXT NOT NULL,PRIMARY KEY(project_id,command_id,version))")
            &&d->exec("PRAGMA user_version=1");
        if(!okay||!d->db.commit()){d->db.rollback();return false;}
    }
    if(!q.exec("PRAGMA quick_check")||!q.next()||q.value(0).toString()!="ok")return false;q.finish();
    if(!d->recover("state IN (0,1,2)",{},"CONTROL_RESTART_UNKNOWN"))return false;
    d->ready=true;return true;
}
ProtocolJournalResult ProtocolControlRepository::find(QStringView project,QStringView command) {
    if(!d->usable())return result(ProtocolJournalOutcome::Unavailable);
    QSqlQuery q(d->db);q.prepare("SELECT payload,digest,state,version,selection_id,reason,target_key,deadline FROM protocol_commands WHERE project_id=? AND command_id=?");q.addBindValue(project.toString());q.addBindValue(command.toString());
    if(!q.exec())return result(ProtocolJournalOutcome::Unavailable);
    if(!q.next())return result(ProtocolJournalOutcome::Existing);
    const auto bytes=q.value(0).toByteArray();const auto json=QJsonDocument::fromJson(bytes).object();
    ProtocolControlRecord r;r.intent={json["projectId"].toString(),json["commandId"].toString(),json["targetKey"].toString(),QDateTime::fromString(json["deadline"].toString(),Qt::ISODateWithMs),json["command"].toObject()};
    const int state=q.value(2).toInt();bool versionOkay=false,selectionOkay=false;
    r.version=q.value(3).toULongLong(&versionOkay);const auto selection=q.value(4).toString();r.selectionRequestId=selection.toULongLong(&selectionOkay);r.reason=q.value(5).toString();r.state=ProtocolControlState(state);
    if(!valid(r.intent)||r.intent.projectId!=project||r.intent.commandId!=command||encode(r.intent)!=bytes||digest(bytes)!=q.value(1).toByteArray()
        ||state<0||state>5||!versionOkay||!r.version||r.version>6||!selectionOkay||QString::number(r.selectionRequestId)!=selection
        ||((state==1||state==2||state==3)&&!r.selectionRequestId)||r.reason.size()>64
        ||q.value(6).toString()!=r.intent.targetKey||q.value(7).toString()!=r.intent.deadline.toUTC().toString(Qt::ISODateWithMs))return result(ProtocolJournalOutcome::Unavailable);
    return {ProtocolJournalOutcome::Existing,r,false};
}
ProtocolJournalResult ProtocolControlRepository::beginSelect(const ProtocolControlIntent &intent) {
    if(!d->usable())return result(ProtocolJournalOutcome::Unavailable);
    if(!valid(intent))return result(ProtocolJournalOutcome::Invalid);
    auto old=find(intent.projectId,intent.commandId);
    if(old.outcome==ProtocolJournalOutcome::Unavailable)return old;
    if(old.record){if(encode(old.record->intent)!=encode(intent))return result(ProtocolJournalOutcome::Conflict);return old;}
    if(intent.deadline<=QDateTime::currentDateTimeUtc())return result(ProtocolJournalOutcome::Invalid);
    if(QFileInfo(d->path).size()>MaximumBytes)return result(ProtocolJournalOutcome::Unavailable);
    QSqlQuery q(d->db);if(!q.exec("SELECT COUNT(*) FROM protocol_commands")||!q.next()||q.value(0).toLongLong()>=100000)return result(ProtocolJournalOutcome::Unavailable);q.finish();
    q.prepare("SELECT 1 FROM protocol_commands WHERE project_id=? AND target_key=? AND state IN(0,1,2,5)");q.addBindValue(intent.projectId);q.addBindValue(intent.targetKey);
    if(!q.exec())return result(ProtocolJournalOutcome::Unavailable);if(q.next())return result(ProtocolJournalOutcome::Conflict);q.finish();
    if(!d->db.transaction())return result(ProtocolJournalOutcome::Unavailable);
    const auto bytes=encode(intent);ProtocolControlRecord r{intent,ProtocolControlState::SelectIntent,1,0,{}};
    if(!d->exec("INSERT INTO protocol_commands VALUES(?,?,?,?,?,?,0,1,'0','')",{intent.projectId,intent.commandId,intent.targetKey,intent.deadline.toUTC().toString(Qt::ISODateWithMs),bytes,digest(bytes)})||!d->audit(r)){d->db.rollback();return result(ProtocolJournalOutcome::Unavailable);}
    if(!d->db.commit()){d->db.rollback();d->ready=false;return result(ProtocolJournalOutcome::Unavailable);}
    return {ProtocolJournalOutcome::Applied,r,true};
}
ProtocolJournalResult ProtocolControlRepository::change(QStringView project,QStringView command,quint64 version,ProtocolControlState next,QString reason,quint64 requestId) {
    auto current=find(project,command);if(!current.record)return current;
    auto r=*current.record;
    if(r.version!=version)return result(ProtocolJournalOutcome::Conflict);
    const bool pending=r.state==ProtocolControlState::SelectIntent||r.state==ProtocolControlState::Selected||r.state==ProtocolControlState::ExecuteIntent;
    const bool legal=(r.state==ProtocolControlState::SelectIntent&&next==ProtocolControlState::Selected&&requestId)
        ||(r.state==ProtocolControlState::Selected&&next==ProtocolControlState::ExecuteIntent)
        ||(r.state==ProtocolControlState::ExecuteIntent&&next==ProtocolControlState::ProtocolCompleted)
        ||(pending&&next==ProtocolControlState::ResultUnknown)
        ||((r.state==ProtocolControlState::SelectIntent||r.state==ProtocolControlState::Selected)&&next==ProtocolControlState::Rejected);
    if(!legal||reason.size()>64||(next!=ProtocolControlState::ResultUnknown&&next!=ProtocolControlState::Rejected&&r.intent.deadline<=QDateTime::currentDateTimeUtc()))return result(ProtocolJournalOutcome::Invalid);
    r.state=next;++r.version;r.reason=reason.isNull()?QStringLiteral(""):std::move(reason);if(requestId)r.selectionRequestId=requestId;
    if(!d->db.transaction())return result(ProtocolJournalOutcome::Unavailable);
    if(!d->exec("UPDATE protocol_commands SET state=?,version=?,selection_id=?,reason=? WHERE project_id=? AND command_id=? AND version=?",
        {int(next),qulonglong(r.version),QString::number(r.selectionRequestId),r.reason,project.toString(),command.toString(),qulonglong(version)})||!d->changedOne()||!d->audit(r)){d->db.rollback();return result(ProtocolJournalOutcome::Unavailable);}
    if(!d->db.commit()){d->db.rollback();d->ready=false;return result(ProtocolJournalOutcome::Unavailable);}
    return {ProtocolJournalOutcome::Applied,r,next==ProtocolControlState::ExecuteIntent};
}
ProtocolJournalResult ProtocolControlRepository::selected(QStringView p,QStringView c,quint64 v,quint64 request) {return change(p,c,v,ProtocolControlState::Selected,{},request);}
ProtocolJournalResult ProtocolControlRepository::beginExecute(QStringView p,QStringView c,quint64 v) {return change(p,c,v,ProtocolControlState::ExecuteIntent,{});}
ProtocolJournalResult ProtocolControlRepository::finish(QStringView p,QStringView c,quint64 v,ProtocolControlState state,QString reason) {
    if(state!=ProtocolControlState::ProtocolCompleted&&state!=ProtocolControlState::Rejected&&state!=ProtocolControlState::ResultUnknown)return result(ProtocolJournalOutcome::Invalid);
    return change(p,c,v,state,std::move(reason));
}
bool ProtocolControlRepository::expire(const QDateTime &now) {return d->usable()&&now.isValid()&&d->recover("state IN(0,1,2) AND deadline<=?",{now.toUTC().toString(Qt::ISODateWithMs)},"CONTROL_DEADLINE_UNKNOWN");}
bool ProtocolControlRepository::backup(const QString &destination) {
    if(!d->usable()||destination.isEmpty()||QFileInfo::exists(destination))return false;
    return d->exec("VACUUM INTO ?",{QFileInfo(destination).absoluteFilePath()});
}
}
