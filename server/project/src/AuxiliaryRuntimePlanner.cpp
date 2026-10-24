#include "powercommscada/project/EngineeringSetup.h"
#include <QHostAddress>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <algorithm>

namespace powercommscada::project {
namespace {
QJsonObject channelJson(const Channel &c) {
    return {{"nodeId",c.nodeId},{"protocolId",c.protocolId},{"enabled",c.enabled},
        {"iec104Client",c.iec104Client?QJsonValue(QJsonDocument::fromJson(encodeIec104ClientSettings(*c.iec104Client)).object()):QJsonValue(QJsonValue::Null)}};
}
QJsonObject pointJson(const LogicalPoint &p) {
    return {{"type",logicalPointTypeName(p.type)},{"name",p.name},{"unit",p.unit},
        {"inputs",QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array()},
        {"historyPolicy",p.historyPolicy?QJsonValue(QJsonDocument::fromJson(encodeHistoryRecordPolicy(*p.historyPolicy)).object()):QJsonValue(QJsonValue::Null)}};
}
QString rowKey(const QJsonObject &v) {
    return QString::fromLatin1(engineeringDigest({{"file",v.value("fileId")},
        {"sheet",v.value("sourceSheet")},{"row",v.value("sourceRow")}}));
}
}

QByteArray auxiliaryStructureDigest(const QJsonObject &input) {
    auto structural=engineeringEditableSetup(input);
    auto options=structural.value("auxiliaryDraft").toObject();options.remove("runtime");
    structural["auxiliaryDraft"]=options;structural.remove("resolutions");
    auto files=[](QJsonArray values){for(int i=0;i<values.size();++i){auto f=values[i].toObject();f.remove("contentBase64");f.remove("size");f.remove("uploadId");
        auto defaults=f.value("defaults").toObject();for(const auto &key:{"nodeId","remoteAddress","port","commonAddress"})defaults.remove(key);f["defaults"]=defaults;values[i]=f;}return values;};
    auto sources=structural.value("sources").toArray();
    for(int i=0;i<sources.size();++i){auto s=sources[i].toObject();for(const auto &key:{"nodeId","remoteAddress","port","commonAddress","stationTimeZone"})s.remove(key);s["files"]=files(s.value("files").toArray());sources[i]=s;}
    structural["sources"]=sources;structural["drawings"]=files(structural.value("drawings").toArray());
    return engineeringDigest(structural);
}

bool completeAuxiliaryRuntime(const EngineeringSnapshot &snapshot,const QJsonObject &input,
    const QJsonArray &records,const QStringList &nodes,EngineeringProjection *projection,QJsonArray *issues) {
    const auto initialIssues=issues->size();
    auto issue=[&](QString code,QString message){issues->append(QJsonObject{{"code",code},{"message",message},
        {"target","sources"},{"channelId",""},{"fileId",""},{"row",0},{"field","runtime"},{"resolutionKey",""}});};
    const auto options=input.value("auxiliaryDraft").toObject(),runtime=options.value("runtime").toObject();
    if(runtime.isEmpty()||!runtime.value("confirmed").toBool())issue("RUNTIME_MAPPING_CONFIRMATION_REQUIRED",QStringLiteral("请核对并确认采集映射，不能将结构槽直接当作运行点"));
    if(options.value("acquisitionMode")!="collect")issue("FORWARDING_MAPPING_REQUIRED",QStringLiteral("上送意图尚需实际转发映射，本次只生成仅采集运行配置"));
    const auto old=input.value("generated").toObject();
    if(old.isEmpty()||old.value("structureInputSha256").toString().toLatin1()!=auxiliaryStructureDigest(input))
        issue("STRUCTURE_SOURCE_CHANGED",QStringLiteral("原件或结构来源已变化，请先核对结构差异，不能直接套用采集映射"));
    if(!snapshot.directory.rowVersion||projection->directory.equipment.isEmpty())issue("STRUCTURE_REQUIRED",QStringLiteral("请先生成并保存设备结构"));

    QMap<QString,QJsonObject> sourceRows,sources;
    for(const auto &value:records){auto r=value.toObject();if(r.value("disposition")!="input_slot")continue;
        r["sourceSheet"]=r.value("sheet");r["sourceRow"]=r.value("row");sourceRows[rowKey(r)]=r;}
    for(const auto &value:input.value("sources").toArray()){const auto source=value.toObject();sources[source.value("channelId").toString()]=source;}
    QMap<QString,Channel> channels;for(const auto &c:projection->channels)channels[c.channelId]=c;
    QMap<QString,LogicalPoint> points;for(const auto &p:projection->points)points[p.pointId]=p;
    auto baselineChannels=old.value("channels").toObject(),baselinePoints=old.value("points").toObject(),origins=old.value("origins").toObject();
    QSet<QString> usedChannels,addresses,boundSlots,sourceKeys;
    QMap<QString,int> deviceIndex;
    for(int i=0;i<projection->directory.equipment.size();++i)deviceIndex[projection->directory.equipment[i].equipmentId]=i;

    for(const auto &value:runtime.value("mappings").toArray()) {
        const auto m=value.toObject();const auto channelId=m.value("channelId").toString(),pointId=m.value("pointId").toString(),slotId=m.value("slotId").toString(),equipmentId=m.value("equipmentId").toString();
        const auto record=sourceRows.value(rowKey(m));
        if(record.isEmpty()||record.value("channelId")!=channelId||!deviceIndex.contains(equipmentId)){
            issue("RUNTIME_SOURCE_REFERENCE_INVALID",QStringLiteral("采集映射必须引用当前原件的监测行和设备"));continue;
        }
        auto &device=projection->directory.equipment[deviceIndex[equipmentId]];
        auto slot=std::find_if(device.pointSlots.begin(),device.pointSlots.end(),[&](const auto &s){return s.slotId==slotId;});
        if(slot==device.pointSlots.end()){issue("RUNTIME_SLOT_NOT_FOUND",QStringLiteral("映射点槽不属于所选设备"));continue;}
        const auto priorOrigin=origins.value(pointId).toObject();
        if(priorOrigin.isEmpty()) {
            if(record.value("equipmentId")!=equipmentId||record.value("slotId")!=slotId||record.value("recordId")!=m.value("sourceKey")){
                issue("RUNTIME_SOURCE_IDENTITY_INVALID",QStringLiteral("首次映射必须沿用资料识别分配的设备和槽身份"));continue;
            }
        } else if(priorOrigin.value("channelId")!=channelId||priorOrigin.value("equipmentId")!=equipmentId
            ||priorOrigin.value("fileId")!=m.value("fileId")||priorOrigin.value("row")!=m.value("sourceRow")||priorOrigin.value("sourcePointKey")!=m.value("sourceKey")
            ||(priorOrigin.contains("sourceSheet")?priorOrigin.value("sourceSheet")!=m.value("sourceSheet"):record.value("recordId")!=m.value("sourceKey"))){
            issue("RUNTIME_SOURCE_IDENTITY_CHANGED",QStringLiteral("逻辑点的原来源身份不能被新地址映射替换"));continue;
        }
        const auto address=channelId+":"+QString::number(m.value("ioa").toInt());
        const auto key=channelId+":"+m.value("sourceKey").toString();
        if(addresses.contains(address)||boundSlots.contains(slotId)||sourceKeys.contains(key)){
            issue("RUNTIME_SOURCE_DUPLICATE",QStringLiteral("点槽、来源点编码或通道内IOA重复"));continue;
        }
        addresses.insert(address);boundSlots.insert(slotId);sourceKeys.insert(key);
        if(!usedChannels.contains(channelId)) {
            const auto source=sources.value(channelId);Channel c;c.projectId=snapshot.project.projectId;c.revisionId=snapshot.revision.revisionId;c.channelId=channelId;
            c.nodeId=source.value("nodeId").toString();if(c.nodeId.isEmpty()&&nodes.size()==1)c.nodeId=nodes.first();c.protocolId=source.value("protocolId").toString();c.enabled=true;
            Iec104ClientSettings settings;settings.remoteAddress=source.value("remoteAddress").toString();settings.port=quint16(source.value("port").toInt());settings.commonAddress=quint16(source.value("commonAddress").toInt());settings.stationTimeZone=source.value("stationTimeZone").toString();c.iec104Client=settings;
            QHostAddress host;QString error;
            if(c.protocolId!="iec104"||!nodes.contains(c.nodeId)||!host.setAddress(settings.remoteAddress)||!validateChannel(c,&error)
                ||(runtime.value("purpose")=="simulation"&&!host.isLoopback())){
                issue("RUNTIME_CONNECTION_REQUIRED",QStringLiteral("请填写登记节点、有效IEC104装置地址、端口、公共地址及时区；隔离模拟仅允许回环装置地址"));continue;
            }
            if(channels.contains(channelId)) {
                if(!baselineChannels.contains(channelId)){issue("RUNTIME_CHANNEL_OWNERSHIP_CONFLICT",QStringLiteral("同ID通道为已有人工配置，不能覆盖"));continue;}
                if(channelJson(channels[channelId])!=baselineChannels.value(channelId).toObject()&&channelJson(channels[channelId])!=channelJson(c)){
                    issue("RUNTIME_CHANNEL_MANUAL_CONFLICT",QStringLiteral("采集通道已有人工修改，请先核对差异"));continue;
                }
                c.rowVersion=channels[channelId].rowVersion;
            }
            channels[channelId]=c;baselineChannels[channelId]=channelJson(c);usedChannels.insert(channelId);
        }
        if(!usedChannels.contains(channelId))continue;
        const auto typeId=m.value("typeId").toInt();LogicalPoint point;point.projectId=snapshot.project.projectId;point.revisionId=snapshot.revision.revisionId;point.pointId=pointId;point.name=slot->name;point.unit=m.value("unit").toString();
        point.type=(typeId==1||typeId==30)?LogicalPointType::SinglePoint:(typeId==3||typeId==31)?LogicalPointType::DoublePoint:(typeId==15||typeId==37)?LogicalPointType::Counter:LogicalPointType::Analog;
        const auto semantic=point.type==LogicalPointType::SinglePoint?equipment::PointSemantic::SinglePoint:point.type==LogicalPointType::DoublePoint?equipment::PointSemantic::DoublePoint:point.type==LogicalPointType::Counter?equipment::PointSemantic::Counter:equipment::PointSemantic::Analog;
        point.iec104Inputs.append({m.value("inputBindingId").toString(),channelId,quint32(m.value("ioa").toInt()),quint8(typeId),true});
        QString error;
        if(!slot->allowedPointTypes.contains(semantic)||(!slot->unit.isEmpty()&&slot->unit!=point.unit)||!validateLogicalPoint(point,&error)){
            issue("RUNTIME_POINT_SEMANTIC_INVALID",QStringLiteral("采集类型、单位与现有点槽语义不兼容"));continue;
        }
        if(points.contains(pointId)) {
            if(!baselinePoints.contains(pointId)){issue("RUNTIME_POINT_OWNERSHIP_CONFLICT",QStringLiteral("逻辑点ID已被人工点使用，不能覆盖"));continue;}
            const auto current=points[pointId];point.historyPolicy=current.historyPolicy;point.rowVersion=current.rowVersion;
            auto prior=baselinePoints.value(pointId).toObject(),currentJson=pointJson(current),candidate=pointJson(point);
            // History is managed separately; importing addresses never erases it.
            prior["historyPolicy"]=currentJson.value("historyPolicy");
            if(currentJson!=prior&&currentJson!=candidate){issue("RUNTIME_POINT_MANUAL_CONFLICT",QStringLiteral("逻辑点已有人工修改，请先核对差异"));continue;}
        }
        auto binding=std::find_if(device.pointBindings.begin(),device.pointBindings.end(),[&](const auto &b){return b.slotId==slotId;});
        if(binding!=device.pointBindings.end()&&(binding->pointId!=pointId||binding->bindingId!=m.value("equipmentBindingId").toString())){
            issue("RUNTIME_SLOT_BINDING_CONFLICT",QStringLiteral("点槽已有不同绑定，未覆盖人工配置"));continue;
        }
        if(binding==device.pointBindings.end())device.pointBindings.append({m.value("equipmentBindingId").toString(),slotId,pointId});
        points[pointId]=point;baselinePoints[pointId]=pointJson(point);
        origins[pointId]=QJsonObject{{"channelId",channelId},{"sourcePointKey",m.value("sourceKey")},{"fileId",m.value("fileId")},{"row",m.value("sourceRow")},
            {"equipmentId",equipmentId},{"equipmentCode",device.code},{"stationId",device.stationId},{"stationCode","site"},{"sourceSheet",m.value("sourceSheet")}};
    }
    if(boundSlots.isEmpty())issue("RUNTIME_MAPPING_REQUIRED",QStringLiteral("尚未导入可核验的采集地址和类型映射"));
    for(auto &device:projection->directory.equipment) {
        bool complete=true;
        for(const auto &slot:device.pointSlots)if(slot.required&&!boundSlots.contains(slot.slotId)){complete=false;break;}
        if(!complete)issue("RUNTIME_SLOT_UNBOUND",device.name+QStringLiteral("：仍有必填点槽未配置采集映射"));
        else if(device.attributeDefinitions.isEmpty()&&!device.auxiliaryMonitoring)device.configurationStatus=equipment::ConfigurationStatus::Ready;
    }
    // Source ownership ignores the assigned node: one device source cannot be
    // duplicated merely by assigning it to a second Forward process.
    QSet<QString> endpoints;
    for(const auto &c:channels)if(c.enabled&&c.iec104Client){QHostAddress host(c.iec104Client->remoteAddress);const auto endpoint=host.toString()+":"+QString::number(c.iec104Client->port)+":"+QString::number(c.iec104Client->commonAddress);
        if(endpoints.contains(endpoint))issue("RUNTIME_SOURCE_OWNERSHIP_CONFLICT",QStringLiteral("同一装置来源被多个通道重复采集"));endpoints.insert(endpoint);}
    projection->channels=channels.values();projection->points=points.values();
    auto generated=projection->generated;generated["channels"]=baselineChannels;generated["points"]=baselinePoints;generated["origins"]=origins;
    QJsonObject devices;
    for(const auto &value:equipment::equipmentDirectoryToJson(projection->directory).value("equipment").toArray()){auto device=value.toObject();device["areaId"]="";device.remove("auxiliaryMonitoring");devices[device.value("equipmentId").toString()]=device;}
    generated["equipment"]=devices;generated["inputSha256"]=QString::fromLatin1(engineeringDigest(engineeringEditableSetup(input)));
    generated["structureInputSha256"]=QString::fromLatin1(auxiliaryStructureDigest(input));projection->generated=generated;
    QString error;if(!equipment::validateEquipmentDirectory(projection->directory,&error)||!validateEngineeringGenerated(snapshot.project.projectId,u"auxiliary",generated,&error))issue("RUNTIME_PROJECTION_INVALID",QStringLiteral("采集运行配置的类型或引用闭包校验未通过"));
    return issues->size()==initialIssues;
}
}
