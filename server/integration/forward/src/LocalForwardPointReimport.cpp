#include "powercommscada/integration/forward/LocalForwardPointImport.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "infrastructure/repositories/LocalForwardConfigStore.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSet>
#include <QtEndian>
#include <zlib.h>

namespace powercommscada::integration::forward_ {
namespace {
using namespace project;
QString binding(const QString &id) {
    return "local-input-"+QString::fromLatin1(QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256).toHex().left(40));
}
QJsonObject source(const QString &channelId,const QJsonObject &file,const QJsonObject &channel={}) {
    return {{"channelId",channelId},{"name",channel.value("name").toString("source")},{"vendor",""},
        {"protocolId","iec104"},{"nodeId","local-node"},{"remoteAddress",channel.value("address").toString("192.0.2.1")},
        {"port",channel.value("port").toInt(2404)},{"commonAddress",channel.value("commonAddress").toInt(1)},
        {"stationTimeZone",channel.value("timeZone").toString("UTC")},{"equipmentCode",""},{"equipmentName",""},
        {"category","general"},{"stationCode","site"},{"stationName",""},{"files",QJsonArray{file}}};
}
EngineeringSnapshot snapshot(const QJsonObject &channel,const QJsonObject &file,const QJsonObject &generated,const QJsonObject &resolutions={}) {
    EngineeringSnapshot value;value.project.projectId="local-project";value.project.name="local";
    value.revision.projectId="local-project";value.revision.revisionId="local-import";value.revision.rowVersion=1;
    auto input=emptyEngineeringSetup(u"local-project",u"forward");
    input["sources"]=QJsonArray{source(channel.value("id").toString(),file,channel)};
    input["generated"]=generated;input["resolutions"]=resolutions;
    value.setup={"local-project","local-import",1,QJsonDocument(input).toJson(QJsonDocument::Compact)};
    return value;
}
LocalForwardPointImportResult rejected(const QString &code,const QString &message,const QJsonObject &report={}) {
    LocalForwardPointImportResult result;result.code=code;result.message=message;result.reimportReport=report;return result;
}
QJsonObject diagnostic(const QString &code,const QString &message,const LocalForwardPointImportRequest &request,const QString &key={}) {
    return {{"ready",false},{"issueCount",1},{"issuesTruncated",false},{"files",QJsonArray{}},{"warnings",QJsonArray{}},
        {"candidates",QJsonArray{}},{"identityReviews",QJsonArray{}},{"issues",QJsonArray{QJsonObject{
            {"code",code},{"message",message},{"target","mapping"},{"channelId",request.channelId},
            {"fileId",request.file.value("fileId")},{"row",0},{"field",""},{"resolutionKey",key}}}}};
}
QString address(const LogicalPoint &point) {
    const auto &input=point.iec104Inputs.first();return QString::number(input.ioa)+":"+QString::number(input.typeId);
}
QString address(const QJsonObject &point) {
    return QString::number(point.value("address").toInt())+":"+QString::number(point.value("typeId").toInt());
}
using LocalStore=PowerCommForwarder::LocalForwardConfigStore;
QJsonObject unpackGenerated(const QJsonObject &table) {
    if(table.value("schemaVersion")==1)return table.value("generated").toObject();
    if(table.value("schemaVersion")!=2)return {};
    const auto packed=table.value("generated").toObject();
    const auto size=packed["bytes"].toInteger(-1);
    const auto encoded=packed["packed"].toString().toLatin1();
    const auto sha=packed["sha256"].toString().toLatin1();
    if(packed.size()!=3||size<1||size>LocalStore::MaximumChannelBaselineBytes||sha.size()!=64
       ||encoded.isEmpty()||encoded.size()>((size+2)/3)*4)return {};
    const auto compressed=QByteArray::fromBase64Encoding(encoded,QByteArray::AbortOnBase64DecodingErrors);
    if(!compressed||compressed.decoded.size()<=4||compressed.decoded.toBase64()!=encoded
       ||qFromBigEndian<quint32>(compressed.decoded.constData())!=quint32(size))return {};
    QByteArray bytes(size,Qt::Uninitialized);
    uLongf written=size;uLong consumed=compressed.decoded.size()-4;
    if(uncompress2(reinterpret_cast<Bytef*>(bytes.data()),&written,
        reinterpret_cast<const Bytef*>(compressed.decoded.constData()+4),&consumed)!=Z_OK
       ||written!=uLong(size)||consumed!=uLong(compressed.decoded.size()-4)
       ||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=sha)return {};
    QJsonParseError error;
    const auto doc=QJsonDocument::fromJson(bytes,&error);
    return error.error==QJsonParseError::NoError?doc.object():QJsonObject{};
}

QJsonObject encodeTable(const QJsonObject &file,const QJsonObject &generated,const QJsonObject &resolutions){
    QJsonObject table{{"schemaVersion",1},{"file",file},{"generated",generated},{"resolutions",resolutions}};
    const auto bytes=QJsonDocument(generated).toJson(QJsonDocument::Compact);
    if(bytes.size()<256*1024||bytes.size()>LocalStore::MaximumChannelBaselineBytes)return table;
    const auto packed=qCompress(bytes,6).toBase64();
    if(packed.isEmpty()||packed.size()+128>=bytes.size())return table;
    table["schemaVersion"]=2;
    table["generated"]=QJsonObject{{"bytes",bytes.size()},
        {"packed",QString::fromLatin1(packed)},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())}};
    return table;
}

}

