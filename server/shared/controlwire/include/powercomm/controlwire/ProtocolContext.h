#pragma once
#include "ProtocolAuthorization.h"
namespace PowerComm::ControlWire {
inline bool validContextQuery(const QJsonObject &r){
    if(r.size()!=13||r["protocolVersion"]!=QJsonValue(1)||r["messageType"]!=QJsonValue("ProtocolControlContextQuery"))return false;
    for(const auto key:{"projectId","nodeId","instanceId","configRevision","channelId","pointId","bindingId"})
        if(!r[key].isString()||!identifier(r[key].toString()))return false;
    const auto id=r["requestId"].toString();const auto ca=r["commonAddress"];
    return !QUuid(id).isNull()&&QUuid(id).toString(QUuid::WithoutBraces)==id&&generation(r["sessionEpoch"].toString())
        &&generation(r["sourceGeneration"].toString())&&ca.isDouble()&&ca.toDouble()==ca.toInt(-1)&&ca.toInt()>0&&ca.toInt()<=65535;
}
inline QJsonObject contextResult(const QJsonObject &query,quint64 channelGeneration){
    if(!validContextQuery(query))return {};
    auto result=query;result["messageType"]="ProtocolControlContextResult";result["available"]=channelGeneration!=0;
    result["channelGeneration"]=QString::number(channelGeneration);return result;
}
inline bool matchesContextResult(const QJsonObject &result,const QJsonObject &query){
    if(!validContextQuery(query)||result.size()!=15||result["messageType"]!=QJsonValue("ProtocolControlContextResult")||!result["available"].isBool())return false;
    auto echo=result;echo.remove("available");echo.remove("channelGeneration");echo["messageType"]="ProtocolControlContextQuery";
    return echo==query&&(result["available"].toBool()?generation(result["channelGeneration"].toString()):result["channelGeneration"]==QJsonValue("0"));
}
}
