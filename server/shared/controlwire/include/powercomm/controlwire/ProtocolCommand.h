#pragma once
#include "ProtocolContext.h"
#include "TypedControlValue.h"
#include <optional>
#include <QtEndian>
#include <QStringList>
#include <cmath>
#include <cstring>
namespace PowerComm::ControlWire {
// Dispatch baselines are evidence of a pending observation, never a completed
// device result. Validate their wire shape before either host sends any frame.
inline bool pendingProtocolFeedback(const QJsonObject &command){
    const auto target=command["target"].toObject();
    if(!target.contains("feedback"))return !command.contains("feedbackEvidence");
    const auto feedback=target["feedback"].toObject(),e=command["feedbackEvidence"].toObject();
    const bool typed=command["schemaVersion"]==QJsonValue(2);
    if(feedback.size()!=(typed?6:5)||e.size()!=7)return false;
    for(const auto key:{"pointId","bindingId","sourceGeneration","timeoutMillis"})if(!feedback.contains(key))return false;
    if(typed){
        const auto predicate=feedback["predicate"].toObject();
        if(!feedback["predicate"].isObject()||predicate.size()!=4
            ||!predicate["kind"].isString()||!QStringList{"boolean","doublePoint","enum","range"}.contains(predicate["kind"].toString())
            ||!predicate["value"].isString()||!predicate["minimum"].isString()||!predicate["maximum"].isString()
            ||(feedback["expectedSource"]!=QJsonValue("fixed")&&feedback["expectedSource"]!=QJsonValue("parameter")))return false;
    }else if(!feedback.contains("expectedValue")||!feedback["expectedValue"].isBool())return false;
    for(const auto key:{"armedAt","protocolCompletedAt","deadline","streamId","baselineSeconds","baselineNanos","sample"})if(!e.contains(key))return false;
    const auto timeout=feedback["timeoutMillis"].toInt(-1),nanos=e["baselineNanos"].toInt(-1);
    bool secondsOkay=false;const auto seconds=e["baselineSeconds"].toString().toLongLong(&secondsOkay);
    const auto armed=QDateTime::fromString(e["armedAt"].toString(),Qt::ISODateWithMs);
    const auto until=QDateTime::fromString(e["deadline"].toString(),Qt::ISODateWithMs);
    const auto created=QDateTime::fromString(command["createdAt"].toString(),Qt::ISODateWithMs);
    const auto deadline=QDateTime::fromString(command["deadline"].toString(),Qt::ISODateWithMs);
    return identifier(feedback["pointId"].toString())&&identifier(feedback["bindingId"].toString())
        &&feedback["pointId"]!=target["pointId"]&&feedback["bindingId"]!=target["targetBindingId"]
        &&generation(feedback["sourceGeneration"].toString())
        &&feedback["timeoutMillis"].isDouble()&&feedback["timeoutMillis"].toDouble()==timeout&&timeout>=100&&timeout<=(typed?60000:30000)
        &&e["protocolCompletedAt"]==QJsonValue("")&&e["sample"].isObject()&&e["sample"].toObject().isEmpty()
        &&e["streamId"].isString()&&!e["streamId"].toString().isEmpty()&&e["streamId"].toString().size()<=128
        &&secondsOkay&&QString::number(seconds)==e["baselineSeconds"].toString()
        &&e["baselineNanos"].isDouble()&&e["baselineNanos"].toDouble()==nanos&&nanos>=0&&nanos<1000000000
        &&armed.isValid()&&armed.toUTC().toString(Qt::ISODateWithMs)==e["armedAt"].toString()
        &&created.isValid()&&armed>=created&&until.isValid()&&until.toUTC().toString(Qt::ISODateWithMs)==e["deadline"].toString()
        &&deadline.isValid()&&until>armed&&until<=armed.addMSecs(timeout)&&until<=deadline;
}
// Structural wire check only. It does not replace the center's exact
// configuration/parameter recomputation or Forward's execution guard.
inline bool validTypedWireValue(const QJsonObject &wire,const QJsonObject &protocol){
    if(wire.size()!=4||!wire["engineeringValue"].isString()||wire["engineeringValue"].toString().isEmpty()
        ||wire["engineeringValue"].toString().size()>64||!wire["protocolValue"].isString()||wire["protocolValue"].toString().isEmpty()
        ||wire["protocolValue"].toString().size()>64||!wire["typeId"].isDouble()||wire["typeId"].toDouble()!=wire["typeId"].toInt(-1)
        ||wire["typeId"]!=protocol["typeId"]||!wire["encodedHex"].isString())return false;
    const int type=wire["typeId"].toInt();if(type<45||type>50)return false;
    const auto hex=wire["encodedHex"].toString().toLatin1();const auto bytes=QByteArray::fromHex(hex);
    if(bytes.toHex()!=hex||bytes.size()!=(type<=47?1:type<=49?2:4))return false;
    if(type<=47){const auto value=quint8(bytes[0]);return value<=(type==45?1:2)&&value>=(type==45?0:1);}
    if(type<=49)return true;
    const auto bits=qFromLittleEndian<quint32>(bytes.constData());float value=0;std::memcpy(&value,&bits,sizeof(value));return std::isfinite(value);
}
// Wire correlation only. Business validation and fresh authorization stay with
// the central control service; Forward must additionally validate the command.
inline std::optional<Execution> requestExecution(const QJsonObject &r,bool allowLocalDirect=false,bool allowManagedDirect=false){
    if(r.size()!=10||r["protocolVersion"]!=QJsonValue(1)||r["messageType"]!=QJsonValue("ProtocolControlRequest")
        ||!identifier(r["instanceId"].toString())||!generation(r["sessionEpoch"].toString())||!generation(r["channelGeneration"].toString())
        ||!hash(r["executionSha256"].toString())||!r["command"].isObject())return {};
    const auto c=r["command"].toObject(),t=c["target"].toObject(),p=t["protocolControl"].toObject();
    const bool typed=c["schemaVersion"]==QJsonValue(2);
    if((c["schemaVersion"]!=QJsonValue(1)&&!typed)||c["status"]!=QJsonValue("dispatching")||c["archived"]!=QJsonValue(false)
        ||c["projectId"]!=r["projectId"]||c["commandId"]!=r["commandId"]||c["executionGeneration"]!=r["sessionEpoch"]
        ||t["nodeId"]!=r["nodeId"]||t["executionMode"]!=QJsonValue("protocol")||t["enabled"]!=QJsonValue(true)
        ||!identifier(t["equipmentId"].toString())||!identifier(t["pointId"].toString())||!hash(c["requestSha256"].toString())||!pendingProtocolFeedback(c)
        ||!p["selectBeforeExecute"].isBool())return {};
    if(!p["selectBeforeExecute"].toBool()){
        const bool local=allowLocalDirect&&r["projectId"]==QJsonValue("local-project")
            &&r["nodeId"]==QJsonValue("local-node")&&t["approvalRequired"]==QJsonValue(false)
            &&(!typed||p["typeId"]==QJsonValue(50));
        if(!local&&(!allowManagedDirect||!managedDirectCommand(c)))return {};
    }
    if(typed){
        if(!t["operation"].isObject()||!t["feedback"].isObject()||p.size()!=11||p["schemaVersion"]!=QJsonValue(2)
            ||p["kind"]!=QJsonValue("iec104Typed")||!p["channelId"].isString()||!p["valueSource"].isString()
            ||!p["value"].isString()||!p["scale"].isString()||!p["offset"].isString()||!c["wireValue"].isObject()
            ||!validTypedWireValue(c["wireValue"].toObject(),p)||!c["parameter"].isObject()||!c["parameter"].toObject()["value"].isString()
            ||typedControlValue(p,t["operation"].toObject(),c["parameter"].toObject()["value"].toString())!=c["wireValue"].toObject())return {};
    }else if(p.size()!=7||p["schemaVersion"]!=QJsonValue(1)||p["kind"]!=QJsonValue("iec104Single")||!p["close"].isBool()||c.contains("wireValue"))return {};
    for(const auto key:{"commonAddress","ioa"})if(!p[key].isDouble()||p[key].toDouble()!=p[key].toInt(-1))return {};
    const auto deadline=QDateTime::fromString(c["deadline"].toString(),Qt::ISODateWithMs);
    if(!deadline.isValid()||deadline.toUTC().toString(Qt::ISODateWithMs)!=c["deadline"].toString())return {};
    QJsonObject identity;for(const auto key:{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","deadline"})identity[key]=c[key];
    if(typed)identity["wireValue"]=c["wireValue"];
    if(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex()!=c["requestSha256"].toString().toLatin1())return {};
    Execution e{r["projectId"].toString(),r["commandId"].toString(),r["nodeId"].toString(),p["channelId"].toString(),t["configRevision"].toString(),t["targetBindingId"].toString(),t["sourceGeneration"].toString(),
        r["sessionEpoch"].toString().toULongLong(),r["channelGeneration"].toString().toULongLong(),p["commonAddress"].toInt(),p["ioa"].toInt(),p["close"].toBool(),deadline,c};
    if(e.digest().isEmpty()||e.digest().toHex()!=r["executionSha256"].toString().toLatin1())return {};
    return e;
}
inline bool checkMatchesRequest(const QJsonObject &check,const QJsonObject &request){
    if(!validCheck(check))return false;
    for(const auto key:{"projectId","commandId","nodeId","instanceId","sessionEpoch","executionSha256"})if(check[key]!=request[key])return false;
    return check["requestSha256"]==request["command"].toObject()["requestSha256"];
}
inline bool resultMatchesRequest(const QJsonObject &r,const QJsonObject &request){
    if(r.size()!=12||r["protocolVersion"]!=QJsonValue(1)||r["messageType"]!=QJsonValue("ProtocolControlResult")||!r["persisted"].isBool()
        ||!r["reasonCode"].isString()||r["reasonCode"].toString().size()>96)return false;
    for(const auto key:{"projectId","commandId","nodeId","instanceId","sessionEpoch","executionSha256"})if(r[key]!=request[key])return false;
    if(r["requestSha256"]!=request["command"].toObject()["requestSha256"])return false;
    const auto state=r["state"].toString();return (state=="protocol_completed"||state=="rejected"||state=="result_unknown")
        &&(r["persisted"].toBool()||state=="result_unknown");
}
}
