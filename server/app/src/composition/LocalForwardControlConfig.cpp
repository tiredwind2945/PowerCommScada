#include "powercommscada/app/LocalForwardControlConfig.h"
#include "repositories/forwardcontrolroutestore.h"
#include "repositories/localcontrolrepository.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QHash>
#include <QTemporaryDir>
#include <QLockFile>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace powercommscada::app {
using PowerCommForwarder::Infrastructure::ForwardControlRouteStore;
using PowerCommForwarder::Infrastructure::LocalControlRepository;
using namespace powercommscada::control;
namespace {
constexpr auto Project="local-project";
constexpr qint64 MaxManifest=2*1024*1024;
using Action=LocalForwardControlConfig::Action;
using Result=LocalForwardControlConfig::Result;
using Store=ForwardControlRouteStore;

QString bindingId(const QString &point){
    return QStringLiteral("local-input-")+QString::fromLatin1(QCryptographicHash::hash(
        point.toUtf8(),QCryptographicHash::Sha256).toHex().left(40));
}
std::optional<ControlTargetSet> loadTargets(const QString &path,qint64 generation,QByteArrayView sha,
    const QJsonObject &acquisition){
    const QFileInfo info(path);
    constexpr auto other=QFileDevice::ReadGroup|QFileDevice::WriteGroup|QFileDevice::ExeGroup
        |QFileDevice::ReadOther|QFileDevice::WriteOther|QFileDevice::ExeOther;
    if(!info.isFile()||info.isSymLink()||(info.permissions()&other)||info.size()>MaxManifest
#ifdef Q_OS_UNIX
        ||info.ownerId()!=uint(geteuid())
#endif
        )return {};
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly))return {};
    const auto bytes=file.read(MaxManifest+1);
    if(bytes.size()>MaxManifest)return {};
    const auto envelope=QJsonDocument::fromJson(bytes).object();
    ControlTargetSet targets;
    if(envelope.size()!=4||envelope["schemaVersion"]!=1||envelope["forwardGeneration"]!=QString::number(generation)
        ||envelope["forwardSha256"].toString().toLatin1()!=sha||!envelope["targets"].isObject()
        ||!decodeControlTargetSet(QJsonDocument(envelope["targets"].toObject()).toJson(QJsonDocument::Compact),&targets)
        ||targets.projectId!=Project||!targets.scenes.isEmpty()||targets.targets.size()>256)return {};
    QHash<QString,QJsonObject> points,channels;
    for(const auto &v:acquisition["points"].toArray()){const auto p=v.toObject();points.insert(p["id"].toString(),p);}
    for(const auto &v:acquisition["channels"].toArray()){const auto c=v.toObject();channels.insert(c["id"].toString(),c);}
    for(const auto &t:targets.targets){
        if(!t.enabled||t.nodeId!="local-node"||t.executionMode!="protocol"||!t.protocolControl||!t.approvalRequired
            ||t.sourceGeneration!=QString::number(generation)||t.targetBindingId!=bindingId(t.pointId))
            return {};
        const auto p=points.value(t.pointId),channel=channels.value(t.protocolControl->channelId);
        if(p.isEmpty()||!p["enabled"].toBool(true)||p["channelId"]!=t.protocolControl->channelId
            ||channel["protocol"]!="iec104"||!channel["enabled"].toBool(true)
            ||channel["commonAddress"]!=t.protocolControl->commonAddress)return {};
        if(t.action==ControlAction::Setpoint){
            if(!t.operation||!t.feedback||!t.protocolControl->encoding||t.protocolControl->encoding->typeId!=50)return {};
        }else if((t.action!=ControlAction::Open&&t.action!=ControlAction::Close)||t.operation)return {};
        if(t.feedback){
            const auto &f=*t.feedback;const auto feedback=points.value(f.pointId);
            if(feedback.isEmpty()||!feedback["enabled"].toBool(true)||feedback["channelId"]!=t.protocolControl->channelId
                ||f.bindingId!=bindingId(f.pointId)||f.sourceGeneration!=QString::number(generation)
                ||(t.action==ControlAction::Setpoint&&(feedback["type"]!="analog"||feedback["unit"]!=t.operation->unit)))return {};
        }
        for(const auto &permit:t.permissives){
            const auto p=points.value(permit.pointId);
            if(p.isEmpty()||!p["enabled"].toBool(true)||permit.bindingId!=bindingId(permit.pointId)
                ||permit.sourceGeneration!=QString::number(generation))return {};
        }
    }
    return targets;
}
QJsonObject base(){
    return {{"schemaVersion",1},{"project",Project},{"active",false},{"available",false},
        {"generation","0"},{"targetRevision",""},{"draftSha256",""},{"published",QJsonArray{}},
        {"draft",QJsonValue(QJsonValue::Null)},{"targets",QJsonArray{}}};
}
Result error(Store::Status status){
    switch(status){
    case Store::Status::Conflict:return {409,"CONTROL_ROUTES_CONFLICT",{}};
    case Store::Status::Invalid:return {422,"CONTROL_ROUTES_INVALID",{}};
    case Store::Status::Forbidden:return {403,"CONTROL_ROUTES_FORBIDDEN",{}};
    default:return {503,"CONTROL_ROUTES_UNAVAILABLE",{}};
    }
}
}
struct LocalForwardControlConfig::Impl {
    QString dir;
    std::unique_ptr<Store> store;
};
LocalForwardControlConfig::LocalForwardControlConfig(QString dir):d(std::make_unique<Impl>()){
    d->dir=std::move(dir);
}
LocalForwardControlConfig::~LocalForwardControlConfig()=default;
Result LocalForwardControlConfig::run(Action a,const QJsonObject &input,qint64 acquisitionGeneration,
    QByteArrayView acquisitionDigest,const QJsonObject &acquisition,const QString &actor,const std::function<bool()> &commit){
    const auto targets=loadTargets(QDir(d->dir).filePath("control-target-catalog.json"),
        acquisitionGeneration,acquisitionDigest,acquisition);
    if(!targets)return a==Action::Read?Result{200,"CONTROL_TARGET_CATALOG_UNPROVISIONED",base()}
                                      :Result{409,"CONTROL_TARGET_CATALOG_UNPROVISIONED",{}};
    if(a==Action::JournalBackup||a==Action::JournalPreview||a==Action::JournalRecover){
        using persistence::DbError;
        using persistence::DbErrorCode;
        const auto failure=[](const DbError &error)->Result{
            const int code=error.code==DbErrorCode::PermissionDenied?403:error.code==DbErrorCode::InvalidData?422:
                error.code==DbErrorCode::Conflict?409:503;
            return {code,error.diagnosticCode,{}};
        };
        const auto file=QDir(d->dir).filePath("control-journal.sqlite");
        if(a==Action::JournalBackup){
            if(!QFileInfo::exists(file))return {404,"CONTROL_JOURNAL_NOT_FOUND",{}};
            LocalControlRepository repo(file,*targets);
            if(!repo.openForArchiveRead())return {503,"CONTROL_JOURNAL_UNAVAILABLE",{}};
            // The initiating/final Web permission gates are independent of this
            // read-only scoped snapshot; it cannot classify or modify a command.
            const auto exported=repo.exportRecoveryArchive(actor,[&]{return isControlIdentifier(actor);});
            if(!exported)return failure(exported.error());
            return {200,"OK",QJsonDocument::fromJson(exported.value()).object()};
        }
        if(!commit||!commit())return {403,"CONTROL_JOURNAL_FORBIDDEN",{}};
        const auto archive=QJsonDocument(input["archive"].toObject()).toJson(QJsonDocument::Compact);
        const auto now=QDateTime::currentDateTimeUtc();
        // Always validate the exact archive and preview digest before opening or
        // creating a real instance journal. Scratch data never enables runtime.
        QTemporaryDir temporary(QDir(d->dir).filePath(".control-journal-XXXXXX"));
        if(!temporary.isValid())return {503,"CONTROL_JOURNAL_UNAVAILABLE",{}};
        const auto scratch=temporary.filePath("history.sqlite");
        LocalControlRepository previewRepo(temporary.filePath("preview.sqlite"),*targets);
        if(!previewRepo.openForArchiveMerge())return {503,"CONTROL_JOURNAL_UNAVAILABLE",{}};
        const auto preview=previewRepo.previewRecoveryArchive(archive,commit);
        if(!preview)return failure(preview.error());
        if(a==Action::JournalPreview)
            return {200,"OK",{{"schemaVersion",1},{"sha256",QString::fromLatin1(preview.value().sha256)},
                {"commands",QString::number(preview.value().commands)},
                {"unknownInterlocks",QString::number(preview.value().unknownInterlocks)},{"active",false}}};
        if(preview.value().sha256!=input["expectedSha256"].toString().toLatin1())
            return {409,"CONTROL_JOURNAL_PREVIEW_CHANGED",{}};
        const auto merge=[&](const QString &destination)->Result{
            LocalControlRepository repo(destination,*targets);
            if(!repo.openForArchiveMerge())return {409,"CONTROL_JOURNAL_OWNER_BUSY_OR_INVALID",{}};
            const auto merged=repo.mergeRecoveryArchive(archive,preview.value().sha256,actor,now,commit);
            if(!merged)return failure(merged.error());
            return {200,"OK",{{"schemaVersion",1},{"archivedCount",QString::number(merged.value())},{"active",false}}};
        };
        if(QFileInfo::exists(file))return merge(file);
        // Absent original: commit into private scratch first. Install only if
        // the intended path is still absent under the same runtime owner lock.
        const auto result=merge(scratch);
        if(result.status!=200)return result;
        QLockFile owner(file+".owner.lock");owner.setStaleLockTime(0);
        if(!owner.tryLock()||QFileInfo::exists(file)||!commit()
            ||!QFile::setPermissions(scratch,QFile::ReadOwner|QFile::WriteOwner)||!QFile::rename(scratch,file))
            return {409,"CONTROL_JOURNAL_INSTALL_CONFLICT",{}};
        return result;
    }
    if(!d->store){
        auto store=std::make_unique<Store>(QDir(d->dir).filePath("control-routes.sqlite"),Project);
        if(!store->open())return error(Store::Status::Unavailable);
        d->store=std::move(store);
    }
    if(a==Action::Backup){
        const auto exported=d->store->exportPublished(*targets);
        return exported?Result{200,"OK",QJsonDocument::fromJson(*exported).object()}:error(Store::Status::Conflict);
    }
    if(a!=Action::Read){
        const auto generation=input["expectedGeneration"].toString().toLongLong();
        const auto digest=input["draftSha256"].toString().toLatin1();
        const auto authorized=[&](QStringView,const auto &,const auto &){return commit&&commit();};
        const auto allowedPublish=[&](QStringView who,QStringView project,const auto &before,const auto &after){
            return who==actor&&authorized(project,before,after);
        };
        Store::Result result;
        if(a==Action::Stage){
            const auto rows=Store::decodeRows(input["routes"].toArray());
            if(!rows)return error(Store::Status::Invalid);
            result=d->store->saveDraft(*rows,*targets,generation,digest,authorized);
        }else if(a==Action::Publish)result=d->store->publish(*targets,generation,digest,actor,allowedPublish);
        else if(a==Action::Rollback)result=d->store->stageRollback(*targets,generation,digest,authorized);
        else if(a==Action::Import)result=d->store->stageImport(QJsonDocument(input["package"].toObject()).toJson(QJsonDocument::Compact),
            *targets,generation,digest,authorized);
        if(result.status!=Store::Status::Ok)return error(result.status);
    }
    const auto current=d->store->read(*targets);
    if(current.status!=Store::Status::Ok)return error(current.status);
    auto body=base();body["available"]=true;body["generation"]=QString::number(current.generation);
    body["targetRevision"]=targets->revisionId;body["draftSha256"]=QString::fromLatin1(current.draftSha256);
    body["published"]=Store::encodeRows(current.published);
    if(current.draft)body["draft"]=Store::encodeRows(*current.draft);
    QJsonArray options;
    for(const auto &t:targets->targets)options.append(QJsonObject{{"targetId",t.targetId},{"equipmentId",t.equipmentId},
        {"pointId",t.pointId},{"action",controlActionName(t.action)},{"revision",t.configRevision},
        {"sourceGeneration",t.sourceGeneration},{"unit",t.operation?t.operation->unit:QString()}});
    body["targets"]=options;
    return {200,"OK",body};
}
}
