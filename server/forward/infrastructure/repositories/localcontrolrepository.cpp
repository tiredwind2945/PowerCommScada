#include "localcontrolrepository.h"

#include <QFileInfo>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QLockFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>
#include <limits>

namespace PowerCommForwarder::Infrastructure {
using namespace powercommscada::control;
using powercommscada::persistence::DbErrorCode;
using powercommscada::persistence::DbResult;

namespace {
constexpr int HistoryPageLimit = 1000;
constexpr qint64 StorageLimitBytes = 64 * 1024 * 1024;
constexpr int ControlApplicationId = 0x5043544c; // PCTL
template<typename T> DbResult<T> fail(DbErrorCode code = DbErrorCode::Unavailable,
                                     QString reason = QStringLiteral("LOCAL_CONTROL_STORAGE_UNAVAILABLE"))
{
    return DbResult<T>::failure({code, {}, std::move(reason), false});
}
constexpr qsizetype MaxArchiveBytes=32*1024*1024, MaxAuditRows=16000;
QByteArray sha(QByteArrayView v){return QCryptographicHash::hash(v,QCryptographicHash::Sha256).toHex();}
using Command=LocalControlRepository::Command;
struct AuditEntry {Command command; QByteArray payload; QString actor;};
using Chain=QVector<AuditEntry>;
using Audit=QMap<QString,Chain>;
bool uncertain(const Command &c){
    return c.status==ControlStatus::Dispatching||c.status==ControlStatus::Sent||c.status==ControlStatus::ResultUnknown;
}
Command archiveCommand(Command c,QStringView actor,const QDateTime &now){
    c.archived=true;
    if(c.status==ControlStatus::Dispatching||c.status==ControlStatus::Sent){
        c.status=ControlStatus::ResultUnknown;c.reasonCode="COMMAND_RESULT_UNKNOWN";
    }else if(c.status==ControlStatus::AwaitingApproval||c.status==ControlStatus::Ready){
        c.status=ControlStatus::Expired;c.reasonCode="LOCAL_CONTROL_RESTORED_EXPIRED";
    }
    ++c.rowVersion;c.auditActorId=actor.toString();c.updatedAtUtc=qMax(c.updatedAtUtc,now);
    return c;
}
bool follows(const AuditEntry &entry,const Chain &chain){
    const auto &c=entry.command;
    if(chain.isEmpty())
        return c.rowVersion==1&&!c.archived
            &&(c.status==ControlStatus::Ready||c.status==ControlStatus::AwaitingApproval);
    const auto &old=chain.constLast().command;
    if(old.rowVersion>=quint64(std::numeric_limits<qint64>::max())||old.archived||c.rowVersion!=old.rowVersion+1
        ||c.updatedAtUtc<old.updatedAtUtc||!sameControlCommandIdentity(old,c))return false;
    if(c.archived)return entry.payload==encodeControlCommand(archiveCommand(old,entry.actor,c.updatedAtUtc));
    return controlTransitionAllowed(old.status,c.status)&&controlEvidenceTransitionAllowed(old,c);
}
std::optional<Audit> readArchive(QByteArrayView bytes,QStringView project){
    if(bytes.isEmpty()||bytes.size()>MaxArchiveBytes)return {};
    const auto doc=QJsonDocument::fromJson(bytes.toByteArray());
    if(!doc.isObject()||doc.toJson(QJsonDocument::Compact)!=bytes)return {};
    const auto o=doc.object();
    if(o.size()!=5||o["schemaVersion"]!=1||o["project"].toString()!=project
      ||!isControlIdentifier(o["exportedBy"].toString())||!o["events"].isArray()||!o["eventsSha256"].isString())return {};
    const auto events=o["events"].toArray();
    if(events.size()>MaxAuditRows||sha(QJsonDocument(events).toJson(QJsonDocument::Compact))!=o["eventsSha256"].toString().toLatin1())return {};
    Audit audit;QSet<QString> operationKeys;
    for(const auto &v:events){
        const auto j=v.toObject();
        const auto actor=j["actor"].toString();
        if(j.size()!=2||!isControlIdentifier(actor)||!j["command"].isObject())return {};
        const auto payload=QJsonDocument(j["command"].toObject()).toJson(QJsonDocument::Compact);
        Command c;
        if(!decodeControlCommand(payload,&c)||encodeControlCommand(c)!=payload||c.projectId!=project)return {};
        auto &chain=audit[c.commandId];
        if(chain.isEmpty()){
            const auto key=c.actor.actorId+"/"+c.idempotencyKey;
            if(operationKeys.contains(key))return {};
            operationKeys.insert(key);
        }
        AuditEntry entry{std::move(c),payload,actor};
        if(!follows(entry,chain))return {};
        chain.append(std::move(entry));
    }
    return audit;
}
QString utcText(const QDateTime &value) { return value.toUTC().toString(Qt::ISODateWithMs); }
bool guard(const std::function<bool()> &authorize)
{
    try { return authorize && authorize(); } catch (...) { return false; }
}
}
struct LocalControlRepository::Impl {
    QString path, connection;
    const ControlTargetSet published;
    QThread *const owner = QThread::currentThread();
    QSqlDatabase db;
    std::unique_ptr<QLockFile> lock;
    bool ready = false, readOnly = false, archiveOnly = false;

