#pragma once
#include <QByteArrayView>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QUuid>

namespace PowerComm::ForwardWire {
inline constexpr qsizetype MaximumChannelStateBytes = 256 * 1024;
inline constexpr qsizetype MaximumChannelStates = 1024;
inline constexpr qint64 ChannelStateValidityMillis = 6000;
inline constexpr qint64 ChannelStateRequestMillis = 2000;
inline bool requestId(const QJsonValue &v){return v.isString()&&!QUuid(v.toString()).isNull()&&QUuid(v.toString()).toString(QUuid::WithoutBraces)==v.toString();}
inline bool identifier(const QString &value) {
    if (value.isEmpty() || value.size()>64) return false;
    for (qsizetype i=0;i<value.size();++i) {
        const auto c=value[i].unicode();
        if ((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')) continue;
        if (i && (c=='_'||c=='.'||c==':'||c=='-')) continue;
        return false;
    }
    return true;
}
inline bool uint64(const QJsonValue &value, bool nonzero=true) {
    if (!value.isString()) return false;
    const auto text=value.toString(); bool ok=false; const auto n=text.toULongLong(&ok);
    return ok && (!nonzero||n) && QString::number(n)==text;
}
inline bool instant(const QJsonValue &value) {
    if (!value.isObject()) return false;
    const auto o=value.toObject(); const auto seconds=o["seconds"];
    bool ok=false; const auto n=seconds.toString().toLongLong(&ok); const auto nanos=o["nanos"];
    return o.size()==2 && seconds.isString() && ok && QString::number(n)==seconds.toString()
        && nanos.isDouble() && nanos.toDouble()==nanos.toInt(-1) && nanos.toInt(-1)>=0 && nanos.toInt(-1)<1000000000;
}
inline QJsonObject instant(const QDateTime &time) {
    return {{"seconds",QString::number(time.toSecsSinceEpoch())},{"nanos",time.time().msec()*1000000}};
}
inline bool channel(const QJsonValue &value) {
    if (!value.isObject()) return false;
    const auto c=value.toObject(); const auto state=c["state"].toString();
    static const QSet<QString> states{"stopped","starting","connecting","initializing","running","disconnected","stopping","error","unavailable"};
    return c.size()==3 && c["channelId"].isString() && identifier(c["channelId"].toString())
        && c["state"].isString() && states.contains(state)
        && (state=="unavailable" ? c["generation"]==QJsonValue("0") : uint64(c["generation"]));
}
inline bool runtimeStatistics(const QJsonValue &value) {
    if (!value.isArray() || value.toArray().size()>1280) return false;
    QSet<QString> ids;
    const auto time=[](const QJsonValue &v){return v.isNull() || (v.isString() && v.toString().endsWith(u'Z') && QDateTime::fromString(v.toString(),Qt::ISODateWithMs).isValid());};
    for (const auto &entry:value.toArray()) {
        const auto row=entry.toObject();
        if(row.size()!=(row.contains("network")?12:11) || !channel(QJsonObject{{"channelId",row["channelId"]},{"generation",row["generation"]},{"state",row["state"]}})
            || ids.contains(row["channelId"].toString()))return false;
        ids.insert(row["channelId"].toString());
        for(const auto key:{"receivedPoints","submittedRequests","completedRequests","failedRequests"}) if(!uint64(row[key],false))return false;
        if(!row["queuedRequests"].isDouble()||row["queuedRequests"].toDouble()!=row["queuedRequests"].toInt(-1)||row["queuedRequests"].toInt(-1)<0
            ||!time(row["lastReceiveTime"])||!time(row["lastSubmitTime"]))return false;
        if(!row["udp"].isNull()) {const auto udp=row["udp"].toObject();if(udp.size()!=3||!uint64(udp["sentDatagrams"],false)||!uint64(udp["rejectedRequests"],false)||!time(udp["lastSendTime"]))return false;}
        if(row.contains("network")){
            const auto n=row["network"].toObject();
            if(n.size()!=11||!QSet<QString>{"iec104","iec61850","modbus","udp","other"}.contains(n["protocol"].toString())
                ||!QSet<QString>{"client","server","sender","receiver","other"}.contains(n["role"].toString())
                ||!QSet<QString>{"none","invalid_argument","invalid_project","duplicate_id","reference_not_found","address_conflict","type_mismatch","mapping_cycle","invalid_state","queue_full","timeout","cancelled","unsupported","protocol_failure","resource_failure","internal_error","other"}.contains(n["lastErrorCode"].toString()))return false;
            for(const auto key:{"receivedBytes","sentBytes","reconnectCount","errorCount","timedOutRequests","cancelledRequests","droppedRequests"})if(!uint64(n[key],false))return false;
            if(!n["inFlightRequests"].isDouble()||n["inFlightRequests"].toDouble()!=n["inFlightRequests"].toInt(-1)
                ||n["inFlightRequests"].toInt(-1)<0||n["inFlightRequests"].toInt(-1)>1000000)return false;
        }
    }
    return true;
}
inline bool hasNetworkDiagnostics(const QJsonValue &statistics){
    for(const auto &v:statistics.toArray())if(v.toObject().contains("network"))return true;
    return false;
}
inline bool validChannelStateBatch(const QJsonObject &o) {
    if (o.size()!=(o.contains("runtimeStatistics")?13:12) || (o.contains("runtimeStatistics")&&!runtimeStatistics(o["runtimeStatistics"])) || o["protocolVersion"]!=QJsonValue("1") || o["schemaVersion"]!=QJsonValue(1) || o["messageType"]!=QJsonValue("ChannelStateBatch") || !requestId(o["requestId"])
        || !uint64(o["sessionEpoch"]) || !uint64(o["sequence"]) || !instant(o["sampledTime"]) || !o["channels"].isArray()) return false;
    for (const auto key:{"projectId","nodeId","instanceId","configRevision"})
        if (!o[key].isString() || !identifier(o[key].toString())) return false;
    const auto list=o["channels"].toArray();
    if (list.isEmpty() || list.size()>MaximumChannelStates) return false;
    QSet<QString> seen;
    for (const auto &v:list) {
        if (!channel(v)) return false;
        const auto id=v.toObject()["channelId"].toString();
        if (seen.contains(id)) return false;
        seen.insert(id);
    }
    return QJsonDocument(o).toJson(QJsonDocument::Compact).size()<=MaximumChannelStateBytes;
}
inline QJsonObject channelEvidence(const QJsonObject &batch,const QJsonObject &row) {
    auto result=batch; result.remove("runtimeStatistics"); result.remove("protocolVersion");result.remove("schemaVersion");result.remove("messageType");result.remove("channels");result["channel"]=row;return result;
}
inline bool validChannelEvidence(const QJsonObject &evidence) {
    if (evidence.size()!=9) return false;
    auto batch=evidence;batch.remove("channel");batch["protocolVersion"]="1";batch["schemaVersion"]=1;batch["messageType"]="ChannelStateBatch";
    batch["channels"]=QJsonArray{evidence["channel"]};return validChannelStateBatch(batch);
}
inline bool validChannelStateRequest(const QJsonObject &o){
    if(o.size()!=9||o["protocolVersion"]!=QJsonValue("1")||o["schemaVersion"]!=QJsonValue(1)||o["messageType"]!=QJsonValue("ChannelStateRequest")||!requestId(o["requestId"])||!uint64(o["sessionEpoch"]))return false;
    for(const auto key:{"projectId","nodeId","instanceId","configRevision"})if(!o[key].isString()||!identifier(o[key].toString()))return false;
    return true;
}
} // namespace PowerComm::ForwardWire
