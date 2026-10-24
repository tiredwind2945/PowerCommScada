#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/AlarmTransitionQuery.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QTest>
using namespace powercommscada;using namespace alarm;
namespace {
AlarmRule leaf(QString id,QString point){AlarmRule r;r.projectId="project";r.configRevision="revision";r.nodeId="node";r.ruleId=id;r.ruleVersion="v1";r.pointId=point;r.bindingId=point+"-binding";r.channelId="channel";r.severity="warning";r.guidance="";return r;}
AlarmRule combined(const AlarmRule &a,const AlarmRule &b){auto r=a;r.ruleId="combined";r.kind=AlarmConditionKind::CrossPoint;r.inputs={{a.ruleId,a.pointId,a.bindingId,a.channelId},{b.ruleId,b.pointId,b.bindingId,b.channelId}};return r;}
realtime::PointState point(const AlarmRule &r,realtime::TypedValue value,qint64 seconds=100){realtime::PointState p;p.pointId=r.pointId;p.bindingId=r.bindingId;p.channelId=r.channelId;p.sourceGeneration=1;p.value=value;p.receivedTime={seconds,0};p.sourceTime=realtime::SourceInstant{{seconds-2,123000000},realtime::TimePrecision::Millisecond,false};p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;p.quality.raw=realtime::RawQuality{"iec104",17};return p;}
class Repository:public IAlarmRuntimeRepository {
public:
 QMap<QString,AlarmRuntimeRecord> records;QVector<AlarmTransitionRecord> events;QString failRule;
 persistence::DbResult<std::optional<AlarmRuntimeRecord>> findState(const AlarmRule &r)override{using R=persistence::DbResult<std::optional<AlarmRuntimeRecord>>;return R::success(records.contains(r.ruleId)?std::optional{records[r.ruleId]}:std::nullopt);}
 persistence::DbResult<QVector<AlarmRuntimeRecord>> listStates(QStringView,QStringView,qsizetype,QStringView)override{return persistence::DbResult<QVector<AlarmRuntimeRecord>>::success({});}
 persistence::DbResult<QVector<AlarmTransitionRecord>> listTransitions(QStringView,QStringView,QStringView,qsizetype,quint64)override{return persistence::DbResult<QVector<AlarmTransitionRecord>>::success(events);}
 persistence::DbResult<void> replaceState(const AlarmRuntimeRecord &next,quint64 expected,const std::optional<AlarmTransition> &event)override{
  using R=persistence::DbResult<void>;if(next.rule.ruleId==failRule)return R::failure({persistence::DbErrorCode::Unavailable,"injected","INJECTED",false});
  if((records.contains(next.rule.ruleId)?records[next.rule.ruleId].state.rowVersion:0)!=expected||!validateAlarmRuntimeRecord(next)||(event&&!validateAlarmTransition(next.rule,*event)))return R::failure({persistence::DbErrorCode::InvalidData,"invalid","INVALID",false});
  records[next.rule.ruleId]=next;if(event)events.append({quint64(events.size()+1),next.rule,*event});return R::success();
 }
};
}
class AlarmCrossPointTest:public QObject {Q_OBJECT
private slots:
 void referencesVersionsAndClone(){
  auto a=leaf("a","point-a"),b=leaf("b","point-b"),r=combined(a,b);QVERIFY(validateAlarmRuleDependencies({{a},{b},{r}}));
  AlarmRule decoded;QVERIFY(decodeAlarmRule(encodeAlarmRule(r),&decoded));QCOMPARE(alarmRuleFingerprint(decoded),alarmRuleFingerprint(r));QCOMPARE(QJsonDocument::fromJson(encodeAlarmRule(r)).object()["schemaVersion"].toInt(),8);
  auto bad=r;bad.inputs[1]=bad.inputs[0];QVERIFY(!validateAlarmRule(bad));bad=r;bad.activationDelayMillis=1;QVERIFY(!validateAlarmRule(bad));
  auto wrong=b;wrong.nodeId="other";QVERIFY(!validateAlarmRuleDependencies({{a},{wrong},{r}}));wrong=b;wrong.inhibition=AlarmInhibition{a.ruleId,a.pointId,a.bindingId,a.channelId};QVERIFY(!validateAlarmRuleDependencies({{a},{wrong},{r}}));
  QVERIFY(!validateAlarmRuleDependencies({{a},{b,false},{r}}));auto unassigned=r;unassigned.nodeId="unassigned";QVERIFY(validateAlarmRuleDependencies({{a},{b},{unassigned,false}}));
  project::ReferenceRewriteMap rewrites;for(const auto &entry:{std::pair{u"project",u"project"},std::pair{u"projectRevision",u"revision"},std::pair{u"alarmRule",u"a"},std::pair{u"alarmRule",u"b"},std::pair{u"alarmRule",u"combined"},std::pair{u"logicalPoint",u"point-a"},std::pair{u"logicalPoint",u"point-b"},std::pair{u"sourceBinding",u"point-a-binding"},std::pair{u"sourceBinding",u"point-b-binding"},std::pair{u"channel",u"channel"}})QVERIFY(rewrites.add(entry.first,entry.second,QString::fromUtf16(entry.second)+"-copy"));
  AlarmRuleRecord clone;QVERIFY(project::AlarmRulePackageCodec::decode(project::AlarmRulePackageCodec::encode({r},project::PackageCoverage::FullProject),project::ProjectPackageImportMode::Clone,rewrites,&clone));QCOMPARE(clone.rule.inputs[1].pointId,QString("point-b-copy"));QCOMPARE(clone.rule.inputs[0].ruleId,QString("a-copy"));QVERIFY(!clone.enabled);
 }
 void typedDelayUncertaintyAcknowledgementAndBackup(){
  auto a=leaf("a","point-a"),b=leaf("b","point-b");b.kind=AlarmConditionKind::IntegerHigh;b.threshold=10;b.hysteresis=2;b.activationDelayMillis=100;
  auto r=combined(a,b);const QVector<AlarmRule> rules{a,b,r};Repository repo;AlarmRuntimeProcessor::State states;int notifications=0;
  AlarmRuntimeProcessor processor(repo,states,[&](const auto &event,quint64){QVERIFY(event.ruleId!=r.ruleId);++notifications;});
  realtime::PointPartitionSnapshot snapshot;snapshot.identity={"project","node","instance","revision","stream"};snapshot.snapshotId="snapshot";snapshot.sessionEpoch=1;snapshot.nextSequence=1;
  snapshot.points={{a.pointId,point(a,false)},{b.pointId,point(b,qint64(0))}};snapshot.sourceGenerations={{a.bindingId,1},{b.bindingId,1}};
  auto result=processor.processBoundary(snapshot,rules);QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QCOMPARE(result.value(),3);QVERIFY(repo.events.isEmpty());
  auto update=[&](quint64 sequence,const AlarmRule &source,realtime::TypedValue value,bool bad=false){auto p=point(source,value,100+qint64(sequence));if(bad)p.quality.validity=realtime::Validity::Bad;return realtime::PointPartitionBatch{snapshot.identity,1,{{sequence,p}}};};
  QVERIFY(processor.processBatch(update(1,a,true),rules,{200,0}));QVERIFY(!repo.records[r.ruleId].state.active);
  QVERIFY(processor.processBatch(update(2,b,qint64(12)),rules,{200,0}));QVERIFY(repo.records[r.ruleId].state.indeterminate);QVERIFY(!repo.records[r.ruleId].state.active);
  QVERIFY(processor.processElapsed(b,repo.records[b.ruleId].state.rowVersion,100,{201,0},[]{return true;}));
  auto state=repo.records[r.ruleId];QVERIFY(state.state.active);QVERIFY(!state.state.indeterminate);QCOMPARE(notifications,1);
  auto event=repo.events.last();QCOMPARE(event.rule.ruleId,r.ruleId);QVERIFY(event.transition.composite);QCOMPARE(event.transition.inputId,QString("cross-point-elapsed"));
  QCOMPARE(std::get<bool>(event.transition.point.value),true);QCOMPARE(event.transition.point.receivedTime.seconds,qint64(101));
  QCOMPARE(event.transition.composite->triggerRuleId,b.ruleId);QVERIFY(validateAlarmTransition(r,event.transition));
  AlarmTransitionQuery query;query.projectId="project";query.pointId=a.pointId;query.from={102,0};query.through={103,0};query.timeBasis=AlarmHistoryTimeBasis::Received;QVERIFY(matchesAlarmTransitionQuery(query,event));
  const auto publicRecord=encodeAlarmStateJson(state);QVERIFY(!QJsonDocument(publicRecord).toJson().contains("checkpoint"));
  auto evidence=publicRecord["state"].toObject()["composite"].toObject();QCOMPARE(evidence["inputs"].toArray()[1].toObject()["state"].toObject()["lastPoint"].toObject()["value"].toObject()["value"].toString(),QString("12"));
  std::optional<AlarmRuntimeRecord> restored;QVERIFY(project::AlarmRuntimePackageCodec::decodeState(project::AlarmRuntimePackageCodec::encodeState(state),project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored&&restored->state.composite);QVERIFY(encodeAlarmRuntimeRecord(*restored)==encodeAlarmRuntimeRecord(state));
  std::optional<AlarmTransitionRecord> restoredEvent;QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(project::AlarmRuntimePackageCodec::encodeTransition(event),project::ProjectPackageImportMode::BackupRestore,&restoredEvent));QVERIFY(restoredEvent&&restoredEvent->transition.composite);
  auto ack=processor.acknowledge(r,{state.state.occurrenceId,"operator","ack",{202,0}},state.state.rowVersion,[]{return true;});QVERIFY(ack);QVERIFY(ack.value().state.active&&ack.value().state.acknowledged);
  QVERIFY(processor.processBatch(update(3,b,qint64(9)),rules,{203,0}));QVERIFY(repo.records[r.ruleId].state.active); // Hysteresis belongs to source B.
  QVERIFY(processor.processBatch(update(4,a,true,true),rules,{204,0}));QVERIFY(repo.records[r.ruleId].state.indeterminate);QVERIFY(repo.records[r.ruleId].state.active);
  QVERIFY(processor.processBatch(update(5,a,false),rules,{205,0}));QVERIFY(!repo.records[r.ruleId].state.active);QVERIFY(repo.records[r.ruleId].state.acknowledged);
  AlarmStateMachine restart(r);QVERIFY(restart.restoreStale(repo.records[r.ruleId].checkpointBytes));QVERIFY(!restart.state().synchronized&&restart.state().indeterminate);
  const auto count=repo.events.size();AlarmRuntimeProcessor::State fresh;AlarmRuntimeProcessor afterRestart(repo,fresh);snapshot.nextSequence=6;snapshot.points[a.pointId]=point(a,false,105);snapshot.points[b.pointId]=point(b,qint64(9),103);
  QVERIFY(afterRestart.processBoundary(snapshot,rules));QCOMPARE(repo.events.size(),count);QVERIFY(repo.records[r.ruleId].state.acknowledged);
 }
 void timerCauseNamesExactRuleWhenTwoThresholdsShareOnePoint(){
  auto a=leaf("a","point-a"),b=leaf("b","point-b");b.kind=AlarmConditionKind::IntegerHigh;b.threshold=10;b.activationDelayMillis=100;
  auto c=b;c.ruleId="c";c.threshold=20;c.activationDelayMillis=200;auto r=combined(a,b);r.inputs.append({c.ruleId,c.pointId,c.bindingId,c.channelId});
  const QVector<AlarmRule> rules{a,b,c,r};Repository repo;AlarmRuntimeProcessor::State states;AlarmRuntimeProcessor processor(repo,states);
  realtime::PointPartitionSnapshot s;s.identity={"project","node","instance","revision","stream"};s.snapshotId="snapshot";s.sessionEpoch=1;s.nextSequence=1;s.points={{a.pointId,point(a,false)},{b.pointId,point(b,qint64(0))}};s.sourceGenerations={{a.bindingId,1},{b.bindingId,1}};
  QVERIFY(processor.processBoundary(s,rules));QVERIFY(processor.processBatch({s.identity,1,{{1,point(a,true,101)},{2,point(b,qint64(30),102)}}},rules,{200,0}));
  QVERIFY(processor.processElapsed(b,repo.records[b.ruleId].state.rowVersion,100,{201,0},[]{return true;}));QVERIFY(repo.records[r.ruleId].state.indeterminate);
  QVERIFY(processor.processElapsed(c,repo.records[c.ruleId].state.rowVersion,200,{202,0},[]{return true;}));QVERIFY(repo.records[r.ruleId].state.active);
  QCOMPARE(repo.events.last().transition.composite->triggerRuleId,c.ruleId);
 }
 void anyDoesNotHideUnknownAndFailedCommitDoesNotAdvance(){
  auto a=leaf("a","point-a"),b=leaf("b","point-b"),r=combined(a,b);r.combination=AlarmCombination::Any;
  Repository repo;AlarmRuntimeProcessor::State states;AlarmRuntimeProcessor processor(repo,states);const QVector<AlarmRule> rules{a,b,r};
  realtime::PointPartitionSnapshot s;s.identity={"project","node","instance","revision","stream"};s.snapshotId="snapshot";s.sessionEpoch=1;s.nextSequence=1;s.points={{a.pointId,point(a,false)},{b.pointId,point(b,false)}};s.sourceGenerations={{a.bindingId,1},{b.bindingId,1}};QVERIFY(processor.processBoundary(s,rules));
  auto value=point(a,true,101);realtime::PointPartitionBatch batch{s.identity,1,{{1,value}}};repo.failRule=r.ruleId;QVERIFY(!processor.processBatch(batch,rules,{200,0}));QVERIFY(!repo.records[r.ruleId].state.active);QCOMPARE(repo.records[r.ruleId].state.rowVersion,quint64(1));
  repo.failRule.clear();QVERIFY(processor.processBatch(batch,rules,{200,0}));QVERIFY(repo.records[r.ruleId].state.active);
  value=point(b,false,102);value.quality.validity=realtime::Validity::Bad;batch.updates={{2,value}};QVERIFY(processor.processBatch(batch,rules,{200,0}));QVERIFY(repo.records[r.ruleId].state.active&&repo.records[r.ruleId].state.indeterminate);
  auto proof=*repo.records[r.ruleId].state.composite;proof.operands[1].rule=b;proof.operands[1].rule.kind=AlarmConditionKind::CrossPoint;QVERIFY(encodeAlarmCompositeEvidence(proof).isEmpty());
 }
};
QTEST_GUILESS_MAIN(AlarmCrossPointTest)
#include "test_alarm_cross_point.moc"
