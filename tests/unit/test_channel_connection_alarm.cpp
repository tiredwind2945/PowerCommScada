#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada;
using namespace alarm;
namespace {

AlarmRule rule() {
    AlarmRule r;r.projectId="project";r.configRevision="revision";r.nodeId="node";r.pointId="point";
    r.bindingId="binding";r.channelId="channel";r.ruleId="channel-loss";r.ruleVersion="v1";
    r.kind=AlarmConditionKind::ChannelConnectionLost;r.severity="warning";r.activationDelayMillis=1000;return r;
}
AlarmConnectionEvidence evidence(QString state,quint64 sequence,qint64 seconds=100,quint64 generation=1,quint64 epoch=7) {
    QJsonObject proof{{"projectId","project"},{"nodeId","node"},{"instanceId","forward-instance"},{"configRevision","revision"},
        {"sessionEpoch",QString::number(epoch)},{"sequence",QString::number(sequence)},
        {"requestId","50eb1fd8-1334-442f-a228-897852c0898d"},{"sampledTime",QJsonObject{{"seconds",QString::number(seconds-10)},{"nanos",123456789}}},
        {"channel",QJsonObject{{"channelId","channel"},{"generation",QString::number(generation)},{"state",state}}}};
    const bool running=state==u"running";
    using R=integration::forward_::ForwardSessionCloseReason;
    return {"runtime",epoch,running,{seconds,0},running?R::None:state==u"disconnected"?R::TransportDisconnected:R::ConfigurationChanged,proof};
}
class Repository final:public IAlarmRuntimeRepository {
public:
    std::optional<AlarmRuntimeRecord> state;QVector<AlarmTransitionRecord> events;bool fail=false;
    persistence::DbResult<std::optional<AlarmRuntimeRecord>> findState(const AlarmRule &) override{return decltype(findState(rule()))::success(state);}
    persistence::DbResult<QVector<AlarmRuntimeRecord>> listStates(QStringView,QStringView,qsizetype,QStringView) override{return persistence::DbResult<QVector<AlarmRuntimeRecord>>::success({});}
    persistence::DbResult<QVector<AlarmTransitionRecord>> listTransitions(QStringView,QStringView,QStringView,qsizetype,quint64) override{return persistence::DbResult<QVector<AlarmTransitionRecord>>::success(events);}
    persistence::DbResult<void> replaceState(const AlarmRuntimeRecord &next,quint64 expected,const std::optional<AlarmTransition> &event) override{
        using R=persistence::DbResult<void>;
        if(fail)return R::failure({persistence::DbErrorCode::Unavailable,"injected","INJECTED",false});
        if((state?state->state.rowVersion:0)!=expected||!validateAlarmRuntimeRecord(next)||(event&&!validateAlarmTransition(next.rule,*event)))
            return R::failure({persistence::DbErrorCode::InvalidData,"invalid","INVALID",false});
        state=next;if(event)events.append({quint64(events.size()+1),next.rule,*event});return R::success();
    }
};
}

