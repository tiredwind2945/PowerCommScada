#include "powercommscada/project/EngineeringSetup.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fields(const QJsonObject &o,const QSet<QString>&keys){if(o.size()!=keys.size())return false;for(auto i=o.begin();i!=o.end();++i)if(!keys.contains(i.key()))return false;return true;}
QByteArray encoded(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
bool id(const QJsonValue &v){return v.isString()&&equipment::isEquipmentIdentifier(v.toString());}
}
bool validateEngineeringGenerated(QStringView projectId,QStringView scheme,const QJsonObject &g,QString *error) {
    auto invalid=[&](){if(error)*error=QStringLiteral("生成基线、来源身份或引用闭包无效");return false;};
    const auto channels=g.value("channels").toObject(),points=g.value("points").toObject(),devices=g.value("equipment").toObject(),scenes=g.value("screens").toObject(),origins=g.value("origins").toObject(),screenKeys=g.value("screenKeys").toObject();
    const auto inputHash=g.value("inputSha256").toString().toLatin1();bool validVersion=false;const auto version=g.value("revisionRowVersion").toString().toULongLong(&validVersion);
    for(const auto &key:{"structureInputSha256","locationInputSha256"})if(g.contains(key)){const auto hash=g.value(key).toString().toLatin1();if(hash.size()!=64||QByteArray::fromHex(hash).toHex()!=hash)return invalid();}
    if(inputHash.size()!=64||QByteArray::fromHex(inputHash).toHex()!=inputHash||!validVersion||!version||g.value("revisionRowVersion").toString()!=QString::number(version))return invalid();
    if(channels.size()>256||scenes.size()>screens::MaximumRevisionScreens||screenKeys.size()>screens::MaximumRevisionScreens||origins.size()!=points.size())return invalid();
    for(auto i=channels.begin();i!=channels.end();++i){if(!equipment::isEquipmentIdentifier(i.key())||!i.value().isObject())return invalid();const auto o=i.value().toObject();
        if(!fields(o,{"nodeId","protocolId","enabled","iec104Client"})||!id(o.value("nodeId"))||!o.value("protocolId").isString()||!o.value("enabled").isBool())return invalid();
        Channel c;c.projectId=projectId.toString();c.revisionId="validation";c.channelId=i.key();c.nodeId=o.value("nodeId").toString();c.protocolId=o.value("protocolId").toString();c.enabled=o.value("enabled").toBool();
        if(o.value("iec104Client").isObject()){Iec104ClientSettings settings;if(!decodeIec104ClientSettings(encoded(o.value("iec104Client").toObject()),&settings))return invalid();c.iec104Client=settings;}
        else if(!o.value("iec104Client").isNull())return invalid();
        if(!validateChannel(c))return invalid();}
    for(auto i=points.begin();i!=points.end();++i){if(!equipment::isEquipmentIdentifier(i.key())||!i.value().isObject())return invalid();const auto o=i.value().toObject();
        if(!fields(o,{"type","name","unit","inputs","historyPolicy"})||!o.value("name").isString()||!o.value("unit").isString()||!o.value("inputs").isArray())return invalid();
        LogicalPoint p;p.projectId=projectId.toString();p.revisionId="validation";p.pointId=i.key();p.name=o.value("name").toString();p.unit=o.value("unit").toString();
        if(!parseLogicalPointType(o.value("type").toString(),&p.type)||!decodeIec104InputBindings(QJsonDocument(o.value("inputs").toArray()).toJson(QJsonDocument::Compact),&p.iec104Inputs)||p.iec104Inputs.size()!=(origins[i.key()].toObject().contains("mmsType")?0:1))return invalid();
        if(o.value("historyPolicy").isObject()){history::HistoryRecordPolicy policy;if(!decodeHistoryRecordPolicy(encoded(o.value("historyPolicy").toObject()),&policy))return invalid();p.historyPolicy=policy;}
        else if(!o.value("historyPolicy").isNull())return invalid();
        if(!validateLogicalPoint(p)||(!p.iec104Inputs.isEmpty()&&!channels.contains(p.iec104Inputs.first().channelId)))return invalid();}
    equipment::EquipmentDirectory directory;directory.projectId=projectId.toString();QJsonArray deviceRows;QSet<QString> stationIds;
    for(auto i=devices.begin();i!=devices.end();++i){if(!equipment::isEquipmentIdentifier(i.key())||!i.value().isObject())return invalid();const auto o=i.value().toObject();
        if(o.value("equipmentId")!=i.key()||!id(o.value("stationId"))||o.value("areaId")!=QString{})return invalid();
        stationIds.insert(o.value("stationId").toString());deviceRows.append(o);}
    for(const auto &station:stationIds)directory.stations.append({station,station,{},{}});
    auto directoryJson=equipment::equipmentDirectoryToJson(directory);directoryJson.insert("equipment",deviceRows);
    if(!equipment::decodeEquipmentDirectory(encoded(directoryJson),&directory))return invalid();
    for(const auto &ref:equipment::equipmentPointReferences(directory))if(!points.contains(ref.pointId))return invalid();
    for(auto i=scenes.begin();i!=scenes.end();++i){if(!equipment::isEquipmentIdentifier(i.key())||!i.value().isObject())return invalid();const auto o=i.value().toObject();
        if(o.value("projectId")!=projectId.toString()||o.value("screenId")!=i.key())return invalid();QJsonObject parsed;
        if(!screens::decodeScreenScene(encoded(o),&parsed))return invalid();for(const auto &r:screens::screenPointReferences(parsed))if(!points.contains(r.pointId)&&!g.contains("pointStorage"))return invalid();}
    static const QRegularExpression screenKey(QStringLiteral("\\A(general|fire|security|monitoring|environment|power|water|lighting):[1-9][0-9]{0,2}\\z"));
    for(auto i=screenKeys.begin();i!=screenKeys.end();++i)if(!screenKey.match(i.key()).hasMatch()||!id(i.value())||!scenes.contains(i.value().toString()))return invalid();
    QSet<QString> sourceKeys;QMap<QString,QString> equipmentKeys,stationKeys;
    for(auto i=origins.begin();i!=origins.end();++i){if(!points.contains(i.key())||!i.value().isObject())return invalid();const auto o=i.value().toObject();
        auto originFields=QSet<QString>{"channelId","sourcePointKey","fileId","row","equipmentId","equipmentCode","stationId","stationCode"};
        if(o.contains("mmsType")){originFields.insert("mmsType");if(!QStringList{"single_point","double_point","analog","integer"}.contains(o["mmsType"].toString())||channels[o["channelId"].toString()].toObject()["protocolId"]!="iec61850")return invalid();}
        if(o.contains("sourceSheet")){originFields.insert("sourceSheet");if(!o.value("sourceSheet").isString()||o.value("sourceSheet").toString().size()>128)return invalid();}
        if(o.contains("ioaSequenceUsed")){originFields.insert("ioaSequenceUsed");if(!o.value("ioaSequenceUsed").isBool())return invalid();}
        if(o.contains("autoSourceSha256")){originFields.insert("autoSourceSha256");const auto hash=o.value("autoSourceSha256").toString().toLatin1();if(!o.value("autoSourceSha256").isString()||hash.size()!=64||QByteArray::fromHex(hash).toHex()!=hash)return invalid();}
        if(o.contains("unassigned")){originFields.insert("unassigned");if(o.value("unassigned")!=true)return invalid();}
        const bool unassigned=o.value("unassigned").toBool();
        if(!fields(o,originFields)||!id(o.value("channelId"))||!channels.contains(o.value("channelId").toString())
            ||!id(o.value("fileId"))||(unassigned?o.value("equipmentId")!=QString{}:!id(o.value("equipmentId")))||!id(o.value("stationId"))||!o.value("sourcePointKey").isString()||o.value("sourcePointKey").toString().isEmpty()||o.value("sourcePointKey").toString().size()>4096
            ||!o.value("equipmentCode").isString()||(unassigned?!o.value("equipmentCode").toString().isEmpty():o.value("equipmentCode").toString().isEmpty())||o.value("equipmentCode").toString().size()>128
            ||!o.value("stationCode").isString()||o.value("stationCode").toString().isEmpty()||o.value("stationCode").toString().size()>128
            ||!o.value("row").isDouble()||o.value("row").toDouble()!=double(o.value("row").toInt())||o.value("row").toInt()<1||o.value("row").toInt()>11000)return invalid();
        const auto key=QString::fromLatin1(engineeringDigest({{"channel",o.value("channelId")},{"point",o.value("sourcePointKey")}}));if(sourceKeys.contains(key))return invalid();sourceKeys.insert(key);
        if(!o.contains("mmsType")&&points.value(i.key()).toObject().value("inputs").toArray().first().toObject().value("channelId")!=o.value("channelId"))return invalid();
        const auto deviceKey=QString::fromLatin1(engineeringDigest({{"channel",o.value("channelId")},{"station",o.value("stationCode")},{"equipment",o.value("equipmentCode")}}));
        if(!unassigned){if(equipmentKeys.contains(deviceKey)&&equipmentKeys.value(deviceKey)!=o.value("equipmentId").toString())return invalid();equipmentKeys.insert(deviceKey,o.value("equipmentId").toString());}
        const auto stationCode=o.value("stationCode").toString();if(stationKeys.contains(stationCode)&&stationKeys.value(stationCode)!=o.value("stationId").toString())return invalid();stationKeys.insert(stationCode,o.value("stationId").toString());
        if(scheme!=u"forward"&&!o.value("unassigned").toBool()&&(!devices.contains(o.value("equipmentId").toString())||devices.value(o.value("equipmentId").toString()).toObject().value("stationId")!=o.value("stationId")))return invalid();
    }
    return true;
}
}
