#pragma once
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUuid>
namespace PowerComm::ControlWire {
inline bool identifier(const QString &s){static const QRegularExpression re("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z");return re.match(s).hasMatch();}
inline bool hash(const QString &s){static const QRegularExpression re("\\A[a-f0-9]{64}\\z");return re.match(s).hasMatch();}
inline bool generation(const QString &s){bool okay=false;const auto n=s.toULongLong(&okay);return okay&&n&&QString::number(n)==s;}
struct Execution {
    QString projectId,commandId,nodeId,channelId,configRevision,bindingId,sourceGeneration;
    quint64 sessionEpoch=0,channelGeneration=0;
    int commonAddress=0,ioa=-1;
    bool close=false;
    QDateTime deadline;
    QJsonObject command;
    bool valid()const {
        for(const auto &id:{projectId,commandId,nodeId,channelId,configRevision,bindingId})if(!identifier(id))return false;
        return generation(sourceGeneration)&&sessionEpoch&&channelGeneration&&commonAddress>=1&&commonAddress<=65535
            &&ioa>=0&&ioa<=0xffffff&&deadline.isValid()&&!command.isEmpty();
    }
    QString targetKey()const{return nodeId+"/"+channelId+"/"+QString::number(commonAddress)+"/"+QString::number(ioa);}
    QJsonObject routedCommand()const{return {{"schemaVersion",1},{"command",command},{"nodeId",nodeId},{"channelId",channelId},
        {"commonAddress",commonAddress},{"configRevision",configRevision},{"bindingId",bindingId},{"sourceGeneration",sourceGeneration},
        {"sessionEpoch",QString::number(sessionEpoch)},{"channelGeneration",QString::number(channelGeneration)},{"ioa",ioa},{"close",close}};}
    QByteArray digest()const {
        if(!valid())return {};
        const auto bytes=QJsonDocument(QJsonObject{{"projectId",projectId},{"commandId",commandId},{"targetKey",targetKey()},
            {"deadline",deadline.toUTC().toString(Qt::ISODateWithMs)},{"command",routedCommand()}}).toJson(QJsonDocument::Compact);
        return bytes.size()<=32000?QCryptographicHash::hash(bytes,QCryptographicHash::Sha256):QByteArray{};
    }
};
inline bool validCheck(const QJsonObject &r){
    if(r.size()!=11||r["protocolVersion"]!=QJsonValue(1)||r["messageType"]!=QJsonValue("ProtocolControlAuthorizationCheck"))return false;
    for(const auto key:{"commandId","projectId","nodeId","instanceId"})if(!r[key].isString()||!identifier(r[key].toString()))return false;
    const auto id=r["requestId"].toString();return !QUuid(id).isNull()&&QUuid(id).toString(QUuid::WithoutBraces)==id
        &&generation(r["sessionEpoch"].toString())&&hash(r["requestSha256"].toString())&&hash(r["executionSha256"].toString())
        &&(r["phase"]==QJsonValue("select")||r["phase"]==QJsonValue("execute"));
}
inline QJsonObject challenge(const Execution &e,const QString &instance,const QString &phase,const QString &requestHash){
    const auto digest=e.digest();if(digest.isEmpty())return {};
    QJsonObject result{{"protocolVersion",1},{"messageType","ProtocolControlAuthorizationCheck"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"commandId",e.commandId},{"projectId",e.projectId},{"nodeId",e.nodeId},{"instanceId",instance},{"sessionEpoch",QString::number(e.sessionEpoch)},
        {"phase",phase},{"requestSha256",requestHash},{"executionSha256",QString::fromLatin1(digest.toHex())}};
    return validCheck(result)?result:QJsonObject{};
}
// A response is usable only for the original, still-live check. Caller consumes
// that check exactly once and invalidates it on timeout or session loss.
inline bool granted(const QJsonObject &result,const QJsonObject &check,const QDateTime &now,const QDateTime &deadline){
    if(!validCheck(check)||result.size()!=13||result["messageType"]!=QJsonValue("ProtocolControlAuthorizationResult")
        ||result["authorized"]!=QJsonValue(true)||!result["grantUntil"].isString()||!now.isValid()||!deadline.isValid())return false;
    auto echoed=result;echoed.remove("authorized");echoed.remove("grantUntil");echoed["messageType"]="ProtocolControlAuthorizationCheck";
    if(echoed!=check)return false;
    const auto text=result["grantUntil"].toString();const auto until=QDateTime::fromString(text,Qt::ISODateWithMs);
    return until.isValid()&&until.toUTC().toString(Qt::ISODateWithMs)==text&&until>now&&until<=now.addSecs(2)&&until<=deadline;
}
}
