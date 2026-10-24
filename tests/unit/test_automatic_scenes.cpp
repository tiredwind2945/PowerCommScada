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
        QVector<ControlCommand> result;for(const auto &c:commands)if(c.status==ControlStatus::Sent&&c.reasonCode=="CONTROL_FEEDBACK_PENDING"&&(project.isEmpty()||c.projectId==project))result.append(c);return DbResult<QVector<ControlCommand>>::success(result);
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
std::unique_ptr<app::AutomaticScenePipeline> pipeline(Shared &s,app::AutomaticScenePipeline::AlarmPermit permit={},bool protocolEnabled=false){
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
 [&](const ControlCommand&,std::function<bool()> authorize){if(!authorize())return QJsonObject{{"notSent",true}};++s.sends;if(s.afterSend){auto callback=std::move(s.afterSend);s.afterSend={};callback();}if(s.revoke)s.allow=false;return QJsonObject{{"state",s.unknown?"result_unknown":"protocol_completed"},{"reasonCode",s.protocol?"CONTROL_PROTOCOL_COMPLETED":"SIMULATED"}};},true,std::move(permit),protocolEnabled);
}
}
class AutomaticScenesTest:public QObject{Q_OBJECT
private slots:
 void feedbackWorkerAndTimeout();
 void feedbackOverflow();
 void edgesAndQuality();
 void pipelineSequence();
 void unknownAndRevocation();
 void committedAlarmOnly();
 void maintenancePermitRechecked();
 void boundedQueueFailsClosed();
 void pointRunContinuity();
 void supersededTriggerNeverStarts();
 void protocolPipelineRequiresExplicitPolicyAndFeedback();
};
void AutomaticScenesTest::feedbackWorkerAndTimeout(){
 for(int mode=0;mode<3;++mode){Shared s;auto &t=s.repository.published.targets[0];t.feedback=ControlFeedback{"feedback","feedback-binding","7",true,mode==2?250:5000};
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
    else QTest::qWait(750);
    worker.stop();QCOMPARE(s.repository.commands["feedback-command"].status,mode==0?ControlStatus::ProtocolCompleted:ControlStatus::ResultUnknown);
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
QTEST_GUILESS_MAIN(AutomaticScenesTest)
#include "test_automatic_scenes.moc"
