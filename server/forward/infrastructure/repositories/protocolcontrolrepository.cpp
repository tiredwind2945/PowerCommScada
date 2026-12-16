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
#include <powercomm/controlwire/ProtocolRecovery.h>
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
bool validManagedDirectIntent(const ProtocolControlIntent &i){
    const auto e=PowerComm::ControlWire::journalRecordExecution({
        {"projectId",i.projectId},{"commandId",i.commandId},{"targetKey",i.targetKey},
        {"deadline",i.deadline.toUTC().toString(Qt::ISODateWithMs)},{"command",i.command}});
    return e&&e->managedDirect();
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
    QString journalId;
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
bool ProtocolControlRepository::initializeAndRecover(const QJsonObject &trustedLegacyContext) {
    if(d->path.isEmpty()||d->owner!=QThread::currentThread()||d->db.isValid()||QFileInfo(d->path).isSymLink()||QFileInfo(d->path).size()>MaximumBytes)return false;
    d->lock=std::make_unique<QLockFile>(d->path+".owner.lock");d->lock->setStaleLockTime(0);
    if(!d->lock->tryLock())return false;
    d->connection="protocol-control-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->db=QSqlDatabase::addDatabase("QSQLITE",d->connection);d->db.setDatabaseName(d->path);d->db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1000");
    if(!d->db.open())return false;
    QSqlQuery q(d->db);if(!q.exec("PRAGMA user_version")||!q.next())return false;const int version=q.value(0).toInt();q.finish();
    if(version<0||version>2)return false;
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
    if(version<2){
        if(!d->db.transaction())return false;
        bool okay=d->exec("ALTER TABLE protocol_commands ADD COLUMN endpoint_key TEXT NOT NULL DEFAULT ''")
            &&d->exec("ALTER TABLE protocol_commands ADD COLUMN equipment_key TEXT NOT NULL DEFAULT ''")
            &&d->exec("ALTER TABLE protocol_commands ADD COLUMN legacy_unmapped INTEGER NOT NULL DEFAULT 1 CHECK(legacy_unmapped IN(0,1))")
            &&d->exec("ALTER TABLE protocol_commands ADD COLUMN release_id TEXT NOT NULL DEFAULT ''")
            &&d->exec("ALTER TABLE protocol_commands ADD COLUMN release_sha256 TEXT NOT NULL DEFAULT ''")
            &&d->exec("ALTER TABLE protocol_commands ADD COLUMN release_review TEXT NOT NULL DEFAULT '0'")
            &&d->exec("ALTER TABLE protocol_commands ADD COLUMN released_at TEXT NOT NULL DEFAULT ''")
            &&d->exec("DROP INDEX protocol_target_lock")
            &&d->exec("CREATE INDEX protocol_target_lock ON protocol_commands(project_id,target_key,state,release_id)")
            &&d->exec("CREATE INDEX protocol_endpoint_lock ON protocol_commands(endpoint_key,state,release_id)")
            &&d->exec("CREATE INDEX protocol_equipment_lock ON protocol_commands(equipment_key,state,release_id)")
            &&d->exec("CREATE TABLE protocol_journal_metadata(id INTEGER PRIMARY KEY CHECK(id=1),journal_id TEXT NOT NULL)")
            &&d->exec("INSERT INTO protocol_journal_metadata VALUES(1,?)",{QUuid::createUuid().toString(QUuid::WithoutBraces)})
            &&d->exec("CREATE TABLE protocol_release_audit(project_id TEXT NOT NULL,command_id TEXT NOT NULL,release_id TEXT NOT NULL,review_version TEXT NOT NULL,release_sha256 TEXT NOT NULL,command_version INTEGER NOT NULL,recorded_at TEXT NOT NULL,PRIMARY KEY(project_id,command_id,release_id))")
            &&d->exec("PRAGMA user_version=2");
        if(!okay||!d->db.commit()){d->db.rollback();return false;}
    }
    if(!q.exec("SELECT journal_id FROM protocol_journal_metadata WHERE id=1")||!q.next())return false;
    d->journalId=q.value(0).toString();q.finish();
    if(QUuid(d->journalId).isNull()||QUuid(d->journalId).toString(QUuid::WithoutBraces)!=d->journalId)return false;
    if(!q.exec("PRAGMA quick_check")||!q.next()||q.value(0).toString()!="ok")return false;q.finish();
    if(!d->recover("state IN (0,1,2)",{},"CONTROL_RESTART_UNKNOWN"))return false;
    d->ready=true;
    if(!q.exec("SELECT project_id,command_id FROM protocol_commands")){d->ready=false;return false;}
    QVector<QPair<QString,QString>> ids;while(q.next()){if(ids.size()>=100000){d->ready=false;return false;}ids.append({q.value(0).toString(),q.value(1).toString()});}q.finish();
    for(const auto &key:ids){
        auto old=find(key.first,key.second);if(!old.record){d->ready=false;return false;}
        auto r=*old.record;
        if(!r.legacyUnmapped||r.released||trustedLegacyContext["projectId"]!=QJsonValue(r.intent.projectId))continue;
        const auto evidence=PowerComm::ControlWire::journalRecordExecution(protocolControlRecordToJson(r));
        if(!evidence||evidence->configRevision!=trustedLegacyContext["configRevision"].toString())continue;
        const auto channel=trustedLegacyContext["channels"].toObject()[evidence->channelId].toObject();
        const auto equipment=evidence->command["target"].toObject()["equipmentId"].toString();
        if(channel.isEmpty()||channel["commonAddress"].toInt()!=evidence->commonAddress||!PowerComm::ControlWire::identifier(equipment)
            ||channel["canonicalIp"].toString().isEmpty()||channel["port"].toInt()<1||channel["port"].toInt()>65535)continue;
        r.endpointKey=PowerComm::ControlWire::protocolEndpointKey(channel["canonicalIp"].toString(),quint16(channel["port"].toInt()),quint16(evidence->commonAddress),quint32(evidence->ioa));
        r.equipmentKey=PowerComm::ControlWire::protocolEquipmentKey(r.intent.projectId,equipment);++r.version;
        auto audit=r;audit.reason="CONTROL_LEGACY_RESOURCE_MAPPED";
        if(!d->db.transaction()||!d->exec("UPDATE protocol_commands SET endpoint_key=?,equipment_key=?,legacy_unmapped=0,version=? WHERE project_id=? AND command_id=? AND version=? AND legacy_unmapped=1",
            {r.endpointKey,r.equipmentKey,qulonglong(r.version),r.intent.projectId,r.intent.commandId,qulonglong(r.version-1)})||!d->changedOne()||!d->audit(audit)||!d->db.commit()){
            d->db.rollback();d->ready=false;return false;
        }
    }
    return true;
}
ProtocolJournalResult ProtocolControlRepository::find(QStringView project,QStringView command) {
    if(!d->usable())return result(ProtocolJournalOutcome::Unavailable);
    QSqlQuery q(d->db);q.prepare("SELECT payload,digest,state,version,selection_id,reason,target_key,deadline,endpoint_key,equipment_key,legacy_unmapped,release_id,release_sha256,release_review,released_at FROM protocol_commands WHERE project_id=? AND command_id=?");q.addBindValue(project.toString());q.addBindValue(command.toString());
    if(!q.exec())return result(ProtocolJournalOutcome::Unavailable);
    if(!q.next())return result(ProtocolJournalOutcome::Existing);
    const auto bytes=q.value(0).toByteArray();const auto json=QJsonDocument::fromJson(bytes).object();
    ProtocolControlRecord r;r.intent={json["projectId"].toString(),json["commandId"].toString(),json["targetKey"].toString(),QDateTime::fromString(json["deadline"].toString(),Qt::ISODateWithMs),json["command"].toObject()};
    const int state=q.value(2).toInt();bool versionOkay=false,selectionOkay=false;
    r.version=q.value(3).toULongLong(&versionOkay);const auto selection=q.value(4).toString();r.selectionRequestId=selection.toULongLong(&selectionOkay);r.reason=q.value(5).toString();r.state=ProtocolControlState(state);
    r.journalId=d->journalId;r.originalPayload=bytes;r.originalPayloadSha256=q.value(1).toByteArray().toHex();
    r.endpointKey=q.value(8).toString();r.equipmentKey=q.value(9).toString();r.legacyUnmapped=q.value(10).toBool();
    r.intent.endpointKey=r.endpointKey;r.intent.equipmentKey=r.equipmentKey;
    const auto commandJson=r.intent.command.value("command").toObject();
    const auto mode=commandJson.value("target").toObject().value("protocolControl").toObject().value("selectBeforeExecute");
    const bool direct=mode==QJsonValue(false);
    if(direct&&!PowerComm::ControlWire::localDirectCommand(commandJson)&&!validManagedDirectIntent(r.intent))
        return result(ProtocolJournalOutcome::Unavailable);
    r.releaseId=q.value(11).toString();r.releaseSha256=q.value(12).toString();bool reviewOkay=false;
    r.releaseReviewVersion=q.value(13).toString().toULongLong(&reviewOkay);r.releasedAt=q.value(14).toString();r.released=!r.releaseId.isEmpty();
    if(!valid(r.intent)||r.intent.projectId!=project||r.intent.commandId!=command||encode(r.intent)!=bytes||digest(bytes)!=q.value(1).toByteArray()
        ||state<0||state>5||!versionOkay||!r.version||r.version>65535||!selectionOkay||QString::number(r.selectionRequestId)!=selection
        ||(direct?(r.selectionRequestId||state==0||state==1||r.legacyUnmapped)
                  :((state==1||state==2||state==3)&&!r.selectionRequestId))||r.reason.size()>64
        ||q.value(6).toString()!=r.intent.targetKey||q.value(7).toString()!=r.intent.deadline.toUTC().toString(Qt::ISODateWithMs)
        ||r.endpointKey.size()>512||r.equipmentKey.size()>256||!reviewOkay||QString::number(r.releaseReviewVersion)!=q.value(13).toString()
        ||(!r.legacyUnmapped&&(r.endpointKey.isEmpty()||r.equipmentKey.isEmpty()))
        ||(r.released&&(!id(r.releaseId)||!PowerComm::ControlWire::hash(r.releaseSha256)||!r.releaseReviewVersion
            ||!QDateTime::fromString(r.releasedAt,Qt::ISODateWithMs).isValid()))
        ||(!r.released&&(!r.releaseSha256.isEmpty()||r.releaseReviewVersion||!r.releasedAt.isEmpty())))return result(ProtocolJournalOutcome::Unavailable);
    q.finish();
    if(r.released){
        QSqlQuery audit(d->db);audit.prepare("SELECT review_version,release_sha256,command_version,recorded_at FROM protocol_release_audit WHERE project_id=? AND command_id=? AND release_id=?");
        audit.addBindValue(project.toString());audit.addBindValue(command.toString());audit.addBindValue(r.releaseId);
        if(!audit.exec()||!audit.next()||audit.value(0).toString()!=QString::number(r.releaseReviewVersion)||audit.value(1).toString()!=r.releaseSha256
            ||audit.value(2).toULongLong()!=r.version||audit.value(3).toString()!=r.releasedAt)return result(ProtocolJournalOutcome::Unavailable);
    }
    return {ProtocolJournalOutcome::Existing,r,false};
}
ProtocolJournalResult ProtocolControlRepository::beginSelect(const ProtocolControlIntent &intent) {
    return begin(intent,ProtocolControlState::SelectIntent);
}
ProtocolJournalResult ProtocolControlRepository::beginDirectExecute(const ProtocolControlIntent &intent) {
    return begin(intent,ProtocolControlState::ExecuteIntent);
}
ProtocolJournalResult ProtocolControlRepository::begin(const ProtocolControlIntent &intent,ProtocolControlState initial) {
    if(!d->usable())return result(ProtocolJournalOutcome::Unavailable);
    if(!valid(intent))return result(ProtocolJournalOutcome::Invalid);
    const auto command=intent.command["command"].toObject();
    const QJsonValue mode=command.value("target").toObject().value("protocolControl").toObject().value("selectBeforeExecute");
    const bool direct=initial==ProtocolControlState::ExecuteIntent;
    if(direct!=(mode.isBool()&&!mode.toBool())||(direct&&((!PowerComm::ControlWire::localDirectCommand(command)&&!validManagedDirectIntent(intent))
        ||intent.endpointKey.isEmpty()||intent.equipmentKey.isEmpty())))return result(ProtocolJournalOutcome::Invalid);
    auto old=find(intent.projectId,intent.commandId);
    if(old.outcome==ProtocolJournalOutcome::Unavailable)return old;
    if(old.record){if(encode(old.record->intent)!=encode(intent))return result(ProtocolJournalOutcome::Conflict);return old;}
    if(intent.deadline<=QDateTime::currentDateTimeUtc())return result(ProtocolJournalOutcome::Invalid);
    if(QFileInfo(d->path).size()>MaximumBytes)return result(ProtocolJournalOutcome::Unavailable);
    QSqlQuery q(d->db);if(!q.exec("SELECT COUNT(*) FROM protocol_commands")||!q.next()||q.value(0).toLongLong()>=100000)return result(ProtocolJournalOutcome::Unavailable);q.finish();
    q.prepare("SELECT 1 FROM protocol_commands WHERE state IN(0,1,2,5) AND release_id='' AND (legacy_unmapped=1 OR (project_id=? AND target_key=?) OR (endpoint_key<>'' AND endpoint_key=?) OR (equipment_key<>'' AND equipment_key=?))");q.addBindValue(intent.projectId);q.addBindValue(intent.targetKey);q.addBindValue(intent.endpointKey);q.addBindValue(intent.equipmentKey);
    if(!q.exec())return result(ProtocolJournalOutcome::Unavailable);if(q.next())return result(ProtocolJournalOutcome::Conflict);q.finish();
    if(!d->db.transaction())return result(ProtocolJournalOutcome::Unavailable);
    const auto bytes=encode(intent);ProtocolControlRecord r{intent,initial,1,0,{}};
    if(intent.endpointKey.size()>512||intent.equipmentKey.size()>256||intent.endpointKey.isEmpty()!=intent.equipmentKey.isEmpty()){d->db.rollback();return result(ProtocolJournalOutcome::Invalid);}
    const bool unmapped=intent.endpointKey.isEmpty();
    if(!d->exec("INSERT INTO protocol_commands(project_id,command_id,target_key,deadline,payload,digest,state,version,selection_id,reason,endpoint_key,equipment_key,legacy_unmapped) VALUES(?,?,?,?,?,?,?,1,'0','',?,?,?)",{intent.projectId,intent.commandId,intent.targetKey,intent.deadline.toUTC().toString(Qt::ISODateWithMs),bytes,digest(bytes),int(initial),intent.endpointKey.isNull()?QStringLiteral(""):intent.endpointKey,intent.equipmentKey.isNull()?QStringLiteral(""):intent.equipmentKey,unmapped?1:0})||!d->audit(r)){d->db.rollback();return result(ProtocolJournalOutcome::Unavailable);}
    if(!d->db.commit()){d->db.rollback();d->ready=false;return result(ProtocolJournalOutcome::Unavailable);}
    const auto stored=find(intent.projectId,intent.commandId);if(!stored.record)return result(ProtocolJournalOutcome::Unavailable);
    return {ProtocolJournalOutcome::Applied,stored.record,true};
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
QString ProtocolControlRepository::journalId()const{return d->usable()?d->journalId:QString{};}
QJsonObject protocolControlRecordToJson(const ProtocolControlRecord &r){
    static const QStringList states{"select_intent","selected","execute_intent","protocol_completed","rejected","result_unknown"};
    return {{"schemaVersion",2},{"projectId",r.intent.projectId},{"commandId",r.intent.commandId},{"targetKey",r.intent.targetKey},
        {"deadline",r.intent.deadline.toUTC().toString(Qt::ISODateWithMs)},{"command",r.intent.command},
        {"payloadBase64",QString::fromLatin1(r.originalPayload.toBase64())},{"payloadSha256",QString::fromLatin1(r.originalPayloadSha256)},
        {"state",states.value(int(r.state))},{"version",QString::number(r.version)},{"selectionRequestId",QString::number(r.selectionRequestId)},
        {"reasonCode",r.reason},{"endpointKey",r.endpointKey},{"equipmentKey",r.equipmentKey},{"legacyUnmapped",r.legacyUnmapped},
        {"released",r.released},{"releaseId",r.releaseId},{"releaseSha256",r.releaseSha256},{"releaseReviewVersion",QString::number(r.releaseReviewVersion)},
        {"releasedAt",r.releasedAt},{"journalId",r.journalId}};
}
ProtocolJournalResult ProtocolControlRepository::release(QStringView project,QStringView command,quint64 expectedVersion,QByteArray expectedSha,
    QString releaseId,quint64 reviewVersion,QString releaseSha,const QDateTime &grantUntil,std::function<bool()> current){
    auto found=find(project,command);if(!found.record)return found;auto r=*found.record;
    if(r.released)return r.releaseId==releaseId?found:result(ProtocolJournalOutcome::Conflict);
    const auto now=QDateTime::currentDateTimeUtc();
    if(!id(releaseId)||!reviewVersion||!PowerComm::ControlWire::hash(releaseSha)||!grantUntil.isValid()||grantUntil<=now||grantUntil>now.addSecs(2)
        ||r.intent.deadline>now||r.version!=expectedVersion||r.version>=65535||PowerComm::ControlWire::journalRecordDigest(protocolControlRecordToJson(r))!=expectedSha
        ||(r.state!=ProtocolControlState::ResultUnknown&&r.state!=ProtocolControlState::ProtocolCompleted&&r.state!=ProtocolControlState::Rejected))return result(ProtocolJournalOutcome::Conflict);
    if(current&&!current())return result(ProtocolJournalOutcome::Invalid);
    if(!d->db.transaction())return result(ProtocolJournalOutcome::Unavailable);
    r.released=true;r.releaseId=std::move(releaseId);r.releaseSha256=std::move(releaseSha);r.releaseReviewVersion=reviewVersion;r.releasedAt=now.toUTC().toString(Qt::ISODateWithMs);++r.version;
    if(!d->exec("UPDATE protocol_commands SET version=?,release_id=?,release_sha256=?,release_review=?,released_at=? WHERE project_id=? AND command_id=? AND version=? AND release_id=''",
        {qulonglong(r.version),r.releaseId,r.releaseSha256,QString::number(reviewVersion),r.releasedAt,project.toString(),command.toString(),qulonglong(expectedVersion)})||!d->changedOne()
        ||!d->exec("INSERT INTO protocol_release_audit VALUES(?,?,?,?,?,?,?)",{project.toString(),command.toString(),r.releaseId,QString::number(reviewVersion),r.releaseSha256,qulonglong(r.version),r.releasedAt})
        ||(current&&!current())||QDateTime::currentDateTimeUtc()>=grantUntil){d->db.rollback();return result(ProtocolJournalOutcome::Unavailable);}
    if(!d->db.commit()){d->db.rollback();d->ready=false;return result(ProtocolJournalOutcome::Unavailable);}
    return {ProtocolJournalOutcome::Applied,r,false};
}
bool ProtocolControlRepository::backup(const QString &destination) {
    if(!d->usable()||destination.isEmpty()||QFileInfo::exists(destination))return false;
    return d->exec("VACUUM INTO ?",{QFileInfo(destination).absoluteFilePath()});
}
}
