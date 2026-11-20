#include "powercommscada/alarm/ObservationMonoEvidence.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
namespace powercommscada::alarm {
namespace R=PowerComm::ForwardWire::Recovery;
namespace W=PowerComm::ForwardWire;
namespace {
bool sha(const QJsonValue &v){const auto b=v.toString().toLatin1();return v.isString()&&b.size()==64&&QByteArray::fromHex(b).toHex()==b;}
bool origin(const QJsonValue &v,quint64 seq,quint64 mono){if(!v.isObject())return false;const auto o=v.toObject();return R::keys(o,{"sequence","monotonicNanos"})&&W::uint64(o["sequence"])&&W::uint64(o["monotonicNanos"],false)&&o["sequence"].toString().toULongLong()<=seq&&o["monotonicNanos"].toString().toULongLong()<=mono;}
bool evidence(const QJsonObject &e,const realtime::PointPartitionIdentity &id,quint64 sequence){
    const bool covered=e["schemaVersion"]==QJsonValue(2);auto base=e;if(covered){if(!sha(base.take("catalogSha256")))return false;}
    if(!R::keys(base,{"schemaVersion","streamId","captureId","monotonicEpoch","rawSequence","monotonicNanos","recordSha256","recordKind","continuous","validity","condition","lastObservation","continuityOrigin","pending","lastFence","operands","channel","completedOrigin"})
        ||(e["schemaVersion"]!=QJsonValue(1)&&!covered)||e["streamId"]!=QJsonValue(id.streamId)||e["captureId"]!=QJsonValue(id.instanceId)||!W::identifier(e["monotonicEpoch"].toString())
        ||e["rawSequence"]!=QJsonValue(QString::number(sequence))||!W::uint64(e["monotonicNanos"],false)||!sha(e["recordSha256"])||!e["continuous"].isBool()
        ||!QSet<QString>{"observation","clockFence","sourceValidity"}.contains(e["recordKind"].toString())||!QSet<QString>{"valid","invalid","unknown"}.contains(e["validity"].toString())
        ||!QSet<QString>{"normal","abnormal","indeterminate"}.contains(e["condition"].toString())||!e["operands"].isArray()||e["operands"].toArray().size()>8)return false;
    const auto mono=e["monotonicNanos"].toString().toULongLong();if(!origin(e["continuityOrigin"],sequence,mono)||(!e["lastObservation"].isNull()&&!origin(e["lastObservation"],sequence,mono)))return false;
    if(!e["completedOrigin"].isNull()&&!origin(e["completedOrigin"],sequence,mono))return false;
    if(!e["pending"].isNull()){auto p=e["pending"].toObject();if(!p["target"].isBool())return false;p.remove("target");if(!origin(p,sequence,mono))return false;}
    if(!e["lastFence"].isNull()){auto f=e["lastFence"].toObject();if(!sha(f.take("sha256"))||!origin(f,sequence,mono))return false;}
    QSet<QString> operands;for(const auto &v:e["operands"].toArray()){const auto o=v.toObject();if(!v.isObject()||!R::keys(o,{"ruleId","ruleFingerprint","checkpointBase64"})||!W::identifier(o["ruleId"].toString())||operands.contains(o["ruleId"].toString())||!sha(o["ruleFingerprint"])||!o["checkpointBase64"].isString())return false;const auto b=o["checkpointBase64"].toString().toLatin1();if(b.size()>64*1024||QByteArray::fromBase64(b,QByteArray::AbortOnBase64DecodingErrors).toBase64()!=b)return false;operands.insert(o["ruleId"].toString());}
    return e["channel"].isNull()||W::channel(e["channel"]);
}
}
bool validateObservationMonoEvidence(const AlarmRule &rule,const AlarmState &state){
    if(!observationMono(rule)||!validateAlarmRule(rule)||!state.observationEvidence||state.calculationEvidence||state.connection||state.composite||state.pendingSince
        ||!evidence(*state.observationEvidence,state.identity,state.lastSequence))return false;
    const auto &e=*state.observationEvidence;const auto p=e["pending"].toObject();
    if(connectionAlarm(rule)?state.lastPoint.has_value():!state.lastPoint&&!(e["schemaVersion"]==QJsonValue(2)&&state.indeterminate&&!state.pendingActive&&e["lastObservation"].isNull()&&e["validity"]==QJsonValue("unknown")&&e["condition"]==QJsonValue("indeterminate")))return false;
    if(state.lastPoint&&(state.lastPoint->pointId!=rule.pointId||state.lastPoint->bindingId!=rule.bindingId||state.lastPoint->channelId!=rule.channelId))return false;
    if(state.pendingActive.has_value()!=!e["pending"].isNull()||(state.pendingActive&&(*state.pendingActive!=p["target"].toBool()||*state.pendingActive==state.active)))return false;
    if(!state.synchronized)return state.indeterminate&&!state.pendingActive;
    if(state.indeterminate)return !state.pendingActive;
    if(!e["continuous"].toBool()||e["validity"]!=QJsonValue("valid")||e["condition"]==QJsonValue("indeterminate"))return false;
    const bool desired=e["condition"]==QJsonValue("abnormal");return state.pendingActive?*state.pendingActive==desired:state.active==desired;
}
bool validateObservationMonoTransition(const AlarmRule &rule,const AlarmTransition &t){
    if(!observationMono(rule)||!validateAlarmRule(rule)||!t.observationEvidence||t.calculationEvidence||t.connection||t.composite||!evidence(*t.observationEvidence,t.identity,t.sequence)
        ||!W::identifier(t.transitionId)||!W::identifier(t.occurrenceId)||!W::identifier(t.inputId)||t.projectId!=rule.projectId||t.ruleId!=rule.ruleId||t.ruleVersion!=rule.ruleVersion||t.configRevision!=rule.configRevision||t.pointId!=rule.pointId
        ||t.identity.projectId!=rule.projectId||t.identity.nodeId!=rule.nodeId||t.identity.configRevision!=rule.configRevision||t.processedTime.nanos>=1000000000)return false;
    if(!connectionAlarm(rule)&&!(t.kind==AlarmTransitionKind::Acknowledged&&t.point.pointId.isEmpty()&&t.observationEvidence->value("schemaVersion")==QJsonValue(2)&&t.observationEvidence->value("validity")==QJsonValue("unknown")&&t.observationEvidence->value("condition")==QJsonValue("indeterminate")&&t.observationEvidence->value("lastObservation").isNull())&&(t.point.pointId!=rule.pointId||t.point.bindingId!=rule.bindingId||t.point.channelId!=rule.channelId))return false;
    if(t.kind==AlarmTransitionKind::Acknowledged)return W::identifier(t.operatorId);
    const auto &e=*t.observationEvidence;if(!t.operatorId.isEmpty()||!e["continuous"].toBool()||e["validity"]!=QJsonValue("valid")||e["condition"]!=QJsonValue(t.kind==AlarmTransitionKind::Activated?"abnormal":"normal"))return false;
    const auto delay=t.kind==AlarmTransitionKind::Activated?rule.activationDelayMillis:rule.recoveryDelayMillis;
    if(delay){if(e["completedOrigin"].isNull())return false;const auto origin=e["completedOrigin"].toObject()["monotonicNanos"].toString().toULongLong();if(e["monotonicNanos"].toString().toULongLong()-origin<delay*1000000ULL)return false;}
    return true;
}
}
