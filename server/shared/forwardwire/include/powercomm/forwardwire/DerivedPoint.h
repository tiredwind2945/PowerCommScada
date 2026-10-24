#pragma once
#include "ChannelState.h"
#include <cmath>
#include <QRegularExpression>

namespace PowerComm::ForwardWire {
inline constexpr qsizetype MaximumDerivedPointBytes = 16 * 1024;
inline bool derivedQuality(const QJsonValue &v) {
    if(!v.isObject())return false;const auto q=v.toObject();
    return q.size()==5 && (q["validity"]==QJsonValue("good")||q["validity"]==QJsonValue("suspect")||q["validity"]==QJsonValue("bad"))
        && (q["freshness"]==QJsonValue("fresh")||q["freshness"]==QJsonValue("stale")||q["freshness"]==QJsonValue("unknown"))
        && q["test"].isBool()&&q["substituted"].isBool()&&q["raw"].isNull();
}
inline bool derivedValue(const QJsonValue &v) {
    if(v.isNull())return true;if(!v.isObject())return false;const auto o=v.toObject();if(o.size()!=2)return false;
    if(o["kind"]==QJsonValue("singlePoint"))return o["value"].isBool();
    if(o["kind"]==QJsonValue("float64"))return o["value"].isDouble()&&std::isfinite(o["value"].toDouble());
    if(o["kind"]!=QJsonValue("int64")||!o["value"].isString())return false;
    bool ok=false;const auto n=o["value"].toString().toLongLong(&ok);return ok&&QString::number(n)==o["value"].toString();
}
inline bool derivedContext(const QJsonObject &o) {
    if(o["protocolVersion"]!=QJsonValue("1")||o["schemaVersion"]!=QJsonValue(1)||!uint64(o["sessionEpoch"])||!uint64(o["sequence"])||!requestId(o["executionId"]))return false;
    for(const auto key:{"projectId","nodeId","instanceId","configRevision","routeId","pointId"})if(!o[key].isString()||!identifier(o[key].toString()))return false;
    return true;
}
inline bool validDerivedPointInput(const QJsonObject &o) {
    static const QRegularExpression digest(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    return o.size()==20&&derivedContext(o)&&o["messageType"]==QJsonValue("DerivedPointInput")
        && o["leaseMillis"].isDouble()&&o["leaseMillis"].toDouble()==o["leaseMillis"].toInt()&&o["leaseMillis"].toInt()>=100&&o["leaseMillis"].toInt()<=5000
        &&o["definitionSha256"].isString()&&digest.match(o["definitionSha256"].toString()).hasMatch()
        &&requestId(o["calculationExecutionId"])&&uint64(o["calculationSequence"])
        &&derivedValue(o["value"])&&derivedQuality(o["quality"])&&o["sourceTime"].isNull()&&instant(o["receivedTime"])
        &&QJsonDocument(o).toJson(QJsonDocument::Compact).size()<=MaximumDerivedPointBytes;
}
inline QJsonObject derivedPointInputResult(const QJsonObject &input,const QString &status,const QString &reasonCode) {
    QJsonObject result;for(const auto key:{"protocolVersion","schemaVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","routeId","pointId","executionId","sequence"})result.insert(key,input[key]);
    result["messageType"]="DerivedPointInputResult";result["status"]=status;result["reasonCode"]=reasonCode;return result;
}
inline bool validDerivedPointInputResult(const QJsonObject &o) {
    return o.size()==14&&derivedContext(o)&&o["messageType"]==QJsonValue("DerivedPointInputResult")
        &&(o["status"]==QJsonValue("accepted")||o["status"]==QJsonValue("invalidated")||o["status"]==QJsonValue("rejected"))
        &&o["reasonCode"].isString()&&identifier(o["reasonCode"].toString());
}
inline bool derivedModelEnvelope(const QJsonValue &v) {
    if(!v.isObject())return false;const auto o=v.toObject();if(o.size()!=2||o["schemaVersion"]!=QJsonValue(1)||!o["routes"].isArray())return false;
    const auto routes=o["routes"].toArray();if(routes.isEmpty()||routes.size()>128)return false;QSet<QString>ids,points;int outputs=0;
    static const QRegularExpression digest(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    for(const auto &v:routes){if(!v.isObject())return false;const auto r=v.toObject();const auto id=r["routeId"].toString(),point=r["pointId"].toString();
        if(r.size()!=4||!identifier(id)||!identifier(point)||ids.contains(id)||points.contains(point)||!r["definitionSha256"].isString()||!digest.match(r["definitionSha256"].toString()).hasMatch()||!r["outputs"].isArray())return false;
        const auto rules=r["outputs"].toArray();if(rules.isEmpty()||(outputs+=rules.size())>128)return false;
        for(const auto &rule:rules)if(!rule.isObject()||rule.toObject()["sourceChannelId"]!=QJsonValue("")||rule.toObject()["sendPolicy"].toObject()["durable"]!=QJsonValue(false))return false;
        ids.insert(id);points.insert(point);
    }return true;
}
} // namespace PowerComm::ForwardWire
