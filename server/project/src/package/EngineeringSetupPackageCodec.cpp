#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString *error){if(error)*error=QStringLiteral("工程输入备份的类型、版本、摘要或引用重写无效");return false;}
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
bool fields(const QJsonObject &o,const QSet<QString>&keys){if(o.size()!=keys.size())return false;for(auto i=o.begin();i!=o.end();++i)if(!keys.contains(i.key()))return false;return true;}
bool version(const QJsonValue &v,quint64 *out){bool ok=false;*out=v.toString().toULongLong(&ok);return ok&&*out&&v.toString()==QString::number(*out);}
bool rewriteValue(QJsonObject &o,const char *key,QStringView type,const ReferenceRewriteMap &r){const auto v=r.rewrite(type,o.value(key).toString());if(v.isEmpty())return false;o.insert(key,v);return true;}
// Raw manufacturer files are immutable evidence. Only canonical identities and
// mapping metadata are rewritten. Source keys inside the files remain external.
bool transform(EngineeringSetupRecord &record,ProjectPackageImportMode mode,const ReferenceRewriteMap &r){
    auto setup=QJsonDocument::fromJson(record.setupJson).object();auto g=setup.value("generated").toObject();
    setup.remove("historyAutoCleanupEnabled");
    const auto sourceProject=record.projectId,sourceRevision=record.revisionId;
    const bool clone=mode==ProjectPackageImportMode::Clone;
    if(clone){record.projectId=r.rewrite(u"project",record.projectId);record.revisionId=r.rewrite(u"projectRevision",record.revisionId);if(record.projectId.isEmpty()||record.revisionId.isEmpty())return false;setup["projectId"]=record.projectId;}
    if(clone&&setup.contains("auxiliarySites")){
        auto sites=setup.value("auxiliarySites").toObject();
        auto models=sites.value("models").toArray();
        for(qsizetype i=0;i<models.size();++i){
            auto model=models[i].toObject();
            if(!rewriteValue(model,"stationId",u"station",r))return false;
            auto anchors=model.value("anchors").toArray();
            for(qsizetype j=0;j<anchors.size();++j){
                auto anchor=anchors[j].toObject();
                if(!rewriteValue(anchor,"equipmentId",u"equipment",r))return false;
                anchors[j]=anchor;
            }
            model["anchors"]=anchors;models[i]=model;
        }
        sites["models"]=models;setup["auxiliarySites"]=sites;
    }
    auto sources=setup.value("sources").toArray();QJsonObject reviews;
    for(qsizetype i=0;i<sources.size();++i){auto s=sources[i].toObject();if(clone&&!rewriteValue(s,"channelId",u"channel",r))return false;
        s["nodeId"]="";s["remoteAddress"]="";s["port"]=0;s["commonAddress"]=0;
        auto files=s.value("files").toArray();for(qsizetype j=0;j<files.size();++j){auto f=files[j].toObject();auto defaults=f.value("defaults").toObject();for(const auto &key:{"nodeId","remoteAddress","port","commonAddress"})defaults.remove(key);f["defaults"]=defaults;files[j]=f;}s["files"]=files;
        reviews[QStringLiteral("channel.%1.imported").arg(s.value("channelId").toString())]="keep_manual";sources[i]=s;}
    setup["sources"]=sources;setup["resolutions"]=reviews;
    if(setup.contains("auxiliaryDraft")){auto a=setup.value("auxiliaryDraft").toObject();auto targets=a.value("forwardingTargets").toArray();for(qsizetype i=0;i<targets.size();++i){auto t=targets[i].toObject();t["nodeId"]="";t["host"]="";t["port"]=0;t["commonAddress"]=0;targets[i]=t;}a["forwardingTargets"]=targets;
        if(a.contains("runtime")){auto runtime=a.value("runtime").toObject();auto mappings=runtime.value("mappings").toArray();
            for(qsizetype i=0;i<mappings.size();++i){auto m=mappings[i].toObject();const auto owner=m.value("equipmentId").toString();
                if(clone){const auto slot=r.rewrite(u"equipmentSlot",EquipmentDirectoryPackageCodec::scopedLocalId(owner,m.value("slotId").toString()));if(slot.isEmpty())return false;m["slotId"]=slot;
                    if(!rewriteValue(m,"equipmentId",u"equipment",r)||!rewriteValue(m,"pointId",u"logicalPoint",r)||!rewriteValue(m,"inputBindingId",u"sourceBinding",r)||!rewriteValue(m,"equipmentBindingId",u"equipmentBinding",r)||!rewriteValue(m,"channelId",u"channel",r))return false;}
                mappings[i]=m;}
            runtime["mappings"]=mappings;runtime["confirmed"]=false;a["runtime"]=runtime;}
        setup["auxiliaryDraft"]=a;}

    if(!g.isEmpty()){
        QJsonObject channels,points,devices,scenes,origins,screenKeys;
        const auto oldChannels=g.value("channels").toObject();for(auto i=oldChannels.begin();i!=oldChannels.end();++i){const auto key=clone?r.rewrite(u"channel",i.key()):i.key();if(key.isEmpty())return false;auto o=i.value().toObject();o["nodeId"]="unassigned";o["enabled"]=false;o["iec104Client"]=QJsonValue::Null;channels[key]=o;}
        const auto oldPoints=g.value("points").toObject();for(auto i=oldPoints.begin();i!=oldPoints.end();++i){const auto key=clone?r.rewrite(u"logicalPoint",i.key()):i.key();if(key.isEmpty())return false;auto o=i.value().toObject();auto inputs=o.value("inputs").toArray();for(qsizetype j=0;j<inputs.size();++j){auto binding=inputs[j].toObject();if(clone&&(!rewriteValue(binding,"bindingId",u"sourceBinding",r)||!rewriteValue(binding,"channelId",u"channel",r)))return false;binding["enabled"]=false;inputs[j]=binding;}o["inputs"]=inputs;points[key]=o;}
        // Reuse the directory codec for scoped slot/attribute IDs and binding closure.
        equipment::EquipmentDirectory d;d.projectId=sourceProject;QJsonArray rows;QSet<QString> stations;
        const auto oldDevices=g.value("equipment").toObject();for(auto i=oldDevices.begin();i!=oldDevices.end();++i){rows.append(i.value());stations.insert(i.value().toObject().value("stationId").toString());}
        for(const auto &s:stations)d.stations.append({s,s,{},{}});auto dj=equipment::equipmentDirectoryToJson(d);dj["equipment"]=rows;
        equipment::EquipmentDirectoryRecord source{sourceProject,sourceRevision,1,bytes(dj),{}};source.sha256=QCryptographicHash::hash(source.directoryJson,QCryptographicHash::Sha256);equipment::EquipmentDirectoryRecord target;
        if(!EquipmentDirectoryPackageCodec::decode(EquipmentDirectoryPackageCodec::encode(source),mode,r,&target))return false;
        for(const auto &v:QJsonDocument::fromJson(target.directoryJson).object().value("equipment").toArray()){const auto o=v.toObject();devices[o.value("equipmentId").toString()]=o;}
        const auto oldScenes=g.value("screens").toObject();for(auto i=oldScenes.begin();i!=oldScenes.end();++i){screens::ScreenSceneRecord scene{sourceProject,sourceRevision,i.key(),1,bytes(i.value().toObject())},targetScene;
            if(!ScreenScenePackageCodec::decode(ScreenScenePackageCodec::encode(scene),mode,r,&targetScene))return false;scenes[targetScene.screenId]=QJsonDocument::fromJson(targetScene.sceneJson).object();}
        const auto oldOrigins=g.value("origins").toObject();for(auto i=oldOrigins.begin();i!=oldOrigins.end();++i){const auto key=clone?r.rewrite(u"logicalPoint",i.key()):i.key();if(key.isEmpty())return false;auto o=i.value().toObject();
            if(clone&&(!rewriteValue(o,"channelId",u"channel",r)||(!o.value("unassigned").toBool()&&!rewriteValue(o,"equipmentId",u"equipment",r))||!rewriteValue(o,"stationId",u"station",r)))return false;origins[key]=o;}
        const auto oldKeys=g.value("screenKeys").toObject();for(auto i=oldKeys.begin();i!=oldKeys.end();++i){const auto key=clone?r.rewrite(u"screen",i.value().toString()):i.value().toString();if(key.isEmpty())return false;screenKeys[i.key()]=key;}
        g["channels"]=channels;g["points"]=points;g["equipment"]=devices;g["screens"]=scenes;g["origins"]=origins;g["screenKeys"]=screenKeys;g["inputSha256"]=QString(64,QChar('0'));setup["generated"]=g;
        if(g.contains("structureInputSha256")){g["structureInputSha256"]=QString::fromLatin1(engineeringStructureDigest(setup));setup["generated"]=g;}
    }
    record.rowVersion=1;record.setupJson=bytes(setup);return validateEngineeringSetupRecord(record);
}
}
PackageParticipantDescriptor EngineeringSetupPackageCodec::descriptor(){return {QStringLiteral("project.engineeringSetups"),QStringLiteral("project"),1,{QStringLiteral("project.revisions"),QStringLiteral("project.channels"),QStringLiteral("project.logicalPoints"),QStringLiteral("equipment.directory"),QStringLiteral("screens.scenes")},{PackageCoverage::FullProject,PackageCoverage::FullBackup},33};}
PackageParticipantDescriptor EngineeringOperationPackageCodec::descriptor(){return {QStringLiteral("project.engineeringOperations"),QStringLiteral("project"),1,{QStringLiteral("project.engineeringSetups"),QStringLiteral("identity.accounts")},{PackageCoverage::FullBackup},33};}
QByteArray EngineeringSetupPackageCodec::encode(const EngineeringSetupRecord &r,PackageCoverage coverage){if(coverage==PackageCoverage::SanitizedTemplate||!validateEngineeringSetupRecord(r))return {};const auto setup=QJsonDocument::fromJson(r.setupJson).object();return bytes({{"recordType","engineeringSetup"},{"schemaVersion",1},{"projectId",r.projectId},{"revisionId",r.revisionId},{"rowVersion",QString::number(r.rowVersion)},{"contentSha256",QString::fromLatin1(engineeringDigest(setup))},{"setup",setup}});}
bool EngineeringSetupPackageCodec::decode(QByteArrayView raw,ProjectPackageImportMode mode,const ReferenceRewriteMap &rewrites,EngineeringSetupRecord *out,QString *error){
    if(!out||raw.isEmpty()||raw.size()>MaximumEngineeringSetupBytes+4096)return fail(error);QJsonParseError parse;const auto doc=QJsonDocument::fromJson(raw.toByteArray(),&parse);const auto o=doc.object();
    if(parse.error!=QJsonParseError::NoError||!doc.isObject()||!fields(o,{"recordType","schemaVersion","projectId","revisionId","rowVersion","contentSha256","setup"})||o.value("recordType")!="engineeringSetup"||o.value("schemaVersion")!=1||!o.value("setup").isObject())return fail(error);
    EngineeringSetupRecord r{o.value("projectId").toString(),o.value("revisionId").toString(),0,bytes(o.value("setup").toObject())};
    if(!version(o.value("rowVersion"),&r.rowVersion)||!validateEngineeringSetupRecord(r)||o.value("contentSha256").toString().toLatin1()!=engineeringDigest(o.value("setup").toObject()))return fail(error);
    if(mode!=ProjectPackageImportMode::BackupRestore&&!transform(r,mode,rewrites))return fail(error);*out=std::move(r);if(error)error->clear();return true;
}
QByteArray EngineeringOperationPackageCodec::encode(const EngineeringOperationRecord &r){if(!validateEngineeringOperationRecord(r))return {};return bytes({{"recordType","engineeringOperation"},{"schemaVersion",1},{"projectId",r.projectId},{"revisionId",r.revisionId},{"operationId",r.operationId},{"actorUserId",r.actorUserId},{"action",r.action},{"requestSha256",QString::fromLatin1(r.requestSha256)},{"setupRowVersion",QString::number(r.setupRowVersion)},{"revisionRowVersion",QString::number(r.revisionRowVersion)},{"createdAt",r.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)}});}
bool EngineeringOperationPackageCodec::decode(QByteArrayView raw,ProjectPackageImportMode mode,std::optional<EngineeringOperationRecord>*out,QString *error){
    if(!out||raw.isEmpty()||raw.size()>4096)return fail(error);QJsonParseError parse;const auto doc=QJsonDocument::fromJson(raw.toByteArray(),&parse);const auto o=doc.object();
    if(parse.error!=QJsonParseError::NoError||!doc.isObject()||!fields(o,{"recordType","schemaVersion","projectId","revisionId","operationId","actorUserId","action","requestSha256","setupRowVersion","revisionRowVersion","createdAt"})||o.value("recordType")!="engineeringOperation"||o.value("schemaVersion")!=1)return fail(error);
    EngineeringOperationRecord r;r.projectId=o.value("projectId").toString();r.revisionId=o.value("revisionId").toString();r.operationId=o.value("operationId").toString();r.actorUserId=o.value("actorUserId").toString();r.action=o.value("action").toString();r.requestSha256=o.value("requestSha256").toString().toLatin1();r.createdAtUtc=QDateTime::fromString(o.value("createdAt").toString(),Qt::ISODateWithMs);
    if(!version(o.value("setupRowVersion"),&r.setupRowVersion)||!version(o.value("revisionRowVersion"),&r.revisionRowVersion)||!validateEngineeringOperationRecord(r)||r.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)!=o.value("createdAt").toString())return fail(error);
    if(mode==ProjectPackageImportMode::BackupRestore)*out=r;else out->reset();if(error)error->clear();return true;
}
}
