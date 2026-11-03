#include "powercommscada/project/EngineeringReview.h"
#include "powercommscada/project/EngineeringStaging.h"
#include "EngineeringInspectionSemantics.h"
#include "EngineeringPointFields.h"
#include <QJsonDocument>
#include <QSet>
#include <QHash>
#include <limits>
namespace powercommscada::project {
namespace {
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
bool fields(const QJsonObject &o,const QStringList &keys){if(o.size()!=keys.size())return false;for(const auto &k:keys)if(!o.contains(k))return false;return true;}
bool integer(const QJsonValue &v,int maximum){return v.isDouble()&&v.toDouble()>=0&&v.toDouble()<=maximum&&v.toDouble()==v.toInt(-1);}
bool version(const QJsonValue &v,quint64 &out){bool ok=false;out=v.toString().toULongLong(&ok);return ok&&out>0&&out<std::numeric_limits<quint64>::max()&&QString::number(out)==v.toString();}
const QStringList statuses{"added","modified","unchanged","conflict","source_removed"};
QJsonObject comparable(QJsonObject value){QJsonObject result;for(const auto &k:{"type","name","unit","inputs"})result[k]=value[k];return result;}
QJsonObject proposed(const QJsonObject &c){return {{"type",c["type"]},{"name",c["name"]},{"unit",c["unit"]},{"inputs",QJsonArray{QJsonObject{{"bindingId",c["bindingId"]},{"channelId",c["channelId"]},{"ioa",c["ioa"]},{"typeId",c["typeId"]},{"enabled",true}}}}};}
}
QString engineeringStableId(QStringView prefix,const QStringList &parts){QJsonArray a;for(const auto &p:parts)a.append(p);return prefix.toString()+QString::fromLatin1(engineeringDigest({{"keys",a}}).left(40));}
QJsonObject engineeringComparablePoint(const LogicalPoint &p){return {{"type",logicalPointTypeName(p.type)},{"name",p.name},{"unit",p.unit},{"inputs",QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array()}};}
QJsonObject engineeringStagingJson(const EngineeringStagingTask &t){QJsonObject result{{"schemaVersion",1},{"recordType","engineeringStaging"},{"projectId",t.projectId},{"revisionId",t.revisionId},{"taskId",t.taskId},{"inspectionId",t.inspectionId},{"actorUserId",t.actorUserId},{"inputSha256",t.inputSha256},{"setupRowVersion",QString::number(t.setupRowVersion)},{"revisionRowVersion",QString::number(t.revisionRowVersion)},{"rowVersion",QString::number(t.rowVersion)},{"state",t.state},{"fileIndex",t.fileIndex},{"afterSourceRow",t.afterSourceRow},{"afterPointId",t.afterPointId},{"rowCount",t.rowCount},{"counts",t.counts},{"generationEligible",false},{"createdAt",t.createdAt.toUTC().toString(Qt::ISODateWithMs)},{"updatedAt",t.updatedAt.toUTC().toString(Qt::ISODateWithMs)}};if(!t.reviewPlan.isEmpty())result["reviewPlan"]=t.reviewPlan;if(!t.preparation.isEmpty())result["preparation"]=t.preparation;if(!t.verification.isEmpty())result["verification"]=t.verification;if(!t.commit.isEmpty())result["commit"]=t.commit;return result;}
bool decodeEngineeringStaging(QByteArrayView raw,EngineeringStagingTask *out){
    if(!out||raw.isEmpty()||raw.size()>16384)return false;const auto doc=QJsonDocument::fromJson(raw.toByteArray());auto o=doc.object();const auto plan=o.take("reviewPlan"),preparation=o.take("preparation"),verification=o.take("verification"),commit=o.take("commit");
    if(!doc.isObject()||!fields(o,{"schemaVersion","recordType","projectId","revisionId","taskId","inspectionId","actorUserId","inputSha256","setupRowVersion","revisionRowVersion","rowVersion","state","fileIndex","afterSourceRow","afterPointId","rowCount","counts","generationEligible","createdAt","updatedAt"})||o["schemaVersion"]!=1||o["recordType"]!="engineeringStaging"||o["generationEligible"]!=false)return false;
    EngineeringStagingTask t;for(const auto *key:{"projectId","revisionId","taskId","inspectionId","actorUserId"})if(!equipment::isEquipmentIdentifier(o[key].toString()))return false;
    t.projectId=o["projectId"].toString();t.revisionId=o["revisionId"].toString();t.taskId=o["taskId"].toString();t.inspectionId=o["inspectionId"].toString();t.actorUserId=o["actorUserId"].toString();t.inputSha256=o["inputSha256"].toString();
    if(t.inputSha256.size()!=64||QByteArray::fromHex(t.inputSha256.toLatin1()).toHex()!=t.inputSha256.toLatin1()||!version(o["setupRowVersion"],t.setupRowVersion)||!version(o["revisionRowVersion"],t.revisionRowVersion)||!version(o["rowVersion"],t.rowVersion))return false;
    t.state=o["state"].toString();if(!QStringList{"parsing","comparing","completed","cancelled","purging","purged"}.contains(t.state)||!integer(o["fileIndex"],160)||!integer(o["afterSourceRow"],11000)||!integer(o["rowCount"],200000)||!o["afterPointId"].isString())return false;
    t.fileIndex=o["fileIndex"].toInt();t.afterSourceRow=o["afterSourceRow"].toInt();t.rowCount=o["rowCount"].toInt();t.afterPointId=o["afterPointId"].toString();if(!t.afterPointId.isEmpty()&&!equipment::isEquipmentIdentifier(t.afterPointId))return false;
    if(!o["counts"].isObject()||!fields(o["counts"].toObject(),statuses))return false;t.counts=o["counts"].toObject();int count=0;for(const auto &k:statuses){if(!integer(t.counts[k],200000))return false;count+=t.counts[k].toInt();}if(count!=t.rowCount||(t.state=="purged"&&count))return false;
    for(const auto *key:{"createdAt","updatedAt"}){const auto time=QDateTime::fromString(o[key].toString(),Qt::ISODateWithMs);if(!time.isValid()||time.toUTC().toString(Qt::ISODateWithMs)!=o[key].toString())return false;}
    t.createdAt=QDateTime::fromString(o["createdAt"].toString(),Qt::ISODateWithMs);t.updatedAt=QDateTime::fromString(o["updatedAt"].toString(),Qt::ISODateWithMs);if(t.updatedAt<t.createdAt)return false;if(!plan.isUndefined()){if(!plan.isObject()||!validateEngineeringReviewPlan(plan.toObject())||plan.toObject()["taskRowVersion"]!=(preparation.isObject()?preparation.toObject()["planTaskRowVersion"]:o["rowVersion"])||t.state!="completed")return false;t.reviewPlan=plan.toObject();int total=0;for(const auto &v:t.reviewPlan["counts"].toObject())total+=v.toInt();if(total!=t.rowCount)return false;}if(!preparation.isUndefined()){if(!preparation.isObject()||!validateEngineeringPreparation(preparation.toObject(),t))return false;t.preparation=preparation.toObject();}if(!commit.isUndefined()){if(!commit.isObject())return false;t.commit=commit.toObject();}if(!verification.isUndefined()){if(!verification.isObject()||!validateEngineeringVerification(verification.toObject(),t))return false;t.verification=verification.toObject();}if(!commit.isUndefined()&&!validateEngineeringCommit(t.commit,t))return false;*out=t;return true;
}
bool validateEngineeringStagedRow(const QJsonObject &input){
    auto o=input;const auto prepared=o.take("prepared");if(!prepared.isUndefined()&&(!prepared.isObject()||!validateEngineeringPreparedRow(prepared.toObject(),o)))return false;const auto decision=o.take("decision");if(!decision.isUndefined()&&(!decision.isObject()||!validateEngineeringDecision(decision.toObject())||(decision.toObject()["choice"]=="delete"&&o["status"]!="source_removed")||(decision.toObject()["choice"]=="use_source"&&o["candidate"].isNull())))return false;
    if(bytes(input).size()>16384||!fields(o,{"schemaVersion","recordType","projectId","revisionId","taskId","sequence","pointId","name","status","reason","candidate","current","generationEligible"})||o["schemaVersion"]!=1||o["recordType"]!="engineeringStagedRow"||o["generationEligible"]!=false)return false;
    for(const auto *k:{"projectId","revisionId","taskId","pointId"})if(!equipment::isEquipmentIdentifier(o[k].toString()))return false;
    if(!integer(o["sequence"],200000)||!o["sequence"].toInt()||!o["name"].isString()||o["name"].toString().isEmpty()||o["name"].toString().size()>200||!statuses.contains(o["status"].toString())||!QStringList{"NEW","SAME","SOURCE_CHANGED","MANUAL_PRESERVED","BOTH_CHANGED","UNOWNED_COLLISION","MANUAL_REMOVAL","SOURCE_REMOVED","EXISTING_UNMANAGED","CHANNEL_REVIEW","STATE_SEMANTICS_REVIEW"}.contains(o["reason"].toString()))return false;
    const auto status=o["status"].toString(),reason=o["reason"].toString();
    const QMap<QString,QStringList> reasons{{"added",{"NEW"}},{"modified",{"SOURCE_CHANGED"}},{"unchanged",{"SAME","MANUAL_PRESERVED","EXISTING_UNMANAGED"}},{"conflict",{"BOTH_CHANGED","UNOWNED_COLLISION","MANUAL_REMOVAL","CHANNEL_REVIEW","STATE_SEMANTICS_REVIEW"}},{"source_removed",{"SOURCE_REMOVED"}}};
    if(!reasons.value(status).contains(reason))return false;
    const bool sourceAbsent=reason=="SOURCE_REMOVED"||reason=="EXISTING_UNMANAGED";
    if(o["candidate"].isNull()!=sourceAbsent||sourceAbsent&&o["current"].isNull()||(reason=="NEW"||reason=="MANUAL_REMOVAL")&&!o["current"].isNull()||(reason=="SAME"||reason=="MANUAL_PRESERVED"||reason=="SOURCE_CHANGED"||reason=="BOTH_CHANGED"||reason=="UNOWNED_COLLISION"||reason=="STATE_SEMANTICS_REVIEW")&&o["current"].isNull())return false;
    const auto c=o["candidate"].toObject();
    if(!o["candidate"].isNull()){
        if(!o["candidate"].isObject()||!fields(c,{"pointId","bindingId","channelId","sourceKey","fileId","sheetName","sourceRow","name","type","unit","ioa","typeId","nodeId","remoteAddress","port","commonAddress","stationTimeZone","equipmentCode","equipmentName","stationCode","stationName","category"})||c["pointId"]!=o["pointId"]||c["name"]!=o["name"])return false;
        for(const auto *k:{"pointId","bindingId","channelId","fileId","nodeId"})if(!equipment::isEquipmentIdentifier(c[k].toString()))return false;
        for(const auto *k:{"sourceKey","sheetName","name","unit","remoteAddress","stationTimeZone","equipmentCode","equipmentName","stationCode","stationName","category"})if(!c[k].isString()||c[k].toString().size()>256||c[k].toString().contains(QChar::Null))return false;
        if(c["sourceKey"].toString().isEmpty()||!integer(c["sourceRow"],11000)||!c["sourceRow"].toInt()||!integer(c["ioa"],0xffffff)||!integer(c["typeId"],255)||!c["typeId"].toInt()||!integer(c["port"],65535)||!c["port"].toInt()||!integer(c["commonAddress"],65535)||!c["commonAddress"].toInt())return false;
    }
    if(o["candidate"].isNull()&&o["current"].isNull())return false;
    for(const auto &v:{o["candidate"].isNull()?QJsonValue(QJsonValue::Null):QJsonValue(proposed(c)),QJsonValue(o["current"])})if(!v.isNull()){
        if(!v.isObject()||!fields(v.toObject(),{"type","name","unit","inputs"}))return false;const auto p=v.toObject();LogicalPoint point;point.projectId=o["projectId"].toString();point.revisionId=o["revisionId"].toString();point.pointId=o["pointId"].toString();point.name=p["name"].toString();point.unit=p["unit"].toString();if(!parseLogicalPointType(p["type"].toString(),&point.type)||!p["inputs"].isArray()||!decodeIec104InputBindings(QJsonDocument(p["inputs"].toArray()).toJson(QJsonDocument::Compact),&point.iec104Inputs)||!validateLogicalPoint(point))return false;
    }
    return true;
}
QJsonObject engineeringStagedDifference(const QJsonObject &candidate,const std::optional<LogicalPoint> &current,const QJsonObject &generated){
    const auto id=candidate["pointId"].toString();const auto old=generated["points"].toObject()[id].toObject();const auto p=proposed(candidate);QString status,reason;
    if(!current){status=old.isEmpty()?"added":"conflict";reason=old.isEmpty()?"NEW":"MANUAL_REMOVAL";}
    else {const auto actual=engineeringComparablePoint(*current);if(old.isEmpty()){status="conflict";reason="UNOWNED_COLLISION";}
        else if(actual==p){status="unchanged";reason="SAME";}
        else if(actual==comparable(old)){status="modified";reason="SOURCE_CHANGED";}
        else if(p==comparable(old)){status="unchanged";reason="MANUAL_PRESERVED";}
        else {status="conflict";reason="BOTH_CHANGED";}
        if(current->stateSemantics&&(actual["name"]!=p["name"]||actual["inputs"]!=p["inputs"])){status="conflict";reason="STATE_SEMANTICS_REVIEW";}
    }
    return {{"pointId",id},{"name",candidate["name"]},{"status",status},{"reason",reason},{"candidate",candidate},{"current",current?QJsonValue(engineeringComparablePoint(*current)):QJsonValue(QJsonValue::Null)}};
}
std::optional<EngineeringParsedChunk> parseEngineeringStagingChunk(const EngineeringInputState &state,const EngineeringInspectionTask &inspection,int fileIndex,int afterRow,const std::function<bool()> &cancelled){
    if(!inspection.semanticCompleted||inspection.state!="completed"||!engineeringInspectionMatches(inspection,state)||fileIndex<0||fileIndex>=inspection.totalFiles||afterRow<0||afterRow>11000)return {};
    auto check=inspection;const auto input=QJsonDocument::fromJson(state.setup.setupJson).object();const auto generated=input["generated"].toObject();
    QHash<QString,QString> previous;
    const auto origins=generated["origins"].toObject();for(auto i=origins.begin();i!=origins.end();++i){const auto o=i.value().toObject();previous.insert(o["channelId"].toString()+QChar::Null+o["sourcePointKey"].toString(),i.key());}
    EngineeringParsedChunk result;result.lastRow=afterRow;
    const bool ok=inspectEngineeringInputSemantics(check,input,cancelled,[&](QJsonObject row){
        if(row["sourceRow"].toInt()<=afterRow)return;if(result.rows.size()==500){result.more=true;return;}
        const auto channel=row["channelId"].toString(),source=row["sourceKey"].toString();
        const auto id=previous.value(channel+QChar::Null+source,engineeringStableId(u"p-",{state.project.projectId,channel,source}));row["pointId"]=id;
        auto binding=engineeringStableId(u"b-",{state.project.projectId,channel,source});
        for(const auto &v:generated["points"].toObject()[id].toObject()["inputs"].toArray())if(v.toObject()["channelId"]==channel){binding=v.toObject()["bindingId"].toString();break;}
        row["bindingId"]=binding;if(row["unit"].toString().isEmpty()){LogicalPointType type;if(parseLogicalPointType(row["type"].toString(),&type))row["unit"]=engineering_fields::explicitNameUnit(row["name"].toString(),type);}result.lastRow=row["sourceRow"].toInt();result.rows.append(row);
    },fileIndex);
    if(!ok||engineeringInspectionJson(check)["errorCount"].toInt()!=0)return {};return result;
}
PackageParticipantDescriptor EngineeringStagingPackageCodec::descriptor(){return {"project.engineeringStagingTasks","project",1,{"project.engineeringInspections"},{PackageCoverage::FullBackup},49};}
PackageParticipantDescriptor EngineeringStagingPackageCodec::rowDescriptor(){return {"project.engineeringStagedRows","project",1,{"project.engineeringStagingTasks"},{PackageCoverage::FullBackup},49};}
QByteArray EngineeringStagingPackageCodec::encode(const EngineeringStagingTask &t){auto raw=bytes(engineeringStagingJson(t));EngineeringStagingTask checked;return decodeEngineeringStaging(raw,&checked)?raw:QByteArray{};}
bool EngineeringStagingPackageCodec::decode(QByteArrayView raw,ProjectPackageImportMode mode,std::optional<EngineeringStagingTask> *out){EngineeringStagingTask t;if(!out||!decodeEngineeringStaging(raw,&t))return false;if(mode==ProjectPackageImportMode::BackupRestore)*out=t;else out->reset();return true;}
QByteArray EngineeringStagingPackageCodec::encodeRow(const QJsonObject &o){return validateEngineeringStagedRow(o)?bytes(o):QByteArray{};}
bool EngineeringStagingPackageCodec::decodeRow(QByteArrayView raw,ProjectPackageImportMode mode,std::optional<QJsonObject> *out){if(!out||raw.size()>16384)return false;const auto doc=QJsonDocument::fromJson(raw.toByteArray());if(!doc.isObject()||!validateEngineeringStagedRow(doc.object()))return false;if(mode==ProjectPackageImportMode::BackupRestore)*out=doc.object();else out->reset();return true;}
}
