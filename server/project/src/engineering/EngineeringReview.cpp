#include "powercommscada/project/EngineeringReview.h"
#include <QCryptographicHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <limits>
namespace powercommscada::project {
namespace {
bool keys(const QJsonObject &o,const QStringList &fields){if(o.size()!=fields.size())return false;for(const auto &f:fields)if(!o.contains(f))return false;return true;}
bool version(const QJsonValue &v){bool ok=false;const auto n=v.toString().toULongLong(&ok);return ok&&n&&n<std::numeric_limits<quint64>::max()&&QString::number(n)==v.toString();}
bool number(const QJsonValue &v,int max){return v.isDouble()&&v.toInt(-1)>=0&&v.toDouble()==v.toInt()&&v.toInt()<=max;}
bool time(const QJsonValue &v){const auto t=QDateTime::fromString(v.toString(),Qt::ISODateWithMs);return t.isValid()&&t.toUTC().toString(Qt::ISODateWithMs)==v.toString();}
QByteArray hash(const QJsonArray &a){return QCryptographicHash::hash(QJsonDocument(a).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);}
QJsonObject proposal(const QJsonObject &c){return {{"type",c["type"]},{"name",c["name"]},{"unit",c["unit"]},{"inputs",QJsonArray{QJsonObject{{"bindingId",c["bindingId"]},{"channelId",c["channelId"]},{"ioa",c["ioa"]},{"typeId",c["typeId"]},{"enabled",true}}}}};}
QString address(QString value){QHostAddress a;if(!a.setAddress(value))return {};bool ipv4=false;const auto n=a.toIPv4Address(&ipv4);return ipv4?QHostAddress(n).toString():a.toString();}
}
bool validateEngineeringDecision(const QJsonObject &o){return keys(o,{"schemaVersion","choice","ownerEquipmentId","actorUserId","taskRowVersion","decidedAt"})&&o["schemaVersion"]==1&&QStringList{"auto","keep_current","use_source","delete"}.contains(o["choice"].toString())&&o["ownerEquipmentId"].isString()&&(o["ownerEquipmentId"].toString().isEmpty()||equipment::isEquipmentIdentifier(o["ownerEquipmentId"].toString()))&&equipment::isEquipmentIdentifier(o["actorUserId"].toString())&&version(o["taskRowVersion"])&&time(o["decidedAt"]);}
bool validateEngineeringReviewPlan(const QJsonObject &o){
    if(!keys(o,{"schemaVersion","taskRowVersion","readyForGeneration","generationEligible","counts","pointCount","blockerCount","blockers","contentSha256","createdAt"})||o["schemaVersion"]!=1||!version(o["taskRowVersion"])||!o["readyForGeneration"].isBool()||o["generationEligible"]!=false||!number(o["pointCount"],200000)||!number(o["blockerCount"],4000000)||!o["blockers"].isArray()||!time(o["createdAt"]))return false;
    const auto counts=o["counts"].toObject();if(!keys(counts,{"added","modified","kept","deleted","unresolved"}))return false;int total=0;for(const auto &v:counts){if(!number(v,200000))return false;total+=v.toInt();}if(total>200000||o["pointCount"].toInt()>total)return false;
    const int blocked=o["blockerCount"].toInt();if(o["readyForGeneration"].toBool()!=(blocked==0)||o["blockers"].toArray().size()!=qMin(20,blocked)||(counts["unresolved"].toInt()>0&&blocked==0))return false;
    const auto sha=o["contentSha256"].toString().toLatin1();if(sha.size()!=64||QByteArray::fromHex(sha).toHex()!=sha)return false;
    for(const auto &v:o["blockers"].toArray()){const auto b=v.toObject();if(!keys(b,{"code","pointId","message"})||!equipment::isEquipmentIdentifier(b["code"].toString())||!b["pointId"].isString()||(!b["pointId"].toString().isEmpty()&&!equipment::isEquipmentIdentifier(b["pointId"].toString()))||!b["message"].isString()||b["message"].toString().size()>160)return false;}return true;
}
QString engineeringReviewChoice(const QJsonObject &row){auto choice=row["decision"].toObject()["choice"].toString();if(!choice.isEmpty()&&choice!="auto")return choice;const auto status=row["status"].toString();return status=="conflict"?QStringLiteral("unresolved"):(status=="added"||status=="modified")?QStringLiteral("use_source"):QStringLiteral("keep_current");}
QByteArray engineeringReviewSeed(const EngineeringReviewContext &c){return hash({c.projectId,QString::fromLatin1(equipment::encodeEquipmentDirectory(c.directory).toHex())});}
EngineeringReviewBuilder::EngineeringReviewBuilder(EngineeringReviewContext c):m_context(std::move(c)){
    for(const auto &d:m_context.directory.equipment){m_devices.insert(d.equipmentId,d);m_deviceCodes[hash({d.stationId,d.code})].append(d.equipmentId);}for(const auto &s:m_context.directory.stations){m_stations.insert(s.stationId,s);m_stationCodes[s.code].append(s.stationId);}
    for(const auto *k:{"added","modified","kept","deleted","unresolved"})m_counts[k]=0;m_digest=engineeringReviewSeed(m_context);
}
void EngineeringReviewBuilder::issue(QString code,QString point,QString message){++m_blockers;if(m_issues.size()<20)m_issues.append(QJsonObject{{"code",code},{"pointId",point},{"message",message.left(160)}});}
bool EngineeringReviewBuilder::append(const QJsonObject &row){
    m_lastOwner.clear();m_finishedReady=false;
    if(m_failed||m_points.size()>=200000||!validateEngineeringStagedRow(row))return m_failed=true,false;
    const auto id=row["pointId"].toString();if(m_points.contains(id))return m_failed=true,false;m_points.insert(id);
    m_digest=QCryptographicHash::hash(m_digest+QJsonDocument(row).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
    const auto choice=engineeringReviewChoice(row);const auto candidate=row["candidate"].toObject(),current=row["current"].toObject();const auto decision=row["decision"].toObject();
    QString category=choice=="unresolved"?"unresolved":choice=="delete"?"deleted":choice=="keep_current"?"kept":current.isEmpty()?"added":proposal(candidate)==current?"kept":"modified";m_counts[category]=m_counts[category].toInt()+1;
    if(choice=="unresolved"){issue("UNRESOLVED_CONFLICT",id,"请处理该点的来源与人工修改冲突");return true;}
    const auto refs=m_context.references.value(id);
    if(choice=="delete"){
        if(row["status"]!="source_removed"||current.isEmpty())issue("DELETE_NOT_ALLOWED",id,"只能申请删除来源已移除的现有点");
        if(!refs.isEmpty())issue("POINT_REFERENCED",id,"删除受阻，仍被引用："+QStringList(refs.values()).join("、"));return true;
    }
    const auto effective=choice=="use_source"?proposal(candidate):current;if(effective.isEmpty()){if(!refs.isEmpty())issue("REFERENCE_POINT_MISSING",id,"保持移除受阻，该点仍被引用");return true;}++m_pointCount;
    if(choice=="use_source"&&candidate.isEmpty()){issue("SOURCE_MISSING",id,"候选来源不存在");return true;}
    if(choice=="use_source"&&row["reason"]=="CHANNEL_REVIEW")issue("CHANNEL_REVIEW_REQUIRED",id,"通道配置有差异，请先修正资料或通道并重新暂存");
    if(choice=="use_source"&&row["reason"]=="STATE_SEMANTICS_REVIEW")issue("STATE_SEMANTICS_REVIEW_REQUIRED",id,"先在点位配置复核状态含义并重新暂存");
    if(!current.isEmpty()&&!refs.isEmpty()&&(effective["type"]!=current["type"]||effective["unit"]!=current["unit"]||effective["inputs"]!=current["inputs"]))issue("REFERENCE_REVIEW_REQUIRED",id,"类型、单位或采集绑定变化，须先处理引用："+QStringList(refs.values()).join("、"));
    QString owner=decision["ownerEquipmentId"].toString();const auto assigned=m_context.assignments.value(id);
    if(!owner.isEmpty()&&!m_devices.contains(owner))issue("OWNER_NOT_FOUND",id,"选定的主归属设备已不存在");
    if(owner.isEmpty()&&assigned.ownerType=="equipment")owner=assigned.ownerId;
    if(owner.isEmpty()&&!current.isEmpty()){
        const auto origin=m_context.generated["origins"].toObject()[id].toObject();const auto prior=origin["equipmentId"].toString();
        if(m_devices.contains(prior))owner=prior;
    }
    // Slot references never confer primary ownership. Explicit selection or a
    // stable, unambiguous source/old-generation identity is required.
    if(owner.isEmpty()&&!candidate.isEmpty()){
        const auto stationCode=candidate["stationCode"].toString(),code=candidate["equipmentCode"].toString(),channel=candidate["channelId"].toString();
        if(stationCode.isEmpty()||code.isEmpty())issue("OWNER_SOURCE_REQUIRED",id,"请填写站点和设备编码，或选择现有主归属设备");
        else {
            const auto stations=m_stationCodes.value(stationCode);QString station=stations.value(0);if(stations.size()>1)issue("STATION_AMBIGUOUS",id,"站点编码在目录中不唯一");
            if(station.isEmpty())station=engineeringStableId(u"s-",{m_context.projectId,stationCode});
            auto matches=m_deviceCodes.value(hash({station,code}));matches.append(m_deviceCodes.value(hash({station,channel+":"+code})));matches.removeDuplicates();
            if(matches.size()>1)issue("OWNER_AMBIGUOUS",id,"同站设备编码存在多个匹配，请明确主归属设备");
            else if(matches.size()==1)owner=matches.first();
            else {
                owner=engineeringStableId(u"e-",{m_context.projectId,stationCode,channel,code});
                const QJsonObject device{{"stationId",station},{"code",code},{"name",candidate["equipmentName"]},{"category",candidate["category"]}};
                if(m_devices.contains(owner))issue("OWNER_ID_COLLISION",id,"候选设备身份与现有目录冲突");
                if(m_newDevices.contains(owner)&&m_newDevices[owner]!=device)issue("OWNER_DEFINITION_CONFLICT",id,"同一设备来源的名称或类别不一致");else if(m_newDevices.size()<2000)m_newDevices.insert(owner,device);else issue("DIRECTORY_CAPACITY",id,"候选设备结构超过预算");
                if(m_stations.contains(station)&&m_stations[station].code!=stationCode)issue("STATION_ID_COLLISION",id,"候选站点身份与现有目录冲突");
                if(!m_stations.contains(station)){const QJsonObject s{{"code",stationCode},{"name",candidate["stationName"]}};if(m_newStations.contains(station)&&m_newStations[station]!=s)issue("STATION_DEFINITION_CONFLICT",id,"同站编码对应不同名称");else if(m_newStations.size()<2000)m_newStations.insert(station,s);else issue("DIRECTORY_CAPACITY",id,"候选站点结构超过预算");}
                if(m_newDevices.size()+m_devices.size()+m_newStations.size()+m_stations.size()+m_context.directory.areas.size()>equipment::MaximumEquipmentDirectoryNodes)issue("DIRECTORY_CAPACITY",id,"设备目录结构超过当前预算");
            }
        }
    }
    if(!owner.isEmpty()&&!m_devices.contains(owner)&&!m_newDevices.contains(owner))issue("OWNER_NOT_FOUND",id,"主归属设备不在当前目录或候选结构中");
    if(choice=="use_source"&&decision["ownerEquipmentId"].toString().isEmpty()&&m_devices.contains(owner)&&!candidate["equipmentCode"].toString().isEmpty()){
        const auto d=m_devices[owner];const auto station=m_stations.value(d.stationId);const auto code=candidate["equipmentCode"].toString();
        if(station.code!=candidate["stationCode"].toString()||(d.code!=code&&d.code!=candidate["channelId"].toString()+":"+code))issue("OWNER_SOURCE_MISMATCH",id,"来源设备与现有主归属不一致，请明确选择现有设备或先完成范围变更");
    }
    if(owner.isEmpty())issue("OWNER_REQUIRED",id,"该点尚无可核验的设备主归属");
    if(!owner.isEmpty()&&!assigned.ownerType.isEmpty()&&assigned.ownerType!="unassigned"&&(assigned.ownerType!="equipment"||assigned.ownerId!=owner))issue("OWNER_SCOPE_REVIEW_REQUIRED",id,"主归属变更必须先通过设备可信范围流程");
    m_lastOwner=owner;
    if(choice=="use_source"&&!m_context.channels.contains(candidate["channelId"].toString())){
        QJsonObject definition;for(const auto *key:{"nodeId","remoteAddress","port","commonAddress","stationTimeZone"})definition[key]=candidate[key];
        const auto channel=candidate["channelId"].toString();
        if(m_newChannels.contains(channel)&&m_newChannels.value(channel)!=definition)issue("CHANNEL_DEFINITION_CONFLICT",id,"同一候选通道的连接参数不一致");
        else if(!m_newChannels.contains(channel)&&m_newChannels.size()+m_context.channels.size()>=256)issue("CHANNEL_CAPACITY",id,"采集通道超过当前预算");
        else m_newChannels[channel]=definition;
    }
    for(const auto &value:effective["inputs"].toArray()){
        const auto binding=value.toObject();const auto key=hash({binding["bindingId"]});
        if(m_bindings.contains(key))issue("BINDING_DUPLICATE",id,"采集绑定身份与点 "+m_bindings[key]+" 重复");else m_bindings.insert(key,id);
        if(m_bindings.size()>400000)return m_failed=true,false;
        if(!binding["enabled"].toBool())continue;
        const auto channelId=binding["channelId"].toString();const auto channel=m_context.channels.value(channelId);QString remote,node;int port=0,common=0;
        if(!channel.channelId.isEmpty()&&channel.enabled&&channel.iec104Client){remote=address(channel.iec104Client->remoteAddress);port=channel.iec104Client->port;common=channel.iec104Client->commonAddress;node=channel.nodeId;}
        else if(choice=="use_source"&&channel.channelId.isEmpty()&&candidate["channelId"]==channelId){remote=address(candidate["remoteAddress"].toString());port=candidate["port"].toInt();common=candidate["commonAddress"].toInt();node=candidate["nodeId"].toString();}
        if(remote.isEmpty()||node.isEmpty()||!port||!common){issue("INPUT_CHANNEL_INVALID",id,"选用的采集通道缺失、停用或参数不可核验");continue;}
        const auto endpoint=hash({remote,port,common});const auto prior=m_endpoints.value(endpoint);if(!prior.isEmpty()&&prior!=channelId)issue("ENDPOINT_DUPLICATE",id,"同一物理端点被多个采集通道使用");else m_endpoints.insert(endpoint,channelId);
        const auto input=hash({QString::fromLatin1(endpoint.toHex()),binding["ioa"],binding["typeId"]});
        if(m_inputs.contains(input))issue("INPUT_DUPLICATE",id,"采集来源与点 "+m_inputs[input]+" 重复");else m_inputs.insert(input,id);
        if(m_inputs.size()>400000)return m_failed=true,false;
    }
    return true;
}
QJsonObject EngineeringReviewBuilder::finish(quint64 version,const QDateTime &now){if(m_failed)return {};for(auto i=m_context.references.cbegin();i!=m_context.references.cend();++i)if(!m_points.contains(i.key()))issue("REFERENCE_POINT_MISSING",i.key(),"当前配置已有悬空点位引用");if(m_pointCount>100000)issue("POINT_CAPACITY",{},"最终点数超过首轮10万点预算");m_finishedReady=m_blockers==0;return {{"schemaVersion",1},{"taskRowVersion",QString::number(version)},{"readyForGeneration",m_blockers==0},{"generationEligible",false},{"counts",m_counts},{"pointCount",m_pointCount},{"blockerCount",m_blockers},{"blockers",m_issues},{"contentSha256",QString::fromLatin1(m_digest.toHex())},{"createdAt",now.toUTC().toString(Qt::ISODateWithMs)}};}
QJsonObject EngineeringReviewBuilder::structureEvidence() const {
    if(!m_finishedReady)return {};
    QJsonObject stations,devices,channels;
    for(auto i=m_newStations.cbegin();i!=m_newStations.cend();++i)stations[i.key()]=i.value();
    for(auto i=m_newDevices.cbegin();i!=m_newDevices.cend();++i)devices[i.key()]=i.value();
    for(auto i=m_context.channels.cbegin();i!=m_context.channels.cend();++i){const auto &c=i.value();channels[i.key()]=QJsonObject{{"nodeId",c.nodeId},{"role",channelRoleName(c.role)},{"protocolId",c.protocolId},{"enabled",c.enabled},{"rowVersion",QString::number(c.rowVersion)},{"settings",c.iec104Client?QJsonValue(QJsonDocument::fromJson(encodeIec104ClientSettings(*c.iec104Client)).object()):QJsonValue(QJsonValue::Null)}};}
    return {{"directory",equipment::equipmentDirectoryToJson(m_context.directory)},{"channels",channels},{"newStations",stations},{"newEquipment",devices},{"newChannels",m_newChannels}};
}

}