class ChannelConnectionAlarmTest:public QObject {
 Q_OBJECT
private slots:
 void versionScopeAndRoundTrip(){
    auto r=rule();QVERIFY(validateAlarmRule(r));AlarmRule decoded;
    const auto bytes=encodeAlarmRule(r);QCOMPARE(QJsonDocument::fromJson(bytes)["schemaVersion"].toInt(),9);
    QVERIFY(decodeAlarmRule(bytes,&decoded));QCOMPARE(alarmRuleFingerprint(r),alarmRuleFingerprint(decoded));
    for(int version:{1,3,6,8}){auto value=QJsonDocument::fromJson(bytes).object();value["schemaVersion"]=version;QVERIFY(!decodeAlarmRule(QJsonDocument(value).toJson(),&decoded));}
    auto e=evidence("disconnected",9007199254740993ULL);AlarmConnectionEvidence copy;
    QVERIFY(decodeAlarmConnectionEvidence(encodeAlarmConnectionEvidence(e),&copy));QCOMPARE(alarmConnectionSequence(copy),9007199254740993ULL);
    QCOMPARE(encodeAlarmConnectionEvidence(copy),encodeAlarmConnectionEvidence(e));QVERIFY(alarmConnectionMatches(r,e));
    auto json=encodeAlarmConnectionEvidence(e);json["schemaVersion"]=1;QVERIFY(!decodeAlarmConnectionEvidence(json,&copy));
    e.connected=true;QVERIFY(!validateAlarmConnectionEvidence(e));e=evidence("running",1);(*e.channel)["configRevision"]="other";QVERIFY(!alarmConnectionMatches(r,e));
    auto node=r;node.kind=AlarmConditionKind::NodeConnectionLost;QVERIFY(!alarmConnectionMatches(node,evidence("running",1)));
    QVERIFY(!ordinaryCompositeSource(r));r.inhibition=AlarmInhibition{"gate","p2","b2","c2"};QVERIFY(!validateAlarmRule(r));
 }
 void occurrenceAckRecoveryAndBackup(){
    AlarmStateMachine m(rule());auto step=m.prepareConnection(evidence("running",1),{100,0});QVERIFY(m.commit(step));QVERIFY(!step.transition);
    step=m.prepareConnection(evidence("disconnected",2,101),{101,0});QVERIFY(m.commit(step));QVERIFY(m.state().pendingActive);
    // Later probes refresh proof, retaining the first continuously observed phase.
    step=m.prepareConnection(evidence("disconnected",3,102),{102,0});QVERIFY(m.commit(step));QCOMPARE(m.state().connection->observedTime.seconds,101);
    QCOMPARE(m.prepareElapsed(m.state().rowVersion,999,{102,0}).decision,AlarmDecision::DuplicateOrOld);
    step=m.prepareElapsed(m.state().rowVersion,1000,{102,0});QVERIFY(step.transition);QVERIFY(validateAlarmTransition(rule(),*step.transition));QVERIFY(m.commit(step));
    const auto occurrence=m.state().occurrenceId;QVERIFY(m.state().active);QVERIFY(!m.state().lastPoint);
    AlarmRuntimeRecord record{rule(),m.state(),m.checkpoint()};QVERIFY(validateAlarmRuntimeRecord(record));
    std::optional<AlarmRuntimeRecord> restored;
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(project::AlarmRuntimePackageCodec::encodeState(record),project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
    std::optional<AlarmTransitionRecord> event;
    QVERIFY(project::AlarmRuntimePackageCodec::decodeTransition(project::AlarmRuntimePackageCodec::encodeTransition({1,rule(),*step.transition}),project::ProjectPackageImportMode::BackupRestore,&event));QVERIFY(event);
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(project::AlarmRuntimePackageCodec::encodeState(record),project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    step=m.prepareAcknowledgement({occurrence,"operator","ack",{103,0}});QVERIFY(m.commit(step));QVERIFY(m.state().active);
    step=m.prepareConnection(evidence("running",4,104),{104,0});QVERIFY(step.transition);QCOMPARE(step.transition->kind,AlarmTransitionKind::Recovered);QVERIFY(validateAlarmTransition(rule(),*step.transition));QVERIFY(m.commit(step));
    QVERIFY(!m.state().active);QVERIFY(m.state().acknowledged);QCOMPARE(m.state().occurrenceId,occurrence);
 }
 void managementUnknownAndGeneration(){
    for(const auto &state:{"stopped","starting","connecting","initializing","stopping","error","unavailable"}){
        AlarmStateMachine m(rule());QVERIFY(m.commit(m.prepareConnection(evidence("running",1),{100,0})));
        QVERIFY(m.commit(m.prepareConnection(evidence("disconnected",2,101),{101,0})));
        QVERIFY(m.commit(m.prepareConnection(evidence(state,3,102,QString(state)=="unavailable"?0:1),{102,0})));
        QVERIFY(m.state().indeterminate);QVERIFY(!m.state().pendingActive);QVERIFY(!m.state().active);
        QVERIFY(m.commit(m.prepareConnection(evidence("disconnected",4,103),{103,0})));QVERIFY(m.state().indeterminate);QVERIFY(!m.state().pendingActive);
    }
    AlarmStateMachine m(rule());QVERIFY(m.commit(m.prepareConnection(evidence("disconnected",1),{100,0})));QVERIFY(m.state().indeterminate);
    QVERIFY(m.commit(m.prepareConnection(evidence("running",2,101),{101,0})));
    QCOMPARE(m.prepareConnection(evidence("disconnected",2,102),{102,0}).decision,AlarmDecision::DuplicateOrOld);
    QVERIFY(m.commit(m.prepareConnection(evidence("disconnected",3,102,2),{102,0})));QVERIFY(m.state().indeterminate);
    QVERIFY(m.commit(m.prepareConnection(evidence("running",4,103,2),{103,0})));
    QCOMPARE(m.prepareConnection(evidence("disconnected",5,104,1),{104,0}).decision,AlarmDecision::DuplicateOrOld);
    QVERIFY(m.commit(m.prepareConnection(evidence("disconnected",5,104,2,8),{104,0})));QVERIFY(m.state().indeterminate);
 }
 void staleRestartAndPersistenceFailure(){
    Repository repo;AlarmRuntimeProcessor::State state;int actions=0;AlarmRuntimeProcessor p(repo,state,[&](const auto &,quint64){++actions;});
    QVERIFY(p.processConnection({rule()},evidence("running",1),{100,0}));
    QVERIFY(p.processConnection({rule()},evidence("disconnected",2,101),{101,0}));
    auto version=repo.state->state.rowVersion;
    int proofChecks=0;const auto raced=p.processElapsed(rule(),version,1000,{102,0},[&]{return ++proofChecks==1;});
    QVERIFY(!raced);QCOMPARE(raced.error().code,persistence::DbErrorCode::Conflict);QCOMPARE(raced.error().diagnosticCode,QString("ALARM_EVIDENCE_EXPIRED"));
    QCOMPARE(repo.state->state.rowVersion,version);QVERIFY(!repo.state->state.active);
    QVERIFY(!p.processElapsed(rule(),version,1000,{102,0},[]{return false;}));QVERIFY(!repo.state->state.active);
    repo.fail=true;QVERIFY(!p.processElapsed(rule(),version,1000,{102,0},[]{return true;}));QCOMPARE(repo.state->state.rowVersion,version);
    repo.fail=false;QVERIFY(p.processElapsed(rule(),version,1000,{102,0},[]{return true;}));QCOMPARE(repo.events.size(),1);QCOMPARE(actions,0);
    const auto occurrence=repo.state->state.occurrenceId;
    QVERIFY(p.staleConnection(rule()));QVERIFY(repo.state->state.active);QVERIFY(!repo.state->state.synchronized);
    AlarmRuntimeProcessor::State restart;AlarmRuntimeProcessor restored(repo,restart);
    QVERIFY(restored.processConnection({rule()},evidence("disconnected",3,103),{103,0}));QVERIFY(repo.state->state.indeterminate);QVERIFY(repo.state->state.active);QCOMPARE(repo.events.size(),1);
    QVERIFY(restored.acknowledge(rule(),{occurrence,"operator","ack",{104,0}},repo.state->state.rowVersion,[]{return true;}));
    QVERIFY(restored.processConnection({rule()},evidence("running",4,105),{105,0}));QVERIFY(!repo.state->state.active);QVERIFY(repo.state->state.acknowledged);QCOMPARE(repo.events.size(),3);
 }
 void publicCurrentGateAndClone(){
    auto e=evidence("running",1);QJsonObject current{{"schemaVersion",1},{"status","current"},{"reason",""},{"evidence",*e.channel},
        {"receivedTime",QJsonObject{{"seconds","100"},{"nanos",0}}},{"validForMillis",6000}};
    AlarmConnectionEvidence decoded;QVERIFY(currentChannelAlarmEvidence(rule(),current,u"runtime",&decoded));
    for(auto value:{QJsonValue(0),QJsonValue(6001),QJsonValue(0.5)}){auto bad=current;bad["validForMillis"]=value;QVERIFY(!currentChannelAlarmEvidence(rule(),bad,u"runtime",&decoded));}
    for(const auto &status:{"unknown","stale"}){auto bad=current;bad["status"]=status;QVERIFY(!currentChannelAlarmEvidence(rule(),bad,u"runtime",&decoded));}
    auto bad=current;bad["extra"]=true;QVERIFY(!currentChannelAlarmEvidence(rule(),bad,u"runtime",&decoded));
    project::ReferenceRewriteMap rewrites;
    for(const auto &entry:{std::pair{u"project",u"project"},std::pair{u"projectRevision",u"revision"},std::pair{u"logicalPoint",u"point"},std::pair{u"sourceBinding",u"binding"},std::pair{u"channel",u"channel"},std::pair{u"alarmRule",u"channel-loss"}})
        QVERIFY(rewrites.add(entry.first,entry.second,QString::fromUtf16(entry.second)+"-copy"));
    AlarmRuleRecord copy;QVERIFY(project::AlarmRulePackageCodec::decode(project::AlarmRulePackageCodec::encode({rule(),true,1},project::PackageCoverage::FullBackup),project::ProjectPackageImportMode::Clone,rewrites,&copy));
    QVERIFY(!copy.enabled);QCOMPARE(copy.rule.nodeId,QString("unassigned"));QCOMPARE(copy.rule.channelId,QString("channel-copy"));
 }
};
QTEST_APPLESS_MAIN(ChannelConnectionAlarmTest)
#include "test_channel_connection_alarm.moc"
