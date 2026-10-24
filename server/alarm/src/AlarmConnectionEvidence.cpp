#include "powercommscada/alarm/AlarmConnectionEvidence.h"
#include <QRegularExpression>
#include <limits>
#include "powercomm/forwardwire/ChannelState.h"

namespace powercommscada::alarm {
using Reason = integration::forward_::ForwardSessionCloseReason;
bool currentChannelAlarmEvidence(const AlarmRule &rule,const QJsonObject &value,QStringView runtime,AlarmConnectionEvidence *out) {
    if(!out || rule.kind!=AlarmConditionKind::ChannelConnectionLost || value.size()!=6 || value["schemaVersion"]!=1
        || value["status"]!="current" || value["reason"]!="" || !value["validForMillis"].isDouble()
        || value["validForMillis"].toDouble()<1 || value["validForMillis"].toDouble()>6000
        || value["validForMillis"].toDouble()!=value["validForMillis"].toInt()
        || !value["evidence"].isObject() || !PowerComm::ForwardWire::instant(value["receivedTime"]))return false;
    AlarmConnectionEvidence e; e.channel=value["evidence"].toObject();e.runtimeId=runtime.toString();
    e.sessionEpoch=(*e.channel)["sessionEpoch"].toString().toULongLong();
    const auto state=(*e.channel)["channel"].toObject()["state"].toString();e.connected=state==u"running";
    e.reason=e.connected?Reason::None:state==u"disconnected"?Reason::TransportDisconnected:Reason::ConfigurationChanged;
    const auto time=value["receivedTime"].toObject();e.observedTime={time["seconds"].toString().toLongLong(),quint32(time["nanos"].toInt())};
    if(!alarmConnectionMatches(rule,e))return false;*out=std::move(e);return true;
}
quint64 alarmConnectionSequence(const AlarmConnectionEvidence &e) { return e.channel ? (*e.channel)["sequence"].toString().toULongLong() : e.sessionEpoch; }
QString alarmConnectionStream(const AlarmConnectionEvidence &e) { return e.channel ? QStringLiteral("channel-connection") : QStringLiteral("node-connection"); }
bool alarmConnectionMatches(const AlarmRule &r,const AlarmConnectionEvidence &e) {
    if(!validateAlarmConnectionEvidence(e) || !connectionAlarm(r))return false;
    if(r.kind==AlarmConditionKind::NodeConnectionLost)return !e.channel;
    return e.channel && (*e.channel)["projectId"]==r.projectId && (*e.channel)["nodeId"]==r.nodeId
        && (*e.channel)["configRevision"]==r.configRevision && (*e.channel)["channel"].toObject()["channelId"]==r.channelId;
}
bool validateAlarmConnectionEvidence(const AlarmConnectionEvidence &e) {
    static const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    if(e.channel){
        const auto &c=*e.channel;const auto state=c["channel"].toObject()["state"].toString();
        if(!PowerComm::ForwardWire::validChannelEvidence(c) || c["sessionEpoch"].toString()!=QString::number(e.sessionEpoch)
            || alarmConnectionSequence(e)==std::numeric_limits<quint64>::max()
            || (state==u"running" ? !e.connected || e.reason!=Reason::None
                : e.connected || e.reason!=(state==u"disconnected"?Reason::TransportDisconnected:Reason::ConfigurationChanged)))return false;
    }
    return id.match(e.runtimeId).hasMatch() && e.sessionEpoch && e.sessionEpoch < std::numeric_limits<quint64>::max()
        && e.observedTime.nanos < 1000000000
        && (e.connected ? e.reason == Reason::None : !integration::forward_::forwardSessionCloseReasonName(e.reason).isEmpty());
}
bool abnormalConnection(const AlarmConnectionEvidence &e) {
    return validateAlarmConnectionEvidence(e) && !e.connected
        && (e.reason == Reason::TransportDisconnected || e.reason == Reason::SessionTimeout || e.reason == Reason::ProtocolRejected);
}
QJsonObject encodeAlarmConnectionEvidence(const AlarmConnectionEvidence &e) {
    if (!validateAlarmConnectionEvidence(e)) return {};
    QJsonObject out{{"schemaVersion",e.channel?2:1},{"runtimeId",e.runtimeId},{"sessionEpoch",QString::number(e.sessionEpoch)},
        {"connected",e.connected},{"observedTime",QJsonObject{{"seconds",QString::number(e.observedTime.seconds)},{"nanos",int(e.observedTime.nanos)}}},
        {"disconnectReason",integration::forward_::forwardSessionCloseReasonName(e.reason)}};
    if(e.channel)out["channel"]=*e.channel;return out;
}
bool decodeAlarmConnectionEvidence(const QJsonValue &value, AlarmConnectionEvidence *out) {
    if (!out || !value.isObject()) return false;
    const auto o=value.toObject(); const auto t=o["observedTime"].toObject();
    if ((o.size()!=(o["schemaVersion"]==2?7:6)) || (o["schemaVersion"]!=1 && o["schemaVersion"]!=2) || !o["runtimeId"].isString() || !o["connected"].isBool()
        || !o["sessionEpoch"].isString() || !o["disconnectReason"].isString() || t.size()!=2
        || !t["seconds"].isString() || !t["nanos"].isDouble()) return false;
    AlarmConnectionEvidence e; bool ok=false;
    e.runtimeId=o["runtimeId"].toString();e.connected=o["connected"].toBool();
    e.sessionEpoch=o["sessionEpoch"].toString().toULongLong(&ok);
    if (!ok || QString::number(e.sessionEpoch)!=o["sessionEpoch"].toString()) return false;
    e.observedTime.seconds=t["seconds"].toString().toLongLong(&ok);
    const auto nanos=t["nanos"].toDouble();
    if (!ok || QString::number(e.observedTime.seconds)!=t["seconds"].toString() || nanos<0 || nanos>=1000000000 || nanos!=quint32(nanos)) return false;
    e.observedTime.nanos=quint32(nanos);
    if (!e.connected) {
        bool found=false;
        for (auto reason : {Reason::TransportDisconnected,Reason::ProtocolRejected,Reason::SessionTimeout,Reason::CenterRevoked,
                Reason::ConfigurationChanged,Reason::SessionReplaced,Reason::ServiceStopped,Reason::CenterProcessingFailed})
            if (integration::forward_::forwardSessionCloseReasonName(reason)==o["disconnectReason"].toString()) {e.reason=reason;found=true;break;}
        if (!found) return false;
    } else if (o["disconnectReason"]!="") return false;
    if(o["schemaVersion"]==2){if(!o["channel"].isObject())return false;e.channel=o["channel"].toObject();}
    if (!validateAlarmConnectionEvidence(e) || encodeAlarmConnectionEvidence(e)!=o) return false;
    *out=std::move(e);return true;
}
}
