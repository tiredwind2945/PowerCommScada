#include "powercommscada/alarm/AlarmCompositeEvidence.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/AlarmRuntimeRecord.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
namespace powercommscada::alarm {
namespace {
bool stateOf(const AlarmCompositeOperand &operand,AlarmState *state){
    return ordinaryCompositeSource(operand.rule) && validateAlarmRule(operand.rule)
        && AlarmStateMachine::decodeCheckpoint(operand.rule,operand.checkpoint,state);
}
bool sameIdentity(const realtime::PointPartitionIdentity &a,const realtime::PointPartitionIdentity &b){
    return a.projectId==b.projectId&&a.nodeId==b.nodeId&&a.instanceId==b.instanceId&&a.configRevision==b.configRevision&&a.streamId==b.streamId;
}
}
QJsonObject encodeAlarmCompositeEvidence(const AlarmCompositeEvidence &e){
    if(e.operands.size()<2||e.operands.size()>8)return {};
    QJsonArray inputs;QSet<QString> ids;
    for(const auto &operand:e.operands){
        AlarmState state;if(!stateOf(operand,&state)||ids.contains(operand.rule.ruleId))return {};
        ids.insert(operand.rule.ruleId);
        inputs.append(QJsonObject{{"rule",QJsonDocument::fromJson(encodeAlarmRule(operand.rule)).object()},
            {"checkpointBase64",QString::fromLatin1(operand.checkpoint.toBase64())}});
    }
    if(!ids.contains(e.triggerRuleId))return {};
    QJsonObject object{{"schemaVersion",1},{"triggerRuleId",e.triggerRuleId},{"inputs",inputs}};
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size()<=MaximumAlarmCompositeEvidenceBytes?object:QJsonObject{};
}
bool decodeAlarmCompositeEvidence(const QJsonValue &value,AlarmCompositeEvidence *out){
    const auto object=value.toObject();
    if(!out||!value.isObject()||object.size()!=3||object["schemaVersion"]!=1||!object["triggerRuleId"].isString()
        ||!object["inputs"].isArray()||object["inputs"].toArray().size()<2||object["inputs"].toArray().size()>8
        ||QJsonDocument(object).toJson(QJsonDocument::Compact).size()>MaximumAlarmCompositeEvidenceBytes)return false;
    AlarmCompositeEvidence e;e.triggerRuleId=object["triggerRuleId"].toString();
    for(const auto &entry:object["inputs"].toArray()){
        const auto input=entry.toObject();AlarmCompositeOperand operand;
        if(!entry.isObject()||input.size()!=2||!input["rule"].isObject()||!input["checkpointBase64"].isString()
            ||!decodeAlarmRule(QJsonDocument(input["rule"].toObject()).toJson(QJsonDocument::Compact),&operand.rule)
            ||!ordinaryCompositeSource(operand.rule))return false;
        const auto encoded=input["checkpointBase64"].toString().toLatin1();
        operand.checkpoint=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
        if(operand.checkpoint.toBase64()!=encoded)return false;e.operands.append(std::move(operand));
    }
    if(encodeAlarmCompositeEvidence(e)!=object)return false;*out=std::move(e);return true;
}
QJsonObject publicAlarmCompositeEvidence(const AlarmCompositeEvidence &e){
    if(encodeAlarmCompositeEvidence(e).isEmpty())return {};
    QJsonArray inputs;for(const auto &operand:e.operands){AlarmState state;if(!stateOf(operand,&state))return {};
        inputs.append(encodeAlarmStateJson({operand.rule,state,operand.checkpoint}));}
    return {{"schemaVersion",1},{"triggerRuleId",e.triggerRuleId},{"inputs",inputs}};
}
AlarmCondition evaluateAlarmCompositeEvidence(const AlarmRule &rule,const AlarmCompositeEvidence &e,
    const realtime::PointPartitionIdentity &identity,quint64 sequence,realtime::PointState *anchor,realtime::UtcInstant *received){
    if(!validateAlarmRule(rule)||rule.kind!=AlarmConditionKind::CrossPoint||e.operands.size()!=rule.inputs.size()
        ||identity.projectId!=rule.projectId||identity.nodeId!=rule.nodeId||identity.configRevision!=rule.configRevision
        ||encodeAlarmCompositeEvidence(e).isEmpty())return AlarmCondition::Invalid;
    bool combined=rule.combination==AlarmCombination::All,unknown=false,trigger=false;quint64 maximum=0;
    for(qsizetype i=0;i<e.operands.size();++i){
        const auto &operand=e.operands[i];const auto &source=operand.rule;const auto &ref=rule.inputs[i];AlarmState state;
        if(!stateOf(operand,&state)||!state.lastPoint||source.projectId!=rule.projectId||source.configRevision!=rule.configRevision
            ||source.nodeId!=rule.nodeId||source.ruleId!=ref.ruleId||source.pointId!=ref.pointId||source.bindingId!=ref.bindingId
            ||source.channelId!=ref.channelId||!sameIdentity(state.identity,identity)||state.lastSequence>sequence)return AlarmCondition::Invalid;
        maximum=qMax(maximum,state.lastSequence);
        if(i==0&&anchor)*anchor=*state.lastPoint;
        if(source.ruleId==e.triggerRuleId){trigger=true;if(received)*received=state.lastPoint->receivedTime;}
        const auto &q=state.lastPoint->quality;
        unknown=unknown||!state.synchronized||state.indeterminate||state.pendingActive.has_value()
            ||q.validity!=realtime::Validity::Good||q.freshness!=realtime::Freshness::Fresh||q.test||q.substituted;
        if(rule.combination==AlarmCombination::All)combined=combined&&state.active;else combined=combined||state.active;
    }
    if(!trigger||maximum!=sequence)return AlarmCondition::Invalid;
    return unknown?AlarmCondition::Indeterminate:combined?AlarmCondition::Abnormal:AlarmCondition::Normal;
}
} // namespace powercommscada::alarm
