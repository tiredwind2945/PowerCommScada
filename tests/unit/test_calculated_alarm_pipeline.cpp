#include "powercommscada/app/CalculatedAlarmPipeline.h"
#include "powercommscada/app/CalculationRuntime.h"
#include "powercommscada/alarm/CalculatedAlarmEvidence.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <atomic>
using namespace powercommscada;
namespace {
alarm::AlarmRule rule(){alarm::AlarmRule r;r.projectId="project";r.configRevision="revision";r.ruleId="alarm";r.ruleVersion="version";r.pointId="calculated";r.severity="warning";r.guidance=QStringLiteral("");r.calculation=alarm::AlarmRule::CalculationSource{QString(64,'a'),{"input"}};return r;}
QJsonObject evidence(quint64 sequence,bool value,QString execution="execution"){
    const QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};
    return {{"schemaVersion",1},{"sourceKind","calculated"},{"projectId","project"},{"configRevision","revision"},{"pointId","calculated"},{"definitionSha256",QString(64,'a')},{"executionId",execution},{"sequence",QString::number(sequence)},{"availability","current"},{"value",QJsonObject{{"kind","singlePoint"},{"value",value}}},{"quality",quality},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds",QString::number(10+sequence)},{"nanos",123}}},{"dependencies",QJsonArray{"input"}},{"evidence",QJsonArray{QJsonObject{{"pointId","input"},{"nodeId","actual-node"},{"streamId","actual-stream"},{"sourceGeneration","1"},{"evidenceKind","snapshotBoundary"},{"nextSequence","1"},{"value",QJsonObject{{"kind","singlePoint"},{"value",false}}},{"quality",quality},{"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","10"},{"nanos",0}}}}}},{"errorCode",""}};
}
template<class T> persistence::DbResult<T> okay(T v){return persistence::DbResult<T>::success(std::move(v));}
struct State {QMutex mutex;alarm::AlarmRule configuredRule=rule();std::optional<alarm::AlarmRuntimeRecord> record;QVector<alarm::AlarmTransition> transitions;std::atomic<int> writes{0},reads{0},connections{0};std::atomic<bool> failWrite{false},holdWrite{false},wrongThread{false};QSemaphore entered,release;QThread *main=QThread::currentThread();
    std::atomic<bool> failRulesOnce{false},failReadOnce{false},failBeginOnce{false},unknownCommitOnce{false};
};
class Runtime final:public alarm::IAlarmRuntimeRepository {
public:
    explicit Runtime(std::shared_ptr<State> state):s(std::move(state)){}
    persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>> findState(const alarm::AlarmRule &)override{
        if (s->failReadOnce.exchange(false))
            return persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>>::failure(
                {persistence::DbErrorCode::Unavailable,{},"MYSQL_ALARM_STATE_READ_FAILED",true});
        QMutexLocker lock(&s->mutex);return okay(s->record);
    }
    persistence::DbResult<QVector<alarm::AlarmRuntimeRecord>> listStates(QStringView,QStringView,qsizetype,QStringView)override{return okay(QVector<alarm::AlarmRuntimeRecord>{});}
    persistence::DbResult<QVector<alarm::AlarmTransitionRecord>> listTransitions(QStringView,QStringView,QStringView,qsizetype,quint64)override{return okay(QVector<alarm::AlarmTransitionRecord>{});}
    persistence::DbResult<void> replaceState(const alarm::AlarmRuntimeRecord &record,quint64 expected,const std::optional<alarm::AlarmTransition> &transition)override{return replaceStateGuarded(record,expected,transition,[] {return true;});}
    persistence::DbResult<void> replaceStateGuarded(const alarm::AlarmRuntimeRecord &record,quint64 expected,const std::optional<alarm::AlarmTransition> &transition,const std::function<bool()> &guard)override{
        ++s->writes;
        if (s->failBeginOnce.exchange(false))
            return persistence::DbResult<void>::failure(
                {persistence::DbErrorCode::Internal,{},"MYSQL_ALARM_BEGIN_FAILED",false});
        if(s->holdWrite.exchange(false)){s->entered.release();if(!s->release.tryAcquire(1,5000))return denied();}
        QMutexLocker lock(&s->mutex);if(s->failWrite||!guard()||!alarm::validateAlarmRuntimeRecord(record)||record.state.rowVersion!=expected+1||(s->record?s->record->state.rowVersion:0)!=expected||(transition&&!alarm::validateAlarmTransition(record.rule,*transition)))return denied();s->record=record;if(transition)s->transitions.append(*transition);
        if (s->unknownCommitOnce.exchange(false))
            return persistence::DbResult<void>::failure(
                {persistence::DbErrorCode::CommitResultUnknown,{},"MYSQL_ALARM_COMMIT_UNKNOWN",false});
        return persistence::DbResult<void>::success();
    }
private:
    static persistence::DbResult<void> denied(){return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,{},"TEST_GUARD_REJECTED",false});}
    std::shared_ptr<State>s;
};
class Backend final:public app::ICalculatedAlarmBackend {
public:
    explicit Backend(std::shared_ptr<State> state):s(std::move(state)),repo(s),thread(QThread::currentThread()){++s->connections;if(thread==s->main)s->wrongThread=true;}
    ~Backend()override{if(thread!=QThread::currentThread())s->wrongThread=true;}
    persistence::DbResult<QVector<alarm::AlarmRule>> rules(QStringView,QStringView revision)override{
        ++s->reads;
        if (s->failRulesOnce.exchange(false))
            return persistence::DbResult<QVector<alarm::AlarmRule>>::failure(
                {persistence::DbErrorCode::Internal,{},"MYSQL_ALARM_RULE_LIST_FAILED",false});
        if(thread!=QThread::currentThread())s->wrongThread=true;
        return okay(revision==s->configuredRule.configRevision
            ? QVector<alarm::AlarmRule>{s->configuredRule} : QVector<alarm::AlarmRule>{});
    }
    alarm::IAlarmRuntimeRepository &runtime()override{return repo;}
private:std::shared_ptr<State>s;Runtime repo;QThread *thread;
};
app::CalculatedAlarmPipeline::BackendFactory factory(std::shared_ptr<State>s){return [s]{return persistence::DbResult<std::unique_ptr<app::ICalculatedAlarmBackend>>::success(std::make_unique<Backend>(s));};}
}
class CalculatedAlarmTest final:public QObject {
    Q_OBJECT
private slots:
    void unrelatedSourceLossKeepsCalculatedAlarmCurrent();
    void stateMachineSeparatesBaselineLiveFailureAndAcknowledgement();
    void sourceCodecAndBackupNeverInventAcquisitionIdentity();
    void orderedPipelineCommitsAndGuardFailureClosesCurrent();
    void boundedOverflowRequiresResumeAndDoesNotDropIntoCurrent();
    void executionFenceImmediatelyClosesCurrentAndAcknowledgement();
    void cacheFollowsPublicationAndExecution();
    void negativeMatchSkipsQueueAndStillChecksProof();
    void reconnectsBeforeWriteWithoutReplayingCommit();
    void rechecksExecutionAfterReconnect();
};
void CalculatedAlarmTest::unrelatedSourceLossKeepsCalculatedAlarmCurrent(){
    const auto makeSnapshot=[](QString node,QString point){
        auto snapshot=std::make_shared<realtime::PointPartitionSnapshot>();
        snapshot->identity={"project",node,"instance","revision","stream"};
        snapshot->sessionEpoch=1;snapshot->nextSequence=1;snapshot->snapshotId="snapshot";
        realtime::PointState value;value.pointId=point;value.bindingId="binding";value.channelId="channel";
        value.sourceGeneration=1;value.value=false;value.quality.validity=realtime::Validity::Good;
        value.quality.freshness=realtime::Freshness::Fresh;value.receivedTime={10,0};
        snapshot->points.insert(point,value);snapshot->sourceGenerations.insert("binding",1);return snapshot;
    };
    auto a=makeSnapshot("node-a","other"),b=makeSnapshot("node-b","input");
    rules::CalculationDefinition healthy;healthy.pointId="calculated";
    healthy.valueType=rules::CalculationValueType::Boolean;healthy.maxSkewMillis=10000;
    healthy.inputs={{"input","node-b",rules::CalculationValueType::Boolean,"",10000}};
    healthy.expression={{"op","ref"},{"pointId","input"}};
    auto affected=healthy;affected.pointId="affected";affected.inputs[0].pointId="other";
    affected.inputs[0].nodeId="node-a";affected.expression["pointId"]="other";
    const rules::CalculationConfiguration configuration{"project","revision",{healthy,affected}};
    app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
        [](QStringView,QStringView){return true;},[configuration]{return okay(QVector<rules::CalculationConfiguration>{configuration});});
    runtime.start();QTRY_VERIFY(runtime.point(u"project",u"calculated").has_value());
    auto initial=*runtime.point(u"project",u"calculated");
    auto state=std::make_shared<State>();state->configuredRule.calculation->definitionSha256=initial.result.definitionSha256;
    app::CalculatedAlarmPipeline pipeline(factory(state));
    const auto submit=[&](const app::CalculatedPointView &view){
        return pipeline.observe(app::calculatedPointJson(view),runtime.executionGuard(u"project",u"revision",view.executionId,u"calculated"),view.boundary);
    };
    QVERIFY(submit(initial));QTRY_VERIFY(pipeline.current(state->configuredRule));
    const auto writes=state->writes.load();
    a->points.clear();QTRY_VERIFY(!runtime.point(u"project",u"affected")->result.succeeded());
    QVERIFY(pipeline.current(state->configuredRule));QCOMPARE(state->writes.load(),writes);
    QCOMPARE(runtime.point(u"project",u"calculated")->executionId,initial.executionId);
    // The healthy output still emits the next genuine activation after the
    // unrelated loss, instead of treating it as a replacement baseline.
    b->points["input"].value=true;b->nextSequence=2;
    runtime.observe({b->identity,1,{{1,b->points["input"]}}});
    QTRY_VERIFY(std::get<bool>(*runtime.point(u"project",u"calculated")->result.value));
    const auto live=*runtime.point(u"project",u"calculated");QVERIFY(!live.boundary);QVERIFY(submit(live));
    QTRY_VERIFY(pipeline.current(state->configuredRule));
    {QMutexLocker lock(&state->mutex);QCOMPARE(state->transitions.size(),1);QCOMPARE(state->transitions[0].kind,alarm::AlarmTransitionKind::Activated);}
    runtime.invalidate(u"project");QVERIFY(!pipeline.current(state->configuredRule));
    pipeline.stop();runtime.stop();
}
void CalculatedAlarmTest::stateMachineSeparatesBaselineLiveFailureAndAcknowledgement(){
    auto r=rule();QVERIFY(alarm::validateAlarmRule(r));alarm::AlarmStateMachine machine(r);
    QCOMPARE(machine.prepareCalculated(evidence(1,false),{100,0}).decision,alarm::AlarmDecision::NotSynchronized);
    auto prepared=machine.prepareCalculated(evidence(1,false),{100,0},true);QCOMPARE(prepared.decision,alarm::AlarmDecision::Prepared);QVERIFY(!prepared.transition);QVERIFY(machine.commit(prepared));QVERIFY(machine.state().synchronized);
    prepared=machine.prepareCalculated(evidence(2,true),{100,0});QVERIFY(prepared.transition);QCOMPARE(prepared.transition->kind,alarm::AlarmTransitionKind::Activated);QVERIFY(alarm::validateAlarmTransition(r,*prepared.transition));QVERIFY(machine.commit(prepared));
    alarm::AlarmAcknowledgement ack{machine.state().occurrenceId,"operator","acknowledgement",{101,0}};prepared=machine.prepareAcknowledgement(ack);QVERIFY(prepared.transition);QVERIFY(machine.commit(prepared));QVERIFY(machine.state().acknowledged);
    prepared=machine.prepareCalculated(evidence(3,false),{102,0});QVERIFY(prepared.transition);QCOMPARE(prepared.transition->kind,alarm::AlarmTransitionKind::Recovered);QVERIFY(prepared.state.acknowledged);QVERIFY(machine.commit(prepared));
    auto bad=evidence(4,false);bad["availability"]="unavailable";bad["value"]=QJsonValue::Null;bad["errorCode"]="CALCULATION_INPUT_EXPIRED";auto quality=bad["quality"].toObject();quality["validity"]="bad";quality["freshness"]="unknown";bad["quality"]=quality;
    prepared=machine.prepareCalculated(bad,{103,0});QVERIFY(!prepared.transition);QVERIFY(machine.commit(prepared));QVERIFY(!machine.state().synchronized);
    QCOMPARE(machine.prepareCalculated(evidence(5,true),{104,0}).decision,alarm::AlarmDecision::NotSynchronized);
    prepared=machine.prepareCalculated(evidence(5,true),{104,0},true);QVERIFY(!prepared.transition);QVERIFY(machine.commit(prepared));QVERIFY(machine.state().active);
    prepared=machine.prepareCalculated(evidence(7,false),{105,0});QCOMPARE(prepared.decision,alarm::AlarmDecision::ResyncRequired);QVERIFY(!prepared.transition);QVERIFY(machine.commit(prepared));
    auto bytes=machine.checkpoint();QVERIFY(!bytes.isEmpty());alarm::AlarmState state;QVERIFY(alarm::AlarmStateMachine::decodeCheckpoint(r,bytes,&state));QVERIFY(state.calculationEvidence);QVERIFY(state.identity.nodeId.isEmpty());
    alarm::AlarmStateMachine restarted(r);QVERIFY(restarted.restoreStale(bytes));QVERIFY(!restarted.state().synchronized);
    QCOMPARE(restarted.prepareCalculated(evidence(1,true,"new-execution"),{106,0}).decision,alarm::AlarmDecision::ContextMismatch);
    prepared=restarted.prepareCalculated(evidence(1,true,"new-execution"),{106,0},true);QVERIFY(!prepared.transition);QVERIFY(restarted.commit(prepared));
}
void CalculatedAlarmTest::sourceCodecAndBackupNeverInventAcquisitionIdentity(){
    auto r=rule();auto bytes=alarm::encodeAlarmRule(r);auto json=QJsonDocument::fromJson(bytes).object();QCOMPARE(json["schemaVersion"].toInt(),10);QVERIFY(!json.contains("nodeId"));QVERIFY(!json.contains("bindingId"));alarm::AlarmRule decoded;QVERIFY(alarm::decodeAlarmRule(bytes,&decoded));QCOMPARE(alarm::alarmRuleFingerprint(decoded),alarm::alarmRuleFingerprint(r));
    auto forged=r;forged.nodeId="fake-center";QVERIFY(!alarm::validateAlarmRule(forged));forged=r;forged.activationDelayMillis=1;QVERIFY(!alarm::validateAlarmRule(forged));
    alarm::AlarmStateMachine machine(r);auto prepared=machine.prepareCalculated(evidence(1,false),{100,0},true);QVERIFY(machine.commit(prepared));prepared=machine.prepareCalculated(evidence(2,true),{100,0});QVERIFY(prepared.transition);alarm::AlarmRuntimeRecord record{r,prepared.state,machine.checkpoint(prepared)};QVERIFY(alarm::validateAlarmRuntimeRecord(record));
    const auto publicState=alarm::encodeAlarmStateJson(record)["state"].toObject();QVERIFY(publicState.contains("calculationEvidence"));QVERIFY(!publicState.contains("identity"));QVERIFY(!publicState.contains("lastPoint"));
    std::optional<alarm::AlarmRuntimeRecord> restored;const auto package=project::AlarmRuntimePackageCodec::encodeState(record);QVERIFY(project::AlarmRuntimePackageCodec::decodeState(package,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QCOMPARE(restored->checkpointBytes,record.checkpointBytes);
    QVERIFY(project::AlarmRuntimePackageCodec::decodeState(package,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    alarm::AlarmTransitionRecord transition{1,r,*prepared.transition};const auto wire=alarm::encodeAlarmTransitionRecord(transition);QVERIFY(!wire.isEmpty());alarm::AlarmTransitionRecord original;QVERIFY(alarm::decodeAlarmTransitionRecord(wire,&original));QVERIFY(original.transition.identity.nodeId.isEmpty());QVERIFY(!alarm::encodeAlarmTransitionJson(original)["transition"].toObject().contains("point"));
    auto tampered=QJsonDocument::fromJson(wire).object();auto event=tampered["transition"].toObject();event["nodeId"]="fake";tampered["transition"]=event;QVERIFY(!alarm::decodeAlarmTransitionRecord(QJsonDocument(tampered).toJson(QJsonDocument::Compact),&original));
}
void CalculatedAlarmTest::orderedPipelineCommitsAndGuardFailureClosesCurrent(){
    auto state=std::make_shared<State>();app::CalculatedAlarmPipeline pipeline(factory(state));const auto allow=[] {return true;};
    QVERIFY(pipeline.observe(evidence(1,false),allow,true));QTRY_VERIFY(pipeline.current(rule()));
    // Evidence can retain one static snapshot input; only trusted boundary context suppresses transitions.
    QVERIFY(pipeline.observe(evidence(2,true),allow,false));QTRY_VERIFY(pipeline.current(rule()));{QMutexLocker lock(&state->mutex);QCOMPARE(state->transitions.size(),1);}
    quint64 version=0;QString occurrence;{QMutexLocker lock(&state->mutex);version=state->record->state.rowVersion;occurrence=state->record->state.occurrenceId;}
    auto acknowledgement=pipeline.acknowledge(rule(),{occurrence,"operator","ack",{100,0}},version,allow);QTRY_VERIFY(acknowledgement.isFinished());QVERIFY(acknowledgement.result());
    state->failWrite=true;QVERIFY(pipeline.observe(evidence(3,false),allow));QTRY_VERIFY(pipeline.failureCount()>0);QVERIFY(!pipeline.current(rule()));{QMutexLocker lock(&state->mutex);QCOMPARE(state->transitions.size(),2);QVERIFY(state->record->state.active);}
    pipeline.stop();state->failWrite=false;pipeline.resume();QVERIFY(pipeline.observe(evidence(1,false,"restart"),allow,true));QTRY_VERIFY(pipeline.current(rule()));QVERIFY(!state->wrongThread);pipeline.stop();
}
void CalculatedAlarmTest::executionFenceImmediatelyClosesCurrentAndAcknowledgement(){
    auto state=std::make_shared<State>();std::atomic<bool> live{true};app::CalculatedAlarmPipeline pipeline(factory(state));const auto proof=[&]{return live.load();};
    QVERIFY(pipeline.observe(evidence(1,false),proof,true));QTRY_VERIFY(pipeline.current(rule()));QVERIFY(pipeline.observe(evidence(2,true),proof));QTRY_VERIFY(pipeline.current(rule()));
    const auto writes=state->writes.load();quint64 version=0;QString occurrence;{QMutexLocker lock(&state->mutex);version=state->record->state.rowVersion;occurrence=state->record->state.occurrenceId;}
    // A harmless duplicate keeps the last committed live state, without another write.
    QVERIFY(pipeline.observe(evidence(2,true),proof));QTRY_VERIFY(pipeline.current(rule()));QCOMPARE(state->writes.load(),writes);
    live=false;QVERIFY(!pipeline.current(rule()));auto denied=pipeline.acknowledge(rule(),{occurrence,"operator","expired-execution-ack",{100,0}},version,[]{return true;});QTRY_VERIFY(denied.isFinished());QVERIFY(!denied.result());QCOMPARE(state->writes.load(),writes);pipeline.stop();
}
void CalculatedAlarmTest::boundedOverflowRequiresResumeAndDoesNotDropIntoCurrent(){
    auto state=std::make_shared<State>();state->holdWrite=true;app::CalculatedAlarmPipeline pipeline(factory(state));QVERIFY(pipeline.observe(evidence(1,false),[] {return true;},true));QVERIFY(state->entered.tryAcquire(1,3000));
    for(quint64 i=2;i<quint64(app::CalculatedAlarmPipeline::MaximumPendingJobs)+2;++i)QVERIFY(pipeline.observe(evidence(i,bool(i%2)),[] {return true;}));
    QVERIFY(!pipeline.observe(evidence(999,true),[] {return true;}));QVERIFY(pipeline.rejectedCount()>0);QVERIFY(!pipeline.current(rule()));state->release.release();pipeline.stop();QVERIFY(!pipeline.current(rule()));
    pipeline.resume();QVERIFY(pipeline.observe(evidence(1,false,"new"),[] {return true;},true));QTRY_VERIFY(pipeline.current(rule()));pipeline.stop();
}
void CalculatedAlarmTest::cacheFollowsPublicationAndExecution()
{
    auto state=std::make_shared<State>();
    app::CalculatedAlarmPipeline pipeline(factory(state));
    const auto allow=[] { return true; };
    QVERIFY(pipeline.observe(evidence(1,false),allow,true));
    QVERIFY(pipeline.observe(evidence(2,true),allow));
    QTRY_VERIFY(pipeline.current(rule()));
    quint64 version;
    QString occurrence;
    {
        QMutexLocker lock(&state->mutex);
        version=state->record->state.rowVersion;
        occurrence=state->record->state.occurrenceId;
    }
    auto ack=pipeline.acknowledge(rule(),{occurrence,"operator","ack",{100,0}},version,allow);
    QTRY_VERIFY(ack.isFinished());
    QVERIFY(ack.result());
    QVERIFY(pipeline.observe(evidence(3,false),allow));
    QTRY_VERIFY(pipeline.current(rule()));
    QCOMPARE(state->connections.load(),1);
    QCOMPARE(state->reads.load(),1);
    {
        QMutexLocker lock(&state->mutex);
        QCOMPARE(state->transitions.size(),3);
        QCOMPARE(state->transitions[0].kind,alarm::AlarmTransitionKind::Activated);
        QCOMPARE(state->transitions[1].kind,alarm::AlarmTransitionKind::Acknowledged);
        QCOMPARE(state->transitions[2].kind,alarm::AlarmTransitionKind::Recovered);
        QVERIFY(state->record->state.acknowledged);
    }
    QVERIFY(pipeline.observe(evidence(1,true,"replacement"),allow,true));
    QTRY_VERIFY(pipeline.current(rule()));
    QCOMPARE(state->reads.load(),2);
    {
        QMutexLocker lock(&state->mutex);
        QCOMPARE(state->transitions.size(),3); // a new execution is a baseline
    }
    const auto before=state->writes.load();
    auto empty=evidence(1,false,"new");
    empty["configRevision"]="empty-revision";
    QVERIFY(pipeline.observe(empty,allow,true));
    QTRY_COMPARE(state->reads.load(),3);
    QTRY_VERIFY(!pipeline.current(rule()));
    // A FIFO fence for this source, without another SQL rule lookup.
    auto fence=pipeline.acknowledge(rule(),{occurrence,"operator","old-ack",{100,0}},version,allow);
    QTRY_VERIFY(fence.isFinished());
    QVERIFY(!fence.result());
    QCOMPARE(state->writes.load(),before);
    QVERIFY(pipeline.observe(evidence(1,false,"return"),allow,true));
    QTRY_VERIFY(pipeline.current(rule()));
    QCOMPARE(state->reads.load(),4);
    QCOMPARE(pipeline.failureCount(),quint64(0));
    pipeline.stop();
    QVERIFY(!state->wrongThread);
}

void CalculatedAlarmTest::negativeMatchSkipsQueueAndStillChecksProof()
{
    auto state=std::make_shared<State>();
    std::atomic<int> proofs{0};
    app::CalculatedAlarmPipeline pipeline(factory(state));
    const auto empty=[](quint64 sequence) {
        auto sample=evidence(sequence,false,"no-match");
        sample["pointId"]="unrelated";
        return sample;
    };
    const auto allow=[] { return true; };
    QVERIFY(pipeline.observe(empty(1),allow,true));
    // Completion of the next job proves that the first result has reached
    // the cache. Hold a real SQL write to keep the worker occupied.
    state->holdWrite=true;
    QVERIFY(pipeline.observe(evidence(1,false),allow,true));
    QVERIFY(state->entered.tryAcquire(1,3000));
    for (quint64 n=2;n<=257;++n)
        QVERIFY(pipeline.observe(empty(n),[&] { ++proofs; return true; }));
    QCOMPARE(proofs.load(),256);
    QCOMPARE(state->reads.load(),1);
    QCOMPARE(pipeline.rejectedCount(),quint64(0));
    state->release.release();
    QTRY_VERIFY(pipeline.current(rule()));
    QVERIFY(pipeline.observe(empty(258),[] {return false;}));
    QTRY_COMPARE(pipeline.failureCount(),quint64(1));
    QVERIFY(pipeline.current(rule()));
    pipeline.stop();
    QVERIFY(!state->wrongThread);
}

void CalculatedAlarmTest::reconnectsBeforeWriteWithoutReplayingCommit()
{
    auto state=std::make_shared<State>();
    app::CalculatedAlarmPipeline pipeline(factory(state));
    const auto allow=[] { return true; };
    state->failRulesOnce=true;
    state->failReadOnce=true;
    QVERIFY(pipeline.observe(evidence(1,false),allow,true));
    QTRY_VERIFY(pipeline.current(rule()));
    QCOMPARE(state->connections.load(),3);
    QCOMPARE(state->reads.load(),2);

    state->failBeginOnce=true;
    QVERIFY(pipeline.observe(evidence(2,true),allow));
    QTRY_VERIFY(pipeline.current(rule()));
    QCOMPARE(state->connections.load(),4);
    quint64 version;
    QString occurrence;
    {
        QMutexLocker lock(&state->mutex);
        QCOMPARE(state->transitions.size(),1);
        QCOMPARE(state->transitions.first().kind,alarm::AlarmTransitionKind::Activated);
        occurrence=state->record->state.occurrenceId;
        version=state->record->state.rowVersion;
    }
    state->failBeginOnce=true;
    auto ack=pipeline.acknowledge(rule(),{occurrence,"operator","ack",{100,0}},version,allow);
    QTRY_VERIFY(ack.isFinished());
    QVERIFY(ack.result());
    QCOMPARE(state->connections.load(),5);
    QCOMPARE(pipeline.failureCount(),quint64(0));

    // The server committed recovery but its reply was lost. Do not replay it.
    const auto writes=state->writes.load();
    state->unknownCommitOnce=true;
    QVERIFY(pipeline.observe(evidence(3,false),allow));
    QTRY_COMPARE(pipeline.failureCount(),quint64(1));
    QVERIFY(!pipeline.current(rule()));
    pipeline.stop();
    QCOMPARE(state->writes.load(),writes+1);
    QCOMPARE(state->connections.load(),5);
    QCOMPARE(state->transitions.size(),3);
    QCOMPARE(state->transitions[1].kind,alarm::AlarmTransitionKind::Acknowledged);
    QCOMPARE(state->transitions[2].kind,alarm::AlarmTransitionKind::Recovered);
    QVERIFY(!state->wrongThread);
}

void CalculatedAlarmTest::rechecksExecutionAfterReconnect()
{
    auto state=std::make_shared<State>();
    app::CalculatedAlarmPipeline pipeline(factory(state));
    QVERIFY(pipeline.observe(evidence(1,false),[]{ return true; },true));
    QTRY_VERIFY(pipeline.current(rule()));
    state->failBeginOnce=true;
    QVERIFY(pipeline.observe(evidence(2,true),[state]{ return state->connections.load()==1; }));
    QTRY_COMPARE(pipeline.failureCount(),quint64(1));
    QVERIFY(!pipeline.current(rule()));
    pipeline.stop();
    QCOMPARE(state->connections.load(),2);
    QCOMPARE(state->writes.load(),2); // baseline and failed BEGIN only
    QVERIFY(state->transitions.isEmpty());
}

QTEST_GUILESS_MAIN(CalculatedAlarmTest)
#include "test_calculated_alarm_pipeline.moc"
