#include "powercommscada/alarm/ObservationMonoMachine.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/ObservationMonoEvidence.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <algorithm>
namespace powercommscada::alarm {
namespace R=PowerComm::ForwardWire::Recovery;
namespace {
template<class T> persistence::DbResult<T> fail(const char *reason){return persistence::DbResult<T>::failure({persistence::DbErrorCode::InvalidData,QStringLiteral("原始观测的单调时钟、来源或规则闭包证明不完整"),QString::fromLatin1(reason),false});}
quint64 number(const QJsonObject &o,const char *key){return o[QLatin1StringView(key)].toString().toULongLong();}
QJsonObject origin(quint64 seq,quint64 mono){return {{"sequence",QString::number(seq)},{"monotonicNanos",QString::number(mono)}};}
QString stable(const AlarmRule &r,const QJsonObject &record,const char *kind,QString occurrence={}){return QString::fromLatin1(QCryptographicHash::hash(alarmRuleFingerprint(r)+R::encode(record)+kind+occurrence.toUtf8(),QCryptographicHash::Sha256).toHex());}
QJsonObject channel(const ObservationMonoCheckpoint &c,QStringView id){for(const auto &v:c.lastFence["fence"].toObject()["channels"].toArray())if(v.toObject()["channelId"]==QJsonValue(id.toString()))return v.toObject();return {};}
QJsonObject source(const ObservationMonoCheckpoint &c,QStringView id){for(const auto &v:c.lastFence["fence"].toObject()["sources"].toArray())if(v.toObject()["pointId"]==QJsonValue(id.toString()))return v.toObject();return {};}
struct Evaluation { AlarmState state;std::optional<AlarmTransition> transition;bool valid=false; };
Evaluation evaluate(const AlarmRule &rule,const AlarmRuntimeRecord *previous,const ObservationMonoCheckpoint &c,
    const QMap<QString,AlarmRuntimeRecord> &operands,const QJsonObject &record,realtime::UtcInstant processed,bool boundary){
    Evaluation out;auto &s=out.state;if(previous)s=previous->state;
    if(s.rowVersion>=std::numeric_limits<quint64>::max()-1)return out;++s.rowVersion;s.synchronized=true;s.lastSequence=number(record,"sequence");s.identity={c.context["projectId"].toString(),c.context["nodeId"].toString(),c.context["captureId"].toString(),c.context["configRevision"].toString(),c.streamId};s.connection.reset();s.composite.reset();s.calculationEvidence.reset();
    const auto seq=s.lastSequence,mono=number(record,"monotonicNanos");const auto nowOrigin=origin(seq,mono);QJsonObject e;
    if(previous&&previous->state.observationEvidence)e=*previous->state.observationEvidence;
    if(boundary||e.isEmpty()||!previous->state.synchronized||previous->state.indeterminate)e["continuityOrigin"]=nowOrigin;
    e["schemaVersion"]=c.coverageCatalog.isEmpty()?1:2;if(!c.coverageCatalog.isEmpty())e["catalogSha256"]=QString::fromLatin1(c.catalogDigest.toHex());e["streamId"]=c.streamId;e["captureId"]=c.context["captureId"];e["monotonicEpoch"]=c.context["monotonicEpoch"];e["rawSequence"]=QString::number(seq);e["monotonicNanos"]=QString::number(mono);e["recordSha256"]=QString::fromLatin1(R::digest(record));e["recordKind"]=record["kind"];e["continuous"]=true;e["completedOrigin"]=QJsonValue::Null;e["operands"]=QJsonArray{};e["channel"]=QJsonValue::Null;
    e["lastFence"]=QJsonObject{{"sequence",c.lastFence["sequence"]},{"monotonicNanos",c.lastFence["monotonicNanos"]},{"sha256",QString::fromLatin1(R::digest(c.lastFence))}};
    AlarmCondition condition=AlarmCondition::Indeterminate;bool sourceValid=false;QJsonObject timerOrigin;
    if(rule.kind==AlarmConditionKind::NodeConnectionLost){s.lastPoint.reset();e["lastObservation"]=QJsonValue::Null;}
    else if(rule.kind==AlarmConditionKind::ChannelConnectionLost){s.lastPoint.reset();e["lastObservation"]=QJsonValue::Null;const auto proof=channel(c,rule.channelId);e["channel"]=proof.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(proof);const auto state=proof["state"].toString();
        if(c.lastFence["fence"].toObject()["nodeState"]==QJsonValue("running")){if(state==u"running"){condition=AlarmCondition::Normal;sourceValid=true;}else if(state==u"disconnected"||state==u"error"||state==u"stopped"){condition=AlarmCondition::Abnormal;sourceValid=true;}}
    }else if(!c.coverageCatalog.isEmpty()&&!c.points.contains(rule.pointId)&&rule.kind!=AlarmConditionKind::CrossPoint){
        s.lastPoint.reset();e["lastObservation"]=QJsonValue::Null;
    }else{
        realtime::PointState point;const bool observed=observationMonoPoint(c.points.value(rule.pointId),c.context,c.streamId,&point);
        if(!observed&&(c.coverageCatalog.isEmpty()||rule.kind!=AlarmConditionKind::CrossPoint))return out;
        if(observed)s.lastPoint=point;else s.lastPoint.reset();
        const auto o=c.origins.value(rule.pointId);e["lastObservation"]=o.sequence?QJsonValue(origin(o.sequence,o.monotonicNanos)):QJsonValue(QJsonValue::Null);
        if(rule.kind==AlarmConditionKind::CrossPoint){QJsonArray proofs;bool all=true,any=false;sourceValid=observed;
            for(const auto &ref:rule.inputs){const auto found=operands.constFind(ref.ruleId);if(found==operands.cend()||found->rule.pointId!=ref.pointId||found->rule.bindingId!=ref.bindingId||found->rule.channelId!=ref.channelId||!observationMono(found->rule))return out;
                proofs.append(QJsonObject{{"ruleId",ref.ruleId},{"ruleFingerprint",QString::fromLatin1(alarmRuleFingerprint(found->rule))},{"checkpointBase64",QString::fromLatin1(observationMonoConditionCheckpoint(*found).toBase64())}});
                if(!found->state.synchronized||found->state.indeterminate)sourceValid=false;all=all&&found->state.active;any=any||found->state.active;}
            e["operands"]=proofs;if(sourceValid)condition=(rule.combination==AlarmCombination::All?all:any)?AlarmCondition::Abnormal:AlarmCondition::Normal;
        }else{
            const auto proof=source(c,rule.pointId),ch=channel(c,rule.channelId);e["channel"]=ch.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(ch);
            const bool actual=record["kind"]==QJsonValue("observation")&&record["point"].toObject()["pointId"]==QJsonValue(rule.pointId);
            const bool exact=number(proof,"lastRawSequence")==o.sequence&&number(proof,"lastStoreSequence")==o.storeSequence&&number(proof,"lastMonotonicNanos")==o.monotonicNanos&&proof["sourceGeneration"]==QJsonValue(QString::number(point.sourceGeneration));
            const bool baseline=!o.sequence&&proof["validity"]==QJsonValue("baseline")&&proof["sourceGeneration"]==QJsonValue(QString::number(point.sourceGeneration));
            sourceValid=(o.sequence||baseline)&&c.lastFence["fence"].toObject()["nodeState"]==QJsonValue("running")&&ch["state"]==QJsonValue("running")&&proof["bindingId"]==QJsonValue(rule.bindingId)&&proof["channelId"]==QJsonValue(rule.channelId)&&(actual||baseline||(exact&&proof["validity"]==QJsonValue("valid"))||(o.sequence>number(c.lastFence,"sequence")&&proof["sourceGeneration"]==QJsonValue(QString::number(point.sourceGeneration))));
            if(sourceValid){condition=evaluateAlarmCondition(rule,point,s.active);if(rule.kind==AlarmConditionKind::HeartbeatTimeout&&condition==AlarmCondition::Normal){auto begin=e["continuityOrigin"].toObject();if(o.monotonicNanos>=number(begin,"monotonicNanos"))begin=origin(o.sequence,o.monotonicNanos);timerOrigin=begin;condition=mono-number(begin,"monotonicNanos")>=rule.activationDelayMillis*1000000ULL?AlarmCondition::Abnormal:AlarmCondition::Normal;}}
        }
    }
    if(previous){
        const auto oldChannel=previous->state.observationEvidence?previous->state.observationEvidence->value("channel").toObject():QJsonObject{};
        const auto newChannel=e["channel"].toObject();
        const bool changedSource=previous->state.lastPoint&&s.lastPoint&&previous->state.lastPoint->sourceGeneration!=s.lastPoint->sourceGeneration;
        const bool changedChannel=!oldChannel.isEmpty()&&!newChannel.isEmpty()&&oldChannel["generation"]!=newChannel["generation"];
        if(changedSource||changedChannel){if(!c.coverageCatalog.isEmpty()&&sourceValid)boundary=true;s.pendingActive.reset();e["pending"]=QJsonValue::Null;e["continuityOrigin"]=nowOrigin;if(rule.kind==AlarmConditionKind::HeartbeatTimeout&&sourceValid){timerOrigin=nowOrigin;condition=AlarmCondition::Normal;}}
    }
    if(!c.coverageCatalog.isEmpty()&&previous&&previous->state.observationEvidence
        &&previous->state.observationEvidence->value("validity")!=QJsonValue("valid")&&sourceValid)boundary=true;
    if(condition==AlarmCondition::Invalid)return out;
    e["validity"]=sourceValid?"valid":"unknown";e["condition"]=condition==AlarmCondition::Normal?"normal":condition==AlarmCondition::Abnormal?"abnormal":"indeterminate";
    s.pendingSince.reset();
    if(!sourceValid||condition==AlarmCondition::Indeterminate){s.indeterminate=true;s.pendingActive.reset();e["pending"]=QJsonValue::Null;e["continuityOrigin"]=nowOrigin;}
    else{
        s.indeterminate=false;const bool desired=condition==AlarmCondition::Abnormal;
        if(boundary){s.active=desired;s.pendingActive.reset();e["pending"]=QJsonValue::Null;if(s.active&&(s.occurrenceId.isEmpty()||(previous&&!previous->state.active))){s.occurrenceId=stable(rule,record,"baseline");s.acknowledged=false;s.acknowledgedBy.clear();s.acknowledgementId.clear();s.acknowledgedTime.reset();}}
        else if(desired==s.active){s.pendingActive.reset();e["pending"]=QJsonValue::Null;}
        else{
            const auto delay=rule.kind==AlarmConditionKind::HeartbeatTimeout&&desired?0:(desired?rule.activationDelayMillis:rule.recoveryDelayMillis);auto pending=e["pending"].toObject();
            if(!s.pendingActive||*s.pendingActive!=desired||!previous||previous->state.indeterminate||pending.isEmpty()){pending=nowOrigin;pending["target"]=desired;}
            s.pendingActive=desired;e["pending"]=pending;
            if(mono-number(pending,"monotonicNanos")>=delay*1000000ULL){
                auto completed=pending;completed.remove("target");if(rule.kind==AlarmConditionKind::HeartbeatTimeout&&desired)completed=timerOrigin;e["completedOrigin"]=completed;
                s.active=desired;s.pendingActive.reset();e["pending"]=QJsonValue::Null;
                if(desired){s.occurrenceId=stable(rule,record,"occurrence");s.acknowledged=false;s.acknowledgedBy.clear();s.acknowledgementId.clear();s.acknowledgedTime.reset();}
                AlarmTransition t;t.transitionId=stable(rule,record,desired?"activated":"recovered",s.occurrenceId);t.occurrenceId=s.occurrenceId;t.projectId=rule.projectId;t.ruleId=rule.ruleId;t.ruleVersion=rule.ruleVersion;t.configRevision=rule.configRevision;t.pointId=rule.pointId;t.kind=desired?AlarmTransitionKind::Activated:AlarmTransitionKind::Recovered;t.inputId=QString::fromLatin1(R::digest(record));t.sequence=seq;t.identity=s.identity;if(s.lastPoint)t.point=*s.lastPoint;const auto at=record["kind"]==QJsonValue("observation")?record["point"].toObject()["receivedTime"].toObject():record["fence"].toObject()["observedTime"].toObject();t.processedTime={at["seconds"].toString().toLongLong(),quint32(at["nanos"].toInt())};t.observationEvidence=e;out.transition=std::move(t);
            }
        }
    }
    s.observationEvidence=std::move(e);out.valid=validateObservationMonoEvidence(rule,s);if(out.transition&&!validateObservationMonoTransition(rule,*out.transition))out.valid=false;return out;
}
}
AlarmRuntimeRecord ObservationMonoMachine::materialize(const AlarmRule &rule,AlarmState state){AlarmStateMachine machine(rule);machine.m_state=std::move(state);return {rule,machine.state(),machine.checkpoint()};}
persistence::DbResult<ObservationMonoCheckpoint> ObservationMonoMachine::seed(const QVector<AlarmRule> &rules,const QJsonObject &fence,const realtime::PointPartitionSnapshot &snapshot,const QJsonArray &originals,const QVector<AlarmRuntimeRecord> &current,QString baselineBoundaryId){
    using Out=persistence::DbResult<ObservationMonoCheckpoint>;if(!PowerComm::ForwardWire::identifier(baselineBoundaryId)||!R::record(fence)||fence["schemaVersion"]!=QJsonValue(2)||(fence["kind"]!=QJsonValue("clockFence")&&fence["kind"]!=QJsonValue("sourceValidity"))||rules.isEmpty()||rules.size()>MaximumConfiguredAlarmRules||snapshot.availability!=realtime::PartitionAvailability::Current)return fail<ObservationMonoCheckpoint>("MONO_BASELINE_INVALID");
    ObservationMonoCheckpoint c;c.baselineBoundaryId=std::move(baselineBoundaryId);c.streamId=fence["streamId"].toString();c.context=fence["context"].toObject();c.nextSequence=number(fence,"sequence")+1;c.rowVersion=1;c.lastStoreSequence=number(fence,"storeSequence");c.lastMonotonicNanos=number(fence,"monotonicNanos");c.lastFence=fence;
    if(snapshot.identity.projectId!=c.context["projectId"].toString()||snapshot.identity.nodeId!=c.context["nodeId"].toString()||snapshot.identity.configRevision!=c.context["configRevision"].toString())return fail<ObservationMonoCheckpoint>("MONO_BASELINE_CONTEXT");
    if(snapshot.coverage){
        realtime::PointPartitionStore validated;if(!validated.installSnapshot(snapshot))return fail<ObservationMonoCheckpoint>("MONO_COVERAGE_SNAPSHOT_INVALID");
        if(snapshot.coverage->entries.isEmpty()||snapshot.coverage->entries.size()>128)return fail<ObservationMonoCheckpoint>("MONO_COVERAGE_CAPACITY");
        for(const auto &entry:snapshot.coverage->entries)c.coverageCatalog.append(entry.binding);
        c.catalogDigest=snapshot.coverage->catalogDigest;
        if(PowerComm::ForwardWire::pointCoverageCatalogDigest(snapshot.identity.projectId,snapshot.identity.configRevision,snapshot.identity.nodeId,c.coverageCatalog)!=c.catalogDigest)return fail<ObservationMonoCheckpoint>("MONO_COVERAGE_CATALOG_INVALID");
    }
    QMap<quint64,QJsonObject> rows;for(const auto &v:originals){const auto r=v.toObject();if(!R::record(r)||r["schemaVersion"]!=QJsonValue(2)||r["kind"]!=QJsonValue("observation")||r["context"]!=QJsonValue(c.context)||r["streamId"]!=QJsonValue(c.streamId)||number(r,"sequence")>=c.nextSequence||rows.contains(number(r,"sequence")))return fail<ObservationMonoCheckpoint>("MONO_BASELINE_SOURCE_INVALID");rows.insert(number(r,"sequence"),r);}
    for(const auto &v:fence["fence"].toObject()["sources"].toArray()){const auto source=v.toObject();const auto pointId=source["pointId"].toString();const auto p=snapshot.points.constFind(pointId);if(p==snapshot.points.cend()){
            const auto binding=std::find_if(c.coverageCatalog.cbegin(),c.coverageCatalog.cend(),[&](const auto &b){return b.pointId==pointId;});
            if(binding==c.coverageCatalog.cend()||source["bindingId"]!=QJsonValue(binding->bindingId)||source["channelId"]!=QJsonValue(binding->channelId)
                ||number(source,"sourceGeneration")||number(source,"lastRawSequence")||number(source,"lastStoreSequence")||number(source,"lastMonotonicNanos")
                ||source["validity"]==QJsonValue("valid")||source["validity"]==QJsonValue("baseline"))return fail<ObservationMonoCheckpoint>("MONO_BASELINE_POINT_MISSING");
            continue;
        }auto wire=observationMonoPointWire(*p);ObservationMonoPointOrigin o;
        const auto seq=number(source,"lastRawSequence");if(seq){const auto r=rows.value(seq);if(r.isEmpty()||r["point"].toObject()["pointId"]!=QJsonValue(pointId)||number(r,"storeSequence")!=number(source,"lastStoreSequence")||number(r,"monotonicNanos")!=number(source,"lastMonotonicNanos"))return fail<ObservationMonoCheckpoint>("MONO_BASELINE_ORIGIN_MISSING");auto normalized=r["point"].toObject();normalized["sequence"]="1";if(normalized!=wire)return fail<ObservationMonoCheckpoint>("MONO_BASELINE_POINT_CHANGED");wire=r["point"].toObject();o={seq,number(r,"storeSequence"),number(r,"monotonicNanos")};}
        c.points.insert(pointId,wire);c.origins.insert(pointId,o);
    }
    if(c.points.size()!=snapshot.points.size())return fail<ObservationMonoCheckpoint>("MONO_BASELINE_POINT_COVERAGE");
    QMap<QString,AlarmRuntimeRecord> states,old;for(const auto &r:current){if(!validateAlarmRuntimeRecord(r)||old.contains(r.rule.ruleId))return fail<ObservationMonoCheckpoint>("MONO_BASELINE_CURRENT_INVALID");old.insert(r.rule.ruleId,r);}
    QList<AlarmRuleRecord> catalog;for(const auto &r:rules){if(!observationMono(r))return fail<ObservationMonoCheckpoint>("MONO_POLICY_REQUIRED");catalog.append({r});}if(!validateAlarmRuleDependencies(catalog))return fail<ObservationMonoCheckpoint>("MONO_RULE_CLOSURE_INVALID");
    for(const bool combined:{false,true})for(const auto &rule:rules){if((rule.kind==AlarmConditionKind::CrossPoint)!=combined)continue;const auto prior=old.constFind(rule.ruleId);if(prior!=old.cend()&&alarmRuleFingerprint(prior->rule)!=alarmRuleFingerprint(rule))return fail<ObservationMonoCheckpoint>("MONO_BASELINE_RULE_CHANGED");auto e=evaluate(rule,prior==old.cend()?nullptr:&*prior,c,states,fence,{0,0},true);if(!e.valid)return fail<ObservationMonoCheckpoint>("MONO_BASELINE_STATE_INVALID");auto r=materialize(rule,std::move(e.state));if(!validateAlarmRuntimeRecord(r))return fail<ObservationMonoCheckpoint>("MONO_BASELINE_CODEC_INVALID");states.insert(rule.ruleId,std::move(r));}
    for(const auto &r:states)c.states.append(r);if(!validateObservationMonoCheckpoint(c))return fail<ObservationMonoCheckpoint>("MONO_BASELINE_CHECKPOINT_INVALID");return Out::success(std::move(c));
}
persistence::DbResult<ObservationMonoCheckpoint> ObservationMonoMachine::mergeConcurrent(const ObservationMonoCheckpoint &before,const QVector<AlarmRuntimeRecord> &current,bool advanceRows,bool allowStaleReadback){
 if(!validateObservationMonoCheckpoint(before)||current.size()!=before.states.size())return fail<ObservationMonoCheckpoint>("MONO_CONCURRENT_SET_CHANGED");
 QMap<QString,AlarmRuntimeRecord> actual,merged;for(const auto &r:current){if(!validateAlarmRuntimeRecord(r)||actual.contains(r.rule.ruleId))return fail<ObservationMonoCheckpoint>("MONO_CONCURRENT_STATE_INVALID");actual.insert(r.rule.ruleId,r);}
 for(const bool combined:{false,true})for(const auto &r:before.states){if((r.rule.kind==AlarmConditionKind::CrossPoint)!=combined)continue;const auto i=actual.constFind(r.rule.ruleId);if(i==actual.cend()||alarmRuleFingerprint(i->rule)!=alarmRuleFingerprint(r.rule)||i->state.rowVersion<r.state.rowVersion||i->state.rowVersion>=std::numeric_limits<quint64>::max()-1)return fail<ObservationMonoCheckpoint>("MONO_CONCURRENT_RULE_CHANGED");
  auto old=encodeAlarmStateJson(r)["state"].toObject(),now=encodeAlarmStateJson(*i)["state"].toObject();const bool stale=allowStaleReadback&&!i->state.synchronized&&i->state.indeterminate;
  if(stale){old["synchronized"]=false;old["indeterminate"]=true;old["pendingActive"]=QJsonValue::Null;old["pendingSince"]=QJsonValue::Null;auto e=old["observationEvidence"].toObject();e["continuous"]=false;e["validity"]="unknown";e["condition"]="indeterminate";e["pending"]=QJsonValue::Null;old["observationEvidence"]=e;}
  for(const auto key:{"rowVersion","acknowledged","acknowledgedBy","acknowledgementId","acknowledgedTime","shelving"}){old.remove(key);now.remove(key);}if(old!=now)return fail<ObservationMonoCheckpoint>("MONO_CONCURRENT_CONDITION_CHANGED");
  auto state=i->state;if(stale){state=r.state;state.rowVersion=i->state.rowVersion;state.acknowledged=i->state.acknowledged;state.acknowledgedBy=i->state.acknowledgedBy;state.acknowledgementId=i->state.acknowledgementId;state.acknowledgedTime=i->state.acknowledgedTime;state.shelving=i->state.shelving;}if(advanceRows)++state.rowVersion;
  if(combined){auto e=*state.observationEvidence;QJsonArray operands;for(const auto &ref:r.rule.inputs){const auto source=merged.constFind(ref.ruleId);if(source==merged.cend())return fail<ObservationMonoCheckpoint>("MONO_CONCURRENT_CLOSURE_CHANGED");operands.append(QJsonObject{{"ruleId",ref.ruleId},{"ruleFingerprint",QString::fromLatin1(alarmRuleFingerprint(source->rule))},{"checkpointBase64",QString::fromLatin1(observationMonoConditionCheckpoint(*source).toBase64())}});}e["operands"]=operands;state.observationEvidence=e;}
  auto next=materialize(r.rule,std::move(state));if(!validateAlarmRuntimeRecord(next))return fail<ObservationMonoCheckpoint>("MONO_CONCURRENT_CODEC_INVALID");merged.insert(r.rule.ruleId,std::move(next));
 }
 auto out=before;out.states.clear();for(const auto &r:merged)out.states.append(r);if(!validateObservationMonoCheckpoint(out))return fail<ObservationMonoCheckpoint>("MONO_CONCURRENT_PROOF_INVALID");return persistence::DbResult<ObservationMonoCheckpoint>::success(std::move(out));
}
persistence::DbResult<ObservationMonoCheckpoint> ObservationMonoMachine::staleInstallation(const ObservationMonoCheckpoint &reconstructed,const QVector<AlarmRuntimeRecord> &current){
 auto result=mergeConcurrent(reconstructed,current,true,true);if(!result)return result;auto c=result.takeValue();QMap<QString,AlarmRuntimeRecord> states;
 for(const bool combined:{false,true})for(const auto &r:c.states){if((r.rule.kind==AlarmConditionKind::CrossPoint)!=combined)continue;auto state=r.state;state.synchronized=false;state.indeterminate=true;staleObservationMonoEvidence(state);if(combined){auto e=*state.observationEvidence;QJsonArray operands;for(const auto &ref:r.rule.inputs){const auto source=states.constFind(ref.ruleId);if(source==states.cend())return fail<ObservationMonoCheckpoint>("MONO_INSTALL_CLOSURE_CHANGED");operands.append(QJsonObject{{"ruleId",ref.ruleId},{"ruleFingerprint",QString::fromLatin1(alarmRuleFingerprint(source->rule))},{"checkpointBase64",QString::fromLatin1(observationMonoConditionCheckpoint(*source).toBase64())}});}e["operands"]=operands;state.observationEvidence=e;}states.insert(r.rule.ruleId,materialize(r.rule,std::move(state)));}
 c.states.clear();for(const auto &r:states)c.states.append(r);if(!validateObservationMonoCheckpoint(c))return fail<ObservationMonoCheckpoint>("MONO_INSTALL_CHECKPOINT_INVALID");return persistence::DbResult<ObservationMonoCheckpoint>::success(std::move(c));
}
persistence::DbResult<ObservationMonoStep> ObservationMonoMachine::advance(const ObservationMonoCheckpoint &before,const QJsonObject &record,realtime::UtcInstant processed){
    using Out=persistence::DbResult<ObservationMonoStep>;if(!validateObservationMonoCheckpoint(before)||!R::record(record)||record["schemaVersion"]!=QJsonValue(2)||record["kind"]==QJsonValue("gap")||record["streamId"]!=QJsonValue(before.streamId)||record["context"]!=QJsonValue(before.context)||number(record,"sequence")!=before.nextSequence||processed.nanos>=1000000000)return fail<ObservationMonoStep>("MONO_INPUT_GAP_OR_CONTEXT");
    const auto mono=number(record,"monotonicNanos"),store=number(record,"storeSequence");if(mono<before.lastMonotonicNanos||mono-number(before.lastFence,"monotonicNanos")>1000000000ULL||store<before.lastStoreSequence||(record["kind"]==QJsonValue("observation")&&store==before.lastStoreSequence))return fail<ObservationMonoStep>("MONO_CLOCK_OR_STORE_DISCONTINUITY");
    ObservationMonoStep out;auto &c=out.checkpoint;c=before;c.nextSequence++;c.rowVersion++;c.lastStoreSequence=store;c.lastMonotonicNanos=mono;if(!c.nextSequence||!c.rowVersion)return fail<ObservationMonoStep>("MONO_SEQUENCE_EXHAUSTED");
    if(record["kind"]==QJsonValue("observation")){const auto p=record["point"].toObject();const auto id=p["pointId"].toString();const auto binding=std::find_if(c.coverageCatalog.cbegin(),c.coverageCatalog.cend(),[&](const auto &b){return b.pointId==id;});
        if(c.coverageCatalog.isEmpty()?(!c.points.contains(id)||c.points[id]["bindingId"]!=p["bindingId"]||c.points[id]["channelId"]!=p["channelId"]):
            (binding==c.coverageCatalog.cend()||p["bindingId"]!=QJsonValue(binding->bindingId)||p["channelId"]!=QJsonValue(binding->channelId)))return fail<ObservationMonoStep>("MONO_SOURCE_CATALOG_CHANGED");
        if(!c.coverageCatalog.isEmpty()&&(number(p,"sourceGeneration")<number(c.points.value(id),"sourceGeneration")||number(p,"sourceGeneration")<number(source(c,id),"sourceGeneration")))return fail<ObservationMonoStep>("MONO_SOURCE_GENERATION_OLD");
        c.points[id]=p;c.origins[id]={number(record,"sequence"),store,mono};}
    else{const auto f=record["fence"].toObject();if(number(f,"previousSequence")!=number(before.lastFence,"sequence")||number(f,"previousMonotonicNanos")!=number(before.lastFence,"monotonicNanos"))return fail<ObservationMonoStep>("MONO_FENCE_CHAIN_INVALID");
        QSet<QString> seen;for(const auto &v:f["sources"].toArray()){const auto s=v.toObject();const auto id=s["pointId"].toString();if(seen.contains(id))return fail<ObservationMonoStep>("MONO_FENCE_SOURCE_COVERAGE");seen.insert(id);
            if(!c.points.contains(id)){
                const auto binding=std::find_if(c.coverageCatalog.cbegin(),c.coverageCatalog.cend(),[&](const auto &b){return b.pointId==id;});
                if(binding==c.coverageCatalog.cend()||s["bindingId"]!=QJsonValue(binding->bindingId)||s["channelId"]!=QJsonValue(binding->channelId)||number(s,"sourceGeneration")||number(s,"lastRawSequence")||number(s,"lastStoreSequence")||number(s,"lastMonotonicNanos"))return fail<ObservationMonoStep>("MONO_FENCE_SOURCE_COVERAGE");
                continue;
            }
            const auto p=c.points[id];const auto o=c.origins[id];if(s["bindingId"]!=p["bindingId"]||s["channelId"]!=p["channelId"]||(number(s,"lastRawSequence")&&(number(s,"lastRawSequence")!=o.sequence||number(s,"lastStoreSequence")!=o.storeSequence||number(s,"lastMonotonicNanos")!=o.monotonicNanos||s["sourceGeneration"]!=p["sourceGeneration"])))return fail<ObservationMonoStep>("MONO_FENCE_SOURCE_POSITION_CHANGED");}
        if(seen.size()!=(c.coverageCatalog.isEmpty()?c.points.size():c.coverageCatalog.size()))return fail<ObservationMonoStep>("MONO_FENCE_SOURCE_COVERAGE");c.lastFence=record;}
    QMap<QString,AlarmRuntimeRecord> states,old;for(const auto &r:before.states)old.insert(r.rule.ruleId,r);
    for(const bool combined:{false,true})for(const auto &r:before.states){if((r.rule.kind==AlarmConditionKind::CrossPoint)!=combined)continue;auto e=evaluate(r.rule,&r,c,states,record,processed,false);if(!e.valid)return fail<ObservationMonoStep>("MONO_RULE_STEP_INVALID");auto next=materialize(r.rule,std::move(e.state));if(!validateAlarmRuntimeRecord(next))return fail<ObservationMonoStep>("MONO_STATE_CODEC_INVALID");if(e.transition)out.transitions.append({0,r.rule,*e.transition});states.insert(r.rule.ruleId,std::move(next));}
    c.states.clear();for(const auto &r:states)c.states.append(r);if(!validateObservationMonoCheckpoint(c))return fail<ObservationMonoStep>("MONO_CHECKPOINT_INVALID");return Out::success(std::move(out));
}
}
