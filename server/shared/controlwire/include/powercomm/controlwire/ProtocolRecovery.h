#pragma once
#include "ProtocolCommand.h"
#include <QSet>
#include <QJsonArray>

namespace PowerComm::ControlWire {
inline QString protocolEndpointKey(QString canonicalIp,quint16 port,quint16 commonAddress,quint32 ioa){
    return QString::fromUtf8(QJsonDocument(QJsonArray{"iec104",canonicalIp,int(port),int(commonAddress),int(ioa)}).toJson(QJsonDocument::Compact));
}
inline QString protocolEquipmentKey(QString project,QString equipment){
    return QString::fromUtf8(QJsonDocument(QJsonArray{"equipment",project,equipment}).toJson(QJsonDocument::Compact));
}
inline bool recoveryFields(const QJsonObject &o,const QSet<QString> &keys){
    if(o.size()!=keys.size())return false;
    for(auto i=o.begin();i!=o.end();++i)if(!keys.contains(i.key()))return false;
    return true;
}
inline QSet<QString> recoveryIdentityFields(){return {"protocolVersion","messageType","requestId","projectId","commandId","nodeId","instanceId","sessionEpoch","requestSha256"};}
inline bool recoveryIdentity(const QJsonObject &q){
    const auto request=q["requestId"].toString();
    if(q["protocolVersion"]!=QJsonValue(1)||QUuid(request).isNull()||QUuid(request).toString(QUuid::WithoutBraces)!=request)return false;
    for(const auto key:{"projectId","commandId","nodeId","instanceId"})if(!identifier(q[key].toString()))return false;
    return generation(q["sessionEpoch"].toString())&&hash(q["requestSha256"].toString());
}
inline bool validJournalQuery(const QJsonObject &q){return recoveryFields(q,recoveryIdentityFields())&&recoveryIdentity(q)&&q["messageType"]==QJsonValue("ProtocolControlJournalQuery");}
inline QByteArray journalRecordDigest(const QJsonObject &record){return QCryptographicHash::hash(QJsonDocument(record).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();}
inline bool localDirectCommand(const QJsonObject &command){
    const auto target=command["target"].toObject();
    return command["projectId"]==QJsonValue("local-project")&&target["nodeId"]==QJsonValue("local-node")
        &&target["approvalRequired"]==QJsonValue(false)
        &&target["protocolControl"].toObject()["selectBeforeExecute"]==QJsonValue(false);
}
inline std::optional<Execution> journalRecordExecution(const QJsonObject &record){
    if(!record["command"].isObject())return {};
    const auto routed=record["command"].toObject(),command=routed["command"].toObject();
    if(!recoveryFields(routed,{"schemaVersion","command","nodeId","channelId","commonAddress","configRevision","bindingId","sourceGeneration","sessionEpoch","channelGeneration","ioa","close"})
        ||routed["schemaVersion"]!=QJsonValue(1)||!routed["close"].isBool())return {};
    Execution e{record["projectId"].toString(),record["commandId"].toString(),routed["nodeId"].toString(),routed["channelId"].toString(),
        routed["configRevision"].toString(),routed["bindingId"].toString(),routed["sourceGeneration"].toString(),routed["sessionEpoch"].toString().toULongLong(),
        routed["channelGeneration"].toString().toULongLong(),routed["commonAddress"].toInt(-1),routed["ioa"].toInt(-1),routed["close"].toBool(),
        QDateTime::fromString(record["deadline"].toString(),Qt::ISODateWithMs),command};
    if(!e.valid()||e.routedCommand()!=routed||e.targetKey()!=record["targetKey"].toString())return {};
    QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",e.projectId},{"commandId",e.commandId},
        {"nodeId",e.nodeId},{"instanceId","journal-evidence"},{"sessionEpoch",QString::number(e.sessionEpoch)},{"channelGeneration",QString::number(e.channelGeneration)},
        {"executionSha256",QString::fromLatin1(e.digest().toHex())},{"command",command}};
    // Parsing persisted evidence cannot grant a fresh execution.
    return requestExecution(request,true,true);
}
inline bool validJournalRecord(const QJsonObject &record){
    if(!recoveryFields(record,{"schemaVersion","projectId","commandId","targetKey","deadline","command","payloadBase64","payloadSha256","state","version","selectionRequestId","reasonCode",
        "endpointKey","equipmentKey","legacyUnmapped","released","releaseId","releaseSha256","releaseReviewVersion","releasedAt","journalId"})
        ||record["schemaVersion"]!=QJsonValue(2)||!record["legacyUnmapped"].isBool()||!record["released"].isBool()
        ||!generation(record["version"].toString())||!hash(record["payloadSha256"].toString())||!record["reasonCode"].isString()||record["reasonCode"].toString().size()>64
        ||!QStringList{"select_intent","selected","execute_intent","protocol_completed","rejected","result_unknown"}.contains(record["state"].toString())
        ||QUuid(record["journalId"].toString()).isNull()||!record["endpointKey"].isString()||record["endpointKey"].toString().size()>512
        ||!record["equipmentKey"].isString()||record["equipmentKey"].toString().size()>256)return false;
    const auto bytes=QByteArray::fromBase64(record["payloadBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    if(bytes.isEmpty()||bytes.size()>32768||bytes.toBase64()!=record["payloadBase64"].toString().toLatin1()
        ||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=record["payloadSha256"].toString().toLatin1())return false;
    const auto payload=QJsonDocument::fromJson(bytes).object();
    if(!recoveryFields(payload,{"schemaVersion","projectId","commandId","targetKey","deadline","command"})||payload["schemaVersion"]!=QJsonValue(1)
        ||QJsonDocument(payload).toJson(QJsonDocument::Compact)!=bytes)return false;
    for(const auto key:{"projectId","commandId","targetKey","deadline","command"})if(payload[key]!=record[key])return false;
    bool okay=false;const auto selection=record["selectionRequestId"].toString().toULongLong(&okay);
    if(!okay||QString::number(selection)!=record["selectionRequestId"].toString())return false;
    const auto execution=journalRecordExecution(record);if(!execution)return false;
    const auto state=record["state"].toString();
    if(localDirectCommand(execution->command)||execution->managedDirect()){
        if(selection||state=="select_intent"||state=="selected"||record["legacyUnmapped"].toBool())return false;
    }else if((state=="selected"||state=="execute_intent"||state=="protocol_completed")&&!selection)return false;
    if(!record["legacyUnmapped"].toBool()&&(record["endpointKey"].toString().isEmpty()||record["equipmentKey"].toString().isEmpty()))return false;
    if(record["released"].toBool()){
        const auto at=QDateTime::fromString(record["releasedAt"].toString(),Qt::ISODateWithMs);
        return identifier(record["releaseId"].toString())&&hash(record["releaseSha256"].toString())&&generation(record["releaseReviewVersion"].toString())
            &&at.isValid()&&at.toUTC().toString(Qt::ISODateWithMs)==record["releasedAt"].toString();
    }
    return record["releaseId"]==QJsonValue("")&&record["releaseSha256"]==QJsonValue("")&&record["releaseReviewVersion"]==QJsonValue("0")&&record["releasedAt"]==QJsonValue("");
}
inline QJsonObject journalResult(const QJsonObject &query,bool available,const QJsonObject &record={},QString reason={}){
    auto result=query;result["messageType"]="ProtocolControlJournalResult";result["available"]=available;result["found"]=!record.isEmpty();
    result["journalId"]=record["journalId"].toString();result["journalVersion"]=record.isEmpty()?QStringLiteral("0"):record["version"].toString();
    result["journalSha256"]=record.isEmpty()?QString{}:QString::fromLatin1(journalRecordDigest(record));result["record"]=record;result["reasonCode"]=reason;
    return result;
}
inline bool recoveryEchoMatches(const QJsonObject &result,const QJsonObject &request){
    for(const auto key:{"protocolVersion","requestId","projectId","commandId","nodeId","instanceId","sessionEpoch","requestSha256"})if(result[key]!=request[key])return false;
    return true;
}
inline bool journalResultMatchesRequest(const QJsonObject &r,const QJsonObject &q){
    auto fields=recoveryIdentityFields();for(const auto key:{"available","found","journalId","journalVersion","journalSha256","record","reasonCode"})fields.insert(key);
    if(!validJournalQuery(q)||!recoveryFields(r,fields)||r["messageType"]!=QJsonValue("ProtocolControlJournalResult")||!recoveryEchoMatches(r,q)
        ||!r["available"].isBool()||!r["found"].isBool()||!r["record"].isObject()||!r["reasonCode"].isString()||r["reasonCode"].toString().size()>96)return false;
    const auto record=r["record"].toObject();
    if(!r["found"].toBool())return record.isEmpty()&&r["journalId"]==QJsonValue("")&&r["journalVersion"]==QJsonValue("0")&&r["journalSha256"]==QJsonValue("");
    const auto execution=journalRecordExecution(record);
    return r["available"].toBool()&&validJournalRecord(record)&&execution&&execution->nodeId==q["nodeId"].toString()
        &&execution->command["requestSha256"]==q["requestSha256"]&&generation(r["journalVersion"].toString())&&hash(r["journalSha256"].toString())
        &&record["projectId"]==q["projectId"]&&record["commandId"]==q["commandId"]&&record["journalId"]==r["journalId"]&&record["version"]==r["journalVersion"]
        &&journalRecordDigest(record)==r["journalSha256"].toString().toLatin1()&&QJsonDocument(record).toJson(QJsonDocument::Compact).size()<=98304;
}
inline QSet<QString> releaseRequestFields(){auto keys=recoveryIdentityFields();for(const auto key:{"releaseId","reviewVersion","expectedJournalVersion","expectedJournalSha256","releaseSha256","deadline"})keys.insert(key);return keys;}
inline bool validReleaseRequest(const QJsonObject &q){
    const auto until=QDateTime::fromString(q["deadline"].toString(),Qt::ISODateWithMs);
    return recoveryFields(q,releaseRequestFields())&&recoveryIdentity(q)&&q["messageType"]==QJsonValue("ProtocolControlReleaseRequest")
        &&identifier(q["releaseId"].toString())&&generation(q["reviewVersion"].toString())&&generation(q["expectedJournalVersion"].toString())
        &&hash(q["expectedJournalSha256"].toString())&&hash(q["releaseSha256"].toString())&&until.isValid()
        &&until.toUTC().toString(Qt::ISODateWithMs)==q["deadline"].toString();
}
inline QJsonObject releaseAuthorizationCheck(const QJsonObject &request){
    if(!validReleaseRequest(request))return {};
    auto check=request;check["messageType"]="ProtocolControlReleaseAuthorizationCheck";check["authorizationId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);return check;
}
inline bool validReleaseAuthorizationCheck(const QJsonObject &check){
    auto request=check;const auto nonce=request.take("authorizationId").toString();request["messageType"]="ProtocolControlReleaseRequest";
    return check["messageType"]==QJsonValue("ProtocolControlReleaseAuthorizationCheck")&&validReleaseRequest(request)
        &&!QUuid(nonce).isNull()&&QUuid(nonce).toString(QUuid::WithoutBraces)==nonce;
}
inline bool releaseAuthorizationGranted(const QJsonObject &r,const QJsonObject &check,const QDateTime &now){
    if(!validReleaseAuthorizationCheck(check)||r.size()!=check.size()+2||r["messageType"]!=QJsonValue("ProtocolControlReleaseAuthorizationResult")||r["authorized"]!=QJsonValue(true))return false;
    auto echoed=r;echoed.remove("authorized");echoed.remove("grantUntil");echoed["messageType"]="ProtocolControlReleaseAuthorizationCheck";
    const auto until=QDateTime::fromString(r["grantUntil"].toString(),Qt::ISODateWithMs),deadline=QDateTime::fromString(check["deadline"].toString(),Qt::ISODateWithMs);
    return echoed==check&&now.isValid()&&until.isValid()&&until.toUTC().toString(Qt::ISODateWithMs)==r["grantUntil"].toString()
        &&until>now&&until<=now.addSecs(2)&&until<=deadline;
}
inline QJsonObject releaseResult(const QJsonObject &request,bool persisted,bool released,const QJsonObject &record={},QString reason={}){
    auto result=request;result["messageType"]="ProtocolControlReleaseResult";result["persisted"]=persisted;result["released"]=released;result["reasonCode"]=reason;
    result["record"]=record;result["journalVersion"]=record.isEmpty()?QStringLiteral("0"):record["version"].toString();
    result["journalSha256"]=record.isEmpty()?QString{}:QString::fromLatin1(journalRecordDigest(record));return result;
}
inline bool releaseResultMatchesRequest(const QJsonObject &r,const QJsonObject &q){
    auto fields=releaseRequestFields();for(const auto key:{"persisted","released","reasonCode","record","journalVersion","journalSha256"})fields.insert(key);
    if(!validReleaseRequest(q)||!recoveryFields(r,fields)||r["messageType"]!=QJsonValue("ProtocolControlReleaseResult")||!recoveryEchoMatches(r,q))return false;
    for(const auto key:{"releaseId","reviewVersion","expectedJournalVersion","expectedJournalSha256","releaseSha256","deadline"})if(r[key]!=q[key])return false;
    if(!r["persisted"].isBool()||!r["released"].isBool()||!r["record"].isObject()||!r["reasonCode"].isString()||r["reasonCode"].toString().size()>96)return false;
    const auto record=r["record"].toObject();
    if(record.isEmpty())return !r["released"].toBool()&&r["journalVersion"]==QJsonValue("0")&&r["journalSha256"]==QJsonValue("");
    const auto execution=journalRecordExecution(record);
    if(!validJournalRecord(record)||!execution||execution->nodeId!=q["nodeId"].toString()||execution->command["requestSha256"]!=q["requestSha256"]
        ||record["projectId"]!=q["projectId"]||record["commandId"]!=q["commandId"]||record["version"]!=r["journalVersion"]||journalRecordDigest(record)!=r["journalSha256"].toString().toLatin1())return false;
    return !r["released"].toBool()||(r["persisted"].toBool()&&record["released"]==QJsonValue(true)&&record["releaseId"]==q["releaseId"]);
}
} // namespace PowerComm::ControlWire
