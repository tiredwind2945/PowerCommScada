#include "forwardcontrolroutestore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>
#include <limits>
#include <algorithm>

namespace PowerCommForwarder::Infrastructure {
using namespace powercommscada::control;
using namespace powercommscada::integration::forward_;
using Entries=ForwardControlRouteStore::Entries;
using Targets=ForwardControlRouteStore::Targets;
using Status=ForwardControlRouteStore::Status;

namespace {
constexpr auto MaxRoutes=MaximumForwardControlRoutes;
constexpr auto MaxPayload=MaximumForwardControlRouteBytes;
// Live, previous and draft coexist. Allow bounded SQLite page/journal headroom.
constexpr qsizetype MaxDatabaseBytes=64*1024*1024;
constexpr int AppId=0x50435254; // PCRT
const QByteArray Empty="[]";
QByteArray sha(const QByteArray &bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
bool valid(const Entries &entries,const Targets &targets){
    if(entries.size()>MaxRoutes||!validateControlTargetSet(targets))return false;
    QHash<QString,ControlTarget> byId;
    for(const auto &t:targets.targets)byId.insert(t.targetId,t);
    QSet<QString> keys;
    QHash<QString,QString> wireBindings,pointBindings;
    QHash<QString,bool> wireModes;
    for(const auto &entry:entries){
        const auto &r=entry.route;
        const auto t=byId.constFind(r.targetId);
        const bool analog=r.action==ControlAction::Setpoint;
        bool generationOkay=false;
        const auto generation=r.sourceGeneration.toULongLong(&generationOkay);
        if(t==byId.cend()||r.projectId!=targets.projectId||r.configRevision!=targets.revisionId
            ||r.configRevision!=t->configRevision||r.sourceGeneration!=t->sourceGeneration||r.action!=t->action
            ||!isControlIdentifier(r.upstreamId)||!isControlIdentifier(r.upstreamPointId)
            ||!isControlIdentifier(t->pointId)||!isControlIdentifier(t->equipmentId)
            ||!generationOkay||!generation||QString::number(generation)!=r.sourceGeneration
            ||!entry.commonAddress||!entry.informationAddress||entry.informationAddress>0xffffff
            ||(r.enabled&&(!t->enabled||t->executionMode!="protocol"||!t->protocolControl)))
            return false;
        if(analog){
            if(!t->operation||t->parameterType!=ControlParameterType::Decimal
                ||!t->feedback||!t->feedback->parameterRelative||!t->protocolControl
                ||!t->protocolControl->encoding||t->protocolControl->encoding->typeId!=50
                ||r.engineeringUnit.isEmpty()||r.engineeringUnit!=t->operation->unit)return false;
        }else if((r.action!=ControlAction::Open&&r.action!=ControlAction::Close)||t->operation
                 ||!r.engineeringUnit.isEmpty()||t->parameterType!=ControlParameterType::None)return false;
        const auto wire=r.upstreamId+"/"+QString::number(entry.commonAddress)+"/"
            +QString::number(entry.informationAddress)+(analog?"/50":"/45");
        const auto point=r.upstreamId+"/"+r.upstreamPointId;
        const auto binding=point+"/"+t->equipmentId+"/"+t->pointId;
        const auto key=wire+"/"+controlActionName(r.action);
        if((wireModes.contains(wire)&&wireModes.value(wire)!=entry.directExecute)
            ||keys.contains(key)||(wireBindings.contains(wire)&&wireBindings.value(wire)!=binding)
            ||(pointBindings.contains(point)&&pointBindings.value(point)!=wire))return false;
        keys.insert(key);wireBindings.insert(wire,binding);pointBindings.insert(point,wire);
        wireModes.insert(wire,entry.directExecute);
    }
    return true;
}
QByteArray encode(const Entries &entries){
    QJsonArray a;
    for(const auto &x:entries){const auto &r=x.route;
        QJsonObject row{{"ca",int(x.commonAddress)},{"ioa",int(x.informationAddress)},
            {"project",r.projectId},{"revision",r.configRevision},{"sourceGeneration",r.sourceGeneration},
            {"enabled",r.enabled},{"peer",r.upstreamId},{"point",r.upstreamPointId},{"target",r.targetId},
            {"unit",r.engineeringUnit},{"action",controlActionName(r.action)}};
        if(x.directExecute)row["upstreamMode"]="direct";
        a.append(row);
    }
    return QJsonDocument(a).toJson(QJsonDocument::Compact);
}
std::optional<Entries> decode(const QByteArray &bytes){
    if(bytes.size()>MaxPayload)return {};
    const auto json=QJsonDocument::fromJson(bytes);
    if(!json.isArray()||json.array().size()>MaxRoutes)return {};
    Entries entries;
    for(const auto &v:json.array()){
        const auto o=v.toObject();
        auto action=ControlAction::Open;
        const int ca=o["ca"].toInt(-1),ioa=o["ioa"].toInt(-1);
        if(ca<1||ca>65535||ioa<1||ioa>0xffffff||!parseControlAction(o["action"].toString(),&action))return {};
        const auto mode=o.value("upstreamMode");
        if(!mode.isUndefined()&&mode!=QJsonValue("direct"))return {};
        entries.append({{o["peer"].toString(),o["point"].toString(),action,o["project"].toString(),o["target"].toString(),
            o["revision"].toString(),o["sourceGeneration"].toString(),o["enabled"].toBool(),o["unit"].toString()},
            quint16(ca),quint32(ioa),!mode.isUndefined()});
    }
    if(encode(entries)!=bytes)return {}; // Exactly the expected fields and types.
    return entries;
}
QJsonArray rowsOf(const QByteArray &bytes){
    const auto doc=QJsonDocument::fromJson(bytes);
    return doc.isObject()?doc.object()["routes"].toArray():doc.array();
}
QJsonObject modesOf(const QByteArray &bytes){
    return QJsonDocument::fromJson(bytes).object()["channelModes"].toObject();
}
QByteArray payload(const Entries &rows,const QJsonObject &modes){
    if(modes.isEmpty())return encode(rows);
    return QJsonDocument(QJsonObject{{"routes",QJsonDocument::fromJson(encode(rows)).array()},
                                    {"channelModes",modes}}).toJson(QJsonDocument::Compact);
}
bool validModes(const QJsonObject &modes,const Entries &rows){
    if(modes.size()>MaximumForwardControlChannelModes)return false;
    for(auto it=modes.begin();it!=modes.end();++it){
        bool ok=false;const auto ca=it.key().toUInt(&ok);
        if(!ok||!ca||ca>65535||QString::number(ca)!=it.key()
            ||(*it!="direct"&&*it!="selectBeforeExecute"))return false;
    }
    return std::all_of(rows.cbegin(),rows.cend(),[&](const auto &row){
        const auto mode=modes.value(QString::number(row.commonAddress));
        return mode.isUndefined()||row.directExecute==(mode=="direct");
    });
}
std::optional<Entries> decodePayload(const QByteArray &bytes){
    if(bytes.size()>MaxPayload)return {};
    const auto rows=decode(QJsonDocument(rowsOf(bytes)).toJson(QJsonDocument::Compact));
    const auto modes=modesOf(bytes);
    if(!rows||!validModes(modes,*rows)||payload(*rows,modes)!=bytes)return {};
    return rows;
}
bool authorized(const ForwardControlRouteStore::Authorize &check,QStringView project,const Entries &old,const Entries &next){
    try {return check&&check(project,old,next);} catch(...){return false;}
}
}
struct ForwardControlRouteStore::Impl{
    QString path,project,name;
    QSqlDatabase db;
    QThread *owner=QThread::currentThread();
    std::unique_ptr<QLockFile> lock;
    bool ready=false, readOnly=false;
    struct State{qint64 generation;QByteArray live,previous,draft,digest;bool local104OnActivation=false;};
    bool exec(const QString &sql,const QVariantList &args={},bool one=false){
        QSqlQuery q(db);
        if(!q.prepare(sql))return false;
        for(const auto &v:args)q.addBindValue(v);
        return q.exec()&&(!one||q.numRowsAffected()==1);
    }
    bool queryPublication(QSqlQuery &q,qint64 generation){
        if(!q.prepare("SELECT sha FROM control_route_publish WHERE generation=?"))return false;
        q.addBindValue(generation);
        return q.exec();
    }
    std::optional<State> state(){
        if(!ready||owner!=QThread::currentThread())return {};
        QSqlQuery q(db);
        if(!q.exec("SELECT generation,live,previous,draft,sha FROM control_route_state WHERE id=1")||!q.next())return {};
        State s{q.value(0).toLongLong(),q.value(1).toByteArray(),q.value(2).toByteArray(),
            q.value(3).toByteArray(),q.value(4).toByteArray()};
        if(s.generation<0||!decodePayload(s.live)||!decodePayload(s.previous)
            ||(!s.draft.isEmpty()&&(!decodePayload(s.draft)||sha(s.draft)!=s.digest))
            ||(s.draft.isEmpty()&&!s.digest.isEmpty()))return {};
        q.finish();
        if(s.generation>0){
            if(!queryPublication(q,s.generation)||!q.next()||q.value(0).toByteArray()!=sha(s.live))return {};
            q.finish();
            // Old databases have no runtime intent table. Treat published rows
            // from such databases as configuration only, including after upgrade.
            if(!q.exec("SELECT count(*) FROM sqlite_master WHERE type='table' AND name='control_route_local104'")||!q.next())return {};
            const bool hasIntentTable=q.value(0).toInt()==1;
            q.finish();
            if(hasIntentTable){
                if(!q.prepare("SELECT sha FROM control_route_local104 WHERE generation=?"))return {};
                q.addBindValue(s.generation);
                if(!q.exec())return {};
                if(q.next()){
                    if(q.value(0).toByteArray()!=sha(s.live))return {};
                    s.local104OnActivation=true;
                }else if(q.lastError().isValid())return {};
            }
        }
        return s;
    }
    bool replace(const State &next,const State &expected,QStringView actor={}){
        if(readOnly||!db.transaction())return false;
        if(!exec("UPDATE control_route_state SET generation=?,live=?,previous=?,draft=COALESCE(?,X''),sha=COALESCE(?,X'') "
            "WHERE id=1 AND generation=? AND sha=COALESCE(?,X'')",
            {next.generation,next.live,next.previous,next.draft,next.digest,expected.generation,expected.digest},true)){
            if(!db.rollback())ready=false;
            return false;
        }
        if(!actor.isEmpty()&&!exec("INSERT INTO control_route_publish(generation,actor,sha,at_utc) VALUES(?,?,?,?)",
            {next.generation,actor.toString(),sha(next.live),QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},true)){
            if(!db.rollback())ready=false;
            return false;
        }
        if(!actor.isEmpty()&&next.local104OnActivation
            &&(!exec("CREATE TABLE IF NOT EXISTS control_route_local104(generation INTEGER PRIMARY KEY,sha BLOB NOT NULL)")
                ||!exec("INSERT INTO control_route_local104(generation,sha) VALUES(?,?)",
                    {next.generation,sha(next.live)},true))) {
            if(!db.rollback())ready=false;
            return false;
        }
        if(db.commit())return true;
        db.rollback();ready=false; // Never report an uncertain commit as success.
        return false;
    }
};
ForwardControlRouteStore::ForwardControlRouteStore(QString path,QString project):d(std::make_unique<Impl>()){
    d->path=std::move(path);d->project=std::move(project);
}
ForwardControlRouteStore::~ForwardControlRouteStore(){
    if(d->db.isValid()){d->db.close();d->db=QSqlDatabase{};QSqlDatabase::removeDatabase(d->name);}
}
std::optional<Entries> ForwardControlRouteStore::decodeRows(const QJsonArray &rows){
    return decode(QJsonDocument(rows).toJson(QJsonDocument::Compact));
}
QJsonArray ForwardControlRouteStore::encodeRows(const Entries &rows){
    return QJsonDocument::fromJson(encode(rows)).array();
}
bool ForwardControlRouteStore::open(){
    const QFileInfo f(d->path);
    if(d->owner!=QThread::currentThread()||d->db.isValid()||!f.isAbsolute()||f.isSymLink()
        ||(f.exists()&&!f.isFile())||f.size()>MaxDatabaseBytes||!isControlIdentifier(d->project))return false;
    d->lock=std::make_unique<QLockFile>(d->path+".owner.lock");d->lock->setStaleLockTime(0);
    if(!d->lock->tryLock())return false;
    d->name="forward-routes-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->db=QSqlDatabase::addDatabase("QSQLITE",d->name);
    d->db.setDatabaseName(d->path);
    if(!d->db.open()||!d->exec("PRAGMA synchronous=FULL"))return false;
    QSqlQuery q(d->db);
    if(!q.exec("PRAGMA user_version")||!q.next())return false;
    const int schema=q.value(0).toInt();q.finish();
    if(!q.exec("PRAGMA application_id")||!q.next())return false;
    const int app=q.value(0).toInt();q.finish();
    if(schema==0&&app==0){
        if(!q.exec("SELECT count(*) FROM sqlite_master WHERE name NOT GLOB 'sqlite_*'")
           ||!q.next()||q.value(0).toInt()!=0)return false;
        q.finish();
        if(!d->db.transaction())return false;
        if(!d->exec("CREATE TABLE control_route_state(id INTEGER PRIMARY KEY CHECK(id=1),project TEXT NOT NULL,"
                "generation INTEGER NOT NULL,live BLOB NOT NULL,previous BLOB NOT NULL,draft BLOB NOT NULL,sha BLOB NOT NULL)")
            ||!d->exec("INSERT INTO control_route_state VALUES(1,?,0,?,?,X'',X'')",{d->project,Empty,Empty},true)
            ||!d->exec("CREATE TABLE control_route_publish(generation INTEGER PRIMARY KEY,actor TEXT NOT NULL,"
                "sha BLOB NOT NULL,at_utc TEXT NOT NULL)")
            ||!d->exec("PRAGMA application_id="+QString::number(AppId))
            ||!d->exec("PRAGMA user_version=1")||!d->db.commit()){d->db.rollback();return false;}
    }else if(schema!=1||app!=AppId)return false;
    if(!q.exec("SELECT project FROM control_route_state WHERE id=1")||!q.next()||q.value(0).toString()!=d->project)return false;
    q.finish();d->ready=true;
    if(!d->state()){d->ready=false;return false;}
    return true;
}
bool ForwardControlRouteStore::openReadOnly(){
    const QFileInfo f(d->path);
    if(d->owner!=QThread::currentThread()||d->db.isValid()||!f.isAbsolute()||f.isSymLink()
        ||!f.isFile()||f.size()>MaxDatabaseBytes||!isControlIdentifier(d->project))return false;
    d->readOnly=true;
    d->name="forward-routes-reader-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->db=QSqlDatabase::addDatabase("QSQLITE",d->name);
    d->db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=0");
    d->db.setDatabaseName(d->path);
    if(!d->db.open()||!d->exec("PRAGMA query_only=ON"))return false;
    const auto check=[&](const QString &sql,const QVariant &expected){
        QSqlQuery q(d->db);
        return q.exec(sql)&&q.next()&&q.value(0)==expected;
    };
    d->ready=check("PRAGMA user_version",1)&&check("PRAGMA application_id",AppId)
        &&check("SELECT project FROM control_route_state WHERE id=1",d->project);
    if(d->ready&&!d->state())d->ready=false;
    return d->ready;
}
std::optional<bool> ForwardControlRouteStore::targetReferenced(QStringView id){
    const auto s=d->state();
    if(!s||!isControlIdentifier(id))return {};
    for(const auto &bytes:{s->live,s->previous,s->draft}){
        if(bytes.isEmpty())continue;
        const auto rows=decodePayload(bytes);
        if(!rows)return {};
        if(std::any_of(rows->cbegin(),rows->cend(),[&](const auto &row){return row.route.targetId==id;}))return true;
    }
    return false;
}
ForwardControlRouteStore::Result ForwardControlRouteStore::read(const Targets &targets){
    const auto s=d->state();
    if(!s)return {};
    const auto live=decodePayload(s->live);
    if(targets.projectId!=d->project||!live||!valid(*live,targets))return {Status::Conflict,s->generation};
    const auto draft=s->draft.isEmpty()?std::nullopt:decodePayload(s->draft);
    return {Status::Ok,s->generation,s->digest,*live,draft,s->local104OnActivation,modesOf(s->live),modesOf(s->draft)};
}
ForwardControlRouteStore::Result ForwardControlRouteStore::saveDraft(const Entries &entries,const Targets &targets,
    qint64 generation,QByteArray expected,const Authorize &authorize,std::optional<QJsonObject> channelModes){
    const auto s=d->state();
    if(!s)return {};
    if(s->generation!=generation||s->digest!=expected)return {Status::Conflict,s->generation};
    const auto modes=channelModes.value_or(modesOf(s->draft.isEmpty()?s->live:s->draft));
    if(targets.projectId!=d->project||!valid(entries,targets)||!validModes(modes,entries)||payload(entries,modes).size()>MaxPayload)return {Status::Invalid,generation};
    const auto live=decodePayload(s->live);
    if(!live||!authorized(authorize,d->project,*live,entries))return {Status::Forbidden,generation};
    auto next=*s;next.draft=payload(entries,modes);next.digest=sha(next.draft);
    if(!d->replace(next,*s))return {};
    return {Status::Ok,generation,next.digest,*live};
}
ForwardControlRouteStore::Result ForwardControlRouteStore::publish(const Targets &targets,qint64 generation,
    QByteArray expected,QStringView actor,const PublishAuthorize &authorize,PublicationPolicy policy){
    const auto s=d->state();
    if(!s)return {};
    if(s->generation!=generation||s->digest!=expected||expected.isEmpty()||generation==std::numeric_limits<qint64>::max())
        return {Status::Conflict,s->generation};
    const auto previous=decodePayload(s->live),proposed=decodePayload(s->draft);
    if(!previous||!proposed||targets.projectId!=d->project||!valid(*proposed,targets))return {Status::Invalid,generation};
    if(policy==PublicationPolicy::Local104OnActivation){
        // The native listener still has the existing Framework allowlist
        // limit per command type. Reject before committing a non-loadable draft.
        constexpr qsizetype MaxNativeAddressesPerType=4096;
        QSet<quint32> single,adjustment;
        for(const auto &row:*proposed){
            if(!row.route.enabled)continue;
            auto &addresses=row.route.action==ControlAction::Setpoint?adjustment:single;
            addresses.insert(row.informationAddress);
            if(addresses.size()>MaxNativeAddressesPerType)return {Status::Invalid,generation};
        }
    }
    const auto configuredModes=modesOf(s->draft);
    if(policy!=PublicationPolicy::Local104OnActivation&&
        (std::any_of(configuredModes.begin(),configuredModes.end(),[](const auto &mode){return mode=="direct";})
            ||std::any_of(proposed->cbegin(),proposed->cend(),[](const auto &row){return row.directExecute;})))
        return {Status::Invalid,generation};
    const auto check=[&](QStringView project,const Entries &old,const Entries &next){
        return isControlIdentifier(actor)&&authorize&&authorize(actor,project,old,next);
    };
    if(!authorized(check,d->project,*previous,*proposed))return {Status::Forbidden,generation};
    const auto next=Impl::State{generation+1,s->draft,s->live,QByteArray(""),QByteArray(""),
        policy==PublicationPolicy::Local104OnActivation};
    if(!d->replace(next,*s,actor))return {};
    return {Status::Ok,next.generation,{},*proposed,std::nullopt,next.local104OnActivation};
}
std::optional<QByteArray> ForwardControlRouteStore::exportPublished(const Targets &targets){
    const auto current=read(targets);
    if(current.status!=Status::Ok)return {};
    const auto bytes=payload(current.published,current.publishedModes);
    QJsonObject backup{{"schemaVersion",1},{"project",d->project},
        {"generation",QString::number(current.generation)},{"sha256",QString::fromLatin1(sha(bytes))},
        {"routes",rowsOf(bytes)}};
    if(!current.publishedModes.isEmpty())backup["channelModes"]=current.publishedModes;
    return QJsonDocument(backup).toJson(QJsonDocument::Compact);
}
ForwardControlRouteStore::Result ForwardControlRouteStore::stageImport(QByteArrayView bytes,const Targets &targets,
    qint64 generation,QByteArray expected,const Authorize &authorize){
    if(bytes.size()>MaxPayload+1024)return {Status::Invalid};
    const auto package=QJsonDocument::fromJson(bytes.toByteArray()).object();
    if(package.size()!=(package.contains("channelModes")?6:5)||(package.contains("channelModes")&&!package["channelModes"].isObject())||package["schemaVersion"]!=1||package["project"]!=d->project
        ||!package["routes"].isArray()||!package["generation"].isString()||!package["sha256"].isString())
        return {Status::Invalid};
    const auto version=package["generation"].toString();
    bool flag=false;const auto exportedGeneration=version.toLongLong(&flag);
    if(!flag||exportedGeneration<0||QString::number(exportedGeneration)!=version)return {Status::Invalid};
    const auto modes=package["channelModes"].toObject();
    const auto parsed=decodeRows(package["routes"].toArray());
    if(!parsed||package["sha256"].toString().toLatin1()!=sha(payload(*parsed,modes)))return {Status::Invalid};
    return saveDraft(*parsed,targets,generation,std::move(expected),authorize,modes);
}
ForwardControlRouteStore::Result ForwardControlRouteStore::stageRollback(const Targets &targets,qint64 generation,
    QByteArray expected,const Authorize &authorize){
    const auto s=d->state();
    if(!s)return {};
    if(s->generation==0||s->generation!=generation||s->digest!=expected)return {Status::Conflict,s->generation};
    const auto previous=decodePayload(s->previous);
    if(!previous)return {};
    return saveDraft(*previous,targets,generation,std::move(expected),authorize,modesOf(s->previous));
}
}