    Impl(QString candidate, ControlTargetSet configuration)
        : path(std::move(candidate)), published(std::move(configuration)) {}
    bool usable() const { return owner == QThread::currentThread() && ready; }
    bool query(QSqlQuery &q, const QString &sql, const QVariantList &values = {})
    {
        if (!q.prepare(sql)) return false;
        for (const auto &value : values) q.addBindValue(value);
        return q.exec();
    }
    bool execute(const QString &sql, const QVariantList &values = {}, bool oneRow = false)
    {
        QSqlQuery q(db);
        return query(q,sql,values) && (!oneRow || q.numRowsAffected()==1);
    }
    DbResult<QVector<Command>> load(const QString &sql, const QVariantList &values)
    {
        if (!usable()) return fail<QVector<Command>>();
        QSqlQuery q(db);
        if (!query(q,sql,values)) return fail<QVector<Command>>();
        QVector<Command> result;
        while (q.next()) {
            Command c;
            if (!decodeControlCommand(q.value(0).toByteArray(), &c)
                || c.projectId != q.value(1).toString() || c.commandId != q.value(2).toString()
                || q.value(3).toULongLong()!=c.rowVersion || controlStatusName(c.status)!=q.value(4).toString()
                || q.value(5).toString()!=c.actor.actorId || q.value(6).toString()!=c.idempotencyKey
                || q.value(7).toString()!=c.target.pointId || q.value(8).toString()!=c.target.equipmentId
                || !q.value(9).toBool())
                return fail<QVector<Command>>(DbErrorCode::InvalidData,"LOCAL_CONTROL_ROW_INVALID");
            result.append(std::move(c));
        }
        if (q.lastError().isValid()) return fail<QVector<Command>>();
        return DbResult<QVector<Command>>::success(std::move(result));
    }
    bool audit(const Command &c)
    {
        return execute("INSERT INTO control_audit(project,id,version,status,actor,at_utc,payload) VALUES(?,?,?,?,?,?,?)",
            {c.projectId,c.commandId,qulonglong(c.rowVersion),controlStatusName(c.status),
             c.auditActorId,utcText(c.updatedAtUtc),encodeControlCommand(c)},true);
    }
    bool insertCommand(const Command &c){
        const auto equipment=c.target.equipmentId.isNull()?QStringLiteral(""):c.target.equipmentId;
        const auto payload=encodeControlCommand(c);
        return !payload.isEmpty()&&execute(
            "INSERT INTO control_command(project,id,actor,idem,point,equipment,version,status,payload) VALUES(?,?,?,?,?,?,?,?,?)",
            {c.projectId,c.commandId,c.actor.actorId,c.idempotencyKey,c.target.pointId,equipment,
             qulonglong(c.rowVersion),controlStatusName(c.status),payload},true);
    }
    bool update(const Command &c, quint64 expected)
    {
        return execute("UPDATE control_command SET version=?,status=?,payload=? WHERE project=? AND id=? AND version=?",
            {qulonglong(c.rowVersion),controlStatusName(c.status),encodeControlCommand(c),
             c.projectId,c.commandId,qulonglong(expected)},true) && audit(c);
    }
    template<typename T> DbResult<T> rollback(DbResult<T> result)
    {
        if (!db.rollback()) ready=false;
        return result;
    }
    template<typename T> DbResult<T> commit(T value)
    {
        if (db.commit()) return DbResult<T>::success(std::move(value));
        db.rollback(); ready=false;
        return fail<T>(DbErrorCode::CommitResultUnknown,"LOCAL_CONTROL_COMMIT_UNKNOWN");
    }
};
namespace {
const QString CommandColumns = "payload,project,id,version,status,actor,idem,point,equipment,"
    "EXISTS (SELECT 1 FROM control_audit a WHERE a.project=control_command.project AND a.id=control_command.id "
    "AND a.version=control_command.version AND a.status=control_command.status AND a.payload=control_command.payload)";
const QString PendingStatuses = "('awaiting_approval','ready','dispatching','sent')";
}
LocalControlRepository::LocalControlRepository(QString path, ControlTargetSet published)
    : d(std::make_unique<Impl>(std::move(path),std::move(published))) {}
LocalControlRepository::~LocalControlRepository()
{
    if (d->db.isValid()) {
        d->db.close(); d->db=QSqlDatabase{}; QSqlDatabase::removeDatabase(d->connection);
    }
}
bool LocalControlRepository::openAndRecover(const QDateTime &nowUtc)
{ return openWritable(false,nowUtc); }
bool LocalControlRepository::openForArchiveMerge()
{ return openWritable(true,QDateTime::currentDateTimeUtc()); }
bool LocalControlRepository::openWritable(bool archiveOnly,const QDateTime &nowUtc)
{
    const QFileInfo info(d->path);
    if (d->owner!=QThread::currentThread() || d->db.isValid() || !info.isAbsolute()
        || info.isSymLink() || (info.exists()&&!info.isFile()) || info.size()>StorageLimitBytes
        || !nowUtc.isValid() || nowUtc.timeSpec()!=Qt::UTC || !validateControlTargetSet(d->published))
        return false;
    d->archiveOnly=archiveOnly;
    d->lock=std::make_unique<QLockFile>(d->path+".owner.lock");
    d->lock->setStaleLockTime(0);
    if (!d->lock->tryLock()) return false;
    d->connection="local-control-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->db=QSqlDatabase::addDatabase("QSQLITE",d->connection);
    d->db.setDatabaseName(d->path);
    d->db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=250");
    if(!d->db.open()||!d->execute("PRAGMA synchronous=FULL")||!d->execute("PRAGMA journal_mode=DELETE"))return false;
    QSqlQuery q(d->db);
    if (!q.exec("PRAGMA page_size")||!q.next())return false;
    const auto page=q.value(0).toLongLong();q.finish();
    if(page<512||page>65536||!d->execute("PRAGMA max_page_count="+QString::number(StorageLimitBytes/page)))return false;
    if(!q.exec("PRAGMA user_version")||!q.next())return false;
    const int version=q.value(0).toInt();q.finish();
    if(!q.exec("PRAGMA application_id")||!q.next())return false;
    const int app=q.value(0).toInt();q.finish();
    if((version==0&&app!=0)||(version!=0&&app!=ControlApplicationId))return false;
    if(version==0){
        if(!q.exec("SELECT count(*) FROM sqlite_master WHERE name NOT GLOB 'sqlite_*'")
            ||!q.next()||q.value(0).toInt()!=0)return false;
        q.finish();
        if(!d->db.transaction())return false;
        if(!d->execute("CREATE TABLE control_command(project TEXT NOT NULL,id TEXT NOT NULL,actor TEXT NOT NULL,"
                "idem TEXT NOT NULL,point TEXT NOT NULL,equipment TEXT NOT NULL,version INTEGER NOT NULL,status TEXT NOT NULL,"
                "payload BLOB NOT NULL,PRIMARY KEY(project,id),UNIQUE(project,actor,idem))")
            ||!d->execute("CREATE INDEX local_control_scope ON control_command(project,point,equipment,status)")
            ||!d->execute("CREATE TABLE control_audit(project TEXT NOT NULL,id TEXT NOT NULL,version INTEGER NOT NULL,"
                "status TEXT NOT NULL,actor TEXT NOT NULL,at_utc TEXT NOT NULL,payload BLOB NOT NULL,PRIMARY KEY(project,id,version))")
            ||!d->execute("CREATE TABLE control_identity(id INTEGER PRIMARY KEY CHECK(id=1), project TEXT NOT NULL)")
            ||!d->execute("INSERT INTO control_identity VALUES(1,?)",{d->published.projectId},true)
            ||!d->execute("PRAGMA application_id="+QString::number(ControlApplicationId))
            ||!d->execute("PRAGMA user_version=1")||!d->db.commit()){
            d->db.rollback();return false;
        }
    }else if(version!=1)return false;
    if(!q.exec("SELECT project FROM control_identity WHERE id=1")||!q.next()
        ||q.value(0).toString()!=d->published.projectId)return false;
    q.finish();
    if(!q.exec("PRAGMA quick_check")||!q.next()||q.value(0).toString()!="ok")return false;
    q.finish();d->ready=true;
    if(!archiveOnly&&!reconcileInterrupted(nowUtc)){d->ready=false;return false;}
    return true;
}
bool LocalControlRepository::openForArchiveRead()
{
    const QFileInfo info(d->path);
    if(d->owner!=QThread::currentThread()||d->db.isValid()||!info.isAbsolute()||info.isSymLink()
       ||!info.isFile()||info.size()<=0||info.size()>StorageLimitBytes||!validateControlTargetSet(d->published))
        return false;
    d->readOnly=true;
    d->connection="local-control-read-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->db=QSqlDatabase::addDatabase("QSQLITE",d->connection);
    d->db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=250");
    d->db.setDatabaseName(d->path);
    if(!d->db.open())return false;
    QSqlQuery q(d->db);
    if(!q.exec("PRAGMA user_version")||!q.next()||q.value(0).toInt()!=1)return false;
    q.finish();
    if(!q.exec("PRAGMA application_id")||!q.next()||q.value(0).toInt()!=ControlApplicationId)return false;
    q.finish();
    if(!q.exec("SELECT project FROM control_identity WHERE id=1")||!q.next()
       ||q.value(0).toString()!=d->published.projectId)return false;
    q.finish();
    if(!q.exec("PRAGMA quick_check")||!q.next()||q.value(0).toString()!="ok")return false;
    d->ready=true;
    return true;
}
auto LocalControlRepository::findTargets(QStringView p,QStringView r) -> Result<std::optional<ControlTargetSet>>
{
    if(!d->usable())return fail<std::optional<ControlTargetSet>>();
    return Result<std::optional<ControlTargetSet>>::success(p==d->published.projectId&&r==d->published.revisionId
        ? std::optional<ControlTargetSet>(d->published):std::nullopt);
}
auto LocalControlRepository::findPublishedTargets(QStringView p) -> Result<std::optional<ControlTargetSet>>
{ return findTargets(p,d->published.revisionId); }
auto LocalControlRepository::saveDraft(const ControlTargetSet &,quint64,quint64,QStringView,QStringView,
    std::function<bool()>) -> Result<ControlTargetSet>
{ return fail<ControlTargetSet>(DbErrorCode::PermissionDenied,"LOCAL_CONTROL_CONFIGURATION_OWNER_REQUIRED"); }

auto LocalControlRepository::findCommand(QStringView p,QStringView id) -> Result<std::optional<Command>>
{
    auto r=d->load("SELECT "+CommandColumns+" FROM control_command WHERE project=? AND id=?",{p.toString(),id.toString()});
    if(!r)return Result<std::optional<Command>>::failure(r.error());
    return Result<std::optional<Command>>::success(r.value().isEmpty()?std::nullopt:std::optional<Command>(r.value().first()));
}
auto LocalControlRepository::findByIdempotency(QStringView p,QStringView a,QStringView k) -> Result<std::optional<Command>>
{
    auto r=d->load("SELECT "+CommandColumns+" FROM control_command WHERE project=? AND actor=? AND idem=?",
        {p.toString(),a.toString(),k.toString()});
    if(!r)return Result<std::optional<Command>>::failure(r.error());
    return Result<std::optional<Command>>::success(r.value().isEmpty()?std::nullopt:std::optional<Command>(r.value().first()));
}
auto LocalControlRepository::listCommands(QStringView p,int limit) -> Result<QVector<Command>>
{
    return d->load("SELECT "+CommandColumns+" FROM control_command WHERE project=? ORDER BY rowid DESC LIMIT ?",
        {p.toString(),qBound(1,limit,HistoryPageLimit)});
}
auto LocalControlRepository::pendingFeedback(QStringView p) -> Result<QVector<Command>>
{
    const auto project=p.isEmpty()?d->published.projectId:p.toString();
    auto r=d->load("SELECT "+CommandColumns+" FROM control_command WHERE project=? AND status='sent' LIMIT ?",
        {project,MaximumPendingControlCommands+1});
    if(r&&r.value().size()>MaximumPendingControlCommands)
        return fail<QVector<Command>>(DbErrorCode::InvalidData,"LOCAL_CONTROL_PENDING_LIMIT");
    return r;
}
auto LocalControlRepository::createCommand(const Command &c,int maximumPending,std::function<bool()> authorize)
    -> Result<Command>
{
    if(!d->usable())return fail<Command>();
    if(d->readOnly||d->archiveOnly)return fail<Command>(DbErrorCode::PermissionDenied,"LOCAL_CONTROL_ARCHIVE_READ_ONLY");
    const auto published=findPublishedTarget(c.projectId,c.target.targetId);
    if(!validateControlCommand(c)||c.archived||c.rowVersion!=1||!published||!published.value()
        ||controlTargetToJson(*published.value())!=controlTargetToJson(c.target)
        ||(c.status!=ControlStatus::Ready&&c.status!=ControlStatus::AwaitingApproval))
        return fail<Command>(DbErrorCode::InvalidData,"LOCAL_CONTROL_COMMAND_INVALID");
    if(!d->db.transaction())return fail<Command>();
    const auto existing=findByIdempotency(c.projectId,c.actor.actorId,c.idempotencyKey);
    if(!existing)return d->rollback(Result<Command>::failure(existing.error()));
    if(existing.value()) {
        if(!guard(authorize))return d->rollback(fail<Command>(DbErrorCode::PermissionDenied));
        if(!sameControlCommandIdentity(*existing.value(),c))
            return d->rollback(fail<Command>(DbErrorCode::Conflict));
        return d->rollback(Result<Command>::success(*existing.value()));
    }
    const auto already=findCommand(c.projectId,c.commandId);
    if(!already)return d->rollback(Result<Command>::failure(already.error()));
    if(already.value())return d->rollback(fail<Command>(DbErrorCode::Conflict));
    QSqlQuery q(d->db);
    if(!d->query(q,"SELECT count(*) FROM control_command WHERE project=? AND status IN "+PendingStatuses,
            {c.projectId})||!q.next())return d->rollback(fail<Command>());
    const auto count=q.value(0).toInt();q.finish();
    if(count>=qBound(1,maximumPending,MaximumPendingControlCommands))
        return d->rollback(fail<Command>(DbErrorCode::CapacityExceeded));
    if(!d->query(q,"SELECT 1 FROM control_command WHERE project=? AND status IN "
            "('awaiting_approval','ready','dispatching','sent','result_unknown') "
            "AND (point=? OR (equipment<>'' AND equipment=?)) LIMIT 1",
            {c.projectId,c.target.pointId,c.target.equipmentId})||q.lastError().isValid())
        return d->rollback(fail<Command>());
    const bool busy=q.next();const bool queryError=q.lastError().isValid();q.finish();
    if(queryError)return d->rollback(fail<Command>());
    if(busy)return d->rollback(fail<Command>(DbErrorCode::Conflict,"CONTROL_TARGET_BUSY"));
    if(!guard(authorize))return d->rollback(fail<Command>(DbErrorCode::PermissionDenied));
    if(!d->insertCommand(c)||!d->audit(c))
        return d->rollback(fail<Command>());
    return d->commit(c);
}
auto LocalControlRepository::transitionCommand(const Command &next,quint64 expected,std::function<bool()> authorize)
    -> Result<Command>
{
    if(!d->usable())return fail<Command>();
    if(d->readOnly||d->archiveOnly)return fail<Command>(DbErrorCode::PermissionDenied,"LOCAL_CONTROL_ARCHIVE_READ_ONLY");
    if(!d->db.transaction())return fail<Command>();
    const auto old=findCommand(next.projectId,next.commandId);
    if(!old)return d->rollback(Result<Command>::failure(old.error()));
    if(!old.value()||old.value()->rowVersion!=expected)
        return d->rollback(fail<Command>(DbErrorCode::Conflict));
    if(expected>=quint64(std::numeric_limits<qint64>::max())||next.rowVersion!=expected+1
        ||!validateControlCommand(next)||next.archived||old.value()->archived
        ||!sameControlCommandIdentity(*old.value(),next)
        ||!controlTransitionAllowed(old.value()->status,next.status)||!controlEvidenceTransitionAllowed(*old.value(),next))
        return d->rollback(fail<Command>(DbErrorCode::InvalidData,"LOCAL_CONTROL_TRANSITION_INVALID"));
    if((next.status==ControlStatus::Ready||next.status==ControlStatus::Dispatching||next.status==ControlStatus::Cancelled||authorize)
        &&!guard(authorize))return d->rollback(fail<Command>(DbErrorCode::PermissionDenied));
    if(!d->update(next,expected))return d->rollback(fail<Command>());
    return d->commit(next);
}
auto LocalControlRepository::exportRecoveryArchive(QStringView actorId,std::function<bool()> authorize) -> Result<QByteArray>{
    if(!d->usable())return fail<QByteArray>();
    if(!guard(authorize)||!isControlIdentifier(actorId))return fail<QByteArray>(DbErrorCode::PermissionDenied);
    if(!d->db.transaction())return fail<QByteArray>();
    auto rows=d->load("SELECT "+CommandColumns+" FROM control_command WHERE project=? ORDER BY id LIMIT ?",
        {d->published.projectId,MaxAuditRows+1});
    if(!rows||rows.value().size()>MaxAuditRows)return d->rollback(fail<QByteArray>());
    Audit audit;QJsonArray events;qsizetype size=0;
    {
        QSqlQuery q(d->db);
        if(!d->query(q,"SELECT id,version,status,actor,at_utc,payload FROM control_audit WHERE project=? ORDER BY id,version LIMIT ?",
                    {d->published.projectId,MaxAuditRows+1}))return d->rollback(fail<QByteArray>());
        while(q.next()){
            const auto payload=q.value(5).toByteArray();
            size+=payload.size()+256;
            if(events.size()>=MaxAuditRows||size>MaxArchiveBytes)return d->rollback(fail<QByteArray>(DbErrorCode::CapacityExceeded));
            Command c;const auto actor=q.value(3).toString();
            if(!decodeControlCommand(payload,&c)||encodeControlCommand(c)!=payload||c.projectId!=d->published.projectId
                ||c.commandId!=q.value(0).toString()||c.rowVersion!=q.value(1).toULongLong()||controlStatusName(c.status)!=q.value(2).toString()
                ||!isControlIdentifier(actor)||utcText(c.updatedAtUtc)!=q.value(4).toString())
                return d->rollback(fail<QByteArray>(DbErrorCode::InvalidData,"LOCAL_CONTROL_AUDIT_INVALID"));
            auto &chain=audit[c.commandId];AuditEntry event{std::move(c),payload,actor};
            if(!follows(event,chain))return d->rollback(fail<QByteArray>(DbErrorCode::InvalidData,"LOCAL_CONTROL_AUDIT_INVALID"));
            events.append(QJsonObject{{"actor",actor},{"command",controlCommandToJson(event.command)}});
            chain.append(std::move(event));
        }
        if(q.lastError().isValid())return d->rollback(fail<QByteArray>());
    }
    if(audit.size()!=rows.value().size())return d->rollback(fail<QByteArray>(DbErrorCode::InvalidData,"LOCAL_CONTROL_AUDIT_INVALID"));
    for(const auto &c:rows.value()){
        const auto i=audit.constFind(c.commandId);
        if(i==audit.cend()||i->constLast().payload!=encodeControlCommand(c))
            return d->rollback(fail<QByteArray>(DbErrorCode::InvalidData,"LOCAL_CONTROL_AUDIT_INVALID"));
    }
    const auto bytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"project",d->published.projectId},
        {"exportedBy",actorId.toString()},{"eventsSha256",QString::fromLatin1(sha(QJsonDocument(events).toJson(QJsonDocument::Compact)))},{"events",events}})
        .toJson(QJsonDocument::Compact);
    if(bytes.size()>MaxArchiveBytes)return d->rollback(fail<QByteArray>(DbErrorCode::CapacityExceeded));
    if(!guard(authorize))return d->rollback(fail<QByteArray>(DbErrorCode::PermissionDenied));
    return d->commit(bytes);
}

