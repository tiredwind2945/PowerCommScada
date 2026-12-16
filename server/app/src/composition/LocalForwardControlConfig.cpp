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
#include <QSaveFile>
#include <QUuid>
#include <algorithm>
#include <limits>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace powercommscada::app {
using PowerCommForwarder::Infrastructure::ForwardControlRouteStore;
using PowerCommForwarder::Infrastructure::LocalControlRepository;
using namespace powercommscada::control;
namespace {
constexpr auto Project="local-project";
constexpr qint64 MaxManifest=MaximumForwardControlCatalogBytes;
using Action=LocalForwardControlConfig::Action;
using Result=LocalForwardControlConfig::Result;
using Store=ForwardControlRouteStore;

QString bindingId(const QString &point){
    return QStringLiteral("local-input-")+QString::fromLatin1(QCryptographicHash::hash(
        point.toUtf8(),QCryptographicHash::Sha256).toHex().left(40));
}
QByteArray readPrivateCatalog(const QString &path){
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
    return bytes.size()>MaxManifest?QByteArray{}:bytes;
}
bool validMode(QJsonValue mode){return mode=="direct"||mode=="selectBeforeExecute";}
std::optional<ControlTargetSet> decodeTargets(QByteArrayView bytes,qint64 generation,QByteArrayView sha,
    const QJsonObject &acquisition,QJsonObject *channelModes=nullptr){
    const auto envelope=QJsonDocument::fromJson(bytes.toByteArray()).object();
    ControlTargetSet targets;
    const auto modes=envelope["channelModes"].toObject();
    if((envelope.size()!=4&&!(envelope.size()==5&&envelope["channelModes"].isObject()))
        ||(envelope.contains("channelModes")&&!envelope["channelModes"].isObject())||modes.size()>256||envelope["schemaVersion"]!=1||envelope["forwardGeneration"]!=QString::number(generation)
        ||envelope["forwardSha256"].toString().toLatin1()!=sha||!envelope["targets"].isObject()
        ||!decodeControlTargetSet(QJsonDocument(envelope["targets"].toObject()).toJson(QJsonDocument::Compact),&targets)
        ||!validateLocalForwardControlCapacity(targets))return {};
    QHash<QString,QJsonObject> points,channels;
    for(const auto &v:acquisition["points"].toArray()){const auto p=v.toObject();points.insert(p["id"].toString(),p);}
    for(const auto &v:acquisition["channels"].toArray()){const auto c=v.toObject();channels.insert(c["id"].toString(),c);}
    for(auto it=modes.begin();it!=modes.end();++it){
        const auto channel=channels.value(it.key());
        if(!validMode(it.value())||channel["protocol"]!="iec104"||!channel["enabled"].toBool(true))return {};
    }
    QHash<QString,bool> addressModes;
    for(const auto &t:targets.targets){
        if(!t.enabled||t.nodeId!="local-node"||t.executionMode!="protocol"||!t.protocolControl
            ||t.sourceGeneration!=QString::number(generation)||t.targetBindingId!=bindingId(t.pointId))
            return {};
        const auto p=points.value(t.pointId),channel=channels.value(t.protocolControl->channelId);
        if(p.isEmpty()||!p["enabled"].toBool(true)||p["channelId"]!=t.protocolControl->channelId
            ||channel["protocol"]!="iec104"||!channel["enabled"].toBool(true)
            ||channel["commonAddress"]!=t.protocolControl->commonAddress)return {};
        const auto &protocol=*t.protocolControl;
        const auto key=protocol.channelId+"/"+QString::number(protocol.commonAddress)+"/"+QString::number(protocol.ioa)
            +(t.action==ControlAction::Setpoint?"/50":"/45");
        if(addressModes.contains(key)&&addressModes.value(key)!=protocol.selectBeforeExecute)return {};
        addressModes.insert(key,protocol.selectBeforeExecute);
        if(modes.contains(protocol.channelId)
            &&(modes[protocol.channelId]=="selectBeforeExecute")!=protocol.selectBeforeExecute)return {};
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
    if(channelModes)*channelModes=modes;
    return targets;
}
bool existsOrLink(const QString &path){
    const QFileInfo file(path);return file.exists()||file.isSymLink();
}
QString digestString(QByteArrayView bytes){
    return bytes.isEmpty()?QString{}:QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
bool simpleTarget(const ControlTarget &target){
    if(target.approvalRequired||!target.permissives.isEmpty()||!target.protocolControl)return false;
    if(!target.operation)return !target.feedback&&
        (target.action==ControlAction::Open||target.action==ControlAction::Close);
    const auto &encoding=target.protocolControl->encoding;
    const auto feedback=target.feedback;
    return target.action==ControlAction::Setpoint&&encoding&&encoding->typeId==50
        &&encoding->valueSource=="parameter"&&encoding->scale=="1"&&encoding->offset=="0"
        &&feedback&&feedback->parameterRelative&&feedback->predicate&&feedback->predicate->kind=="range"
        &&feedback->timeoutMillis==5000&&feedback->predicate->minimum==feedback->predicate->maximum
        &&target.operation->maximumAgeMillis==0;
}
std::optional<ControlTarget> makeTarget(const QJsonObject &input,const QJsonObject &acquisition,
    QString revision,qint64 generation,const ControlTarget *previous){
    const auto text=[&](const char *key){return input[key].toString();};
    auto action=ControlAction::Open;
    if(!parseControlAction(text("action"),&action)
        ||(action!=ControlAction::Open&&action!=ControlAction::Close&&action!=ControlAction::Setpoint))return {};
    const bool analog=action==ControlAction::Setpoint;
    const QSet<QString> basic{"targetId","equipmentId","channelId","pointId","action","ioa"};
    auto expected=basic;
    if(analog)expected.unite({"minimum","maximum","step","feedbackPointId","tolerance"});
    const auto mode=input.value("downstreamMode");
    if(!mode.isUndefined()){
        if(mode!="direct"&&mode!="selectBeforeExecute")return {};
        expected.insert("downstreamMode");
    }
    const auto keys=input.keys();
    if(QSet<QString>(keys.cbegin(),keys.cend())!=expected)return {};
    for(const auto &key:expected)if(key!="ioa"&&(!input[key].isString()||input[key].toString().size()>64))return {};
    const auto ioa=input["ioa"].toInt(-1);
    if(input["ioa"]!=ioa||ioa<1||ioa>0xffffff)return {};
    if(!isControlIdentifier(text("equipmentId"))||!isControlIdentifier(text("pointId"))||
        !isControlIdentifier(text("channelId")))return {};
    if(previous&&(previous->equipmentId!=text("equipmentId")||previous->pointId!=text("pointId")
        ||previous->protocolControl->channelId!=text("channelId")||previous->action!=action))return {};
    QJsonObject channel,point,feedback;
    for(const auto &value:acquisition["channels"].toArray()){
        const auto row=value.toObject();if(row["id"]==text("channelId"))channel=row;
    }
    if(channel.isEmpty()||channel["protocol"]!="iec104"||!channel["enabled"].toBool(true))return {};
    for(const auto &value:acquisition["points"].toArray()){
        const auto row=value.toObject();if(row["channelId"]!=channel["id"]||!row["enabled"].toBool(true))continue;
        if(row["id"]==text("pointId"))point=row;
        if(analog&&row["id"]==text("feedbackPointId"))feedback=row;
    }
    if(point["type"]!=(analog?"analog":"single_point"))return {};
    ControlTarget t;
    t.targetId=previous?previous->targetId:QUuid::createUuid().toString(QUuid::WithoutBraces);
    t.equipmentId=text("equipmentId");t.nodeId="local-node";t.pointId=text("pointId");
    t.targetBindingId=bindingId(t.pointId);t.action=action;t.approvalRequired=false;t.enabled=true;
    t.configRevision=std::move(revision);t.sourceGeneration=QString::number(generation);t.executionMode="protocol";
    t.protocolControl=ControlProtocol{text("channelId"),channel["commonAddress"].toInt(),ioa,action==ControlAction::Close};
    t.protocolControl->selectBeforeExecute=mode.isUndefined()
        ?(!previous||previous->protocolControl->selectBeforeExecute):mode=="selectBeforeExecute";
    if(analog){
        const auto unit=point["unit"].toString(), tolerance=text("tolerance");int cmp=0;
        if(feedback["type"]!="analog"||feedback["unit"]!=unit||unit.isEmpty()||feedback["id"]==point["id"]
            ||!compareControlDecimals(tolerance,u"0",&cmp)||cmp<0)return {};
        t.parameterType=ControlParameterType::Decimal;t.minimum=text("minimum");t.maximum=text("maximum");
        t.operation=ControlOperation{"遥调",unit,text("step"),{},0};
        t.protocolControl->encoding=ControlEncoding{50,"parameter","","1","0"};
        const auto id=text("feedbackPointId");
        t.feedback=ControlFeedback{id,bindingId(id),t.sourceGeneration,false,5000,ControlPredicate{"range","",tolerance,tolerance},true};
    }
    if(!validateControlTarget(t))return {};
    return t;
}
Result targetConfiguration(Action a,const QJsonObject &input,const QString &directory,qint64 generation,
    QByteArrayView sha,const QJsonObject &acquisition,const std::function<bool()> &commit){
    const auto path=QDir(directory).filePath("control-target-catalog.json");
    const auto routePath=QDir(directory).filePath("control-routes.sqlite");
    const auto writable=a!=Action::TargetRead;
    std::unique_ptr<QLockFile> lock;
    if(writable){
        if(!commit||!commit())return {403,"CONTROL_TARGETS_FORBIDDEN",{}};
        if(QFileInfo(path+".owner.lock").isSymLink())return {409,"CONTROL_TARGETS_CHANGED",{}};
        lock=std::make_unique<QLockFile>(path+".owner.lock");lock->setStaleLockTime(0);
        if(!lock->tryLock())return {409,"CONTROL_TARGETS_CHANGED",{}};
    }
    auto bytes=readPrivateCatalog(path);
    const bool absent=!existsOrLink(path);
    QJsonObject channelModes;
    auto targets=decodeTargets(bytes,generation,sha,acquisition,&channelModes);
    const bool available=generation>0&&(absent||bool(targets));
    const auto stale=QStringLiteral("CONTROL_TARGET_CATALOG_STALE");
    if(writable){
        if(!available||input["acquisitionSha256"]!=QString::fromLatin1(sha)
            ||input["expectedCatalogSha256"]!=digestString(bytes))return {409,stale,{}};
        if(!targets){
            ControlTargetSet initial;
            initial.projectId=Project;initial.revisionId="local-control-1";
            initial.rowVersion=0;initial.revisionRowVersion=1;
            targets=initial;
        }
        auto &set=*targets;
        const auto operations=a==Action::TargetBatch?input["operations"].toArray():QJsonArray{
            a==Action::TargetRemove?QJsonObject{{"action","remove"},{"targetId",input["targetId"]}}:
                QJsonObject{{"action","save"},{"target",input["target"]}}};
        if(operations.isEmpty()||operations.size()>MaximumForwardControlEditOperations)return {422,"CONTROL_TARGETS_INVALID",{}};
        const auto unreferenced=[&](const QString &targetId){
            if(!existsOrLink(routePath))return true;
            Store routes(routePath,Project);
            const auto referenced=routes.openReadOnly()?routes.targetReferenced(targetId):std::nullopt;
            return referenced&&!*referenced;
        };
        for(const auto &operation:operations){
            const auto op=operation.toObject();
            if(op["action"]=="channelMode"){
                const auto setting=op["channelMode"].toObject();
                const auto channelId=setting["channelId"].toString();
                const auto mode=setting["mode"];
                bool found=false;
                for(const auto &v:acquisition["channels"].toArray()){
                    const auto ch=v.toObject();
                    if(ch["id"]==channelId&&ch["protocol"]=="iec104"&&ch["enabled"].toBool(true)){found=true;break;}
                }
                if(setting.size()!=2||!isControlIdentifier(channelId)||!found||!validMode(mode))
                    return {422,"CONTROL_TARGETS_INVALID",{}};
                const bool sbo=mode=="selectBeforeExecute";
                for(auto &t:set.targets){
                    if(!t.protocolControl||t.protocolControl->channelId!=channelId||t.protocolControl->selectBeforeExecute==sbo)continue;
                    if(!simpleTarget(t))return {409,"CONTROL_TARGETS_LEGACY_READ_ONLY",{}};
                    if(!unreferenced(t.targetId))return {409,"CONTROL_TARGETS_REFERENCED",{}};
                    t.protocolControl->selectBeforeExecute=sbo;
                }
                channelModes.insert(channelId,mode);
                continue;
            }
            const auto removing=op["action"]=="remove";
            auto row=op["target"].toObject();
            const auto afterId=row.take("afterTargetId").toString();
            const auto id=removing?op["targetId"].toString():row["targetId"].toString();
            if((removing||!id.isEmpty())&&!isControlIdentifier(id))return {422,"CONTROL_TARGETS_INVALID",{}};
            auto it=std::find_if(set.targets.begin(),set.targets.end(),[&](const auto &t){return t.targetId==id;});
            const bool existing=it!=set.targets.end();
            if(!id.isEmpty()&&!existing)return {409,"CONTROL_TARGETS_CHANGED",{}};
            if(existing){
                if(!simpleTarget(*it))return {409,"CONTROL_TARGETS_LEGACY_READ_ONLY",{}};
                if(!unreferenced(id))return {409,"CONTROL_TARGETS_REFERENCED",{}};
            }
            if(removing)set.targets.erase(it);
            else{
                const auto inherited=channelModes.value(row["channelId"].toString());
                if(!inherited.isUndefined()){
                    if(row.contains("downstreamMode")&&row["downstreamMode"]!=inherited)return {422,"CONTROL_TARGETS_INVALID",{}};
                    row["downstreamMode"]=inherited;
                }
                const auto target=makeTarget(row,acquisition,set.revisionId,generation,existing?&*it:nullptr);
                if(!target)return {422,"CONTROL_TARGETS_INVALID",{}};
                const auto &p=*target->protocolControl;
                for(const auto &other:set.targets){
                    if(other.targetId==id||!other.protocolControl)continue;
                    const auto &op=*other.protocolControl;
                    if(p.channelId==op.channelId&&p.ioa==op.ioa
                        &&(target->action==ControlAction::Setpoint)==(other.action==ControlAction::Setpoint)
                        &&(target->action==other.action||target->equipmentId!=other.equipmentId||target->pointId!=other.pointId))
                        return {422,"CONTROL_TARGETS_DUPLICATE_ADDRESS",{}};
                }
                if(!afterId.isEmpty()){
                    if(existing||!isControlIdentifier(afterId))return {422,"CONTROL_TARGETS_INVALID",{}};
                    const auto after=std::find_if(set.targets.begin(),set.targets.end(),[&](const auto &t){return t.targetId==afterId;});
                    if(after==set.targets.end()||!after->protocolControl||after->protocolControl->channelId!=p.channelId
                        ||(after->action==ControlAction::Setpoint)!=(target->action==ControlAction::Setpoint))
                        return {409,"CONTROL_TARGETS_CHANGED",{}};
                    set.targets.insert(after+1,*target);
                }else if(existing)*it=*target;else set.targets.push_back(*target);
                if(target->operation||set.targets.size()>MaximumControlTargets)set.schemaVersion=2;
            }
            if(set.targets.size()>MaximumForwardControlActions)return {422,"CONTROL_TARGETS_INVALID",{}};
        }
        if(set.rowVersion==std::numeric_limits<quint64>::max()||set.targets.size()>MaximumForwardControlActions)return {422,"CONTROL_TARGETS_INVALID",{}};
        ++set.rowVersion;
        QJsonObject manifest{{"schemaVersion",1},{"forwardGeneration",QString::number(generation)},
            {"forwardSha256",QString::fromLatin1(sha)},{"targets",controlTargetSetToJson(set)}};
        if(!channelModes.isEmpty())manifest.insert("channelModes",channelModes);
        const auto json=QJsonDocument(manifest).toJson(QJsonDocument::Compact);
        if(json.size()>MaxManifest||!decodeTargets(json,generation,sha,acquisition))return {422,"CONTROL_TARGETS_INVALID",{}};
        if(!commit()||existsOrLink(path)==absent||readPrivateCatalog(path)!=bytes)return {409,stale,{}};
        QSaveFile file(path);
        if(!file.open(QIODevice::WriteOnly)||!file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            ||file.write(json)!=json.size()||!file.commit())return {503,"CONTROL_TARGETS_UNAVAILABLE",{}};
        bytes=json;
    }
    // Stale catalogs remain non-operable. Read their point references for impact
    // review only, never use this fallback to authorize a write or bind a route.
    QJsonArray review;
    if(targets||!absent){
        const auto envelope=QJsonDocument::fromJson(bytes).object();
        ControlTargetSet historical;
        if(decodeControlTargetSet(QJsonDocument(envelope["targets"].toObject()).toJson(QJsonDocument::Compact),&historical)
            &&validateLocalForwardControlCapacity(historical)){
            for(const auto &t:historical.targets)if(t.protocolControl){
                QJsonObject row{{"pointId",t.pointId},{"channelId",t.protocolControl->channelId},{"ioa",t.protocolControl->ioa},
                    {"action",controlActionName(t.action)}};
                if(t.feedback)row["feedbackPointId"]=t.feedback->pointId;
                review.append(row);
            }
        }
    }
    QHash<QString,QString> names;
    for(const auto &value:acquisition["points"].toArray()){
        const auto point=value.toObject();names.insert(point["id"].toString(),point["name"].toString());
    }
    QJsonArray rows;
    if(targets)for(const auto &t:targets->targets){
        const auto &p=*t.protocolControl;
        QJsonObject row{{"targetId",t.targetId},{"equipmentId",t.equipmentId},{"pointId",t.pointId},
            {"channelId",p.channelId},{"ca",p.commonAddress},{"ioa",p.ioa},{"action",controlActionName(t.action)},
            {"editable",simpleTarget(t)},{"pointName",names.value(t.pointId)}};
        if(!p.selectBeforeExecute)row["downstreamMode"]="direct";
        if(t.operation){
            row["unit"]=t.operation->unit;row["step"]=t.operation->step;row["minimum"]=t.minimum;row["maximum"]=t.maximum;
            if(t.feedback){
                row["feedbackPointId"]=t.feedback->pointId;
                row["feedbackPointName"]=names.value(t.feedback->pointId);
                row["tolerance"]=t.feedback->predicate?t.feedback->predicate->maximum:QString{};
            }
        }
        rows.append(row);
    }
    return {200,"OK",{{"schemaVersion",1},{"available",available},{"stale",!absent&&!available},
        {"acquisitionGeneration",QString::number(generation)},{"acquisitionSha256",QString::fromLatin1(sha)},
        {"catalogSha256",digestString(bytes)},{"channelModes",channelModes},{"targets",rows},{"reviewReferences",review}}};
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
    if(a==Action::TargetRead||a==Action::TargetSave||a==Action::TargetRemove||a==Action::TargetBatch)
        return targetConfiguration(a,input,d->dir,acquisitionGeneration,acquisitionDigest,acquisition,commit);
    const auto targets=decodeTargets(readPrivateCatalog(QDir(d->dir).filePath("control-target-catalog.json")),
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
    if(a!=Action::Read&&a!=Action::RetryApply){
        const auto generation=input["expectedGeneration"].toString().toLongLong();
        const auto digest=input["draftSha256"].toString().toLatin1();
        const auto authorized=[&](QStringView,const auto &,const auto &){return commit&&commit();};
        const auto allowedPublish=[&](QStringView who,QStringView project,const auto &before,const auto &after){
            return who==actor&&authorized(project,before,after);
        };
        const auto uniqueChannel=[&](const QString &key){
            int count=0;
            for(const auto &value:acquisition["destinations"].toArray()){
                const auto row=value.toObject();
                if(row["protocol"]=="iec104Server"&&QString::number(row["commonAddress"].toInt())==key)++count;
            }
            return count==1;
        };
        const auto knownModes=[&](const QJsonObject &modes){
            const auto keys=modes.keys();
            return std::all_of(keys.cbegin(),keys.cend(),uniqueChannel);
        };
        Store::Result result;
        if(a==Action::Stage){
            const auto rows=Store::decodeRows(input["routes"].toArray());
            if(!rows)return error(Store::Status::Invalid);
            std::optional<QJsonObject> modes;
            if(input.contains("channelModes")){
                modes=input["channelModes"].toObject();
                if(!knownModes(*modes))return error(Store::Status::Invalid);
            }
            result=d->store->saveDraft(*rows,*targets,generation,digest,authorized,modes);
        }else if(a==Action::Publish){
            const auto current=d->store->read(*targets);
            if(current.status!=Store::Status::Ok)return error(current.status);
            if(current.generation!=generation||current.draftSha256!=digest)return error(Store::Status::Conflict);
            if(!knownModes(current.draftModes))return error(Store::Status::Invalid);
            result=d->store->publish(*targets,generation,digest,actor,allowedPublish,
                input["activationPolicy"]=="local104OnActivation"?Store::PublicationPolicy::Local104OnActivation
                    :Store::PublicationPolicy::ConfigurationOnly);
        }else if(a==Action::Rollback)result=d->store->stageRollback(*targets,generation,digest,authorized);
        else if(a==Action::Import){
            const auto package=input["package"].toObject();
            if(!knownModes(package["channelModes"].toObject()))return error(Store::Status::Invalid);
            result=d->store->stageImport(QJsonDocument(package).toJson(QJsonDocument::Compact),*targets,generation,digest,authorized);
        }
        if(result.status!=Store::Status::Ok)return error(result.status);
    }
    const auto current=d->store->read(*targets);
    if(current.status!=Store::Status::Ok)return error(current.status);
    if(a==Action::RetryApply&&(!current.local104OnActivation||
        input["expectedGeneration"].toString()!=QString::number(current.generation)))
        return error(Store::Status::Conflict);
    auto body=base();body["available"]=true;body["generation"]=QString::number(current.generation);
    body["targetRevision"]=targets->revisionId;body["draftSha256"]=QString::fromLatin1(current.draftSha256);
    body["published"]=Store::encodeRows(current.published);
    if(current.draft)body["draft"]=Store::encodeRows(*current.draft);
    if(!current.publishedModes.isEmpty())body["publishedModes"]=current.publishedModes;
    if(!current.draftModes.isEmpty())body["draftModes"]=current.draftModes;
    QHash<QString,QString> pointNames;
    for(const auto &value:acquisition["points"].toArray()){
        const auto point=value.toObject();pointNames.insert(point["id"].toString(),point["name"].toString());
    }
    QJsonArray options;
    for(const auto &t:targets->targets)options.append(QJsonObject{{"targetId",t.targetId},{"equipmentId",t.equipmentId},
        {"pointId",t.pointId},{"pointName",pointNames.value(t.pointId)},{"action",controlActionName(t.action)},{"revision",t.configRevision},
        {"sourceGeneration",t.sourceGeneration},{"unit",t.operation?t.operation->unit:QString()}});
    body["targets"]=options;
    return {200,"OK",body};
}
}