namespace {
bool readLocalForwardPointTable(QStringView channelId,const QJsonObject &table,QString *error,QJsonObject *unpacked=nullptr) {
    const auto version=table.value("schemaVersion");
    if(table.size()!=4||(version!=1&&version!=2)||!table.value("file").isObject()||!table.value("generated").isObject()||!table.value("resolutions").isObject()){
        if(error)*error="LOCAL_SOURCE_BASELINE_INVALID";return false;
    }
    const auto generated=unpackGenerated(table);
    if(generated.isEmpty()){if(error)*error="LOCAL_SOURCE_BASELINE_INVALID";return false;}
    // The complete engineering validator checks original bytes, digest, source
    // identities, point baselines and their reference closure. No second parser.
    const auto state=snapshot({{"id",channelId.toString()}},table.value("file").toObject(),generated,table.value("resolutions").toObject());
    if(!validateEngineeringSetupRecord(state.setup,error)||generated.isEmpty())return false;
    const auto channels=generated.value("channels").toObject();
    if(channels.size()!=1||!channels.contains(channelId.toString())
        ||generated.value("points").toObject().size()>MaximumEngineeringFileRows){
        if(error)*error="LOCAL_SOURCE_BASELINE_SCOPE_INVALID";return false;
    }
    for(const auto &origin:generated.value("origins").toObject())
        if(origin.toObject().value("channelId")!=channelId.toString()
            ||origin.toObject().value("fileId")!=table.value("file").toObject().value("fileId")){
            if(error)*error="LOCAL_SOURCE_BASELINE_SCOPE_INVALID";return false;
        }
    if(unpacked)*unpacked=generated;
    return true;
}
}
bool validateLocalForwardPointTable(QStringView channelId,const QJsonObject &table,QString *error) {
    return readLocalForwardPointTable(channelId,table,error);
}