auto LocalControlRepository::previewRecoveryArchive(QByteArrayView bytes,std::function<bool()> authorize) -> Result<RecoveryPreview>{
    if(!d->usable())return fail<RecoveryPreview>();
    if(!guard(authorize))return fail<RecoveryPreview>(DbErrorCode::PermissionDenied);
    const auto audit=readArchive(bytes,d->published.projectId);
    if(!audit)return fail<RecoveryPreview>(DbErrorCode::InvalidData,"LOCAL_CONTROL_ARCHIVE_INVALID");
    RecoveryPreview preview{sha(bytes),quint64(audit->size()),0};
    for(const auto &chain:*audit)if(uncertain(chain.constLast().command))++preview.unknownInterlocks;
    if(!guard(authorize))return fail<RecoveryPreview>(DbErrorCode::PermissionDenied);
    return Result<RecoveryPreview>::success(std::move(preview));
}

auto LocalControlRepository::mergeRecoveryArchive(QByteArrayView bytes,QByteArrayView expected,QStringView actorId,
    const QDateTime &nowUtc,std::function<bool()> authorize) -> Result<quint64>{
    if(!d->usable())return fail<quint64>();
    if(d->readOnly)return fail<quint64>(DbErrorCode::PermissionDenied,"LOCAL_CONTROL_ARCHIVE_READ_ONLY");
    if(!guard(authorize)||!isControlIdentifier(actorId))return fail<quint64>(DbErrorCode::PermissionDenied);
    if(!nowUtc.isValid()||nowUtc.timeSpec()!=Qt::UTC||bytes.isEmpty()||bytes.size()>MaxArchiveBytes
       ||expected!=sha(bytes))return fail<quint64>(DbErrorCode::InvalidData,"LOCAL_CONTROL_ARCHIVE_DIGEST");
    const auto audit=readArchive(bytes,d->published.projectId);
    if(!audit)return fail<quint64>(DbErrorCode::InvalidData,"LOCAL_CONTROL_ARCHIVE_INVALID");
    if(!d->db.transaction())return fail<quint64>();
    {
        QSqlQuery q(d->db);
        if(!d->query(q,"SELECT 1 FROM control_command WHERE project=? AND status IN "+PendingStatuses+" LIMIT 1",
                 {d->published.projectId}))return d->rollback(fail<quint64>());
        if(q.next())return d->rollback(fail<quint64>(DbErrorCode::Conflict,"LOCAL_CONTROL_JOURNAL_BUSY"));
        if(q.lastError().isValid())return d->rollback(fail<quint64>());
    }
    quint64 added=0;
    for(const auto &chain:*audit){
        const auto &incoming=chain.constLast().command;
        const auto existing=findCommand(incoming.projectId,incoming.commandId);
        const auto idem=findByIdempotency(incoming.projectId,incoming.actor.actorId,incoming.idempotencyKey);
        if(!existing||!idem)return d->rollback(fail<quint64>());
        if(existing.value()||idem.value()){
            if(!existing.value()||!idem.value()||idem.value()->commandId!=incoming.commandId
                ||existing.value()->rowVersion<incoming.rowVersion||!sameControlCommandIdentity(*existing.value(),incoming))
                return d->rollback(fail<quint64>(DbErrorCode::Conflict,"LOCAL_CONTROL_ARCHIVE_CONFLICT"));
            QSqlQuery q(d->db);
            if(!d->query(q,"SELECT payload,actor FROM control_audit WHERE project=? AND id=? AND version<=? ORDER BY version",
                  {incoming.projectId,incoming.commandId,qulonglong(incoming.rowVersion)}))return d->rollback(fail<quint64>());
            for(const auto &event:chain)
                if(!q.next()||q.value(0).toByteArray()!=event.payload||q.value(1).toString()!=event.actor)
                    return d->rollback(fail<quint64>(DbErrorCode::Conflict,"LOCAL_CONTROL_ARCHIVE_CONFLICT"));
            if(q.next()||q.lastError().isValid())return d->rollback(fail<quint64>());
            continue; // Never replace local, newer evidence with an archive.
        }
        if(!incoming.archived&&incoming.rowVersion>=quint64(std::numeric_limits<qint64>::max()))
            return d->rollback(fail<quint64>(DbErrorCode::InvalidData,"LOCAL_CONTROL_ARCHIVE_INVALID"));
        const auto final=incoming.archived?incoming:archiveCommand(incoming,actorId,nowUtc);
        if(!d->insertCommand(final))return d->rollback(fail<quint64>());
        for(const auto &event:chain){
            auto c=event.command;c.auditActorId=event.actor;
            if(!d->audit(c))return d->rollback(fail<quint64>());
        }
        if(!incoming.archived&&!d->audit(final))return d->rollback(fail<quint64>());
        ++added;
    }
    if(!guard(authorize))return d->rollback(fail<quint64>(DbErrorCode::PermissionDenied));
    return d->commit(added);
}

