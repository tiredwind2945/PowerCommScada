#include "powercommscada/app/AutomaticScenePipeline.h"
#include "powercommscada/app/ControlFeedbackPipeline.h"
#include <QTest>
#include <QMap>
#include <QSemaphore>
#include <atomic>
using namespace powercommscada;
using namespace control;
using persistence::DbResult;
using persistence::DbErrorCode;
namespace {
ControlTargetSet targetSet(){
 ControlTarget target;target.targetId="fan";target.equipmentId="fan-1";target.nodeId="node";target.pointId="point";target.targetBindingId="binding";
 target.configRevision="revision";target.sourceGeneration="7";target.enabled=true;target.approvalRequired=false;
 ControlTarget second=target;second.targetId="fan2";second.equipmentId="fan-2";second.pointId="point2";second.targetBindingId="binding2";
 ControlTargetSet set;set.projectId="project";set.revisionId="revision";set.targets={target,second};
 set.scenes={{"vent","通风",true,{{"fan",{}},{"fan2",{}}},ControlSceneTrigger{"pointBoolean","rules","node","point","binding","","true"}}};return set;
}
class FakeRepository final:public IControlRepository {
public:
    ControlTargetSet published=targetSet();
    QMap<QString,ControlCommand> commands;
    int writes=0,audits=0;
    bool unavailable=false,auditFailure=false,unknownCreate=false,unknownTransition=false;
    std::function<void()> afterIntent;
    std::function<void()> feedbackDone;
    std::function<void(const ControlCommand &)> afterTransition;
    template<typename T> DbResult<T> failed(DbErrorCode code=DbErrorCode::Unavailable){return DbResult<T>::failure({code,{},"TEST_STORAGE_FAILURE",false});}
    DbResult<std::optional<ControlTargetSet>> findTargets(QStringView p,QStringView r)override{
        if(unavailable)return failed<std::optional<ControlTargetSet>>();
        return DbResult<std::optional<ControlTargetSet>>::success(p==published.projectId&&r==published.revisionId?std::optional<ControlTargetSet>{published}:std::nullopt);
    }
    DbResult<std::optional<ControlTargetSet>> findPublishedTargets(QStringView p)override{return findTargets(p,published.revisionId);}
    DbResult<ControlTargetSet> saveDraft(const ControlTargetSet&s,quint64,quint64,QStringView,QStringView,std::function<bool()>)override{
        return DbResult<ControlTargetSet>::success(s);
    }
    DbResult<std::optional<ControlCommand>> findCommand(QStringView p,QStringView id)override{
        if(unavailable)return failed<std::optional<ControlCommand>>();
        auto found=commands.constFind(id.toString());
        return DbResult<std::optional<ControlCommand>>::success(found!=commands.cend()&&found->projectId==p?std::optional<ControlCommand>{*found}:std::nullopt);
    }
    DbResult<std::optional<ControlCommand>> findByIdempotency(QStringView p,QStringView actor,QStringView key)override{
        if(unavailable)return failed<std::optional<ControlCommand>>();
        for(const auto &command:commands)if(command.projectId==p&&command.actor.actorId==actor&&command.idempotencyKey==key)
            return DbResult<std::optional<ControlCommand>>::success(command);
        return DbResult<std::optional<ControlCommand>>::success(std::nullopt);
    }
    DbResult<QVector<ControlCommand>> listCommands(QStringView p,int limit)override{
        QVector<ControlCommand> results;for(const auto &command:commands)if(command.projectId==p&&results.size()<limit)results.append(command);
        return DbResult<QVector<ControlCommand>>::success(results);
    }
    DbResult<QVector<ControlCommand>> pendingFeedback(QStringView project={})override{
        QVector<ControlCommand> result;for(const auto &c:commands)if(c.status==ControlStatus::Sent&&(project.isEmpty()||c.projectId==project))result.append(c);return DbResult<QVector<ControlCommand>>::success(result);
    }
    DbResult<ControlCommand> createCommand(const ControlCommand &command,int maximumPending,std::function<bool()> authorize)override{
        if(unknownCreate)return failed<ControlCommand>(DbErrorCode::CommitResultUnknown);
        if(unavailable||auditFailure)return failed<ControlCommand>();
        if(!validateControlCommand(command)||command.archived)return failed<ControlCommand>(DbErrorCode::InvalidData);
        auto prior=findByIdempotency(command.projectId,command.actor.actorId,command.idempotencyKey);
        if(prior.value())return sameControlCommandIdentity(*prior.value(),command)?DbResult<ControlCommand>::success(*prior.value()):failed<ControlCommand>(DbErrorCode::Conflict);
        if(commands.contains(command.commandId))return failed<ControlCommand>(DbErrorCode::Conflict);
        int pending=0;for(const auto &c:commands)if(!c.archived&&!controlStatusTerminal(c.status))++pending;
        if(pending>=maximumPending)return failed<ControlCommand>(DbErrorCode::CapacityExceeded);
        if(authorize&&!authorize())return failed<ControlCommand>(DbErrorCode::PermissionDenied);
        ++writes;++audits;commands[command.commandId]=command;return DbResult<ControlCommand>::success(command);
    }
    DbResult<ControlCommand> transitionCommand(const ControlCommand&next,quint64 expected,std::function<bool()> authorize)override{
        if(unknownTransition)return failed<ControlCommand>(DbErrorCode::CommitResultUnknown);
        if(unavailable||auditFailure)return failed<ControlCommand>();
        const auto found=commands.constFind(next.commandId);
        if(found==commands.cend()||found->rowVersion!=expected)return failed<ControlCommand>(DbErrorCode::Conflict);
        if(!validateControlCommand(next)||next.archived||found->archived||next.rowVersion!=expected+1
            ||!sameControlCommandIdentity(*found,next)||!controlTransitionAllowed(found->status,next.status))return failed<ControlCommand>(DbErrorCode::InvalidData);
        if(authorize&&!authorize())return failed<ControlCommand>(DbErrorCode::PermissionDenied);
        ++writes;++audits;commands[next.commandId]=next;
        if(afterTransition)afterTransition(next);
        if(controlStatusTerminal(next.status)&&feedbackDone)feedbackDone();
        if(next.status==ControlStatus::Dispatching&&afterIntent){auto callback=std::move(afterIntent);afterIntent={};callback();}
        return DbResult<ControlCommand>::success(next);
    }
    DbResult<quint64> reconcileInterrupted(const QDateTime&time)override{
        quint64 changed=0;
        for(auto &c:commands){
            if(c.archived||controlStatusTerminal(c.status))continue;
            if(c.status==ControlStatus::Dispatching||c.status==ControlStatus::Sent){c.status=ControlStatus::ResultUnknown;c.reasonCode="COMMAND_RESULT_UNKNOWN";}
            else if(time>=c.deadlineUtc){c.status=ControlStatus::Expired;c.reasonCode="CONTROL_EXPIRED";}
            else continue;
            c.updatedAtUtc=time;++c.rowVersion;++changed;++audits;
        }
        return DbResult<quint64>::success(changed);
    }
};

struct Shared { FakeRepository repository;std::atomic<int> sends{0},rejects{0};bool unknown=false,revoke=false,allow=true,protocol=false,provideFeedback=false;std::function<void()> afterSend; };
class Backend final:public app::IControlHttpBackend {
 Shared &s;
public:
 explicit Backend(Shared &state):s(state){}
 IControlRepository &repository()override{return s.repository;}
 std::optional<ControlActor> systemActor(QStringView,QStringView)override{return ControlActor{"rules",{},1,true};}
 bool authorize(const ControlActor&a,QStringView,const ControlTarget&,QStringView,const QDateTime&)override{return s.allow&&a.system;}
 DbResult<void> recordRejected(const ControlActor&,QStringView,QStringView,QStringView,QStringView,QStringView,QStringView)override{++s.rejects;return DbResult<void>::success();}
};
realtime::PointPartitionBatch batch(bool value,quint64 seq){
 realtime::PointPartitionBatch b;b.identity.projectId="project";b.identity.nodeId="node";b.identity.configRevision="revision";b.identity.instanceId="instance";b.identity.streamId="stream";b.sessionEpoch=5;
 realtime::PointState p;p.pointId="point";p.bindingId="binding";p.sourceGeneration=7;p.value=value;p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;
 p.receivedTime={QDateTime::currentSecsSinceEpoch(),0};b.updates={{seq,p}};return b;
}
std::unique_ptr<app::AutomaticScenePipeline> pipeline(Shared &s,app::AutomaticScenePipeline::AlarmPermit permit={},bool protocolEnabled=false,app::AutomaticScenePipeline::AlarmDependencies dependencies={}){
 app::ControlHttpApi::RuntimeProvider runtime=[&s](QStringView,const ControlTarget &target){ControlRuntimeState state{"revision","7",5,true,true,true,true,true};state.streamId="stream";auto point=batch(true,1).updates[0].point;
    point.pointId=target.pointId;point.bindingId=target.targetBindingId;if(target.pointId.startsWith("feedback")){point.receivedTime.seconds-=1;point.value=false;}state.observation=point;
    if(s.protocol){state.supportsProtocol=state.supportsProtocolFeedback=state.supportsProtocolScenes=state.supportsAutomaticProtocol=true;}return std::optional<ControlRuntimeState>{state};};
 if(s.provideFeedback)s.repository.afterTransition=[&s,runtime](const ControlCommand &command){
    if(command.status!=ControlStatus::Sent||command.reasonCode!="CONTROL_FEEDBACK_PENDING")return;
    QThread::msleep(2);auto b=batch(true,100);auto &p=b.updates[0].point;const auto &f=*command.target.feedback;p.pointId=f.pointId;p.bindingId=f.bindingId;
    const auto time=QDateTime::currentMSecsSinceEpoch();p.receivedTime={time/1000,quint32(time%1000*1000000)};
    ControlService service(s.repository,{},runtime,{},false);service.observeFeedback(command.projectId,command.commandId,&b,QDateTime::currentDateTimeUtc());
 };
 return std::make_unique<app::AutomaticScenePipeline>([&]{return std::make_unique<Backend>(s);},
 runtime,
 [&](const ControlCommand&,std::function<bool()> authorize){if(!authorize())return QJsonObject{{"notSent",true}};++s.sends;if(s.afterSend){auto callback=std::move(s.afterSend);s.afterSend={};callback();}if(s.revoke)s.allow=false;return QJsonObject{{"state",s.unknown?"result_unknown":"protocol_completed"},{"reasonCode",s.protocol?"CONTROL_PROTOCOL_COMPLETED":"SIMULATED"}};},true,std::move(permit),protocolEnabled,std::move(dependencies));
}
}
class AutomaticScenesTest:public QObject{Q_OBJECT
private slots:
 void typedSceneAdmissionDoesNotReplayRecovery();
 void feedbackWorkerAndTimeout();
 void feedbackOverflow();
 void edgesAndQuality();
 void scopedBoundaryPreservesOtherScenes();
 void scopedLossStopsOnlyDependentRun();
 void pipelineSequence();
 void unknownAndRevocation();
 void committedAlarmOnly();
 void maintenancePermitRechecked();
 void alarmDependencyClosureStopsOnlyAffectedRun();
 void boundedQueueFailsClosed();
 void pointRunContinuity();
 void supersededTriggerNeverStarts();
 void repeatedLowWaterWhilePumpStartFeedbackIsPending();
 void queuedWaterEdgeHonorsModeAtItsOriginalSequence();
 void protocolPipelineRequiresExplicitPolicyAndFeedback();
};
void AutomaticScenesTest::typedSceneAdmissionDoesNotReplayRecovery(){
 for(const bool committed:{false,true}){
    Shared s;auto worker=pipeline(s);worker->resume();
    auto plan=std::make_shared<realtime::PointEvidencePlan>();plan->evidence.identity=batch(false,1).identity;plan->evidence.sessionEpoch=5;
    for(int i=0;i<80;++i){const auto b=batch(false,i+1);plan->evidence.changes.append({quint64(i+1),realtime::PointEvidenceKind::Baseline,"point",realtime::PointAvailability::Current,b.updates[0].point});plan->steps.append({b,{"point"},true});}
    plan->records=160;plan->bytes=80*2048;auto gate=std::make_shared<realtime::EvidenceCommit>();
    const auto admitted=worker->evidence(plan,gate);QTest::qWait(20);const auto premature=s.sends.load();gate->settle(committed);
    QVERIFY(admitted);QCOMPARE(premature,0);QCOMPARE(worker->rejectedCount(),quint64(0));
    QVERIFY(worker->live(batch(true,81)));if(committed)QTRY_COMPARE(s.sends.load(),2);
    else{QTest::qWait(30);QCOMPARE(s.sends.load(),0);QVERIFY(worker->live(batch(false,82)));QVERIFY(worker->live(batch(true,83)));QTRY_COMPARE(s.sends.load(),2);}
    worker->stop();QCOMPARE(s.sends.load(),2);QCOMPARE(s.repository.commands.size(),2);
 }
}
void AutomaticScenesTest::feedbackWorkerAndTimeout(){
 for(int mode=0;mode<5;++mode){Shared s;auto &t=s.repository.published.targets[0];t.feedback=ControlFeedback{"feedback","feedback-binding","7",true,mode==2?250:5000};
    auto runtime=[](QStringView,const ControlTarget &t){ControlRuntimeState state{"revision","7",5,true,true,true,true,true};state.streamId="stream";auto p=batch(false,1).updates[0].point;p.pointId=t.pointId;p.bindingId=t.targetBindingId;p.receivedTime.seconds-=1;state.observation=p;return std::optional<ControlRuntimeState>{state};};
    const auto now=QDateTime::currentDateTimeUtc();ControlService service(s.repository,[](const auto&,auto,const auto&,auto,const auto&){return true;},runtime,[](const auto&){return ControlDispatchOutcome::Sent;},true);
    ControlActor actor{"operator","11111111-1111-4111-8111-111111111111",1};
    auto created=service.request({"project","feedback-command","feedback-key","fan",{},"revision","7",now.addSecs(30)},actor,now);QVERIFY(created.succeeded());
    auto sent=service.dispatch(u"project",u"feedback-command",created.command->rowVersion,now);QVERIFY(sent.succeeded());
    QVERIFY(service.receipt(u"project",u"feedback-command",5,ControlStatus::ProtocolCompleted,"SIMULATED",now).succeeded());
    QSemaphore complete;s.repository.feedbackDone=[&]{complete.release();};
    app::ControlFeedbackPipeline worker([&]{return std::make_unique<Backend>(s);},runtime,true);worker.resume();
    if(mode==0){QTest::qWait(20);auto b=batch(true,2);auto &p=b.updates[0].point;p.pointId="feedback";p.bindingId="feedback-binding";const auto time=QDateTime::currentMSecsSinceEpoch();p.receivedTime={time/1000,quint32(time%1000*1000000)};QVERIFY(worker.live(b));QVERIFY(complete.tryAcquire(1,2000));}
    else if(mode==1){worker.boundary("project","node");QVERIFY(complete.tryAcquire(1,2000));}
    else if(mode==2)QTest::qWait(750);
    else{
      auto plan=std::make_shared<realtime::PointEvidencePlan>();auto b=batch(false,2);b.updates.clear();plan->evidence={b.identity,b.sessionEpoch,{},{{2,realtime::PointEvidenceKind::PointUnavailable,"feedback",realtime::PointAvailability::SourceUnavailable,{}}}};
      plan->steps={{b,{"feedback"},false}};plan->records=1;plan->bytes=2048;
      auto gate=std::make_shared<realtime::EvidenceCommit>();const auto admitted=worker.evidence(plan,gate);const auto premature=complete.tryAcquire(1,20);gate->settle(mode==3);
      QVERIFY(admitted);QVERIFY(!premature);
      if(mode==4){auto feedback=batch(true,3);auto &p=feedback.updates[0].point;p.pointId="feedback";p.bindingId="feedback-binding";const auto time=QDateTime::currentMSecsSinceEpoch();p.receivedTime={time/1000,quint32(time%1000*1000000)};QVERIFY(worker.live(feedback));}
      QVERIFY(complete.tryAcquire(1,2000));
    }
    worker.stop();QCOMPARE(s.repository.commands["feedback-command"].status,(mode==0||mode==4)?ControlStatus::ProtocolCompleted:ControlStatus::ResultUnknown);
 }
}
void AutomaticScenesTest::feedbackOverflow(){
 Shared s;QSemaphore entered,release;
 app::ControlFeedbackPipeline worker([&]{entered.release();release.acquire();return std::make_unique<Backend>(s);},{},true);worker.resume();
 QVERIFY(worker.live(batch(false,1)));QVERIFY(entered.tryAcquire(1,2000));
 for(int i=0;i<64;++i)QVERIFY(worker.live(batch(false,i+2)));QVERIFY(!worker.live(batch(true,100)));QVERIFY(!worker.healthy());release.release(100);worker.stop();
}
void AutomaticScenesTest::boundedQueueFailsClosed(){
 Shared s;QSemaphore entered,release;
 app::AutomaticScenePipeline worker([&]{entered.release();release.acquire();return std::make_unique<Backend>(s);},{},{},true);
 QVERIFY(worker.live(batch(false,1)));QVERIFY(entered.tryAcquire(1,2000));
 for(int i=0;i<app::AutomaticScenePipeline::MaximumJobs;++i)QVERIFY(worker.live(batch(true,i+2)));
 QVERIFY(!worker.live(batch(true,100)));QCOMPARE(worker.rejectedCount(),quint64(1));release.release(100);worker.stop();QCOMPARE(s.sends.load(),0);QVERIFY(s.repository.commands.isEmpty());
}
void AutomaticScenesTest::edgesAndQuality(){
 rules::AutomaticScenes engine;auto set=targetSet();auto scene=set.scenes[0];
 auto b=batch(true,1);QVERIFY(!engine.edge(set,scene,b,b.updates[0]));
 b=batch(false,2);QVERIFY(!engine.edge(set,scene,b,b.updates[0]));b=batch(true,3);QVERIFY(engine.edge(set,scene,b,b.updates[0]));QVERIFY(!engine.edge(set,scene,b,b.updates[0]));
 b=batch(false,4);b.updates[0].point.quality.test=true;QVERIFY(!engine.edge(set,scene,b,b.updates[0]));b=batch(true,5);QVERIFY(!engine.edge(set,scene,b,b.updates[0]));
 b=batch(false,6);QVERIFY(!engine.edge(set,scene,b,b.updates[0]));b=batch(true,7);b.sessionEpoch++;QVERIFY(!engine.edge(set,scene,b,b.updates[0]));
 scene.trigger->kind="pointHigh";scene.trigger->value="9007199254740992";auto point=b.updates[0].point;point.value=quint64(9007199254740993ULL);
 QCOMPARE(rules::AutomaticScenes::condition(*scene.trigger,point),std::optional<bool>(true));point.value=QString("9007199254740993");QVERIFY(!rules::AutomaticScenes::condition(*scene.trigger,point));
}
void AutomaticScenesTest::scopedBoundaryPreservesOtherScenes(){
 Shared s;auto &set=s.repository.published;set.scenes[0].steps.resize(1);
 auto second=set.scenes[0];second.sceneId="other";second.steps[0].targetId="fan2";
 second.trigger->pointId="point2";second.trigger->bindingId="binding2";set.scenes.append(second);
 const auto index=rules::AutomaticScenes::dependencyIndex(set);QVERIFY(index);
 QCOMPARE(index->affected({{"node","point2"}}),QSet<QString>{"other"});
 auto worker=pipeline(s);
 auto input=[](QString point,QString binding,bool value,quint64 seq){auto b=batch(value,seq);b.updates[0].point.pointId=point;b.updates[0].point.bindingId=binding;return b;};
 QVERIFY(worker->live(batch(false,1)));QVERIFY(worker->live(input("point2","binding2",false,2)));
 auto boundary=batch(false,3);boundary.updates.clear();QVERIFY(worker->coverageBoundary(boundary,{"point"}));
 // A recovered true is only a baseline; the unrelated false->true still fires.
 QVERIFY(worker->coverageBoundary(batch(true,4),{"point"}));
 QVERIFY(worker->live(input("point2","binding2",true,5)));
 QTRY_COMPARE(worker->completedCount(),quint64(1));QCOMPARE(s.sends.load(),1);
 QVERIFY(worker->live(batch(true,6)));QTest::qWait(50);QCOMPARE(s.sends.load(),1);
 QVERIFY(worker->live(batch(false,7)));QTest::qWait(50);QVERIFY(worker->live(batch(true,8)));
 QTRY_COMPARE(worker->completedCount(),quint64(2));worker->stop();QCOMPARE(s.sends.load(),2);
}
void AutomaticScenesTest::scopedLossStopsOnlyDependentRun(){
 for(const auto &point:QStringList{"unrelated","point2","permit","feedback"}){
    Shared s;auto &target=s.repository.published.targets[1];
    target.permissives={{"permit","permit","permit-binding","7",true}};
    target.feedback=ControlFeedback{"feedback","feedback-binding","7",true,5000};s.provideFeedback=true;
    auto worker=pipeline(s);
    s.afterSend=[&]{auto boundary=batch(false,3);boundary.updates.clear();QVERIFY(worker->coverageBoundary(boundary,{point}));};
    QVERIFY(worker->live(batch(false,1)));QVERIFY(worker->live(batch(true,2)));
    if(point=="unrelated")QTRY_COMPARE(worker->completedCount(),quint64(1));else QTRY_VERIFY(s.rejects.load()>0);
    worker->stop();QCOMPARE(s.sends.load(),point=="unrelated"?2:1);
 }
}
void AutomaticScenesTest::pipelineSequence(){
 Shared s;auto worker=pipeline(s);QVERIFY(worker->live(batch(false,1)));QTest::qWait(50);QVERIFY(worker->live(batch(true,2)));
 QTRY_COMPARE(worker->completedCount(),quint64(1));QCOMPARE(s.sends.load(),2);
 QVERIFY(worker->live(batch(true,2)));worker->stop();QCOMPARE(s.repository.commands.size(),2);
 auto restarted=pipeline(s);restarted->live(batch(false,1));restarted->live(batch(true,2));
 QTest::qWait(100);restarted->stop();QCOMPARE(s.sends.load(),2);
}
void AutomaticScenesTest::pointRunContinuity(){
 for(int mode=0;mode<4;++mode){Shared s;auto worker=pipeline(s);QString originalStep;
    s.afterSend=[&]{originalStep=s.repository.commands.first().commandId;auto changed=batch(mode!=1,3);auto restored=changed;restored.updates[0].sequence=4;restored.updates[0].point.value=true;
        if(mode==2)changed.updates[0].point.quality.test=true;
        if(mode==3)changed.identity.streamId="replacement";
        // Both reversals deliberately have the exact same receive timestamp.
        worker->live(changed);worker->live(restored);
    };
    worker->live(batch(false,1));worker->live(batch(true,2));
    if(mode==0)QTRY_COMPARE(worker->completedCount(),quint64(1));
    else QTRY_VERIFY(s.rejects.load()>0);
    worker->stop();QVERIFY(!originalStep.isEmpty());
    const auto next=originalStep.first(originalStep.size()-1)+u'1';
    QCOMPARE(s.repository.commands.contains(next),mode==0);
    if(mode==0)QCOMPARE(s.sends.load(),2);
    else if(mode!=1)QCOMPARE(s.sends.load(),1); // A later false/true may create a distinct new run.
 }
}
void AutomaticScenesTest::supersededTriggerNeverStarts(){
 Shared s;QSemaphore entered,release;std::atomic<int> loads{0};
 app::AutomaticScenePipeline worker([&]{if(loads.fetch_add(1)==0){entered.release();release.acquire();}return std::make_unique<Backend>(s);},
    [](QStringView,const ControlTarget &){ControlRuntimeState state{"revision","7",5,true,true,true,true,true};state.streamId="stream";state.observation=batch(true,1).updates[0].point;return std::optional<ControlRuntimeState>{state};},
    [&](const ControlCommand&,std::function<bool()>){++s.sends;return QJsonObject{{"state","protocol_completed"},{"reasonCode","SIMULATED"}};},true);
 worker.live(batch(false,1));QVERIFY(entered.tryAcquire(1,2000));worker.live(batch(true,2));worker.live(batch(true,3));release.release();
 QTRY_VERIFY(s.rejects.load()>0);worker.stop();QCOMPARE(s.sends.load(),0);QVERIFY(s.repository.commands.isEmpty());
}
void AutomaticScenesTest::queuedWaterEdgeHonorsModeAtItsOriginalSequence(){
    for(bool modeBeforeWater:{false,true}){
        Shared s;
        s.repository.published.scenes.first().steps.resize(1);
        ControlPermissive mode{"permit","auto-mode","mode-input","7",true};
        mode.automaticOnly=true;
        s.repository.published.targets.first().permissives.append(mode);
        const auto baseline=batch(false,1);
        auto modeSample=baseline.updates.first().point;
        modeSample.pointId=mode.pointId;modeSample.bindingId=mode.bindingId;
        const auto observation=[&](QStringView,const ControlTarget &target){
            ControlRuntimeState state{"revision","7",5,true,true,true,true,true};
            auto point=target.pointId==mode.pointId?modeSample:baseline.updates.first().point;
            point.value=true;state.observation=point;state.streamId="stream";
            return std::optional<ControlRuntimeState>{state};
        };
        QSemaphore entered,release;std::atomic<int> loads{0};
        app::AutomaticScenePipeline worker([&]{
            if(loads.fetch_add(1)==0){entered.release();release.acquire();}
            return std::make_unique<Backend>(s);
        },observation,[&](const auto &,auto){++s.sends;return QJsonObject{{"state","protocol_completed"},{"reasonCode","SIMULATED"}};},true);
        auto initial=baseline;
        initial.updates.append({2,modeSample});
        worker.live(initial);
        QVERIFY(entered.tryAcquire(1,2000));
        auto changes=baseline;
        auto water=baseline.updates.first().point;water.value=true;
        modeSample.value=true;
        changes.updates={{3,modeBeforeWater?modeSample:water},{4,modeBeforeWater?water:modeSample},{5,modeSample}};
        worker.live(changes);
        release.release();
        if(modeBeforeWater)QTRY_COMPARE(worker.completedCount(),quint64(1));
        else QTRY_VERIFY(s.rejects.load()>0);
        worker.stop();
        QCOMPARE(s.sends.load(),modeBeforeWater?1:0);
    }
}
void AutomaticScenesTest::repeatedLowWaterWhilePumpStartFeedbackIsPending(){
    Shared s;
    auto &set=s.repository.published;
    auto start=set.targets.first();
    start.targetId="start";start.action=ControlAction::Start;start.equipmentId="pump";
    start.pointId="pump-command";start.targetBindingId="pump-command-binding";
    start.feedback=ControlFeedback{"pump-running","running-binding","7",true,10000};
    auto stop=start;
    stop.targetId="stop";stop.action=ControlAction::Stop;stop.feedback->expectedValue=false;
    set.targets={start,stop};
    const auto high=*set.scenes.first().trigger;
    auto low=high;low.value="false";
    set.scenes={{"start-pump","启泵",true,{{"start",{}}},high},
                {"stop-pump","停泵",true,{{"stop",{}}},low}};

    std::atomic<bool> highWater{true};
    bool pumpRunning=false;
    QStringList events;
    QSemaphore startAwaitingFeedback,releaseStartFeedback,stopConfirmed;
    auto runtime=[&](QStringView,const ControlTarget &target){
        ControlRuntimeState state{"revision","7",5,true,true,true,true,true};
        state.streamId="stream";
        auto point=batch(target.pointId==high.pointId?highWater.load():pumpRunning,1).updates.first().point;
        point.pointId=target.pointId;point.bindingId=target.targetBindingId;
        point.receivedTime.seconds-=1;state.observation=point;
        return std::optional<ControlRuntimeState>{state};
    };
    app::AutomaticScenePipeline worker([&]{return std::make_unique<Backend>(s);},runtime,
        [&](const ControlCommand &command,std::function<bool()> authorize){
            if(!authorize())return QJsonObject{{"notSent",true}};
            events.append(command.target.targetId);++s.sends;
            return QJsonObject{{"state","protocol_completed"},{"reasonCode","SIMULATED"}};
        },true);
    s.repository.afterTransition=[&](const ControlCommand &command){
        if(command.status!=ControlStatus::Sent||command.reasonCode!="CONTROL_FEEDBACK_PENDING")return;
        const bool starting=command.target.action==ControlAction::Start;
        if(starting){
            startAwaitingFeedback.release();
            if(!releaseStartFeedback.tryAcquire(1,5000))return;
        }
        pumpRunning=starting;
        auto feedback=batch(pumpRunning,starting?5:6);
        auto &point=feedback.updates.first().point;
        point.pointId="pump-running";point.bindingId="running-binding";
        const auto confirmedAt=command.feedbackEvidence->protocolCompletedAtUtc.addMSecs(1);
        point.receivedTime={confirmedAt.toSecsSinceEpoch(),quint32(confirmedAt.time().msec())*1000000u};
        ControlService service(s.repository,{},runtime,{},false);
        const auto result=service.observeFeedback(set.projectId,command.commandId,&feedback,confirmedAt);
        if(!result.succeeded()||result.command->status!=ControlStatus::ProtocolCompleted)return;
        events.append(pumpRunning?"running":"stopped");
        if(!starting)stopConfirmed.release();
    };

    QVERIFY(worker.live(batch(false,1)));
    QVERIFY(worker.live(batch(true,2)));
    QVERIFY(startAwaitingFeedback.tryAcquire(1,3000));
    highWater=false;
    const bool firstLow=worker.live(batch(false,3));
    const bool repeatedLow=worker.live(batch(false,4));
    const int sendsBeforeStartFeedback=s.sends.load();
    releaseStartFeedback.release();
    QVERIFY(firstLow&&repeatedLow);
    QCOMPARE(sendsBeforeStartFeedback,1);
    QVERIFY(stopConfirmed.tryAcquire(1,3000));
    worker.stop();
    QCOMPARE(events,(QStringList{"start","running","stop","stopped"}));
    QCOMPARE(s.repository.commands.size(),2);
}
void AutomaticScenesTest::protocolPipelineRequiresExplicitPolicyAndFeedback(){
 for(bool enabled:{false,true}){Shared s;s.protocol=true;s.provideFeedback=true;
    for(int index=0;index<s.repository.published.targets.size();++index){auto &t=s.repository.published.targets[index];t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel",1,500+index,true};
        t.feedback=ControlFeedback{QStringLiteral("feedback-%1").arg(index),QStringLiteral("feedback-binding-%1").arg(index),"7",true,5000};}
    auto worker=pipeline(s,{},enabled);worker->live(batch(false,1));worker->live(batch(true,2));
    if(enabled)QTRY_COMPARE(worker->completedCount(),quint64(1));else QTRY_VERIFY(s.rejects.load()>0);
    worker->stop();QCOMPARE(s.sends.load(),enabled?2:0);QCOMPARE(s.repository.commands.size(),enabled?2:0);
    if(enabled)for(const auto &c:s.repository.commands){QCOMPARE(c.reasonCode,QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"));QVERIFY(c.actor.system);QVERIFY(c.feedbackEvidence&&!c.feedbackEvidence->sample.isEmpty());}
 }
}
void AutomaticScenesTest::unknownAndRevocation(){
 for(bool revoke:{false,true}){Shared s;s.unknown=!revoke;s.revoke=revoke;auto worker=pipeline(s);worker->live(batch(false,1));worker->live(batch(true,2));
 QTRY_VERIFY(s.rejects.load()>0);worker->stop();QCOMPARE(s.sends.load(),1);QCOMPARE(s.repository.commands.size(),1);QCOMPARE(worker->completedCount(),quint64(0));}
}
void AutomaticScenesTest::committedAlarmOnly(){
 Shared s;s.repository.published.scenes[0].trigger->kind="alarmActivated";s.repository.published.scenes[0].trigger->value.clear();s.repository.published.scenes[0].trigger->ruleId="alarm";
 auto worker=pipeline(s);auto b=batch(true,1);alarm::AlarmTransition t;t.identity=b.identity;t.point=b.updates[0].point;t.ruleId="alarm";t.transitionId="activation";t.sequence=1;
 t.kind=alarm::AlarmTransitionKind::Recovered;QVERIFY(worker->alarm(t,5));QCOMPARE(s.sends.load(),0);
 t.kind=alarm::AlarmTransitionKind::Activated;QVERIFY(worker->alarm(t,5));QTRY_COMPARE(worker->completedCount(),quint64(1));worker->stop();QCOMPARE(s.sends.load(),2);
}
void AutomaticScenesTest::maintenancePermitRechecked(){
 for(int mode=0;mode<3;++mode){
    Shared s;s.repository.published.scenes[0].trigger->kind="alarmActivated";s.repository.published.scenes[0].trigger->ruleId="alarm";
    QString permit=mode==0?QString{}:QStringLiteral("old");
    s.repository.afterIntent=[&]{permit=mode==1?QString{}:QStringLiteral("new");};
    auto worker=pipeline(s,[&](const auto &){return permit;});
    const auto b=batch(true,1);alarm::AlarmTransition transition;transition.kind=alarm::AlarmTransitionKind::Activated;transition.ruleId="alarm";transition.projectId="project";transition.configRevision="revision";transition.identity=b.identity;transition.point=b.updates[0].point;transition.sequence=1;transition.transitionId="transition";
    QVERIFY(worker->alarm(transition,5));QTest::qWait(100);worker->stop();QCOMPARE(s.sends,0);
 }
}
void AutomaticScenesTest::alarmDependencyClosureStopsOnlyAffectedRun(){
 for(int mode=0;mode<5;++mode){
    Shared s;auto &trigger=*s.repository.published.scenes[0].trigger;
    trigger.kind="alarmActivated";trigger.ruleId="alarm";trigger.value.clear();
    QSet<realtime::PointDependencySource> dependencies{{"node","point"},{"node","suppression-leaf"}};
    if(mode==2)dependencies.clear();
    if(mode==3)for(int i=0;i<128;++i)dependencies.insert({"node",QString("operand-%1").arg(i)});
    auto worker=pipeline(s,[](const auto &){return QStringLiteral("same-permit");},false,
        [&](const auto &,QStringView permit){return permit==u"same-permit"?dependencies:QSet<realtime::PointDependencySource>{};});
    s.afterSend=[&]{
        auto boundary=batch(false,3);boundary.updates.clear();
        // A temporary loss followed by a baseline must not resume the old
        // multi-step run even when its textual alarm permit is unchanged.
        const QString point=(mode==0||mode==4)?"unrelated":"suppression-leaf";
        QVERIFY(worker->coverageBoundary(boundary,{point}));
        if(mode==1){auto recovery=batch(true,4);recovery.updates[0].point.pointId=point;
            QVERIFY(worker->coverageBoundary(recovery,{point}));}
        if(mode==4)dependencies={{"node","point"},{"node","replacement-leaf"}};
    };
    const auto b=batch(true,1);alarm::AlarmTransition transition;
    transition.kind=alarm::AlarmTransitionKind::Activated;transition.ruleId="alarm";
    transition.projectId="project";transition.configRevision="revision";transition.identity=b.identity;
    transition.point=b.updates[0].point;transition.sequence=1;transition.transitionId="closure-transition";
    QVERIFY(worker->alarm(transition,5));
    if(mode==0)QTRY_COMPARE(worker->completedCount(),quint64(1));
    else if(mode==1||mode==4)QTRY_VERIFY(s.rejects.load()>0);
    else QTest::qWait(50);
    worker->stop();QCOMPARE(s.sends.load(),mode==0?2:(mode==1||mode==4?1:0));
 }
}
QTEST_GUILESS_MAIN(AutomaticScenesTest)
#include "test_automatic_scenes.moc"
