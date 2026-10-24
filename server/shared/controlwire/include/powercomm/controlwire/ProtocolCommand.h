#pragma once
#include "ProtocolContext.h"
#include <optional>
namespace PowerComm::ControlWire {
// Dispatch baselines are evidence of a pending observation, never a completed
// device result. Validate their wire shape before either host sends any frame.
inline bool pendingProtocolFeedback(const QJsonObject &command){
    const auto target=command["target"].toObject();
    if(!target.contains("feedback"))return !command.contains("feedbackEvidence");
    const auto feedback=target["feedback"].toObject(),e=command["feedbackEvidence"].toObject();
    if(feedback.size()!=5||e.size()!=7)return false;
    for(const auto key:{"pointId","bindingId","sourceGeneration","expectedValue","timeoutMillis"})if(!feedback.contains(key))return false;
    for(const auto key:{"armedAt","protocolCompletedAt","deadline","streamId","baselineSeconds","baselineNanos","sample"})if(!e.contains(key))return false;
    const auto timeout=feedback["timeoutMillis"].toInt(-1),nanos=e["baselineNanos"].toInt(-1);
    bool secondsOkay=false;const auto seconds=e["baselineSeconds"].toString().toLongLong(&secondsOkay);
    const auto armed=QDateTime::fromString(e["armedAt"].toString(),Qt::ISODateWithMs);
    const auto until=QDateTime::fromString(e["deadline"].toString(),Qt::ISODateWithMs);
    const auto created=QDateTime::fromString(command["createdAt"].toString(),Qt::ISODateWithMs);
    const auto deadline=QDateTime::fromString(command["deadline"].toString(),Qt::ISODateWithMs);
    return identifier(feedback["pointId"].toString())&&identifier(feedback["bindingId"].toString())
        &&feedback["pointId"]!=target["pointId"]&&feedback["bindingId"]!=target["targetBindingId"]
        &&generation(feedback["sourceGeneration"].toString())&&feedback["expectedValue"].isBool()
        &&feedback["timeoutMillis"].isDouble()&&feedback["timeoutMillis"].toDouble()==timeout&&timeout>=100&&timeout<=30000
        &&e["protocolCompletedAt"]==QJsonValue("")&&e["sample"].isObject()&&e["sample"].toObject().isEmpty()
        &&e["streamId"].isString()&&!e["streamId"].toString().isEmpty()&&e["streamId"].toString().size()<=128
        &&secondsOkay&&QString::number(seconds)==e["baselineSeconds"].toString()
        &&e["baselineNanos"].isDouble()&&e["baselineNanos"].toDouble()==nanos&&nanos>=0&&nanos<1000000000
        &&armed.isValid()&&armed.toUTC().toString(Qt::ISODateWithMs)==e["armedAt"].toString()
        &&created.isValid()&&armed>=created&&until.isValid()&&until.toUTC().toString(Qt::ISODateWithMs)==e["deadline"].toString()
        &&deadline.isValid()&&until>armed&&until<=armed.addMSecs(timeout)&&until<=deadline;
}
// Wire correlation only. Business validation and fresh authorization stay with
// the central control service; Forward must additionally validate the command.
inline std::optional<Execution> requestExecution(const QJsonObject &r){
    if(r.size()!=10||r["protocolVersion"]!=QJsonValue(1)||r["messageType"]!=QJsonValue("ProtocolControlRequest")
        ||!identifier(r["instanceId"].toString())||!generation(r["sessionEpoch"].toString())||!generation(r["channelGeneration"].toString())
        ||!hash(r["executionSha256"].toString())||!r["command"].isObject())return {};
    const auto c=r["command"].toObject(),t=c["target"].toObject(),p=t["protocolControl"].toObject();
    if(c["schemaVersion"]!=QJsonValue(1)||c["status"]!=QJsonValue("dispatching")||c["archived"]!=QJsonValue(false)
        ||c["projectId"]!=r["projectId"]||c["commandId"]!=r["commandId"]||c["executionGeneration"]!=r["sessionEpoch"]
        ||t["nodeId"]!=r["nodeId"]||t["executionMode"]!=QJsonValue("protocol")||t["enabled"]!=QJsonValue(true)
        ||!identifier(t["equipmentId"].toString())||!identifier(t["pointId"].toString())||!hash(c["requestSha256"].toString())||!pendingProtocolFeedback(c)
        ||p.size()!=7||p["schemaVersion"]!=QJsonValue(1)||p["kind"]!=QJsonValue("iec104Single")||p["selectBeforeExecute"]!=QJsonValue(true)||!p["close"].isBool())return {};
    for(const auto key:{"commonAddress","ioa"})if(!p[key].isDouble()||p[key].toDouble()!=p[key].toInt(-1))return {};
    const auto deadline=QDateTime::fromString(c["deadline"].toString(),Qt::ISODateWithMs);
    if(!deadline.isValid()||deadline.toUTC().toString(Qt::ISODateWithMs)!=c["deadline"].toString())return {};
    QJsonObject identity;for(const auto key:{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","deadline"})identity[key]=c[key];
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