auto LocalControlRepository::reconcileInterrupted(const QDateTime &nowUtc) -> Result<quint64>
{
    if(!d->usable()||!nowUtc.isValid()||nowUtc.timeSpec()!=Qt::UTC)return fail<quint64>();
    if(d->readOnly||d->archiveOnly)return fail<quint64>(DbErrorCode::PermissionDenied,"LOCAL_CONTROL_ARCHIVE_READ_ONLY");
    if(!d->db.transaction())return fail<quint64>();
    const auto rows=d->load("SELECT "+CommandColumns+" FROM control_command WHERE project=? AND status IN "
        +PendingStatuses+" LIMIT ?",{d->published.projectId,MaximumPendingControlCommands+1});
    if(!rows||rows.value().size()>MaximumPendingControlCommands)return d->rollback(fail<quint64>());
    for(auto c:rows.value()){
        if(c.archived||c.rowVersion>=quint64(std::numeric_limits<qint64>::max()))return d->rollback(fail<quint64>());
        const auto old=c;
        const bool uncertain=c.status==ControlStatus::Dispatching||c.status==ControlStatus::Sent;
        c.status=uncertain?ControlStatus::ResultUnknown:ControlStatus::Expired;
        c.reasonCode=uncertain?"COMMAND_RESULT_UNKNOWN":"LOCAL_CONTROL_RESTART_EXPIRED";
        c.updatedAtUtc=qMax(nowUtc,c.updatedAtUtc);
        c.auditActorId="control-service";
        ++c.rowVersion;
        if(!validateControlCommand(c)||!sameControlCommandIdentity(old,c)
            ||!controlTransitionAllowed(old.status,c.status)||!controlEvidenceTransitionAllowed(old,c)
            ||!d->update(c,old.rowVersion))return d->rollback(fail<quint64>());
    }
    return d->commit(quint64(rows.value().size()));
}
}
