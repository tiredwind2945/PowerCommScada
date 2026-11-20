#include "powercommscada/alarm/ObservationRecovery.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/ObservationMonoMachine.h"
#include "powercommscada/alarm/ObservationMonoEvidence.h"
#include "powercommscada/integration/forward/PointUpdateBatch.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QMap>
#include <limits>
namespace powercommscada::alarm {
namespace R=PowerComm::ForwardWire::Recovery;
namespace W=PowerComm::ForwardWire;
namespace {
using Result=persistence::DbResult<ObservationRecoveryReport>;
Result failed(){return Result::failure({persistence::DbErrorCode::InvalidData,QStringLiteral("观测隔离重建证据或预算无效"),QStringLiteral("OBSERVATION_RECOVERY_INVALID"),false});}
QByteArray pointBytes(const realtime::PointState &p){realtime::PointPartitionSnapshot s;s.identity={"comparison-project","comparison-node","comparison-instance","comparison-revision","comparison-stream"};s.snapshotId="comparison-snapshot";s.sessionEpoch=1;s.nextSequence=1;s.availability=realtime::PartitionAvailability::Stale;s.points.insert(p.pointId,p);s.sourceGenerations.insert(p.bindingId,p.sourceGeneration);QByteArray b;return realtime::PointPartitionCheckpointCodec::encode(s,&b)?b:QByteArray{};}
QByteArray encoded(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
}
bool validateObservationRecoveryEvidence(const ObservationRecoveryEvidence &e){
    const auto &b=e.mapping.boundary;const auto &a=e.anchor.anchor;const auto cursor=b["cursor"].toObject();
    if(!e.mapping.anchorOrdinal||!R::boundary(b)||!validateAlarmRecoveryAnchorRecord(e.anchor)||e.checkpoints.size()!=e.anchor.rules.size()
        ||e.mapping.anchorOrdinal!=e.anchor.ordinal||a.anchorId!=b["anchorId"].toString()||a.identity.projectId!=b["projectId"].toString()||a.identity.nodeId!=b["nodeId"].toString()
        ||a.identity.instanceId!=b["instanceId"].toString()||a.identity.configRevision!=b["configRevision"].toString()||a.identity.streamId!=b["pointStreamId"].toString()
        ||a.sessionEpoch!=b["sessionEpoch"].toString().toULongLong()||a.snapshotId!=b["snapshotId"].toString()||a.chunksSha256.toHex()!=b["snapshotChunksSha256"].toString().toLatin1()
        ||a.captureId!=cursor["context"].toObject()["captureId"].toString())return false;
    QMap<QString,QByteArray> expected;for(const auto &rule:e.anchor.rules)expected.insert(rule.ruleId,alarmRuleFingerprint(rule));
    for(const auto &c:e.checkpoints){const auto point=e.anchor.snapshot.points.constFind(c.runtime.rule.pointId);
        if(!validateAlarmRecoveryCheckpointRecord(c)||c.anchorOrdinal!=e.mapping.anchorOrdinal
            ||integration::forward_::AlarmRecoveryAnchorCodec::json(c.anchor)!=integration::forward_::AlarmRecoveryAnchorCodec::json(a)
            ||!alarmRecoveryCheckpointMatchesSnapshot(c,e.anchor.snapshot)
            ||!expected.contains(c.runtime.rule.ruleId)||expected.take(c.runtime.rule.ruleId)!=alarmRuleFingerprint(c.runtime.rule))return false;}
    if(!expected.isEmpty())return false;
    if(a.observationCursor&&*a.observationCursor!=cursor)return false;
    if(e.monoBoundary){const auto &m=*e.monoBoundary;if(!m.boundToAnchor||encodeObservationMonoBoundary(m).isEmpty()||m.boundaryId!=b["boundaryId"].toString()||m.anchor!=integration::forward_::AlarmRecoveryAnchorCodec::json(a))return false;
        for(const auto &c:e.checkpoints)if(observationMono(c.runtime.rule)){const auto i=std::find_if(m.checkpoint.states.cbegin(),m.checkpoint.states.cend(),[&](const auto &r){return r.rule.ruleId==c.runtime.rule.ruleId;});if(i==m.checkpoint.states.cend()||encodeAlarmRuntimeRecord(*i)!=encodeAlarmRuntimeRecord(c.runtime))return false;}
    }
    return true;
}
QByteArray encodeObservationRecoveryEvidence(const ObservationRecoveryEvidence &e){if(!validateObservationRecoveryEvidence(e))return {};QJsonArray rows;for(const auto &r:e.checkpoints)rows.append(QJsonDocument::fromJson(encodeAlarmRecoveryCheckpointRecord(r)).object());
    auto o=QJsonObject{{"schemaVersion",e.monoBoundary?2:1},{"boundary",e.mapping.boundary},{"anchorOrdinal",QString::number(e.mapping.anchorOrdinal)},{"anchor",QJsonDocument::fromJson(encodeAlarmRecoveryAnchorRecord(e.anchor)).object()},{"checkpoints",rows}};if(e.monoBoundary)o["monoBoundary"]=QJsonDocument::fromJson(encodeObservationMonoBoundary(*e.monoBoundary)).object();const auto bytes=encoded(o);return bytes.size()<=128*1024*1024?bytes:QByteArray{};}
bool decodeObservationRecoveryEvidence(QByteArrayView bytes,ObservationRecoveryEvidence *out){if(!out||bytes.isEmpty()||bytes.size()>128*1024*1024)return false;auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    std::optional<ObservationMonoBoundary> mono;if(o["schemaVersion"]==QJsonValue(2)){ObservationMonoBoundary b;if(!decodeObservationMonoBoundary(encoded(o.take("monoBoundary").toObject()),&b))return false;mono=std::move(b);o["schemaVersion"]=1;}
    if(!R::keys(o,{"schemaVersion","boundary","anchorOrdinal","anchor","checkpoints"})||o["schemaVersion"]!=QJsonValue(1)||!W::uint64(o["anchorOrdinal"])||!o["checkpoints"].isArray()||o["checkpoints"].toArray().size()>MaximumConfiguredAlarmRules)return false;
    ObservationRecoveryEvidence e;e.monoBoundary=std::move(mono);e.mapping={o["boundary"].toObject(),o["anchorOrdinal"].toString().toULongLong()};
    if(!decodeAlarmRecoveryAnchorRecord(encoded(o["anchor"].toObject()),&e.anchor))return false;e.anchor.ordinal=e.mapping.anchorOrdinal;
    for(const auto &v:o["checkpoints"].toArray()){AlarmRecoveryCheckpointRecord r;if(!v.isObject()||!decodeAlarmRecoveryCheckpointRecord(encoded(v.toObject()),&r))return false;e.checkpoints.append(std::move(r));}
    if(!validateObservationRecoveryEvidence(e))return false;*out=std::move(e);return true;
}
Result ObservationRecovery::prepare(const ObservationRecoveryEvidence &start,const ObservationRecoveryEvidence &end,const QJsonArray &raw,realtime::UtcInstant processed){
    if(!validateObservationRecoveryEvidence(start)||!validateObservationRecoveryEvidence(end)||processed.nanos>=1000000000||raw.size()>10000||QJsonDocument(raw).toJson(QJsonDocument::Compact).size()>8*1024*1024)return failed();
    const auto sc=start.mapping.boundary["cursor"].toObject(),ec=end.mapping.boundary["cursor"].toObject();const auto from=sc["nextSequence"].toString().toULongLong(),through=ec["nextSequence"].toString().toULongLong();
    if(sc["streamId"]!=ec["streamId"]||sc["context"]!=ec["context"]||through<from||through-from!=quint64(raw.size())||sc["monotonicNanos"].toString().toULongLong()>ec["monotonicNanos"].toString().toULongLong())return failed();
    ObservationRecoveryReport out;out.startBoundaryId=start.mapping.boundary["boundaryId"].toString();out.endBoundaryId=end.mapping.boundary["boundaryId"].toString();out.streamId=sc["streamId"].toString();out.fromSequence=from;out.throughSequence=through;
    if(start.monoBoundary||end.monoBoundary){
        if(!start.monoBoundary||!end.monoBoundary)return failed();auto c=start.monoBoundary->checkpoint;const auto &target=end.monoBoundary->checkpoint;
        if(c.nextSequence!=from||target.nextSequence!=through||c.context!=target.context||c.streamId!=target.streamId||c.states.size()!=target.states.size()||c.catalogDigest!=target.catalogDigest)return failed();
        for(const auto &r:c.states)if(c.coverageCatalog.isEmpty()&&(!r.state.synchronized||r.state.indeterminate))out.blockers.append("BaselineIndeterminate:"+r.rule.ruleId);
        QCryptographicHash inputHash(QCryptographicHash::Sha256),ruleHash(QCryptographicHash::Sha256);QMap<QString,QByteArray> fingerprints;for(const auto &r:target.states)fingerprints.insert(r.rule.ruleId,alarmRuleFingerprint(r.rule));
        for(const auto &r:c.states){if(fingerprints.take(r.rule.ruleId)!=alarmRuleFingerprint(r.rule))return failed();ruleHash.addData(encodeAlarmRule(r.rule));ruleHash.addData(QByteArrayView("\n",1));}if(!fingerprints.isEmpty())return failed();
        for(const auto &v:raw){const auto commitment=observationMonoInputCommitment(v.toObject());if(commitment.isEmpty())return failed();inputHash.addData(commitment);auto next=ObservationMonoMachine::advance(c,v.toObject(),processed);if(!next)return failed();c=next.value().checkpoint;for(const auto &r:c.states)if(c.coverageCatalog.isEmpty()&&r.state.indeterminate&&!out.blockers.contains("IndeterminateInput:"+r.rule.ruleId))out.blockers.append("IndeterminateInput:"+r.rule.ruleId);out.transitions+=next.value().transitions;if(out.transitions.size()>4096)return failed();}
        if(c.nextSequence!=through||c.points!=target.points||c.origins.size()!=target.origins.size()||c.lastFence!=target.lastFence||c.lastStoreSequence!=target.lastStoreSequence||c.lastMonotonicNanos!=target.lastMonotonicNanos)return failed();
        QMap<QString,AlarmRuntimeRecord> expected;for(const auto &r:target.states)expected.insert(r.rule.ruleId,r);
        for(const auto &r:c.states){auto actual=encodeAlarmStateJson(r)["state"].toObject(),frozen=encodeAlarmStateJson(expected[r.rule.ruleId])["state"].toObject();for(const auto key:{"rowVersion","acknowledged","acknowledgedBy","acknowledgementId","acknowledgedTime","shelving"}){actual.remove(key);frozen.remove(key);}if(actual!=frozen)out.blockers.append("EndpointMismatch:"+r.rule.ruleId);}
        // An original legacy rule has a different clock contract. It never gets
        // an implicit upgrade merely because this stream also carries v2 data.
        for(const auto &r:start.anchor.rules)if(!observationMono(r))out.blockers.append("LegacyTimingPolicy:"+r.ruleId);
        out.rawInputComplete=true;out.rulesComplete=out.blockers.isEmpty();out.inputSha256=inputHash.result().toHex();out.ruleSha256=ruleHash.result().toHex();out.states=c.states;out.monoCheckpoint=std::move(c);return Result::success(std::move(out));
    }
    QMap<QString,AlarmRuntimeRecord> originals;QMap<QString,QByteArray> expected;for(const auto &r:start.checkpoints)originals.insert(r.runtime.rule.ruleId,r.runtime);for(const auto &r:end.checkpoints)expected.insert(r.runtime.rule.ruleId,alarmRuleFingerprint(r.runtime.rule));
    if(originals.size()!=expected.size())return failed();QList<AlarmRuleRecord> dependencyRules;for(const auto &r:originals)dependencyRules.append({r.rule});if(!validateAlarmRuleDependencies(dependencyRules))return failed();QCryptographicHash ruleHash(QCryptographicHash::Sha256),inputHash(QCryptographicHash::Sha256);
    std::map<QString,std::unique_ptr<AlarmStateMachine>> machines;
    for(const auto &r:originals){if(expected.value(r.rule.ruleId)!=alarmRuleFingerprint(r.rule))return failed();ruleHash.addData(encodeAlarmRule(r.rule));ruleHash.addData(QByteArrayView("\n",1));
        if(r.rule.calculation||r.rule.activationDelayMillis||r.rule.recoveryDelayMillis||r.rule.kind==AlarmConditionKind::HeartbeatTimeout||r.rule.kind==AlarmConditionKind::CrossPoint||connectionAlarm(r.rule)){out.blockers.append("UnsupportedRuleFamily:"+r.rule.ruleId);continue;}
        if(!r.state.synchronized||r.state.indeterminate||!r.state.lastPoint){out.blockers.append("BaselineIndeterminate:"+r.rule.ruleId);continue;}
        auto machine=std::make_unique<AlarmStateMachine>(r.rule);AlarmState exact;if(!AlarmStateMachine::decodeCheckpoint(r.rule,r.checkpointBytes,&exact))return failed();machine->m_state=std::move(exact);machines.emplace(r.rule.ruleId,std::move(machine));
    }
    quint64 next=from,lastMono=sc["monotonicNanos"].toString().toULongLong(),lastStore=sc["storeThroughSequence"].toString().toULongLong(),lastFenceSequence=from-1,lastFenceMono=lastMono;
    for(const auto &v:raw){if(!v.isObject()||!R::record(v.toObject()))return failed();const auto record=v.toObject();const auto seq=record["sequence"].toString().toULongLong(),mono=record["monotonicNanos"].toString().toULongLong(),store=record["storeSequence"].toString().toULongLong();
        const bool fence=record["schemaVersion"]==QJsonValue(2)&&(record["kind"]==QJsonValue("clockFence")||record["kind"]==QJsonValue("sourceValidity"));
        if(seq!=next++||record["streamId"]!=sc["streamId"]||record["context"]!=sc["context"]||mono<lastMono||mono>ec["monotonicNanos"].toString().toULongLong()||(record["schemaVersion"]==QJsonValue(2)&&mono-lastFenceMono>1000000000ULL)||store<lastStore||(!fence&&store==lastStore)||store>ec["storeThroughSequence"].toString().toULongLong())return failed();lastMono=mono;lastStore=store;
        const auto bytes=R::encode(record);inputHash.addData(bytes);inputHash.addData(QByteArrayView("\n",1));
        if(fence){const auto proof=record["fence"].toObject();if(proof["previousSequence"]!=QJsonValue(QString::number(lastFenceSequence))||proof["previousMonotonicNanos"]!=QJsonValue(QString::number(lastFenceMono))||mono-lastFenceMono>1000000000ULL)return failed();lastFenceSequence=seq;lastFenceMono=mono;bool valid=proof["nodeState"]==QJsonValue("running");for(const auto &v:proof["sources"].toArray()){const auto validity=v.toObject()["validity"].toString();valid=valid&&(validity==u"valid"||validity==u"baseline");}for(const auto &v:proof["channels"].toArray())valid=valid&&v.toObject()["state"]==QJsonValue("running");if(!valid)out.blockers.append("LegacySourceContinuityUnproven");continue;}
        if(record["kind"]!=QJsonValue("observation")){out.blockers.append("InputGap");continue;}
        integration::forward_::PointUpdateBatch decoded;const auto &identity=start.anchor.snapshot.identity;
        QJsonObject batch{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","PointUpdateBatch"},{"projectId",identity.projectId},{"nodeId",identity.nodeId},{"instanceId",identity.instanceId},{"configRevision",identity.configRevision},{"streamId",identity.streamId},{"updates",QJsonArray{record["point"]}}};
        if(!integration::forward_::PointUpdateBatchCodec::decode(encoded(batch),&decoded)||decoded.updates.size()!=1)return failed();const auto &p=decoded.updates[0];
        realtime::PointState point{p.pointId,p.bindingId,p.channelId,p.sourceGeneration,p.value,p.quality,p.sourceTime,p.receivedTime};
        for(auto &[id,machine]:machines){if(machine->rule().pointId!=p.pointId)continue;const auto offset=seq-from+1;const auto base=originals.value(id).state.lastSequence;if(offset>std::numeric_limits<quint64>::max()-base)return failed();
            // The pure state machine has no observers or outputs. The isolated
            // wrapper alone may seed its exact archived state; no public live
            // restore API or pipeline executes this historical observation.
            const auto inputId=QString::fromLatin1(QCryptographicHash::hash(out.streamId.toUtf8()+":"+QByteArray::number(seq)+":"+alarmRuleFingerprint(machine->rule()),QCryptographicHash::Sha256).toHex());
            const AlarmInput input{identity,base+offset,inputId,AlarmInputOrigin::Live,point};const auto prepared=machine->prepareLive(input,processed);
            if(prepared.decision!=AlarmDecision::Prepared||!machine->commit(prepared)){out.blockers.append("SourceOrTimeDiscontinuity:"+id);continue;}
            if(machine->state().indeterminate)out.blockers.append("QualityIndeterminate:"+id);
            if(prepared.transition){if(out.transitions.size()>=4096)return failed();out.transitions.append({0,machine->rule(),*prepared.transition});}
        }
    }
    out.rawInputComplete=next==through;out.inputSha256=inputHash.result().toHex();out.ruleSha256=ruleHash.result().toHex();
    for(auto &[id,machine]:machines){const auto endPoint=end.anchor.snapshot.points.constFind(machine->rule().pointId);if(endPoint==end.anchor.snapshot.points.cend()||!machine->state().lastPoint||pointBytes(*machine->state().lastPoint)!=pointBytes(*endPoint))out.blockers.append("EndpointMismatch:"+id);
        out.states.append({machine->rule(),machine->state(),machine->checkpoint()});}
    out.blockers.removeDuplicates();out.blockers.sort();out.rulesComplete=out.rawInputComplete&&out.blockers.isEmpty()&&out.states.size()==originals.size();return Result::success(std::move(out));
}
QByteArray encodeObservationRecoveryReport(const ObservationRecoveryReport &r){
    if(!W::identifier(r.startBoundaryId)||!W::identifier(r.endBoundaryId)||!W::identifier(r.streamId)||!r.fromSequence||r.throughSequence<r.fromSequence||r.inputSha256.size()!=64||r.ruleSha256.size()!=64
        ||QByteArray::fromHex(r.inputSha256).toHex()!=r.inputSha256||QByteArray::fromHex(r.ruleSha256).toHex()!=r.ruleSha256
        ||r.states.size()>MaximumConfiguredAlarmRules||r.transitions.size()>4096||r.blockers.size()>1024||r.rulesComplete!=bool(r.rawInputComplete&&r.blockers.isEmpty()))return {};
    QJsonArray states,transitions,blockers;for(const auto &s:r.states){const auto bytes=encodeAlarmRuntimeRecord(s);if(bytes.isEmpty())return {};states.append(QJsonDocument::fromJson(bytes).object());}for(const auto &t:r.transitions){const auto bytes=encodeAlarmTransitionRecord(t);if(bytes.isEmpty())return {};transitions.append(QJsonDocument::fromJson(bytes).object());}for(const auto &b:r.blockers)blockers.append(b);
    auto object=QJsonObject{{"schemaVersion",r.monoCheckpoint?2:1},{"startBoundaryId",r.startBoundaryId},{"endBoundaryId",r.endBoundaryId},{"streamId",r.streamId},{"fromSequence",QString::number(r.fromSequence)},{"throughSequence",QString::number(r.throughSequence)},
        {"inputSha256",QString::fromLatin1(r.inputSha256)},{"ruleSha256",QString::fromLatin1(r.ruleSha256)},{"rawInputComplete",r.rawInputComplete},{"rulesComplete",r.rulesComplete},{"installationRequiresCurrentFence",true},{"recoveryOnly",true},{"states",states},{"transitions",transitions},{"blockers",blockers}};if(r.monoCheckpoint){if(!validateObservationMonoCheckpoint(*r.monoCheckpoint)||r.monoCheckpoint->streamId!=r.streamId||r.monoCheckpoint->nextSequence!=r.throughSequence||r.monoCheckpoint->states.size()!=r.states.size())return {};for(qsizetype i=0;i<r.states.size();++i)if(encodeAlarmRuntimeRecord(r.states[i])!=encodeAlarmRuntimeRecord(r.monoCheckpoint->states[i]))return {};object["monoCheckpoint"]=QJsonDocument::fromJson(encodeObservationMonoCheckpoint(*r.monoCheckpoint)).object();object["timingPolicy"]="observationMonoV1";qsizetype unknown=0;for(const auto &state:r.states)if(state.state.indeterminate)++unknown;object["knownRuleCount"]=int(r.states.size()-unknown);object["indeterminateRuleCount"]=int(unknown);}const auto bytes=encoded(object);return bytes.size()<=128*1024*1024?bytes:QByteArray{};
}
bool decodeObservationRecoveryReport(QByteArrayView bytes,ObservationRecoveryReport *out){if(!out||bytes.isEmpty()||bytes.size()>128*1024*1024)return false;auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();std::optional<ObservationMonoCheckpoint> mono;
    if(o["schemaVersion"]==QJsonValue(2)){if(o.take("timingPolicy")!=QJsonValue("observationMonoV1")||!o["knownRuleCount"].isDouble()||!o["indeterminateRuleCount"].isDouble())return false;const auto known=o.take("knownRuleCount").toInt(-1),unknown=o.take("indeterminateRuleCount").toInt(-1);ObservationMonoCheckpoint c;if(!decodeObservationMonoCheckpoint(encoded(o.take("monoCheckpoint").toObject()),&c))return false;qsizetype actualUnknown=0;for(const auto &r:c.states)if(r.state.indeterminate)++actualUnknown;if(known!=c.states.size()-actualUnknown||unknown!=actualUnknown)return false;mono=std::move(c);o["schemaVersion"]=1;}
    if(!R::keys(o,{"schemaVersion","startBoundaryId","endBoundaryId","streamId","fromSequence","throughSequence","inputSha256","ruleSha256","rawInputComplete","rulesComplete","installationRequiresCurrentFence","recoveryOnly","states","transitions","blockers"})||o["schemaVersion"]!=QJsonValue(1)||o["installationRequiresCurrentFence"]!=QJsonValue(true)||o["recoveryOnly"]!=QJsonValue(true)||!W::uint64(o["fromSequence"])||!W::uint64(o["throughSequence"])||!o["rawInputComplete"].isBool()||!o["rulesComplete"].isBool()||!o["states"].isArray()||!o["transitions"].isArray()||!o["blockers"].isArray())return false;
    ObservationRecoveryReport r;r.monoCheckpoint=std::move(mono);r.startBoundaryId=o["startBoundaryId"].toString();r.endBoundaryId=o["endBoundaryId"].toString();r.streamId=o["streamId"].toString();r.fromSequence=o["fromSequence"].toString().toULongLong();r.throughSequence=o["throughSequence"].toString().toULongLong();r.inputSha256=o["inputSha256"].toString().toLatin1();r.ruleSha256=o["ruleSha256"].toString().toLatin1();r.rawInputComplete=o["rawInputComplete"].toBool();r.rulesComplete=o["rulesComplete"].toBool();
    if(o["states"].toArray().size()>MaximumConfiguredAlarmRules||o["transitions"].toArray().size()>4096||o["blockers"].toArray().size()>1024)return false;
    for(const auto &v:o["states"].toArray()){AlarmRuntimeRecord s;if(!decodeAlarmRuntimeRecord(encoded(v.toObject()),&s))return false;r.states.append(std::move(s));}for(const auto &v:o["transitions"].toArray()){AlarmTransitionRecord t;if(!decodeAlarmTransitionRecord(encoded(v.toObject()),&t))return false;r.transitions.append(std::move(t));}for(const auto &v:o["blockers"].toArray()){if(!v.isString()||v.toString().isEmpty()||v.toString().size()>256)return false;r.blockers.append(v.toString());}
    if(encodeObservationRecoveryReport(r)!=bytes.toByteArray())return false;*out=std::move(r);return true;
}
QByteArray encodeObservationRecoveryOperation(const ObservationRecoveryOperation &r){
    const auto report=encodeObservationRecoveryReport(r.report);
    if(!W::identifier(r.operationId)||!W::identifier(r.projectId)||!W::identifier(r.nodeId)||r.processedTime.nanos>=1000000000||report.isEmpty()
        ||r.startEvidenceSha256.size()!=64||r.endEvidenceSha256.size()!=64||QByteArray::fromHex(r.startEvidenceSha256).toHex()!=r.startEvidenceSha256||QByteArray::fromHex(r.endEvidenceSha256).toHex()!=r.endEvidenceSha256)return {};
    for(const auto &s:r.report.states)if(s.rule.projectId!=r.projectId||s.rule.nodeId!=r.nodeId)return {};
    for(const auto &t:r.report.transitions)if(t.rule.projectId!=r.projectId||t.rule.nodeId!=r.nodeId)return {};
    const auto bytes=encoded({{"schemaVersion",1},{"operationId",r.operationId},{"projectId",r.projectId},{"nodeId",r.nodeId},{"processedTime",QJsonObject{{"seconds",QString::number(r.processedTime.seconds)},{"nanos",int(r.processedTime.nanos)}}},
        {"startEvidenceSha256",QString::fromLatin1(r.startEvidenceSha256)},{"endEvidenceSha256",QString::fromLatin1(r.endEvidenceSha256)},{"report",QJsonDocument::fromJson(report).object()}});
    return bytes.size()<=128*1024*1024?bytes:QByteArray{};
}
bool decodeObservationRecoveryOperation(QByteArrayView bytes,ObservationRecoveryOperation *out){if(!out||bytes.isEmpty()||bytes.size()>128*1024*1024)return false;const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    if(!R::keys(o,{"schemaVersion","operationId","projectId","nodeId","processedTime","startEvidenceSha256","endEvidenceSha256","report"})||o["schemaVersion"]!=QJsonValue(1)||!W::instant(o["processedTime"]))return false;
    ObservationRecoveryOperation r;r.operationId=o["operationId"].toString();r.projectId=o["projectId"].toString();r.nodeId=o["nodeId"].toString();const auto t=o["processedTime"].toObject();r.processedTime={t["seconds"].toString().toLongLong(),quint32(t["nanos"].toInt())};
    r.startEvidenceSha256=o["startEvidenceSha256"].toString().toLatin1();r.endEvidenceSha256=o["endEvidenceSha256"].toString().toLatin1();if(!decodeObservationRecoveryReport(encoded(o["report"].toObject()),&r.report)||encodeObservationRecoveryOperation(r)!=bytes.toByteArray())return false;*out=std::move(r);return true;
}
persistence::DbResult<QVector<AlarmRuntimeRecord>> ObservationRecovery::installationStates(const ObservationRecoveryOperation &op,const ObservationRecoveryEvidence &end,const QVector<AlarmRuntimeRecord> &current){
    using Out=persistence::DbResult<QVector<AlarmRuntimeRecord>>;const auto fail=[](){return Out::failure({persistence::DbErrorCode::Conflict,QStringLiteral("恢复安装边界、并发状态或确认归属已变化"),QStringLiteral("OBSERVATION_INSTALL_CONFLICT"),false});};
    if(encodeObservationRecoveryOperation(op).isEmpty()||!op.report.rulesComplete||op.report.states.isEmpty()||!validateObservationRecoveryEvidence(end)||op.report.endBoundaryId!=end.mapping.boundary["boundaryId"].toString()
        ||op.endEvidenceSha256!=QCryptographicHash::hash(encodeObservationRecoveryEvidence(end),QCryptographicHash::Sha256).toHex()||current.size()!=op.report.states.size()||current.size()!=(end.monoBoundary?end.monoBoundary->checkpoint.states.size():end.checkpoints.size()))return fail();
    QMap<QString,AlarmRuntimeRecord> present,base;for(const auto &r:current){if(!validateAlarmRuntimeRecord(r)||present.contains(r.rule.ruleId))return fail();present.insert(r.rule.ruleId,r);}if(end.monoBoundary){for(const auto &r:end.monoBoundary->checkpoint.states)base.insert(r.rule.ruleId,r);}else for(const auto &r:end.checkpoints)base.insert(r.runtime.rule.ruleId,r.runtime);
    QVector<AlarmRuntimeRecord> result;
    for(const auto &r:op.report.states){if(!present.contains(r.rule.ruleId)||!base.contains(r.rule.ruleId))return fail();const auto &now=present[r.rule.ruleId];const auto &expected=base[r.rule.ruleId];
        if(alarmRuleFingerprint(now.rule)!=alarmRuleFingerprint(r.rule)||now.state.rowVersion>=std::numeric_limits<quint64>::max()-1)return fail();
        auto before=encodeAlarmStateJson(expected)["state"].toObject(),after=encodeAlarmStateJson(now)["state"].toObject();
        for(const auto key:{"rowVersion","acknowledged","acknowledgedBy","acknowledgementId","acknowledgedTime","shelving"}){before.remove(key);after.remove(key);}if(before!=after)return fail();
        auto state=r.state;const bool same=now.state.occurrenceId==state.occurrenceId;
        if(now.state.acknowledged){if(!same)return fail();if(state.acknowledged&&state.acknowledgementId!=now.state.acknowledgementId)return fail();state.acknowledged=true;state.acknowledgedBy=now.state.acknowledgedBy;state.acknowledgementId=now.state.acknowledgementId;state.acknowledgedTime=now.state.acknowledgedTime;}
        if(now.state.shelving){if(!now.state.shelving->ruleScope&&!same)return fail();state.shelving=now.state.shelving;}
        state.rowVersion=now.state.rowVersion+1;state.identity=now.state.identity;state.lastSequence=now.state.lastSequence;state.lastPoint=now.state.lastPoint;state.synchronized=false;state.indeterminate=true;state.pendingActive.reset();state.pendingSince.reset();if(observationMono(r.rule))staleObservationMonoEvidence(state);
        AlarmStateMachine isolated(r.rule);isolated.m_state=std::move(state);AlarmRuntimeRecord installed{r.rule,isolated.state(),isolated.checkpoint()};if(!validateAlarmRuntimeRecord(installed))return fail();result.append(std::move(installed));
    }
    return Out::success(std::move(result));
}
QByteArray encodeObservationRecoveryInstallation(const ObservationRecoveryInstallation &r){
    if(!W::identifier(r.installationId)||!W::identifier(r.operationId)||!W::identifier(r.projectId)||!W::identifier(r.nodeId)||r.operationSha256.size()!=64||QByteArray::fromHex(r.operationSha256).toHex()!=r.operationSha256||r.states.isEmpty()||r.states.size()>MaximumConfiguredAlarmRules||!W::identifier(r.streamId)||r.consumerRetainedFrom<2||r.consumerNextSequence<r.consumerRetainedFrom||!r.consumerRowVersion)return {};
    QJsonArray states;QSet<QString> ids;for(const auto &s:r.states){const auto bytes=encodeAlarmRuntimeRecord(s);if(bytes.isEmpty()||s.rule.projectId!=r.projectId||s.rule.nodeId!=r.nodeId||s.state.synchronized||!s.state.indeterminate||s.state.pendingActive||ids.contains(s.rule.ruleId))return {};ids.insert(s.rule.ruleId);states.append(QJsonDocument::fromJson(bytes).object());}
    QJsonObject object{{"schemaVersion",r.monoCheckpoint?2:1},{"installationId",r.installationId},{"operationId",r.operationId},{"projectId",r.projectId},{"nodeId",r.nodeId},{"operationSha256",QString::fromLatin1(r.operationSha256)},{"states",states},{"streamId",r.streamId},{"consumerRetainedFrom",QString::number(r.consumerRetainedFrom)},{"consumerNextSequence",QString::number(r.consumerNextSequence)},{"consumerRowVersion",QString::number(r.consumerRowVersion)},{"liveCurrent",false},{"recoveryOnly",true}};
    if(r.monoCheckpoint){const auto &c=*r.monoCheckpoint;if(!validateObservationMonoCheckpoint(c)||c.streamId!=r.streamId||c.nextSequence!=r.consumerNextSequence||!r.catchUpFromSequence||r.catchUpFromSequence>c.nextSequence||r.catchUpInputSha256.size()!=64||QByteArray::fromHex(r.catchUpInputSha256).toHex()!=r.catchUpInputSha256||c.states.size()!=r.states.size())return {};for(qsizetype i=0;i<r.states.size();++i)if(encodeAlarmRuntimeRecord(r.states[i])!=encodeAlarmRuntimeRecord(c.states[i]))return {};object["monoCheckpoint"]=QJsonDocument::fromJson(encodeObservationMonoCheckpoint(c)).object();object["catchUpFromSequence"]=QString::number(r.catchUpFromSequence);object["catchUpInputSha256"]=QString::fromLatin1(r.catchUpInputSha256);}
    const auto bytes=encoded(object);return bytes.size()<=128*1024*1024?bytes:QByteArray{};
}
bool decodeObservationRecoveryInstallation(QByteArrayView bytes,ObservationRecoveryInstallation *out){if(!out||bytes.isEmpty()||bytes.size()>128*1024*1024)return false;auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();std::optional<ObservationMonoCheckpoint> mono;quint64 catchFrom=0;QByteArray catchSha;if(o["schemaVersion"]==QJsonValue(2)){ObservationMonoCheckpoint c;if(!decodeObservationMonoCheckpoint(encoded(o.take("monoCheckpoint").toObject()),&c)||!W::uint64(o["catchUpFromSequence"]))return false;mono=std::move(c);catchFrom=o.take("catchUpFromSequence").toString().toULongLong();catchSha=o.take("catchUpInputSha256").toString().toLatin1();o["schemaVersion"]=1;}
    if(!R::keys(o,{"schemaVersion","installationId","operationId","projectId","nodeId","operationSha256","states","streamId","consumerRetainedFrom","consumerNextSequence","consumerRowVersion","liveCurrent","recoveryOnly"})||o["schemaVersion"]!=QJsonValue(1)||o["liveCurrent"]!=QJsonValue(false)||o["recoveryOnly"]!=QJsonValue(true)||!o["states"].isArray()||o["states"].toArray().size()>MaximumConfiguredAlarmRules)return false;
    ObservationRecoveryInstallation r;r.monoCheckpoint=std::move(mono);r.catchUpFromSequence=catchFrom;r.catchUpInputSha256=catchSha;r.installationId=o["installationId"].toString();r.operationId=o["operationId"].toString();r.projectId=o["projectId"].toString();r.nodeId=o["nodeId"].toString();r.operationSha256=o["operationSha256"].toString().toLatin1();r.streamId=o["streamId"].toString();if(!W::uint64(o["consumerRetainedFrom"])||!W::uint64(o["consumerNextSequence"])||!W::uint64(o["consumerRowVersion"]))return false;r.consumerRetainedFrom=o["consumerRetainedFrom"].toString().toULongLong();r.consumerNextSequence=o["consumerNextSequence"].toString().toULongLong();r.consumerRowVersion=o["consumerRowVersion"].toString().toULongLong();
    for(const auto &v:o["states"].toArray()){AlarmRuntimeRecord s;if(!decodeAlarmRuntimeRecord(encoded(v.toObject()),&s))return false;r.states.append(std::move(s));}if(encodeObservationRecoveryInstallation(r)!=bytes.toByteArray())return false;*out=std::move(r);return true;
}
}