LocalForwardPointImportResult reimportLocalForwardPoints(const LocalForwardPointImportRequest &request) {
    const auto base=PowerCommForwarder::LocalForwardConfigStore::validate(request.configuration);
    if(!base.ok()||request.file.isEmpty())return rejected("CONFIG_INVALID",QStringLiteral("当前配置或点表资料无效"));
    QJsonObject channel;QJsonArray currentRows;
    for(const auto &value:base.snapshot.configuration.value("channels").toArray())
        if(value.toObject().value("id")==request.channelId)channel=value.toObject();
    if(channel.isEmpty()||channel.value("protocol")!="iec104")return rejected("CHANNEL_INVALID",QStringLiteral("采集通道不存在或协议不支持"));
    for(const auto &value:base.snapshot.configuration.value("points").toArray())
        if(value.toObject().value("channelId")==request.channelId)currentRows.append(value);
    const auto table=channel.value("pointTable").toObject();QString error;
    QJsonObject previousGenerated;
    if(channel.contains("pointTable")&&!readLocalForwardPointTable(request.channelId,table,&error,&previousGenerated))return rejected("SOURCE_BASELINE_INVALID",error);
    if(!table.isEmpty()&&request.file.value("fileId")!=table.value("file").toObject().value("fileId"))
        return rejected("SOURCE_FILE_ID_CHANGED",QStringLiteral("更换点表须保留原文件身份，请重新读取通道后替换"));
    auto state=snapshot(channel,request.file,previousGenerated,request.resolutions);
    QHash<QString,QJsonObject> oldRows;
    for(const auto &value:currentRows){
        const auto row=value.toObject();LogicalPoint point;point.projectId="local-project";point.revisionId="local-import";
        point.pointId=row.value("id").toString();point.name=row.value("name").toString();point.unit=row.value("unit").toString();
        if(!parseLogicalPointType(row.value("type").toString(),&point.type))return rejected("POINT_UNSUPPORTED",QStringLiteral("现有点类型不受支持"));
        point.iec104Inputs={{binding(point.pointId),request.channelId,quint32(row.value("address").toInt()),quint8(row.value("typeId").toInt()),row.value("enabled").toBool(true)}};
        state.points.append(point);oldRows.insert(point.pointId,row);
    }
    if(!table.isEmpty()){
        Channel c;c.projectId="local-project";c.revisionId="local-import";c.channelId=request.channelId;c.nodeId="local-node";c.protocolId="iec104";
        c.enabled=channel.value("enabled").toBool(true);
        Iec104ClientSettings settings;settings.remoteAddress=channel.value("address").toString();settings.port=quint16(channel.value("port").toInt());
        settings.commonAddress=quint16(channel.value("commonAddress").toInt());settings.stationTimeZone=channel.value("timeZone").toString("UTC");c.iec104Client=settings;state.channels={c};
    }
    // Old installations have no provenance. Only an exact full definition match
    // may establish a first baseline, and even that requires an explicit choice.
    const bool legacy=!currentRows.isEmpty()&&table.isEmpty();
    auto planning=state;if(legacy)planning.points.clear();
    auto plan=planEngineeringSetup(planning,{"local-node"},EngineeringPlanDetail::Full);
    if(!plan.ready)return rejected("REIMPORT_REVIEW_REQUIRED",QStringLiteral("点表变更需要核对，请处理检查项后保存"),plan.report);
    QHash<QString,QString> identities;
    if(legacy){
        QHash<QString,QJsonObject> byAddress;bool comparable=plan.projection.points.size()==currentRows.size();
        for(const auto &value:currentRows){const auto row=value.toObject();const auto key=address(row);if(byAddress.contains(key))comparable=false;byAddress.insert(key,row);}
        for(const auto &point:plan.projection.points){const auto row=byAddress.value(address(point));
            if(row.isEmpty()||row.value("name")!=point.name||row.value("unit").toString()!=point.unit||row.value("type")!=logicalPointTypeName(point.type))comparable=false;
            identities.insert(point.pointId,row.value("id").toString());
        }
        const auto key="source-baseline."+QString::fromLatin1(engineeringDigest({{"channelId",request.channelId},{"file",request.file},{"points",currentRows}}));
        if(!comparable||request.resolutions.value(key)!="keep_manual"){
            const auto message=comparable?QStringLiteral("旧点表缺少来源基线；新表与当前 %1 个点的名称、单位、类型及地址逐项一致。核对后可保留原点并建立来源基线。").arg(currentRows.size())
                :QStringLiteral("旧点表缺少来源基线，新表与当前定义不一致。请先用与当前定义一致的点表建立来源，不能按地址或行号猜测关联。");
            return rejected("SOURCE_BASELINE_REQUIRED",message,diagnostic("SOURCE_BASELINE_REQUIRED",message,request,comparable?key:QString{}));
        }
    }
    for(const auto &point:plan.projection.points)if(!identities.contains(point.pointId)){
        const auto &input=point.iec104Inputs.first();const auto bytes=request.channelId.toUtf8()+'\0'+QByteArray::number(input.ioa)+'\0'+QByteArray::number(input.typeId);
        identities.insert(point.pointId,oldRows.contains(point.pointId)?point.pointId:"point-"+QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().left(40)));
    }
    auto generated=plan.projection.generated;QJsonObject baselines,origins;
    const auto previousPoints=generated.value("points").toObject(),previousOrigins=generated.value("origins").toObject();
    for(auto it=previousPoints.begin();it!=previousPoints.end();++it){
        const auto id=identities.value(it.key(),it.key());auto value=it.value().toObject();auto inputs=value.value("inputs").toArray();
        for(int i=0;i<inputs.size();++i){auto input=inputs[i].toObject();input["bindingId"]=binding(id);inputs[i]=input;}
        value["inputs"]=inputs;value["historyPolicy"]=QJsonValue::Null;baselines[id]=value;origins[id]=previousOrigins.value(it.key());
    }
    generated["points"]=baselines;generated["origins"]=origins;
    QHash<QString,QJsonObject> orders;QHash<QString,int> sheetNumbers,sheetRows;
    for(const auto &entry:plan.report.value("candidates").toArray()){
        const auto row=entry.toObject();const auto sheet=row.value("sourceSheet").toString();if(!sheetNumbers.contains(sheet))sheetNumbers.insert(sheet,sheetNumbers.size()+1);
        orders[row.value("pointId").toString()]={{"sourceOrder",++sheetRows[sheet]},{"sourceSheet",sheet},{"sourceSheetOrder",sheetNumbers.value(sheet)}};
    }
    auto config=base.snapshot.configuration;QJsonArray points;
    for(const auto &entry:config.value("points").toArray())if(entry.toObject().value("channelId")!=request.channelId)points.append(entry);
    QSet<QString> retained;
    for(const auto &point:plan.projection.points){
        const auto id=identities.value(point.pointId);const auto &input=point.iec104Inputs.first();auto row=oldRows.value(id);
        if(row.isEmpty())row={{"id",id},{"channelId",request.channelId}};
        row["name"]=point.name;row["unit"]=point.unit;row["type"]=logicalPointTypeName(point.type);row["address"]=int(input.ioa);row["typeId"]=int(input.typeId);row["enabled"]=legacy?row.value("enabled").toBool(true):input.enabled;
        const auto order=orders.value(point.pointId);
        if(order.isEmpty()){row.remove("sourceOrder");row.remove("sourceSheet");row.remove("sourceSheetOrder");}
        for(auto it=order.begin();it!=order.end();++it)row[it.key()]=it.value();
        if(retained.contains(id))return rejected("SOURCE_IDENTITY_COLLISION",QStringLiteral("来源身份与现有点冲突，原配置保持"));
        retained.insert(id);points.append(row);
    }
    for(const auto &entry:config.value("mappings").toArray()){
        const auto id=entry.toObject().value("pointId").toString();if(oldRows.contains(id)&&!retained.contains(id))return rejected("DRAFT_POINT_REFERENCED",QStringLiteral("点位仍有关联的转发映射，原配置保持"));
    }
    const auto nextTable=encodeTable(request.file,generated,request.resolutions);
    if(!validateLocalForwardPointTable(request.channelId,nextTable,&error))return rejected("SOURCE_BASELINE_INVALID",error);
    auto channels=config.value("channels").toArray();for(int i=0;i<channels.size();++i)if(channels[i].toObject().value("id")==request.channelId){auto row=channels[i].toObject();row["pointTable"]=nextTable;channels[i]=row;}
    config["channels"]=channels;config["points"]=points;
    const auto checked=PowerCommForwarder::LocalForwardConfigStore::validate(config);
    if(!checked.ok())return rejected("REIMPORT_CONFIGURATION_INVALID",checked.error);
    LocalForwardPointImportResult result;result.configuration=checked.snapshot.configuration;result.count=retained.size();result.reimportReport=plan.report;return result;
}
}
