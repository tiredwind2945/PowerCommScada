#pragma once
#include <powercomm/forwardwire/ChannelState.h>
#include <QCryptographicHash>
namespace PowerComm::ForwardWire::ProtocolEvents {
inline constexpr int MaximumEvents=16,MaximumBatchBytes=48*1024,MaximumEventBytes=2048;
inline constexpr auto Capability="protocolEventsV1";
inline QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
inline QString digest(const QJsonObject &o){return QString::fromLatin1(QCryptographicHash::hash(bytes(o),QCryptographicHash::Sha256).toHex());}
inline QString uuid(){return QUuid::createUuid().toString(QUuid::WithoutBraces);}
inline QString association(QStringView source,QStringView channel,QStringView generation){
    const auto hash=QCryptographicHash::hash(source.toString().toUtf8()+'\0'+channel.toString().toUtf8()+'\0'+generation.toString().toUtf8(),QCryptographicHash::Sha256);
    return QUuid::fromRfc4122(hash.first(16)).toString(QUuid::WithoutBraces);
}
inline QString incident(const QJsonObject &o){
    const auto scope=QJsonDocument(QJsonArray{o["projectId"],o["nodeId"],o["configRevision"],o["channelId"]}).toJson(QJsonDocument::Compact);
    return association(o["sourceId"].toString(),QString::fromUtf8(scope),o["channelGeneration"].toString());
}
inline bool event(const QJsonObject &o){
    if(o.size()!=20||o["schemaVersion"]!=QJsonValue(1)||!requestId(o["eventId"])||!requestId(o["sourceId"])||!requestId(o["incidentId"])
        ||!uint64(o["sourceSequence"])||!uint64(o["channelGeneration"],false)||!uint64(o["lostRecords"],false)||!instant(o["occurredTime"]))return false;
    for(const auto key:{"projectId","nodeId","configRevision","channelId"})if(!o[key].isString()||!identifier(o[key].toString()))return false;
    if(o["incidentId"]!=QJsonValue(incident(o)))return false;
    if(!o["commandId"].isString()||(!o["commandId"].toString().isEmpty()&&!identifier(o["commandId"].toString())))return false;
    if(!o["requestId"].isString()||(!o["requestId"].toString().isEmpty()&&!requestId(o["requestId"])))return false;
    if(!QSet<QString>{"iec104","iec61850","modbus","udp","tls","other"}.contains(o["protocol"].toString())
        ||!QSet<QString>{"channel","initialization","session","subscription","request","diagnostic","transport","capture","gap"}.contains(o["kind"].toString())
        ||!QSet<QString>{"stopped","starting","connecting","initializing","running","disconnected","stopping","error","opened","closed","active","inactive","enabled","enabling","disabled","gi_in_progress","accepted","submitted","delayed","completed","failed","timed_out","cancelled","encrypted","admitted","capture_started","admission_gap"}.contains(o["phase"].toString())
        ||!QSet<QString>{"none","invalid_argument","invalid_project","duplicate_id","reference_not_found","address_conflict","type_mismatch","mapping_cycle","invalid_state","queue_full","timeout","cancelled","unsupported","protocol_failure","resource_failure","internal_error","other"}.contains(o["reasonCode"].toString())
        ||!QSet<QString>{"none","not_applied","may_have_applied","effect_observed"}.contains(o["effect"].toString())
        ||!QSet<QString>{"none","state_observed","read_value_returned","local_model_updated","protocol_submitted","protocol_confirmed","report_control_applied"}.contains(o["evidence"].toString()))return false;
    static const QHash<QString,QSet<QString>> phases{
        {"channel",{"stopped","starting","connecting","initializing","running","disconnected","stopping","error"}},
        {"initialization",{"submitted","completed","failed","cancelled"}},{"session",{"opened","closed","active","inactive"}},
        {"subscription",{"enabled","enabling","disabled","gi_in_progress","error"}},
        {"request",{"accepted","submitted","delayed","completed","failed","timed_out","cancelled"}},
        {"diagnostic",{"error"}},{"transport",{"connecting","encrypted","admitted","disconnected"}},
        {"capture",{"capture_started"}},{"gap",{"admission_gap"}}};
    if(!phases.value(o["kind"].toString()).contains(o["phase"].toString()))return false;
    const auto seconds=o["occurredTime"].toObject()["seconds"].toString().toLongLong();
    if(seconds< -30610224000LL||seconds>253402300799LL)return false;
    const bool gap=o["kind"]==QJsonValue("gap");
    return (gap==(o["phase"]==QJsonValue("admission_gap")))&&(gap==(o["lostRecords"]!=QJsonValue("0")))&&bytes(o).size()<=MaximumEventBytes;
}
inline bool batch(const QJsonObject &o){
    if(o.size()!=8||o["protocolVersion"]!=QJsonValue("1")||o["schemaVersion"]!=QJsonValue(1)||o["messageType"]!=QJsonValue("ProtocolEventBatch")
        ||!uint64(o["sessionEpoch"])||!identifier(o["instanceId"].toString())||!o["events"].isArray())return false;
    for(const auto key:{"projectId","nodeId"})if(!identifier(o[key].toString()))return false;
    const auto rows=o["events"].toArray();if(rows.isEmpty()||rows.size()>MaximumEvents)return false;
    QSet<QString> ids;QHash<QString,quint64> sequences;
    for(const auto &v:rows){const auto r=v.toObject();const auto source=r["sourceId"].toString(),id=r["eventId"].toString();const auto seq=r["sourceSequence"].toString().toULongLong();
        if(!v.isObject()||!event(r)||r["projectId"]!=o["projectId"]||r["nodeId"]!=o["nodeId"]||ids.contains(id)||seq<=sequences.value(source))return false;
        ids.insert(id);sequences[source]=seq;
    }
    return bytes(o).size()<=MaximumBatchBytes;
}
inline QJsonObject acknowledgement(const QJsonObject &b){
    auto o=b;o.remove("events");o["messageType"]="ProtocolEventAck";o["batchSha256"]=digest(b);o["status"]="committed";QJsonArray ids;
    for(const auto &v:b["events"].toArray())ids.append(v.toObject()["eventId"]);o["eventIds"]=ids;return o;
}
}
