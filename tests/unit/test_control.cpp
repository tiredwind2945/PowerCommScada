#include "powercommscada/control/ControlService.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QTest>

using namespace powercommscada;
using namespace powercommscada::control;
using persistence::DbResult;
using persistence::DbErrorCode;

namespace {
const auto now=QDateTime::fromString(QStringLiteral("2026-10-13T01:00:00.000Z"),Qt::ISODateWithMs);
ControlActor requester(){return {"user-1","11111111-1111-4111-8111-111111111111",3};}
ControlActor reviewer(){return {"user-2","22222222-2222-4222-8222-222222222222",4};}
ControlTarget target(){
    ControlTarget result;result.targetId="breaker-open";result.equipmentId="breaker-1";result.nodeId="node-1";
    result.pointId="point-1";result.targetBindingId="binding-1";result.configRevision="revision-1";
    result.sourceGeneration="7";result.enabled=true;return result;
}
ControlTargetSet targetSet(){ControlTargetSet set;set.projectId="project-1";set.revisionId="revision-1";set.rowVersion=1;set.revisionRowVersion=4;set.targets={target()};return set;}
ControlRequest request(){return {"project-1","command-1","key-1","breaker-open",{},"revision-1","7",now.addSecs(120)};}

class FakeRepository final:public IControlRepository {
public:
    ControlTargetSet published=targetSet();
    QMap<QString,ControlCommand> commands;
    int writes=0,audits=0;
    bool unavailable=false,auditFailure=false,unknownCreate=false,unknownTransition=false;
    std::function<void()> afterIntent;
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
struct Harness {
    FakeRepository repository;
    ControlRuntimeState runtime{"revision-1","7",9,true,true,true,true};
    QString deniedPoint;
    bool requesterAllowed=true,reviewerAllowed=true,readAllowed=true,cancelAllowed=true;
    int dispatches=0;
    ControlDispatchOutcome sendOutcome=ControlDispatchOutcome::Sent;
    QDateTime clockTime=now;
    std::unique_ptr<ControlService> service;
    explicit Harness(bool enabled=true){
        service=std::make_unique<ControlService>(repository,
            [this](const ControlActor&actor,QStringView permission,const ControlTarget&target,QStringView,const QDateTime&){
                if(permission==u"control.read")return readAllowed;
                if(permission==u"control.cancel")return cancelAllowed;
                if(permission==u"control.request")return target.pointId!=deniedPoint&&requesterAllowed&&actor.actorId==requester().actorId&&actor.authzVersion==3;
                if(permission==u"control.approve")return reviewerAllowed&&actor.actorId==reviewer().actorId&&actor.authzVersion==4;
                return false;
            },[this](QStringView,const ControlTarget&){return std::optional<ControlRuntimeState>{runtime};},
            [this](const ControlCommand&){++dispatches;return sendOutcome;},enabled,[this]{return clockTime;});
    }
    ControlResult create(){return service->request(request(),requester(),now);}
    ControlResult approve(){return service->approve(QStringLiteral("project-1"),QStringLiteral("command-1"),repository.commands["command-1"].rowVersion,reviewer(),now.addSecs(1));}
    ControlResult dispatch(){return service->dispatch(QStringLiteral("project-1"),QStringLiteral("command-1"),repository.commands["command-1"].rowVersion,now.addSecs(2));}
};
}

class TestControl final:public QObject {
    Q_OBJECT
private slots:
    void automaticIdentityAndCapability();
    void sceneSequenceGatesAndRoundTrip();
    void strictTargetRoundTripAndLimits();
    void losslessInt64ParameterAndFiniteRange();
    void immutableCommandDigestAndArchive();
    void defaultDisabledDoesNotPersist();
    void approvalRequiresDifferentCurrentActor();
    void happyPathPreservesProtocolVsFeedback();
    void idempotentReplayDoesNotSendAgain();
    void rejectsChangedIdempotencyPayload();
    void requesterAndApproverRevocationPreventSending();
    void latestTargetGenerationAndQualityRequired();
    void rechecksAfterDurableSendIntent();
    void deadlineUsesFreshClockAtCommit();
    void unknownPersistenceNeverSends();
    void unknownResultNeverResendsOrCancels();
    void deadlineUnsentVsSent();
    void pendingCapacityAndAuditFailure();
    void staleRowVersionAndWrongReceiptGeneration();
    void interruptedAndArchivedRecordsDoNotResume();
    void protocolTargetExplicitlyUnsupported();
};
void TestControl::automaticIdentityAndCapability(){
    FakeRepository repo;repo.published.targets[0].approvalRequired=false;
    repo.published.scenes={{"auto","自动",true,{{"breaker-open",{}}},ControlSceneTrigger{"pointBoolean","system-1","node-1","point-1","binding-1","","true"}}};
    ControlTargetSet copy;QVERIFY(decodeControlTargetSet(encodeControlTargetSet(repo.published),&copy));QVERIFY(copy.scenes[0].trigger);
    ControlRuntimeState runtime{"revision-1","7",9,true,true,true,true,true};
    bool authorized=true;int sends=0;
    ControlService service(repo,[&](const ControlActor&a,QStringView,const auto&,QStringView,const auto&){return authorized&&a.system&&a.actorId=="system-1";},
        [&](QStringView,const auto&){return std::optional<ControlRuntimeState>{runtime};},[&](const auto&){++sends;return ControlDispatchOutcome::Sent;},true,[]{return now;});
    ControlActor system{"system-1",{},1,true};const QString run(32,'b');
    const auto submit=[&](const ControlActor &actor){return service.requestSceneStep(u"project-1",u"revision-1",u"auto",run,0,now.addSecs(120),actor,now);};
    QVERIFY(!submit(requester()).succeeded());
    runtime.supportsAutomaticSimulation=false;QVERIFY(!submit(system).succeeded());QVERIFY(repo.commands.isEmpty());
    runtime.supportsAutomaticSimulation=true;auto accepted=submit(system);QVERIFY2(accepted.succeeded(),qPrintable(accepted.reasonCode));
    ControlCommand decoded;QVERIFY(decodeControlCommand(encodeControlCommand(*accepted.command),&decoded));QVERIFY(decoded.actor.system);QVERIFY(decoded.actor.sessionId.isEmpty());
    authorized=false;auto denied=service.dispatch(u"project-1",accepted.command->commandId,accepted.command->rowVersion,now);QVERIFY(denied.command);QCOMPARE(denied.command->status,ControlStatus::Rejected);QCOMPARE(sends,0);
    auto invalid=repo.published;invalid.targets[0].approvalRequired=true;QVERIFY(!validateControlTargetSet(invalid));
}
void TestControl::sceneSequenceGatesAndRoundTrip(){
    Harness h;auto &set=h.repository.published;
    auto second=target();second.targetId="fan-start";second.equipmentId="fan-1";second.pointId="point-2";second.targetBindingId="binding-2";
    set.targets.append(second);set.scenes={{"ventilation","通风",true,{{"breaker-open",{}},{"fan-start",{}}}}};
    ControlTargetSet restored;QVERIFY(decodeControlTargetSet(encodeControlTargetSet(set),&restored));QCOMPARE(restored.scenes[0].name,QStringLiteral("通风"));
    auto invalid=set;invalid.targets[1].enabled=false;QVERIFY(!validateControlTargetSet(invalid));
    invalid=set;invalid.scenes[0].steps[1].targetId="breaker-open";QVERIFY(!validateControlTargetSet(invalid));
    invalid=set;invalid.targets[1].equipmentId.clear();QVERIFY(!validateControlTargetSet(invalid));
    const QString run(32,'a');auto submit=[&](int index){return h.service->requestSceneStep(u"project-1",u"revision-1",u"ventilation",run,index,now.addSecs(120),requester(),now);};
    QVERIFY(!submit(1).succeeded());QCOMPARE(h.repository.writes,0);
    h.deniedPoint="point-2";QCOMPARE(submit(0).outcome,ControlOutcome::Forbidden);QCOMPARE(h.repository.writes,0);h.deniedPoint.clear();
    auto first=submit(0);QVERIFY(first.succeeded());QCOMPARE(first.command->status,ControlStatus::AwaitingApproval);
    QVERIFY(!submit(1).succeeded());auto approved=h.service->approve(u"project-1",first.command->commandId,first.command->rowVersion,reviewer(),now.addSecs(1));QVERIFY(approved.succeeded());
    h.deniedPoint="point-2";auto denied=h.service->dispatch(u"project-1",first.command->commandId,approved.command->rowVersion,now.addSecs(2));QVERIFY(denied.succeeded());QCOMPARE(denied.command->status,ControlStatus::Rejected);QCOMPARE(h.dispatches,0);
    // A distinct, explicitly confirmed run can execute sequentially.
    h.deniedPoint.clear();const QString other(32,'b');
    auto create=[&](int i){return h.service->requestSceneStep(u"project-1",u"revision-1",u"ventilation",other,i,now.addSecs(120),requester(),now);};
    auto command=create(0);QVERIFY(command.succeeded());approved=h.service->approve(u"project-1",command.command->commandId,1,reviewer(),now.addSecs(1));QVERIFY(approved.succeeded());
    auto sent=h.service->dispatch(u"project-1",command.command->commandId,approved.command->rowVersion,now.addSecs(2));QVERIFY(sent.succeeded());
    QVERIFY(!create(1).succeeded());QVERIFY(h.service->receipt(u"project-1",command.command->commandId,9,ControlStatus::ProtocolCompleted,"CONTROL_SIMULATION_COMPLETED",now.addSecs(3)).succeeded());
    QVERIFY(create(1).succeeded());const auto writes=h.repository.writes;QVERIFY(create(1).succeeded());QCOMPARE(h.repository.writes,writes);
    auto spoof=request();spoof.idempotencyKey=controlSceneCommandId(u"ventilation",other,0);QVERIFY(!h.service->request(spoof,requester(),now).succeeded());
    set.scenes[0].enabled=false;QVERIFY(!create(1).succeeded());
}
void TestControl::strictTargetRoundTripAndLimits(){
    auto set=targetSet();const auto bytes=encodeControlTargetSet(set);QVERIFY(!bytes.isEmpty());
    ControlTargetSet decoded;QVERIFY(decodeControlTargetSet(bytes,&decoded));QCOMPARE(decoded.targets[0].sourceGeneration,QString("7"));
    auto json=controlTargetSetToJson(set);json.insert("approved",true);QVERIFY(!decodeControlTargetSet(QJsonDocument(json).toJson(),&decoded));
    set.targets[0].configRevision="other";QVERIFY(!validateControlTargetSet(set));
    set=targetSet();set.targets[0].sourceGeneration="07";QVERIFY(!validateControlTargetSet(set));
    set=targetSet();set.targets[0].targetId+="\n";QVERIFY(!validateControlTargetSet(set));
    set=targetSet();set.targets[0].enabled=false;set.targets[0].nodeId.clear();QVERIFY(validateControlTargetSet(set));
    set.targets[0].enabled=true;QVERIFY(!validateControlTargetSet(set));
    set=targetSet();set.targets.clear();for(int i=0;i<64;++i){auto t=target();t.targetId=QString("t-%1").arg(i);set.targets.append(t);}
    QVERIFY(validateControlTargetSet(set));set.targets.append(target());QVERIFY(!validateControlTargetSet(set));
}
void TestControl::losslessInt64ParameterAndFiniteRange(){
    auto t=target();t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Int64;
    t.minimum="-9223372036854775808";t.maximum="9223372036854775807";QVERIFY(validateControlTarget(t));
    QVERIFY(validateControlParameter({ControlParameterType::Int64,"9007199254740993"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Int64,"9223372036854775808"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Int64,"01"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Int64,"1\n"},t));
    t.parameterType=ControlParameterType::Decimal;t.minimum="-1.25";t.maximum="2.5";QVERIFY(validateControlTarget(t));
    QVERIFY(validateControlParameter({ControlParameterType::Decimal,"2.5"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Decimal,"2.51"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Decimal,"1e999"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Decimal,"nan"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Decimal,"1.0\n"},t));
    t.minimum="9007199254740992";t.maximum="9007199254740992";
    QVERIFY(validateControlParameter({ControlParameterType::Decimal,"9007199254740992"},t));
    QVERIFY(!validateControlParameter({ControlParameterType::Decimal,"9007199254740993"},t));
    t.minimum="0.1000000000000000000000000000000001";t.maximum="0.1000000000000000000000000000000001";
    QVERIFY(!validateControlParameter({ControlParameterType::Decimal,"0.1000000000000000000000000000000002"},t));
    int comparison=99;QVERIFY(compareControlDecimals(u"-1.2500",u"-125e-2",&comparison));QCOMPARE(comparison,0);
    QVERIFY(compareControlDecimals(u"-9007199254740993",u"-9007199254740992",&comparison));QCOMPARE(comparison,-1);
    QVERIFY(compareControlDecimals(u"0.001",u"1e-3",&comparison));QCOMPARE(comparison,0);
    QVERIFY(compareControlDecimals(u"-0.00",u"0",&comparison));QCOMPARE(comparison,0);
}
void TestControl::immutableCommandDigestAndArchive(){
    Harness h;auto created=h.create();QVERIFY(created.succeeded());auto command=*created.command;
    ControlCommand decoded;QVERIFY(decodeControlCommand(encodeControlCommand(command),&decoded));QVERIFY(sameControlCommandIdentity(command,decoded));
    decoded.target.approvalRequired=false;QVERIFY(!validateControlCommand(decoded));
    decoded=command;decoded.actor.authzVersion++;QVERIFY(!validateControlCommand(decoded));
    decoded=command;decoded.actor.sessionId+="\n";decoded.requestSha256=controlCommandDigest(decoded);QVERIFY(!validateControlCommand(decoded));
    auto json=controlCommandToJson(command);json.insert("approved",true);QVERIFY(!decodeControlCommand(QJsonDocument(json).toJson(),&decoded));
    command.archived=true;QVERIFY(validateControlCommand(command));QVERIFY(decodeControlCommand(encodeControlCommand(command),&decoded));QVERIFY(decoded.archived);
}
void TestControl::defaultDisabledDoesNotPersist(){
    Harness h(false);QCOMPARE(h.create().outcome,ControlOutcome::Disabled);QCOMPARE(h.repository.writes,0);QCOMPARE(h.dispatches,0);
}
void TestControl::approvalRequiresDifferentCurrentActor(){
    Harness h;QVERIFY(h.create().succeeded());
    auto self=h.service->approve(QStringLiteral("project-1"),QStringLiteral("command-1"),1,requester(),now.addSecs(1));
    QCOMPARE(self.reasonCode,QString("CONTROL_SELF_APPROVAL_FORBIDDEN"));QCOMPARE(h.repository.commands["command-1"].status,ControlStatus::AwaitingApproval);
    auto stale=reviewer();stale.authzVersion=3;QCOMPARE(h.service->approve(QStringLiteral("project-1"),QStringLiteral("command-1"),1,stale,now.addSecs(1)).outcome,ControlOutcome::Forbidden);
    QVERIFY(h.approve().succeeded());QCOMPARE(h.repository.commands["command-1"].approver.actorId,QString("user-2"));
}
void TestControl::happyPathPreservesProtocolVsFeedback(){
    Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());auto sent=h.dispatch();QVERIFY(sent.succeeded());
    QCOMPARE(sent.command->status,ControlStatus::Sent);QCOMPARE(h.dispatches,1);QCOMPARE(sent.command->executionGeneration,quint64(9));
    auto result=h.service->receipt(QStringLiteral("project-1"),QStringLiteral("command-1"),9,ControlStatus::ProtocolCompleted,"SIMULATION_COMPLETED",now.addSecs(3));
    QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::ProtocolCompleted);
    QCOMPARE(h.service->receipt(QStringLiteral("project-1"),QStringLiteral("command-1"),9,ControlStatus::FeedbackVerified,{},now.addSecs(4)).outcome,ControlOutcome::Unsupported);
    QCOMPARE(h.repository.audits,5);QCOMPARE(h.repository.commands["command-1"].target.pointId,QString("point-1"));
}
void TestControl::idempotentReplayDoesNotSendAgain(){
    Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());QVERIFY(h.dispatch().succeeded());
    auto replay=h.service->request(request(),requester(),now.addSecs(3600));QVERIFY(replay.succeeded());QCOMPARE(replay.command->status,ControlStatus::Sent);
    QCOMPARE(h.dispatches,1);QCOMPARE(h.repository.commands.size(),1);QCOMPARE(h.repository.writes,4);
}
void TestControl::rejectsChangedIdempotencyPayload(){
    Harness h;QVERIFY(h.create().succeeded());auto changed=request();changed.deadlineUtc=changed.deadlineUtc.addSecs(1);
    QCOMPARE(h.service->request(changed,requester(),now).reasonCode,QString("CONTROL_IDEMPOTENCY_CONFLICT"));
    changed=request();changed.commandId="different-id";QCOMPARE(h.service->request(changed,requester(),now).outcome,ControlOutcome::Conflict);
    QCOMPARE(h.repository.commands.size(),1);
}
void TestControl::requesterAndApproverRevocationPreventSending(){
    Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());h.reviewerAllowed=false;
    auto result=h.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);QCOMPARE(h.dispatches,0);
    Harness requesterRevoked;QVERIFY(requesterRevoked.create().succeeded());QVERIFY(requesterRevoked.approve().succeeded());requesterRevoked.requesterAllowed=false;
    result=requesterRevoked.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->reasonCode,QString("CONTROL_FORBIDDEN"));QCOMPARE(requesterRevoked.dispatches,0);
}
void TestControl::latestTargetGenerationAndQualityRequired(){
    for(int failure=0;failure<5;++failure){
        Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());
        if(failure==0)h.runtime.current=false;if(failure==1)h.runtime.goodQuality=false;
        if(failure==2)h.runtime.sourceGeneration="8";if(failure==3)h.runtime.nodeOnline=false;
        if(failure==4)h.repository.published.targets[0].approvalRequired=false;
        auto result=h.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);QCOMPARE(h.dispatches,0);
    }
}
void TestControl::rechecksAfterDurableSendIntent(){
    Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());h.repository.afterIntent=[&]{h.requesterAllowed=false;};
    auto result=h.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);QCOMPARE(result.command->reasonCode,QString("CONTROL_CHANGED_BEFORE_SEND"));
    QCOMPARE(h.dispatches,0);QCOMPARE(h.repository.commands["command-1"].executionGeneration,quint64(9));
}
void TestControl::deadlineUsesFreshClockAtCommit(){
    Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());
    h.repository.afterIntent=[&]{h.clockTime=now.addSecs(121);};
    const auto result=h.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);
    QCOMPARE(h.dispatches,0);QCOMPARE(result.command->updatedAtUtc,now.addSecs(121));
}
void TestControl::unknownPersistenceNeverSends(){
    Harness h;h.repository.unknownCreate=true;QCOMPARE(h.create().reasonCode,QString("CONTROL_PERSISTENCE_UNKNOWN"));QCOMPARE(h.dispatches,0);
    h.repository.unknownCreate=false;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());h.repository.unknownTransition=true;
    QCOMPARE(h.dispatch().reasonCode,QString("CONTROL_PERSISTENCE_UNKNOWN"));QCOMPARE(h.dispatches,0);QCOMPARE(h.repository.commands["command-1"].status,ControlStatus::Ready);
}
void TestControl::unknownResultNeverResendsOrCancels(){
    Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());h.sendOutcome=ControlDispatchOutcome::ResultUnknown;
    auto result=h.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::ResultUnknown);QCOMPARE(h.dispatches,1);
    QVERIFY(!h.dispatch().succeeded());QVERIFY(!h.service->cancel(QStringLiteral("project-1"),QStringLiteral("command-1"),result.command->rowVersion,requester(),now.addSecs(3)).succeeded());
    QCOMPARE(h.dispatches,1);QVERIFY(!controlTransitionAllowed(ControlStatus::ResultUnknown,ControlStatus::Ready));
}
void TestControl::deadlineUnsentVsSent(){
    Harness unsent;QVERIFY(unsent.create().succeeded());auto expired=unsent.service->expire(QStringLiteral("project-1"),QStringLiteral("command-1"),now.addSecs(120));
    QVERIFY(expired.succeeded());QCOMPARE(expired.command->status,ControlStatus::Expired);QCOMPARE(unsent.dispatches,0);
    Harness sent;QVERIFY(sent.create().succeeded());QVERIFY(sent.approve().succeeded());QVERIFY(sent.dispatch().succeeded());
    expired=sent.service->expire(QStringLiteral("project-1"),QStringLiteral("command-1"),now.addSecs(120));QVERIFY(expired.succeeded());QCOMPARE(expired.command->status,ControlStatus::ResultUnknown);
    QCOMPARE(sent.dispatches,1);
}
void TestControl::pendingCapacityAndAuditFailure(){
    Harness h;for(int i=0;i<16;++i){auto r=request();r.commandId=QString("command-%1").arg(i);r.idempotencyKey=QString("key-%1").arg(i);QVERIFY(h.service->request(r,requester(),now).succeeded());}
    auto overflow=request();overflow.commandId="overflow";overflow.idempotencyKey="overflow";
    QCOMPARE(h.service->request(overflow,requester(),now).reasonCode,QString("CONTROL_CAPACITY_EXCEEDED"));QCOMPARE(h.repository.commands.size(),16);
    Harness audit; audit.repository.auditFailure=true;QVERIFY(!audit.create().succeeded());QCOMPARE(audit.repository.commands.size(),0);QCOMPARE(audit.dispatches,0);
    audit.repository.auditFailure=false;QVERIFY(audit.create().succeeded());QVERIFY(audit.approve().succeeded());audit.repository.auditFailure=true;
    QVERIFY(!audit.dispatch().succeeded());QCOMPARE(audit.dispatches,0);QCOMPARE(audit.repository.commands["command-1"].status,ControlStatus::Ready);
}
void TestControl::staleRowVersionAndWrongReceiptGeneration(){
    Harness h;QVERIFY(h.create().succeeded());QCOMPARE(h.service->approve(QStringLiteral("project-1"),QStringLiteral("command-1"),99,reviewer(),now.addSecs(1)).outcome,ControlOutcome::Conflict);
    QVERIFY(h.approve().succeeded());QVERIFY(h.dispatch().succeeded());
    QCOMPARE(h.service->receipt(QStringLiteral("project-1"),QStringLiteral("command-1"),8,ControlStatus::ProtocolCompleted,{},now.addSecs(3)).reasonCode,QString("CONTROL_RECEIPT_GENERATION_MISMATCH"));
    QCOMPARE(h.repository.commands["command-1"].status,ControlStatus::Sent);
    QCOMPARE(h.service->receipt(QStringLiteral("project-1"),QStringLiteral("command-1"),9,ControlStatus::Ready,{},now.addSecs(3)).outcome,ControlOutcome::Unsupported);
}
void TestControl::interruptedAndArchivedRecordsDoNotResume(){
    Harness h;QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());QVERIFY(h.dispatch().succeeded());
    auto recovered=h.repository.reconcileInterrupted(now.addSecs(3));QVERIFY(recovered);QCOMPARE(recovered.value(),quint64(1));
    QCOMPARE(h.repository.commands["command-1"].status,ControlStatus::ResultUnknown);QVERIFY(!h.dispatch().succeeded());QCOMPARE(h.dispatches,1);
    Harness archive;QVERIFY(archive.create().succeeded());QVERIFY(archive.approve().succeeded());archive.repository.commands["command-1"].archived=true;
    QVERIFY(!archive.dispatch().succeeded());QCOMPARE(archive.dispatches,0);QCOMPARE(archive.repository.reconcileInterrupted(now.addSecs(300)).value(),quint64(0));
}
void TestControl::protocolTargetExplicitlyUnsupported(){
    Harness h;h.repository.published.targets[0].executionMode="protocol";
    QCOMPARE(h.create().outcome,ControlOutcome::Unsupported);QCOMPARE(h.repository.commands.size(),0);QCOMPARE(h.dispatches,0);
}
QTEST_GUILESS_MAIN(TestControl)
#include "test_control.moc"
