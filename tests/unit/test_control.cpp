#include "powercommscada/control/ControlService.h"
#include "powercommscada/integration/forward/ForwardControlAdmission.h"
#include "powercommscada/control/ProtocolControlAuthorization.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QTest>
#include <QTemporaryDir>
#include "repositories/localcontrolrepository.h"
#include "repositories/forwardcontrolroutestore.h"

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
    QSet<QString> released;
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
    DbResult<bool> commandInterlockReleased(QStringView,QStringView id)override{return DbResult<bool>::success(released.contains(id.toString()));}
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
            ||!sameControlCommandIdentity(*found,next)||!controlTransitionAllowed(found->status,next.status)||!controlEvidenceTransitionAllowed(*found,next))return failed<ControlCommand>(DbErrorCode::InvalidData);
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
    std::optional<ControlRuntimeState> permissive,feedbackRuntime;
    bool pointReadAllowed=true;
    bool requesterAllowed=true,reviewerAllowed=true,readAllowed=true,cancelAllowed=true;
    int dispatches=0;
    std::function<ControlDispatchOutcome(const ControlCommand &)> onDispatch;
    std::function<void()> onAuthorize;
    ControlDispatchOutcome sendOutcome=ControlDispatchOutcome::Sent;
    QDateTime clockTime=now;
    std::unique_ptr<ControlService> service;
    explicit Harness(bool enabled=true,ProtocolExecutionPolicy policy=ProtocolExecutionPolicy::Disabled,bool managedDirect=false){
        service=std::make_unique<ControlService>(repository,
            [this](const ControlActor&actor,QStringView permission,const ControlTarget&target,QStringView,const QDateTime&){
                if(onAuthorize)onAuthorize();
                if(permission==u"point.read")return pointReadAllowed;
                if(permission==u"control.read")return readAllowed;
                if(permission==u"control.cancel")return cancelAllowed;
                if(permission==u"control.request")return target.pointId!=deniedPoint&&requesterAllowed&&actor.actorId==requester().actorId&&actor.authzVersion==3;
                if(permission==u"control.approve")return reviewerAllowed&&actor.actorId==reviewer().actorId&&actor.authzVersion==4;
                return false;
            },[this](QStringView,const ControlTarget&t){return t.pointId=="feedback-point"?feedbackRuntime:t.pointId=="permit-point"?permissive:std::optional<ControlRuntimeState>{runtime};},
            [this](const ControlCommand&c){++dispatches;return onDispatch?onDispatch(c):sendOutcome;},enabled,[this]{return clockTime;},policy,managedDirect);
    }
    ControlResult create(){return service->request(request(),requester(),now);}
    ControlResult approve(){return service->approve(QStringLiteral("project-1"),QStringLiteral("command-1"),repository.commands["command-1"].rowVersion,reviewer(),now.addSecs(1));}
    ControlResult dispatch(){return service->dispatch(QStringLiteral("project-1"),QStringLiteral("command-1"),repository.commands["command-1"].rowVersion,now.addSecs(2));}
};
void prepareProtocolFeedback(Harness &h){
    auto &t=h.repository.published.targets[0];
    t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};
    t.feedback=ControlFeedback{"feedback-point","feedback-binding","7",true,5000};
    h.runtime.supportsSimulation=false;h.runtime.supportsProtocol=true;h.runtime.supportsProtocolFeedback=true;h.runtime.streamId="stream";
    h.feedbackRuntime=h.runtime;
    realtime::PointState p;p.pointId="feedback-point";p.bindingId="feedback-binding";p.sourceGeneration=7;p.value=false;
    p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;
    p.receivedTime={now.toSecsSinceEpoch(),0};h.feedbackRuntime->observation=p;
}
ControlResult pendingProtocolFeedback(Harness &h){
    auto result=h.create();if(!result.succeeded())return result;
    result=h.approve();if(!result.succeeded())return result;
    result=h.dispatch();if(!result.succeeded())return result;
    return h.service->receipt(u"project-1",u"command-1",9,ControlStatus::ProtocolCompleted,"CONTROL_PROTOCOL_COMPLETED",now.addSecs(3));
}
realtime::PointPartitionBatch protocolFeedbackBatch(const Harness &h){
    realtime::PointPartitionBatch b;b.identity={"project-1","node-1","instance","revision-1","stream"};b.sessionEpoch=9;
    auto p=*h.feedbackRuntime->observation;p.value=true;p.receivedTime={now.addSecs(4).toSecsSinceEpoch(),0};b.updates={{10,p}};return b;
}
}

class TestControl final:public QObject {
    Q_OBJECT
private slots:
    void forwardAdmissionUsesCommonControlService();
    void authenticatedGatewayRequiresIndependentApproval();
    void localRepositoryPersistsAndFencesUnknown();
    void localRepositoryRequiresCurrentAuthorization();
    void forwardRoutePublicationAndRollback();
    void forwardSetpointRequiresExplicitCapabilityAndUnit();
    void managedFloatSetpointRequiresOptInPeerCapabilityAndIndependentApproval();
    void managedDirectSinglePointRequiresLocalOptInPeerCapabilityAndApproval();
    void forwardAdmissionRejectsUnsafeRoutes();
    void protocolServiceDurablePhaseAuthorization();
    void protocolServiceAdmissionAndIntentFailures();
    void durableAuthorizationRejectsChangedRow_data();
    void durableAuthorizationRejectsChangedRow();
    void protocolAddressRoundTripAndDigest();
    void independentFeedbackLifecycle();
    void scopedDependencyLossKeepsUnknownAndNeverResends();
    void protocolFeedbackLifecycle();
    void typedFeedbackLifecycleWhileCapabilityClosed();
    void typedPermissiveScopeAndFreshness();
    void typedExecutionRemainsUnavailable();
    void protocolFeedbackAdmissionAndReauthorization();
    void protocolFeedbackUnsafeSamples_data();
    void protocolFeedbackUnsafeSamples();
    void protocolFeedbackEvidenceAndRestart();
    void protocolFeedbackWindowEndsBeforeLaterPhase();
    void protocolScenesRemainUnsupported();
    void protocolScenesRequireScopeAndFeedback();
    void protocolScenePrefixRecheckedAtBothPhases();
    void protocolAutomaticScenePolicy();
    void sceneEntirePrefixRechecked();
    void permissiveConditionsFailClosedAndRecheck();
    void permissiveWireAndDigest();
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
namespace {
using namespace powercommscada::integration::forward_;
ForwardControlRoute forwardingRoute(){
    return {"master-a","upstream-breaker",ControlAction::Open,"project-1","breaker-open","revision-1","7",true};
}
ForwardControlOperation forwardingOperation(){
    return {"upstream-breaker",ControlAction::Open,"op-1",now.addSecs(120)};
}
std::optional<ForwardControlPeer> forwardingPeer(QStringView session){
    if(session!=u"trusted-session")return {};
    return ForwardControlPeer{"master-a",requester()};
}
}
void TestControl::localRepositoryPersistsAndFencesUnknown(){
    using PowerCommForwarder::Infrastructure::LocalControlRepository;
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto file=dir.filePath("commands.sqlite");
    auto published=targetSet();published.targets[0].approvalRequired=false;
    int dispatches=0;
    const ControlRuntimeState runtime{"revision-1","7",9,true,true,true,true};
    const auto allowed=[](const ControlActor &,QStringView,const ControlTarget &,QStringView,const QDateTime &){return true;};
    {
        LocalControlRepository repository(file,published);
        QVERIFY(repository.openAndRecover(now));
        ControlService service(repository,allowed,[&](QStringView,const ControlTarget&){return runtime;},
            [&](const ControlCommand&){++dispatches;return ControlDispatchOutcome::Sent;},true,[]{return now;});
        auto first=service.request(request(),requester(),now);
        QVERIFY2(first.succeeded(),qPrintable(first.reasonCode));
        QCOMPARE(first.command->status,ControlStatus::Ready);
        auto sent=service.dispatch(u"project-1",u"command-1",first.command->rowVersion,now.addSecs(1));
        QVERIFY2(sent.succeeded(),qPrintable(sent.reasonCode));
        QCOMPARE(sent.command->status,ControlStatus::Sent);
        QCOMPARE(dispatches,1);
        LocalControlRepository duplicate(file,published);
        QVERIFY(!duplicate.openAndRecover(now));
    }
    LocalControlRepository recovered(file,published);
    QVERIFY(recovered.openAndRecover(now.addSecs(2)));
    const auto saved=recovered.findCommand(u"project-1",u"command-1");
    QVERIFY(saved&&saved.value());
    QCOMPARE(saved.value()->status,ControlStatus::ResultUnknown);
    ControlService service(recovered,allowed,[&](QStringView,const ControlTarget&){return runtime;},
        [&](const ControlCommand&){++dispatches;return ControlDispatchOutcome::Sent;},true,[]{return now;});
    const auto repeated=service.request(request(),requester(),now.addSecs(3));
    QVERIFY(repeated.succeeded());
    QCOMPARE(repeated.command->status,ControlStatus::ResultUnknown);
    auto retry=request(); retry.commandId="command-2"; retry.idempotencyKey="key-2";
    QCOMPARE(service.request(retry,requester(),now.addSecs(4)).reasonCode,QStringLiteral("CONTROL_TARGET_BUSY"));
    QVERIFY(!service.dispatch(u"project-1",u"command-1",saved.value()->rowVersion,now.addSecs(4)).succeeded());
    QCOMPARE(dispatches,1);
}
void TestControl::localRepositoryRequiresCurrentAuthorization(){
    using PowerCommForwarder::Infrastructure::LocalControlRepository;
    QTemporaryDir dir; QVERIFY(dir.isValid());
    LocalControlRepository repository(dir.filePath("commands.sqlite"),targetSet());
    QVERIFY(repository.openAndRecover(now));
    const ControlRuntimeState runtime{"revision-1","7",9,true,true,true,true};
    int authorizations=0;
    ControlService service(repository,[&](const ControlActor &,QStringView permission,const ControlTarget &,
            QStringView,const QDateTime &){return permission!=u"control.request"||++authorizations==1;},
        [&](QStringView,const ControlTarget&){return runtime;},
        [](const ControlCommand&){return ControlDispatchOutcome::NotSent;},true,[]{return now;});
    QCOMPARE(service.request(request(),requester(),now).outcome,ControlOutcome::Forbidden);
    const auto untouched=repository.findCommand(u"project-1",u"command-1");
    QVERIFY(untouched&&!untouched.value());
}

void TestControl::forwardSetpointRequiresExplicitCapabilityAndUnit(){
    Harness h(true,ProtocolExecutionPolicy::ForwardDiscreteAndFloatSetpoint);prepareProtocolFeedback(h);
    auto &set=h.repository.published;set.schemaVersion=2;
    auto &target=set.targets[0];
    target.action=ControlAction::Setpoint;target.parameterType=ControlParameterType::Decimal;
    target.minimum="16";target.maximum="30";
    target.operation=ControlOperation{"Temperature","degC","0.5",{},0};
    target.protocolControl->encoding=ControlEncoding{50,"parameter","","1","0"};
    target.feedback->predicate=ControlPredicate{"range","","0.1","0.1"};
    target.feedback->parameterRelative=true;
    h.feedbackRuntime->observation->value=18.0;
    auto route=forwardingRoute();route.action=ControlAction::Setpoint;route.engineeringUnit="degC";
    auto op=forwardingOperation();op.action=ControlAction::Setpoint;op.parameter={ControlParameterType::Decimal,"22.5"};
    const auto submit=[&](const auto &candidate){
        return ForwardControlAdmission(*h.service,{candidate},forwardingPeer,true).submit(u"trusted-session",op,now);
    };
    auto wrong=route;wrong.engineeringUnit="degF";
    QCOMPARE(submit(wrong).reasonCode,QStringLiteral("CONTROL_TARGET_UNIT_CONFLICT"));
    wrong.engineeringUnit.clear();
    QCOMPARE(submit(wrong).reasonCode,QStringLiteral("FORWARD_CONTROL_UNIT_REQUIRED"));
    QCOMPARE(submit(route).reasonCode,QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
    h.runtime.supportsForwardFloatSetpoint=true;
    op.parameter.value="22.25";
    QCOMPARE(submit(route).outcome,ControlOutcome::InvalidRequest);
    op.parameter.value="31";
    QCOMPARE(submit(route).outcome,ControlOutcome::InvalidRequest);
    op.parameter.value="nan";
    QCOMPARE(submit(route).outcome,ControlOutcome::InvalidRequest);
    QCOMPARE(h.repository.writes,0);
    op.parameter.value="22.5";
    const auto accepted=submit(route);
    QVERIFY2(accepted.succeeded(),qPrintable(accepted.reasonCode));
    QCOMPARE(accepted.command->status,ControlStatus::AwaitingApproval);
    QCOMPARE(h.dispatches,0);
    op.parameter.value="23.0";
    QCOMPARE(submit(route).reasonCode,QStringLiteral("CONTROL_IDEMPOTENCY_CONFLICT"));
}

void TestControl::managedFloatSetpointRequiresOptInPeerCapabilityAndIndependentApproval(){
    const auto setup=[](Harness &h){
        prepareProtocolFeedback(h);h.repository.published.schemaVersion=2;
        auto &t=h.repository.published.targets[0];
        t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Decimal;
        t.minimum="16";t.maximum="30";t.operation=ControlOperation{"Temperature","degC","0.5",{},0};
        t.protocolControl->close=false;t.protocolControl->encoding=ControlEncoding{50,"parameter","","1","0"};
        t.feedback->predicate=ControlPredicate{"range","","0.1","0.1"};t.feedback->parameterRelative=true;
        h.feedbackRuntime->observation->value=18.0;
    };
    auto q=request();q.parameter={ControlParameterType::Decimal,"22.5"};q.expectedEngineeringUnit=QStringLiteral("degC");
    Harness ordinary(true,ProtocolExecutionPolicy::HumanDiscreteAndScenes);setup(ordinary);
    ordinary.runtime.supportsManagedFloatSetpoint=true;
    QCOMPARE(ordinary.service->request(q,requester(),now).reasonCode,QStringLiteral("CONTROL_DEVICE_OPERATIONS_UNAVAILABLE"));
    Harness h(true,ProtocolExecutionPolicy::HumanDiscreteScenesAndFloatSetpoint);setup(h);
    QCOMPARE(h.service->request(q,requester(),now).reasonCode,QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
    h.runtime.supportsManagedFloatSetpoint=true;
    auto missing=q;missing.expectedEngineeringUnit.reset();
    QCOMPARE(h.service->request(missing,requester(),now).reasonCode,QStringLiteral("CONTROL_SETPOINT_UNIT_REQUIRED"));
    auto wrong=q;wrong.expectedEngineeringUnit=QStringLiteral("degF");
    QCOMPARE(h.service->request(wrong,requester(),now).reasonCode,QStringLiteral("CONTROL_TARGET_UNIT_CONFLICT"));
    wrong=q;wrong.parameter.value="22.25";
    QCOMPARE(h.service->request(wrong,requester(),now).outcome,ControlOutcome::InvalidRequest);
    wrong=q;wrong.parameter.value="31";
    QCOMPARE(h.service->request(wrong,requester(),now).outcome,ControlOutcome::InvalidRequest);
    auto &target=h.repository.published.targets[0];
    target.protocolControl->selectBeforeExecute=false;
    QCOMPARE(h.service->request(q,requester(),now).reasonCode,QStringLiteral("CONTROL_DEVICE_OPERATIONS_UNAVAILABLE"));
    target.protocolControl->selectBeforeExecute=true;target.approvalRequired=false;
    QVERIFY(!h.service->request(q,requester(),now).succeeded());
    target.approvalRequired=true;
    QVERIFY(h.repository.commands.isEmpty());
    const auto admitted=h.service->request(q,requester(),now);
    QVERIFY2(admitted.succeeded(),qPrintable(admitted.reasonCode));
    QCOMPARE(admitted.command->status,ControlStatus::AwaitingApproval);QCOMPARE(h.dispatches,0);
    QVERIFY(!h.dispatch().succeeded());QCOMPARE(h.dispatches,0);
    const auto approved=h.approve();QVERIFY2(approved.succeeded(),qPrintable(approved.reasonCode));
    const auto sent=h.dispatch();QVERIFY2(sent.succeeded(),qPrintable(sent.reasonCode));
    const auto ack=h.service->receipt(u"project-1",u"command-1",9,ControlStatus::ProtocolCompleted,
        "CONTROL_PROTOCOL_COMPLETED",now.addSecs(3));
    QVERIFY2(ack.succeeded(),qPrintable(ack.reasonCode));QCOMPARE(ack.command->status,ControlStatus::Sent);
    auto evidence=protocolFeedbackBatch(h);evidence.updates[0].point.value=22.5;
    h.clockTime=now.addSecs(4);
    const auto confirmed=h.service->observeFeedback(u"project-1",u"command-1",&evidence,now.addSecs(4));
    QVERIFY2(confirmed.succeeded(),qPrintable(confirmed.reasonCode));
    QCOMPARE(confirmed.command->status,ControlStatus::ProtocolCompleted);
    QCOMPARE(h.dispatches,1);
}

void TestControl::managedDirectSinglePointRequiresLocalOptInPeerCapabilityAndApproval(){
    const auto setup=[](Harness &h){prepareProtocolFeedback(h);
        auto &t=h.repository.published.targets[0];t.protocolControl->close=false;
        t.protocolControl->selectBeforeExecute=false;
    };
    Harness disabled(true,ProtocolExecutionPolicy::HumanDiscreteAndScenes);setup(disabled);
    disabled.runtime.supportsManagedDirect=true;
    QCOMPARE(disabled.create().reasonCode,QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
    Harness h(true,ProtocolExecutionPolicy::HumanDiscreteAndScenes,true);setup(h);
    QCOMPARE(h.create().reasonCode,QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
    h.runtime.supportsManagedDirect=true;
    auto &target=h.repository.published.targets[0];target.approvalRequired=false;
    QCOMPARE(h.create().reasonCode,QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
    target.approvalRequired=true;
    const auto admitted=h.create();QVERIFY2(admitted.succeeded(),qPrintable(admitted.reasonCode));
    QCOMPARE(admitted.command->status,ControlStatus::AwaitingApproval);
    QVERIFY(!h.dispatch().succeeded());QCOMPARE(h.dispatches,0);
    const auto approved=h.approve();QVERIFY2(approved.succeeded(),qPrintable(approved.reasonCode));
    const auto sent=h.dispatch();QVERIFY2(sent.succeeded(),qPrintable(sent.reasonCode));
    QCOMPARE(h.dispatches,1);
}

void TestControl::forwardRoutePublicationAndRollback(){
    using PowerCommForwarder::Infrastructure::ForwardControlRouteStore;
    using Status=ForwardControlRouteStore::Status;
    QTemporaryDir dir;QVERIFY(dir.isValid());
    const auto file=dir.filePath("route-catalog.sqlite");
    Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
    auto targets=h.repository.published;
    const auto canDraft=[](QStringView,const auto &,const auto &){return true;};
    const auto canPublish=[](QStringView actor,QStringView project,const auto &,const auto &){
        return actor==u"publisher"&&project==u"project-1";
    };
    const auto route=forwardingRoute();
    const ForwardControlRouteStore::Entries entries{{route,1,11}};
    QByteArray oldSha,exported;
    {
        ForwardControlRouteStore store(file,"project-1");
        QVERIFY(store.open());
        QCOMPARE(store.read(targets).generation,0);
        const auto draft=store.saveDraft(entries,targets,0,{},canDraft);
        QCOMPARE(draft.status,Status::Ok);
        oldSha=draft.draftSha256;
        QVERIFY(!oldSha.isEmpty());
        QVERIFY(store.read(targets).published.isEmpty());
        QCOMPARE(store.saveDraft(entries,targets,0,{},canDraft).status,Status::Conflict);
        QCOMPARE(store.publish(targets,0,oldSha,u"editor",canPublish).status,Status::Forbidden);
        auto changed=targets;changed.targets[0].sourceGeneration="8";
        QCOMPARE(store.publish(changed,0,oldSha,u"publisher",canPublish).status,Status::Invalid);
        const auto published=store.publish(targets,0,oldSha,u"publisher",canPublish);
        QCOMPARE(published.status,Status::Ok);
        QCOMPARE(published.generation,1);
        QCOMPARE(published.published.size(),1);
        const auto backup=store.exportPublished(targets);QVERIFY(backup);
        exported=*backup;
        QCOMPARE(store.publish(targets,0,oldSha,u"publisher",canPublish).status,Status::Conflict);
        auto duplicate=entries;duplicate.append(entries.first());
        QCOMPARE(store.saveDraft(duplicate,targets,1,{},canDraft).status,Status::Invalid);
    }
    ForwardControlRouteStore reopened(file,"project-1");
    QVERIFY(reopened.open());
    QCOMPARE(reopened.read(targets).published.size(),1);
    const auto rollback=reopened.stageRollback(targets,1,{},canDraft);
    QCOMPARE(rollback.status,Status::Ok);
    QVERIFY(!rollback.draftSha256.isEmpty());
    QCOMPARE(reopened.read(targets).published.size(),1); // Rollback draft is not live.
    const auto published=reopened.publish(targets,1,rollback.draftSha256,u"publisher",canPublish);
    QCOMPARE(published.status,Status::Ok);
    QCOMPARE(published.generation,2);
    QVERIFY(published.published.isEmpty());
    auto corrupted=exported;corrupted.replace("breaker-open","breaker-other");
    QCOMPARE(reopened.stageImport(corrupted,targets,2,{},canDraft).status,Status::Invalid);
    const auto imported=reopened.stageImport(exported,targets,2,{},canDraft);
    QCOMPARE(imported.status,Status::Ok);
    QVERIFY(reopened.read(targets).published.isEmpty());
    const auto restored=reopened.publish(targets,2,imported.draftSha256,u"publisher",canPublish);
    QCOMPARE(restored.status,Status::Ok);
    QCOMPARE(restored.generation,3);
    QCOMPARE(restored.published.size(),1);
}

void TestControl::authenticatedGatewayRequiresIndependentApproval(){
    Harness h;h.repository.published.targets.first().approvalRequired=false;
    auto op=forwardingOperation();op.requireNewRequest=true;
    ForwardControlAdmission ingress(*h.service,{forwardingRoute()},forwardingPeer,true);
    QCOMPARE(ingress.submit(u"trusted-session",op,now).reasonCode,
             QStringLiteral("CONTROL_GATEWAY_APPROVAL_POLICY_REQUIRED"));
    QCOMPARE(h.repository.writes,0);
    QCOMPARE(h.dispatches,0);
}

void TestControl::forwardAdmissionUsesCommonControlService(){
    Harness h;
    ForwardControlAdmission ingress(*h.service,{forwardingRoute()},forwardingPeer,true);
    const auto first=ingress.submit(u"trusted-session",forwardingOperation(),now);
    QVERIFY2(first.succeeded(),qPrintable(first.reasonCode));
    QCOMPARE(first.command->status,ControlStatus::AwaitingApproval);
    QCOMPARE(first.command->target.targetId,QStringLiteral("breaker-open"));
    QCOMPARE(h.repository.writes,1);
    QCOMPARE(h.dispatches,0);
    const auto repeated=ingress.submit(u"trusted-session",forwardingOperation(),now);
    QVERIFY(repeated.succeeded());
    QCOMPARE(repeated.command->commandId,first.command->commandId);
    QCOMPARE(h.repository.writes,1);
    auto changed=forwardingOperation();changed.deadlineUtc=now.addSecs(99);
    QCOMPARE(ingress.submit(u"trusted-session",changed,now).outcome,ControlOutcome::Conflict);
    auto republished=forwardingRoute();republished.configRevision="revision-2";
    ForwardControlAdmission nextRevision(*h.service,{republished},forwardingPeer,true);
    QCOMPARE(nextRevision.submit(u"trusted-session",forwardingOperation(),now).reasonCode,
             QStringLiteral("CONTROL_IDEMPOTENCY_CONFLICT"));
    h.readAllowed=false;
    QCOMPARE(ingress.submit(u"trusted-session",forwardingOperation(),now).outcome,ControlOutcome::Forbidden);
    QCOMPARE(h.dispatches,0);
}
void TestControl::forwardAdmissionRejectsUnsafeRoutes(){
    Harness h;auto route=forwardingRoute();auto op=forwardingOperation();
    const auto submit=[&](QVector<ForwardControlRoute> routes,bool enabled=true,QStringView session=u"trusted-session"){
        return ForwardControlAdmission(*h.service,std::move(routes),forwardingPeer,enabled).submit(session,op,now);
    };
    QCOMPARE(submit({route},false).outcome,ControlOutcome::Disabled);
    QCOMPARE(submit({route},true,u"unknown").outcome,ControlOutcome::Forbidden);
    QCOMPARE(submit({}).outcome,ControlOutcome::Forbidden);
    QCOMPARE(submit({route,route}).outcome,ControlOutcome::Conflict);
    auto wrong=route;wrong.upstreamId="master-b";
    QCOMPARE(submit({wrong}).outcome,ControlOutcome::Forbidden);
    wrong=route;wrong.enabled=false;
    QCOMPARE(submit({wrong}).outcome,ControlOutcome::Forbidden);
    wrong=route;wrong.configRevision="old-revision";
    QCOMPARE(submit({wrong}).outcome,ControlOutcome::Conflict);
    wrong=route;wrong.sourceGeneration="6";
    QCOMPARE(submit({wrong}).outcome,ControlOutcome::Conflict);
    wrong=route;wrong.action=op.action=ControlAction::Close;
    QCOMPARE(submit({wrong}).reasonCode,QStringLiteral("CONTROL_TARGET_ACTION_CONFLICT"));
    op.action=ControlAction::Setpoint;
    QCOMPARE(submit({route}).outcome,ControlOutcome::Unsupported);
    op=forwardingOperation();h.requesterAllowed=false;
    QCOMPARE(submit({route}).outcome,ControlOutcome::Forbidden);
    QCOMPARE(h.repository.writes,0);
    QCOMPARE(h.dispatches,0);
}

void TestControl::typedExecutionRemainsUnavailable(){
    Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
    auto &t=h.repository.published.targets[0];t.action=ControlAction::Start;
    t.operation=ControlOperation{"启动","","",{},0};
    t.protocolControl->encoding=ControlEncoding{45,"fixed","1","1","0"};
    t.feedback->predicate=ControlPredicate{"boolean","true","",""};
    auto result=h.create();QVERIFY(!result.succeeded());QCOMPARE(result.reasonCode,QString("CONTROL_DEVICE_OPERATIONS_UNAVAILABLE"));
    QCOMPARE(h.repository.writes,0);QCOMPARE(h.dispatches,0);
}
void TestControl::typedPermissiveScopeAndFreshness(){
    FakeRepository repository;auto t=target();
    t.operation=ControlOperation{"启停","","",{},0};
    t.permissives={{"permit","permit-point","permit-binding","7",false,"other-node",ControlPredicate{"range","","10","12"},0}};
    ControlRuntimeState base{"revision-1","7",9,true,true,true,true};base.streamId="base-stream";
    ControlRuntimeState permit=base;permit.sessionEpoch=10;permit.streamId="other-stream";
    realtime::PointState p;p.pointId="permit-point";p.bindingId="permit-binding";p.sourceGeneration=7;p.value=qint64(11);
    p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;p.receivedTime={now.addSecs(-3600).toSecsSinceEpoch(),0};permit.observation=p;
    QString observedNode;bool allowed=true;
    ControlService service(repository,[&](const auto&,QStringView permission,const auto&,QStringView,const auto&){return permission==u"point.read"&&allowed;},
        [&](QStringView,const ControlTarget &target)->std::optional<ControlRuntimeState>{
            if(target.pointId=="permit-point"){observedNode=target.nodeId;return permit;}return base;
        },{},true,[&]{return now;});
    QVERIFY(service.permissiveBlockReason(t,u"project-1",requester(),now).isEmpty());QCOMPARE(observedNode,QString("other-node"));
    t.permissives[0].maximumAgeMillis=1000;
    QCOMPARE(service.permissiveBlockReason(t,u"project-1",requester(),now),QString("CONTROL_PERMISSIVE_UNAVAILABLE"));
    permit.observation->receivedTime={now.toSecsSinceEpoch(),0};
    QVERIFY(service.permissiveBlockReason(t,u"project-1",requester(),now).isEmpty());
    permit.observation->value=qint64(15);
    QCOMPARE(service.permissiveBlockReason(t,u"project-1",requester(),now),QString("CONTROL_PERMIT_BLOCKED"));
    permit.observation->value=true;
    QCOMPARE(service.permissiveBlockReason(t,u"project-1",requester(),now),QString("CONTROL_PERMISSIVE_UNAVAILABLE"));
    allowed=false;QCOMPARE(service.permissiveBlockReason(t,u"project-1",requester(),now),QString("CONTROL_FORBIDDEN"));
    allowed=true;t.permissives[0].nodeId=t.nodeId;
    QCOMPARE(service.permissiveBlockReason(t,u"project-1",requester(),now),QString("CONTROL_PERMISSIVE_UNAVAILABLE"));
}
void TestControl::typedFeedbackLifecycleWhileCapabilityClosed(){
    for(bool unsafe:{false,true}){
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
        auto &t=h.repository.published.targets[0];t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Decimal;
        t.minimum="16";t.maximum="30";t.approvalRequired=false;
        t.operation=ControlOperation{"温度","℃","0.5",{},0};
        t.protocolControl=ControlProtocol{"channel-1",1,500,false,ControlEncoding{50,"parameter","","1","0"}};
        t.feedback=ControlFeedback{"feedback-point","feedback-binding","7",false,5000,ControlPredicate{"range","","0.1","0.1"},true};
        h.feedbackRuntime->observation->value=realtime::DecimalValue{210,1};
        ControlCommand c;c.projectId="project-1";c.commandId="command-1";c.idempotencyKey="key-1";c.target=t;
        c.parameter={ControlParameterType::Decimal,"22.5"};c.actor=requester();c.createdAtUtc=now;c.updatedAtUtc=now.addSecs(3);
        c.deadlineUtc=now.addSecs(120);c.status=ControlStatus::Sent;c.reasonCode="CONTROL_FEEDBACK_PENDING";c.executionGeneration=9;
        ControlFeedbackEvidence e;e.armedAtUtc=now.addSecs(2);e.protocolCompletedAtUtc=now.addSecs(3);e.deadlineUtc=now.addSecs(7);
        e.streamId="stream";e.baselineReceived={now.toSecsSinceEpoch(),0};c.feedbackEvidence=e;c.requestSha256=controlCommandDigest(c);
        QString error;QVERIFY2(validateControlCommand(c,&error),qPrintable(error));h.repository.commands[c.commandId]=c;
        auto batch=protocolFeedbackBatch(h);batch.updates[0].point.value=realtime::DecimalValue{227,1};h.clockTime=now.addSecs(4);
        auto result=h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(4));
        QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Sent);QCOMPARE(h.dispatches,0);
        if(unsafe)batch.updates[0].point.quality.validity=realtime::Validity::Bad;
        else batch.updates[0].point.value=realtime::DecimalValue{225,1};
        result=h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(4));
        QVERIFY2(result.succeeded(),qPrintable(result.reasonCode));
        QCOMPARE(result.command->status,unsafe?ControlStatus::ResultUnknown:ControlStatus::ProtocolCompleted);
        if(!unsafe)QCOMPARE(result.command->feedbackEvidence->sample["value"].toObject(),controlObservationValueToJson(realtime::DecimalValue{225,1}));
        QCOMPARE(h.dispatches,0);
    }
}
void TestControl::protocolServiceDurablePhaseAuthorization(){
    for(bool feedback:{false,true})for(bool revoke:{false,true}){
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);
        auto &t=h.repository.published.targets[0];t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};
        h.runtime.supportsSimulation=false;h.runtime.supportsProtocol=true;
        if(feedback)prepareProtocolFeedback(h);
        QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());
        bool selected=false,executed=false;ControlCommand dispatched;
        h.onDispatch=[&](const ControlCommand &c){
            dispatched=c;
            ProtocolControlAuthorization phases(c,"instance-1",11,[&]{return h.clockTime;});
            const auto &p=*c.target.protocolControl;
            PowerComm::ControlWire::Execution e{c.projectId,c.commandId,c.target.nodeId,p.channelId,c.target.configRevision,c.target.targetBindingId,
                c.target.sourceGeneration,c.executionGeneration,11,p.commonAddress,p.ioa,p.close,c.deadlineUtc,controlCommandToJson(c)};
            auto authorize=[&](const auto &bound){return h.service->dispatchAuthorizationBlockReason(bound,now.addSecs(2)).isEmpty();};
            auto check=PowerComm::ControlWire::challenge(e,"instance-1","select",QString::fromLatin1(c.requestSha256));
            selected=phases.respond(check,authorize)["authorized"].toBool();
            if(revoke)h.reviewerAllowed=false;
            check=PowerComm::ControlWire::challenge(e,"instance-1","execute",QString::fromLatin1(c.requestSha256));
            executed=phases.respond(check,authorize)["authorized"].toBool();
            return executed?ControlDispatchOutcome::Sent:ControlDispatchOutcome::ResultUnknown;
        };
        auto sent=h.dispatch();QVERIFY2(sent.succeeded(),qPrintable(sent.reasonCode));QVERIFY(selected);QCOMPARE(executed,!revoke);
        QCOMPARE(sent.command->status,revoke?ControlStatus::ResultUnknown:ControlStatus::Sent);
        QVERIFY(!h.service->dispatchAuthorizationBlockReason(dispatched,now.addSecs(3)).isEmpty());
        if(!revoke){
            auto result=h.service->receipt(u"project-1",u"command-1",9,ControlStatus::ProtocolCompleted,"CONTROL_PROTOCOL_COMPLETED",now.addSecs(3));
            QVERIFY(result.succeeded());QCOMPARE(result.command->status,feedback?ControlStatus::Sent:ControlStatus::ProtocolCompleted);
        }
        auto replay=h.create();QVERIFY(replay.succeeded());QCOMPARE(h.dispatches,1);QVERIFY(!h.dispatch().succeeded());
        QCOMPARE(h.repository.audits,h.repository.writes);
    }
}
void TestControl::protocolServiceAdmissionAndIntentFailures(){
    {
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);auto t=target();t.executionMode="protocol";
        t.protocolControl=ControlProtocol{"channel-1",1,500,true};h.runtime.supportsProtocol=true;
        auto system=requester();system.system=true;system.sessionId.clear();
        QCOMPARE(h.service->requestBlockReason(t,u"project-1",system,now),QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
        t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Int64;
        QCOMPARE(h.service->requestBlockReason(t,u"project-1",requester(),now),QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
    }
    for(int mode=0;mode<9;++mode){
        Harness h(true,mode==0?ProtocolExecutionPolicy::Disabled:ProtocolExecutionPolicy::HumanDiscrete);
        auto &t=h.repository.published.targets[0];t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};
        h.runtime.supportsProtocol=true;h.runtime.supportsSimulation=false;
        if(mode==1)h.runtime.supportsProtocol=false;
        if(mode==2)t.protocolControl.reset();
        if(mode==3)t.feedback=ControlFeedback{"feedback-point","feedback-binding","7",true,5000};
        if(mode==4)h.runtime.goodQuality=false;
        if(mode<=4){QVERIFY(!h.create().succeeded());QCOMPARE(h.repository.writes,0);continue;}
        QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());
        if(mode==5)h.repository.unknownTransition=true;
        if(mode==6)h.repository.auditFailure=true;
        if(mode==7)h.repository.afterIntent=[&]{h.runtime.supportsProtocol=false;};
        if(mode==8)h.repository.afterIntent=[&]{h.runtime.sessionEpoch++;};
        const auto result=h.dispatch();QCOMPARE(h.dispatches,0);
        if(mode<=6)QVERIFY(!result.succeeded());else {QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);}
    }
}
void TestControl::durableAuthorizationRejectsChangedRow_data(){
    QTest::addColumn<int>("mutation");
    const char *names[]={"missing","storage-failure","reconciled","row-version","approver","epoch","during-authorization","expired-during-read","requester-revoked","approver-revoked","revision-changed","quality-lost"};
    for(int i=0;i<12;++i)QTest::newRow(names[i])<<i;
}
void TestControl::durableAuthorizationRejectsChangedRow(){
    QFETCH(int,mutation);Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);
    auto &t=h.repository.published.targets[0];t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};h.runtime.supportsProtocol=true;
    QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());QString blocked;bool initiallyAllowed=false;
    h.onDispatch=[&](const ControlCommand &c){
        initiallyAllowed=h.service->dispatchAuthorizationBlockReason(c,now.addSecs(2)).isEmpty();
        auto &stored=h.repository.commands[c.commandId];
        switch(mutation){
        case 0:h.repository.commands.remove(c.commandId);break;
        case 1:h.repository.unavailable=true;break;
        case 2:h.repository.reconcileInterrupted(now.addSecs(3));break;
        case 3:++stored.rowVersion;break;
        case 4:stored.approver.authzVersion++;break;
        case 5:stored.executionGeneration++;break;
        case 6:h.onAuthorize=[&]{++h.repository.commands[c.commandId].rowVersion;};break;
        case 7:h.onAuthorize=[&]{h.clockTime=c.deadlineUtc;};break;
        case 8:h.requesterAllowed=false;break;
        case 9:h.reviewerAllowed=false;break;
        case 10:h.runtime.configRevision="revision-2";break;
        case 11:h.runtime.goodQuality=false;break;
        }
        blocked=h.service->dispatchAuthorizationBlockReason(c,now.addSecs(2));
        h.onAuthorize={};return ControlDispatchOutcome::ResultUnknown;
    };
    h.dispatch();QVERIFY(initiallyAllowed);QVERIFY2(!blocked.isEmpty(),qPrintable(blocked));QCOMPARE(h.dispatches,1);
}
void TestControl::protocolAddressRoundTripAndDigest(){
    auto set=targetSet();auto &t=set.targets[0];t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};
    ControlTargetSet parsed;QVERIFY(decodeControlTargetSet(encodeControlTargetSet(set),&parsed));
    QCOMPARE(parsed.targets[0].protocolControl->ioa,500);
    ControlCommand c;c.target=t;const auto digest=controlCommandDigest(c);
    c.target.protocolControl->close=false;QVERIFY(controlCommandDigest(c)!=digest);
    c.target=t;c.target.protocolControl->ioa++;QVERIFY(controlCommandDigest(c)!=digest);
    for(const auto key:{"commonAddress","ioa","close","selectBeforeExecute","schemaVersion","kind","channelId"}){
        auto o=controlTargetSetToJson(set);auto target=controlTargetToJson(t);auto p=target["protocolControl"].toObject();p.remove(key);target["protocolControl"]=p;o["targets"]=QJsonArray{target};
        QVERIFY(!decodeControlTargetSet(QJsonDocument(o).toJson(),&parsed));
    }
    for(int address:{-1,16777216}){auto invalid=t;invalid.protocolControl->ioa=address;QVERIFY(!validateControlTarget(invalid));}
    auto invalid=t;invalid.executionMode="simulation";QVERIFY(!validateControlTarget(invalid));
    invalid=t;invalid.protocolControl->commonAddress=0;QVERIFY(!validateControlTarget(invalid));
    auto o=controlTargetSetToJson(set);auto obj=controlTargetToJson(t);auto p=obj["protocolControl"].toObject();p["ioa"]=1.5;obj["protocolControl"]=p;o["targets"]=QJsonArray{obj};QVERIFY(!decodeControlTargetSet(QJsonDocument(o).toJson(),&parsed));
}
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
    h.repository.published.targets[0].protocolControl=ControlProtocol{"channel-1",1,500,true};
    QCOMPARE(h.create().outcome,ControlOutcome::Unsupported);QCOMPARE(h.repository.commands.size(),0);QCOMPARE(h.dispatches,0);
}
void TestControl::permissiveConditionsFailClosedAndRecheck(){
    auto setup=[](Harness &h){
        h.repository.published.targets[0].permissives={{"remote","permit-point","permit-binding","7",true}};
        h.permissive=h.runtime;realtime::PointState p;p.pointId="permit-point";p.bindingId="permit-binding";p.sourceGeneration=7;p.value=true;
        p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;
        p.receivedTime={now.toSecsSinceEpoch(),0};h.permissive->observation=p;
    };
    {Harness h;setup(h);QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());QVERIFY(h.dispatch().succeeded());QCOMPARE(h.dispatches,1);
     auto command=h.repository.commands["command-1"];QVERIFY(h.service->executionBlockReason(command,now.addSecs(3)).isEmpty());
     h.permissive->observation->value=false;QCOMPARE(h.service->executionBlockReason(command,now.addSecs(3)),QStringLiteral("CONTROL_REMOTE_REQUIRED"));
     h.permissive->observation->value=true;h.pointReadAllowed=false;QCOMPARE(h.service->executionBlockReason(command,now.addSecs(3)),QStringLiteral("CONTROL_FORBIDDEN"));}
    for(int mode=0;mode<11;++mode){Harness h;setup(h);
        switch(mode){case 0:h.permissive.reset();break;case 1:h.permissive->observation->value=qint64(1);break;
        case 2:h.permissive->observation->quality.test=true;break;case 3:h.permissive->observation->quality.substituted=true;break;
        case 4:h.permissive->observation->quality.validity=realtime::Validity::Bad;break;
        case 5:h.permissive->sourceGeneration="8";break;case 6:h.permissive->sessionEpoch=10;break;
        case 7:h.permissive->observation->receivedTime.seconds-=31;break;case 8:h.permissive->current=false;break;
        case 9:h.permissive->observation->bindingId="wrong";break;case 10:h.permissive->streamId="replacement-stream";break;}
        QCOMPARE(h.create().reasonCode,QStringLiteral("CONTROL_PERMISSIVE_UNAVAILABLE"));QCOMPARE(h.repository.writes,0);QCOMPARE(h.dispatches,0);
    }
    for(const auto &role:QStringList{"remote","maintenance","fault","permit"}){
        Harness h;setup(h);h.repository.published.targets[0].permissives[0].role=role;
        QVERIFY(h.create().succeeded());h.permissive->observation->value=false;
        auto result=h.approve();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);QCOMPARE(h.dispatches,0);
    }
    {Harness h;setup(h);QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());
     h.repository.afterIntent=[&]{h.permissive->observation->value=false;};
     auto result=h.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);QCOMPARE(h.dispatches,0);}
}
void TestControl::permissiveWireAndDigest(){
    auto set=targetSet();set.targets[0].permissives={{"maintenance","permit-point","permit-binding","7",false}};
    const auto bytes=encodeControlTargetSet(set);QVERIFY(!bytes.isEmpty());ControlTargetSet decoded;
    QVERIFY(decodeControlTargetSet(bytes,&decoded));QCOMPARE(encodeControlTargetSet(decoded),bytes);
    auto duplicate=set;duplicate.targets[0].permissives.append(duplicate.targets[0].permissives.first());QVERIFY(!validateControlTargetSet(duplicate));
    auto o=controlTargetSetToJson(set);auto targets=o["targets"].toArray();auto t=targets[0].toObject();auto values=t["permissives"].toArray();auto p=values[0].toObject();p["expectedValue"]="false";values[0]=p;t["permissives"]=values;targets[0]=t;o["targets"]=targets;
    QVERIFY(!decodeControlTargetSet(QJsonDocument(o).toJson(),&decoded));
    ControlCommand command;command.target=set.targets[0];const auto digest=controlCommandDigest(command);
    command.target.permissives[0].expectedValue=true;QVERIFY(controlCommandDigest(command)!=digest);
}

void TestControl::scopedDependencyLossKeepsUnknownAndNeverResends(){
 for(int mode=0;mode<8;++mode){
    Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
    auto &target=h.repository.published.targets[0];target.permissives={{"permit","permit-point","permit-binding","7",true}};
    h.permissive=h.runtime;auto p=*h.feedbackRuntime->observation;p.pointId="permit-point";p.bindingId="permit-binding";p.value=true;h.permissive->observation=p;
    auto pending=pendingProtocolFeedback(h);QVERIFY2(pending.succeeded(),qPrintable(pending.reasonCode));
    auto input=protocolFeedbackBatch(h);QSet<QString> affected{mode==1?"point-1":mode==2?"permit-point":mode==3?"feedback-point":"unrelated"};
    if(mode==4){affected={"point-1"};input.identity.nodeId="another-node";}
    if(mode==5){affected={"point-1"};input.sessionEpoch++;}
    if(mode==6)h.runtime.current=false;
    if(mode==7)h.permissive->current=false;
    auto result=mode<6?h.service->observeDependencyLoss(u"project-1",u"command-1",input.identity,input.sessionEpoch,affected,now.addSecs(4))
        :h.service->observeFeedback(u"project-1",u"command-1",nullptr,now.addSecs(4));
    QVERIFY(result.succeeded());const bool lost=(mode>=1&&mode<=3)||mode>=6;
    QCOMPARE(result.command->status,lost?ControlStatus::ResultUnknown:ControlStatus::Sent);
    if(lost){QCOMPARE(result.command->reasonCode,QStringLiteral("CONTROL_REQUIRED_INPUT_LOST"));
        h.runtime.current=true;h.permissive->current=true;
        const auto restored=h.service->observeFeedback(u"project-1",u"command-1",&input,now.addSecs(4));
        QVERIFY(restored.succeeded());QCOMPARE(restored.command->status,ControlStatus::ResultUnknown);
        QVERIFY(restored.command->feedbackEvidence->sample.isEmpty());}
    QCOMPARE(h.dispatches,1);
 }
}
void TestControl::independentFeedbackLifecycle(){
    auto arm=[](Harness &h){
        h.runtime.streamId="stream";h.feedbackRuntime=h.runtime;
        realtime::PointState p;p.pointId="feedback-point";p.bindingId="feedback-binding";p.sourceGeneration=7;p.value=false;
        p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;p.receivedTime={now.toSecsSinceEpoch(),0};h.feedbackRuntime->observation=p;
        h.repository.published.targets[0].feedback=ControlFeedback{"feedback-point","feedback-binding","7",true,5000};
    };
    auto sent=[&](Harness &h){arm(h);QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());QVERIFY(h.dispatch().succeeded());
        auto receipt=h.service->receipt(u"project-1",u"command-1",9,ControlStatus::ProtocolCompleted,"CONTROL_SIMULATION_COMPLETED",now.addSecs(3));
        QVERIFY(receipt.succeeded());QCOMPARE(receipt.command->status,ControlStatus::Sent);QCOMPARE(receipt.command->reasonCode,QStringLiteral("CONTROL_FEEDBACK_PENDING"));};
    auto batch=[&](Harness &h){realtime::PointPartitionBatch b;b.identity={"project-1","node-1","instance","revision-1","stream"};b.sessionEpoch=9;
        auto p=*h.feedbackRuntime->observation;p.value=true;p.receivedTime={now.addSecs(4).toSecsSinceEpoch(),0};b.updates={{10,p}};return b;};
    {Harness h;sent(h);auto b=batch(h);auto stale=b;stale.updates[0].point.receivedTime={now.toSecsSinceEpoch(),0};
        auto old=h.service->observeFeedback(u"project-1",u"command-1",&stale,now.addSecs(4));QVERIFY(old.succeeded());QCOMPARE(old.command->status,ControlStatus::Sent);
        auto matched=h.service->observeFeedback(u"project-1",u"command-1",&b,now.addSecs(4));QVERIFY(matched.succeeded());QCOMPARE(matched.command->status,ControlStatus::ProtocolCompleted);
        QCOMPARE(matched.command->reasonCode,QStringLiteral("CONTROL_SIMULATION_FEEDBACK_MATCHED"));QVERIFY(!matched.command->feedbackEvidence->sample.isEmpty());
        ControlCommand restored;QVERIFY(decodeControlCommand(encodeControlCommand(*matched.command),&restored));QCOMPARE(encodeControlCommand(restored),encodeControlCommand(*matched.command));
        auto again=h.service->observeFeedback(u"project-1",u"command-1",&b,now.addSecs(5));QCOMPARE(again.command->rowVersion,matched.command->rowVersion);QCOMPARE(h.dispatches,1);
    }
    for(int mode=0;mode<6;++mode){Harness h;sent(h);auto b=batch(h);const realtime::PointPartitionBatch *input=&b;
        switch(mode){case 0:h.clockTime=now.addSecs(8);input=nullptr;break;case 1:b.updates[0].point.quality.test=true;break;
        case 2:b.identity.streamId="reconnected";break;case 3:h.feedbackRuntime->nodeOnline=false;break;
        case 4:input=nullptr;break;case 5:b.updates[0].point.value=false;break;}
        auto result=h.service->observeFeedback(u"project-1",u"command-1",input,now.addSecs(4),mode==4);QVERIFY(result.succeeded());
        QCOMPARE(result.command->status,mode==5?ControlStatus::Sent:ControlStatus::ResultUnknown);QCOMPARE(h.dispatches,1);
    }
    {Harness h;sent(h);h.repository.auditFailure=true;auto b=batch(h);QVERIFY(!h.service->observeFeedback(u"project-1",u"command-1",&b,now.addSecs(4)).succeeded());QCOMPARE(h.repository.commands["command-1"].status,ControlStatus::Sent);}
    {Harness h;sent(h);QVERIFY(h.repository.reconcileInterrupted(now.addSecs(4)));QCOMPARE(h.repository.commands["command-1"].status,ControlStatus::ResultUnknown);auto b=batch(h);QCOMPARE(h.service->observeFeedback(u"project-1",u"command-1",&b,now.addSecs(4)).command->status,ControlStatus::ResultUnknown);}
    {Harness h;arm(h);h.pointReadAllowed=false;QCOMPARE(h.create().outcome,ControlOutcome::Forbidden);QCOMPARE(h.dispatches,0);}
}

void TestControl::protocolFeedbackLifecycle(){
    Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
    auto created=h.create();QVERIFY2(created.succeeded(),qPrintable(created.reasonCode));const auto digest=created.command->requestSha256;
    QVERIFY(h.approve().succeeded());auto sent=h.dispatch();QVERIFY2(sent.succeeded(),qPrintable(sent.reasonCode));
    QCOMPARE(sent.command->status,ControlStatus::Sent);QVERIFY(sent.command->feedbackEvidence);
    QVERIFY(!sent.command->feedbackEvidence->protocolCompletedAtUtc.isValid());QVERIFY(sent.command->feedbackEvidence->sample.isEmpty());
    QCOMPARE(sent.command->feedbackEvidence->armedAtUtc,now.addSecs(2));
    QCOMPARE(sent.command->feedbackEvidence->baselineReceived.seconds,now.toSecsSinceEpoch());
    auto batch=protocolFeedbackBatch(h);
    auto premature=h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(4));
    QVERIFY(premature.succeeded());QCOMPARE(premature.command->rowVersion,sent.command->rowVersion);
    auto pending=h.service->receipt(u"project-1",u"command-1",9,ControlStatus::ProtocolCompleted,"CONTROL_PROTOCOL_COMPLETED",now.addSecs(3));
    QVERIFY2(pending.succeeded(),qPrintable(pending.reasonCode));QCOMPARE(pending.command->status,ControlStatus::Sent);
    QCOMPARE(pending.command->reasonCode,QStringLiteral("CONTROL_FEEDBACK_PENDING"));QCOMPARE(pending.command->requestSha256,digest);
    auto repeated=h.service->receipt(u"project-1",u"command-1",9,ControlStatus::ProtocolCompleted,"CONTROL_PROTOCOL_COMPLETED",now.addSecs(4));
    QVERIFY(repeated.succeeded());QCOMPARE(repeated.command->rowVersion,pending.command->rowVersion);
    // A current cache/snapshot alone is not a new authenticated live increment.
    h.feedbackRuntime->observation=batch.updates[0].point;
    auto cached=h.service->observeFeedback(u"project-1",u"command-1",nullptr,now.addSecs(4));
    QVERIFY(cached.succeeded());QCOMPARE(cached.command->status,ControlStatus::Sent);QVERIFY(cached.command->feedbackEvidence->sample.isEmpty());
    auto old=batch;old.updates[0].point.receivedTime={now.toSecsSinceEpoch(),0};
    QCOMPARE(h.service->observeFeedback(u"project-1",u"command-1",&old,now.addSecs(4)).command->status,ControlStatus::Sent);
    batch.updates[0].point.sourceTime=realtime::SourceInstant{{now.addSecs(4).toSecsSinceEpoch(),0},realtime::TimePrecision::Millisecond,true};
    batch.updates[0].point.quality.raw=realtime::RawQuality{"iec104",0};
    auto matched=h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(4));
    QVERIFY2(matched.succeeded(),qPrintable(matched.reasonCode));QCOMPARE(matched.command->status,ControlStatus::ProtocolCompleted);
    QCOMPARE(matched.command->reasonCode,QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"));QCOMPARE(matched.command->requestSha256,digest);
    QCOMPARE(matched.command->feedbackEvidence->sample["sequence"].toString(),QStringLiteral("10"));
    QCOMPARE(matched.command->feedbackEvidence->sample["sourceTime"].toObject()["trusted"].toBool(),true);
    QCOMPARE(matched.command->feedbackEvidence->sample["quality"].toObject()["raw"].toObject()["protocol"].toString(),QStringLiteral("iec104"));
    ControlCommand restored;const auto bytes=encodeControlCommand(*matched.command);QVERIFY(!bytes.isEmpty());
    QVERIFY(decodeControlCommand(bytes,&restored));QCOMPARE(encodeControlCommand(restored),bytes);
    auto duplicate=h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(5));
    QCOMPARE(duplicate.command->rowVersion,matched.command->rowVersion);QCOMPARE(h.create().command->rowVersion,matched.command->rowVersion);
    QCOMPARE(h.service->receipt(u"project-1",u"command-1",9,ControlStatus::FeedbackVerified,{},now.addSecs(5)).outcome,ControlOutcome::Unsupported);
    QVERIFY(!h.dispatch().succeeded());QCOMPARE(h.dispatches,1);QCOMPARE(h.repository.audits,h.repository.writes);
}

void TestControl::protocolFeedbackAdmissionAndReauthorization(){
    for(int mode=0;mode<6;++mode){
        Harness h(mode!=5,mode==4?ProtocolExecutionPolicy::Disabled:ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
        switch(mode){case 0:h.runtime.supportsProtocol=false;break;case 1:h.runtime.supportsProtocolFeedback=false;break;
        case 2:h.runtime.feedbackMonitoring=false;break;case 3:h.feedbackRuntime.reset();break;default:break;}
        auto result=h.create();QVERIFY(!result.succeeded());QCOMPARE(h.repository.writes,0);QCOMPARE(h.dispatches,0);
        if(mode<2||mode==4)QCOMPARE(result.outcome,ControlOutcome::Unsupported);
        if(mode==2||mode==3)QCOMPARE(result.reasonCode,QStringLiteral("CONTROL_FEEDBACK_UNAVAILABLE"));
        if(mode==5)QCOMPARE(result.outcome,ControlOutcome::Disabled);
    }
    for(int mode=0;mode<6;++mode){
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
        QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());
        h.repository.afterIntent=[&]{switch(mode){case 0:h.runtime.supportsProtocolFeedback=false;break;
            case 1:h.runtime.feedbackMonitoring=false;break;case 2:h.requesterAllowed=false;break;
            case 3:h.reviewerAllowed=false;break;case 4:h.pointReadAllowed=false;break;
            case 5:h.feedbackRuntime->streamId="new-stream";break;}};
        auto result=h.dispatch();QVERIFY2(result.succeeded(),qPrintable(result.reasonCode));QCOMPARE(result.command->status,ControlStatus::Rejected);
        QCOMPARE(result.command->reasonCode,QStringLiteral("CONTROL_CHANGED_BEFORE_SEND"));QCOMPARE(h.dispatches,0);
    }
}

void TestControl::protocolFeedbackUnsafeSamples_data(){
    QTest::addColumn<int>("mutation");QTest::addColumn<bool>("unknown");QTest::addColumn<QString>("reason");
    const char *waiting[]={"old-received-time","cache-only","unexpected-value"};
    for(int i=0;i<3;++i)QTest::newRow(waiting[i])<<i<<false<<QStringLiteral("CONTROL_FEEDBACK_PENDING");
    const char *unsafe[]={"bad-quality","stale-quality","test-value","substituted-value","binding-changed","source-generation-changed"};
    for(int i=0;i<6;++i)QTest::newRow(unsafe[i])<<(i+3)<<true<<QStringLiteral("CONTROL_FEEDBACK_INPUT_UNSAFE");
    const char *changed[]={"stream-changed","epoch-changed","revision-changed","runtime-generation-changed","runtime-stream-changed","node-offline"};
    for(int i=0;i<6;++i)QTest::newRow(changed[i])<<(i+9)<<true<<QStringLiteral("CONTROL_FEEDBACK_SOURCE_CHANGED");
    QTest::newRow("feedback-monitor-unavailable")<<15<<true<<QStringLiteral("CONTROL_FEEDBACK_UNAVAILABLE");
    QTest::newRow("input-lost")<<16<<true<<QStringLiteral("CONTROL_FEEDBACK_INPUT_LOST");
    QTest::newRow("feedback-timeout")<<17<<true<<QStringLiteral("CONTROL_FEEDBACK_TIMEOUT");
    QTest::newRow("runtime-type-changed")<<18<<true<<QStringLiteral("CONTROL_FEEDBACK_SOURCE_CHANGED");
    QTest::newRow("future-received-time")<<19<<false<<QStringLiteral("CONTROL_FEEDBACK_PENDING");
    QTest::newRow("old-trusted-source-time")<<20<<false<<QStringLiteral("CONTROL_FEEDBACK_PENDING");
    QTest::newRow("received-at-arm-time")<<21<<false<<QStringLiteral("CONTROL_FEEDBACK_PENDING");
    QTest::newRow("different-project")<<22<<false<<QStringLiteral("CONTROL_FEEDBACK_PENDING");
}
void TestControl::protocolFeedbackUnsafeSamples(){
    QFETCH(int,mutation);QFETCH(bool,unknown);QFETCH(QString,reason);
    Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
    auto pending=pendingProtocolFeedback(h);QVERIFY2(pending.succeeded(),qPrintable(pending.reasonCode));
    auto batch=protocolFeedbackBatch(h);auto &point=batch.updates[0].point;const realtime::PointPartitionBatch *input=&batch;
    switch(mutation){
    case 0:point.receivedTime={now.toSecsSinceEpoch(),0};break;case 1:input=nullptr;break;case 2:point.value=false;break;
    case 3:point.quality.validity=realtime::Validity::Bad;break;case 4:point.quality.freshness=realtime::Freshness::Stale;break;
    case 5:point.quality.test=true;break;case 6:point.quality.substituted=true;break;case 7:point.bindingId="replacement-binding";break;
    case 8:point.sourceGeneration=8;break;case 9:batch.identity.streamId="replacement-stream";break;case 10:batch.sessionEpoch=10;break;
    case 11:batch.identity.configRevision="revision-2";break;case 12:h.feedbackRuntime->sourceGeneration="8";break;
    case 13:h.feedbackRuntime->streamId="replacement-stream";break;case 14:h.feedbackRuntime->nodeOnline=false;break;
    case 15:h.feedbackRuntime->feedbackMonitoring=false;break;case 16:input=nullptr;break;
    case 17:h.clockTime=now.addSecs(7);input=nullptr;break;case 18:h.feedbackRuntime->observation->value=qint64(1);break;
    case 19:point.receivedTime={now.addSecs(5).toSecsSinceEpoch(),0};break;
    case 20:point.sourceTime=realtime::SourceInstant{{now.toSecsSinceEpoch(),0},realtime::TimePrecision::Second,true};break;
    case 21:point.receivedTime={now.addSecs(2).toSecsSinceEpoch(),0};break;case 22:batch.identity.projectId="other-project";break;
    }
    auto result=h.service->observeFeedback(u"project-1",u"command-1",input,now.addSecs(4),mutation==16);
    QVERIFY2(result.succeeded(),qPrintable(result.reasonCode));QCOMPARE(result.command->status,unknown?ControlStatus::ResultUnknown:ControlStatus::Sent);
    QCOMPARE(result.command->reasonCode,reason);QVERIFY(result.command->feedbackEvidence->sample.isEmpty());QCOMPARE(h.dispatches,1);
    if(unknown){auto valid=protocolFeedbackBatch(h);auto retried=h.service->observeFeedback(u"project-1",u"command-1",&valid,now.addSecs(5));
        QCOMPARE(retried.command->rowVersion,result.command->rowVersion);QVERIFY(!h.dispatch().succeeded());QCOMPARE(h.dispatches,1);}
}

void TestControl::protocolFeedbackEvidenceAndRestart(){
    {
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
        auto pending=pendingProtocolFeedback(h);QVERIFY(pending.succeeded());auto batch=protocolFeedbackBatch(h);
        auto matched=h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(4));QVERIFY(matched.succeeded());
        const auto completed=*matched.command;
        for(int mutation=0;mutation<6;++mutation){auto invalid=completed;
            switch(mutation){case 0:invalid.reasonCode="CONTROL_SIMULATION_FEEDBACK_MATCHED";break;
            case 1:invalid.status=ControlStatus::FeedbackVerified;break;case 2:invalid.feedbackEvidence.reset();break;
            case 3:invalid.feedbackEvidence->sample={};break;case 4:invalid.feedbackEvidence->sample["value"]=false;break;
            case 5:invalid.feedbackEvidence->sample["receivedSeconds"]=QString::number(now.toSecsSinceEpoch());break;}
            QVERIFY(!validateControlCommand(invalid));ControlCommand decoded;
            QVERIFY(!decodeControlCommand(QJsonDocument(controlCommandToJson(invalid)).toJson(),&decoded));
        }
        for(int mutation=0;mutation<4;++mutation){auto invalid=completed;
            switch(mutation){case 0:invalid.feedbackEvidence->streamId="rewritten-stream";break;
            case 1:invalid.feedbackEvidence->armedAtUtc=now.addSecs(1);break;case 2:invalid.feedbackEvidence->baselineReceived.nanos=1;break;
            case 3:invalid.feedbackEvidence->protocolCompletedAtUtc=now.addMSecs(3500);break;}
            QVERIFY(!controlEvidenceTransitionAllowed(*pending.command,invalid));
        }
        auto changed=completed;changed.target.feedback->timeoutMillis++;QVERIFY(!sameControlCommandIdentity(completed,changed));QVERIFY(!validateControlCommand(changed));
        // Ordinary legacy protocol/simulation completion reasons remain readable.
        for(const QString mode:QStringList{"simulation","protocol"}){Harness old(true,ProtocolExecutionPolicy::HumanDiscrete);
            if(mode=="protocol"){old.repository.published.targets[0].executionMode=mode;old.repository.published.targets[0].protocolControl=ControlProtocol{"channel-1",1,500,true};old.runtime.supportsProtocol=true;}
            QVERIFY(old.create().succeeded());QVERIFY(old.approve().succeeded());QVERIFY(old.dispatch().succeeded());
            const auto reason=mode=="protocol"?QStringLiteral("CONTROL_PROTOCOL_COMPLETED"):QStringLiteral("SIMULATED");
            auto legacy=old.service->receipt(u"project-1",u"command-1",9,ControlStatus::ProtocolCompleted,reason,now.addSecs(3));QVERIFY(legacy.succeeded());
            ControlCommand decoded;QVERIFY(decodeControlCommand(encodeControlCommand(*legacy.command),&decoded));
        }
    }
    {
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);QVERIFY(pendingProtocolFeedback(h).succeeded());
        const auto writes=h.repository.writes;h.repository.auditFailure=true;auto batch=protocolFeedbackBatch(h);
        QVERIFY(!h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(4)).succeeded());
        QCOMPARE(h.repository.writes,writes);QCOMPARE(h.repository.commands["command-1"].status,ControlStatus::Sent);
        h.repository.auditFailure=false;QCOMPARE(h.repository.reconcileInterrupted(now.addSecs(4)).value(),quint64(1));
        auto resumed=h.service->observeFeedback(u"project-1",u"command-1",&batch,now.addSecs(5));
        QCOMPARE(resumed.command->status,ControlStatus::ResultUnknown);QVERIFY(resumed.command->feedbackEvidence->sample.isEmpty());
        QVERIFY(!h.dispatch().succeeded());QCOMPARE(h.dispatches,1);
    }
}

void TestControl::protocolScenesRemainUnsupported(){
    Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
    h.repository.published.scenes={{"ventilation","通风",true,{{"breaker-open",{}}}}};
    const QString run(32,'c');
    auto result=h.service->requestSceneStep(u"project-1",u"revision-1",u"ventilation",run,0,now.addSecs(120),requester(),now);
    QCOMPARE(result.outcome,ControlOutcome::Unsupported);QCOMPARE(result.reasonCode,QStringLiteral("CONTROL_PROTOCOL_UNSUPPORTED"));
    QCOMPARE(h.repository.writes,0);QCOMPARE(h.dispatches,0);
}

void TestControl::protocolScenesRequireScopeAndFeedback(){
    for(int mode=0;mode<7;++mode){
        Harness h(true,ProtocolExecutionPolicy::HumanDiscreteAndScenes);prepareProtocolFeedback(h);
        auto &set=h.repository.published;set.targets[0].approvalRequired=false;
        auto second=set.targets[0];second.targetId="fan-second";second.equipmentId="fan-2";second.pointId="point-2";second.targetBindingId="binding-2";
        set.targets.append(second);set.scenes={{"ventilation","通风",true,{{"breaker-open",{}},{"fan-second",{}}}}};
        h.runtime.supportsProtocolScenes=true;
        if(mode==1)h.runtime.supportsProtocolScenes=false;
        if(mode==2)set.targets[1].executionMode="simulation",set.targets[1].protocolControl.reset();
        if(mode==3){auto third=second;third.targetId="third";third.pointId="point-3";third.targetBindingId="binding-3";set.targets.append(third);set.scenes[0].steps.append(ControlSceneStep{"third",{}});}
        if(mode==4)set.targets[1].nodeId="node-2";
        if(mode==5)set.targets[1].feedback.reset();
        if(mode==6)h.runtime.supportsProtocolFeedback=false;
        QVERIFY(validateControlTargetSet(set));
        auto result=h.service->requestSceneStep(u"project-1",u"revision-1",u"ventilation",QString(32,'d'),0,now.addSecs(120),requester(),now);
        if(mode==0){QVERIFY2(result.succeeded(),qPrintable(result.reasonCode));QCOMPARE(result.command->status,ControlStatus::Ready);}
        else{QCOMPARE(result.outcome,ControlOutcome::Unsupported);QCOMPARE(h.repository.writes,0);}
    }
}

void TestControl::protocolScenePrefixRecheckedAtBothPhases(){
    Harness h(true,ProtocolExecutionPolicy::HumanDiscreteAndScenes);prepareProtocolFeedback(h);
    auto &set=h.repository.published;set.targets[0].approvalRequired=false;
    auto second=set.targets[0];second.targetId="fan-second";second.equipmentId="fan-2";second.pointId="point-2";second.targetBindingId="binding-2";
    set.targets.append(second);set.scenes={{"ventilation","通风",true,{{"breaker-open",{}},{"fan-second",{}}}}};h.runtime.supportsProtocolScenes=true;
    const QString run(32,'e');const auto firstId=controlSceneCommandId(u"ventilation",run,0);
    const auto submit=[&](int step,const QDateTime &time){return h.service->requestSceneStep(u"project-1",u"revision-1",u"ventilation",run,step,now.addSecs(120),requester(),time);};
    auto first=submit(0,now);QVERIFY(first.succeeded());
    QVERIFY(h.service->dispatch(u"project-1",firstId,first.command->rowVersion,now.addSecs(2)).succeeded());
    QVERIFY(h.service->receipt(u"project-1",firstId,9,ControlStatus::ProtocolCompleted,"CONTROL_PROTOCOL_COMPLETED",now.addSecs(3)).succeeded());
    QCOMPARE(submit(1,now.addSecs(3)).reasonCode,QStringLiteral("CONTROL_SCENE_PREVIOUS_INCOMPLETE"));
    auto batch=protocolFeedbackBatch(h);QVERIFY(h.service->observeFeedback(u"project-1",firstId,&batch,now.addSecs(4)).succeeded());
    auto next=submit(1,now.addSecs(4));QVERIFY2(next.succeeded(),qPrintable(next.reasonCode));
    bool selectGranted=false,executeDenied=false;
    h.onDispatch=[&](const ControlCommand &command){
        auto phaseTime=now.addSecs(5);ProtocolControlAuthorization phases(command,"instance",7,[&]{return phaseTime;});
        const auto &target=command.target;const auto &p=*target.protocolControl;
        PowerComm::ControlWire::Execution execution{command.projectId,command.commandId,target.nodeId,p.channelId,target.configRevision,target.targetBindingId,
            target.sourceGeneration,command.executionGeneration,7,p.commonAddress,p.ioa,p.close,command.deadlineUtc,controlCommandToJson(command)};
        const auto check=[&](QString phase){return PowerComm::ControlWire::challenge(execution,"instance",phase,QString::fromLatin1(command.requestSha256));};
        const auto authorize=[&](const auto &){return h.service->dispatchAuthorizationBlockReason(command,phaseTime).isEmpty();};
        selectGranted=phases.respond(check("select"),authorize)["authorized"].toBool();
        h.repository.released.insert(firstId); // A release request permanently invalidates the completed prefix.
        executeDenied=phases.respond(check("execute"),authorize)["authorized"]==QJsonValue(false);
        return ControlDispatchOutcome::NotSent;
    };
    auto dispatched=h.service->dispatch(u"project-1",next.command->commandId,next.command->rowVersion,now.addSecs(5));
    QVERIFY(dispatched.succeeded());QVERIFY(selectGranted);QVERIFY(executeDenied);QCOMPARE(dispatched.command->status,ControlStatus::Rejected);
}

void TestControl::protocolAutomaticScenePolicy(){
    for(int mode=0;mode<4;++mode){
        Harness h(true,mode==1?ProtocolExecutionPolicy::HumanDiscreteAndScenes:ProtocolExecutionPolicy::AutomaticScenes);prepareProtocolFeedback(h);
        h.repository.published.targets[0].approvalRequired=false;h.runtime.supportsProtocolScenes=true;h.runtime.supportsAutomaticProtocol=mode!=2;
        h.repository.published.scenes={{"automatic","自动通风",true,{{"breaker-open",{}}},ControlSceneTrigger{"pointBoolean","user-1","node-1","point-1","binding-1","","true"}}};
        auto actor=requester();actor.system=mode!=3;if(actor.system)actor.sessionId.clear();
        auto result=h.service->requestSceneStep(u"project-1",u"revision-1",u"automatic",QString(32,'f'),0,now.addSecs(120),actor,now);
        if(mode==0){QVERIFY2(result.succeeded(),qPrintable(result.reasonCode));QVERIFY(result.command->actor.system);QVERIFY(result.command->actor.sessionId.isEmpty());}
        else{QVERIFY(!result.succeeded());QCOMPARE(h.repository.writes,0);}
    }
}

void TestControl::sceneEntirePrefixRechecked(){
    Harness h;auto &set=h.repository.published;set.targets[0].approvalRequired=false;
    for(int index=1;index<3;++index){auto t=set.targets[0];t.targetId=QStringLiteral("target-%1").arg(index);t.pointId=QStringLiteral("point-%1").arg(index+1);t.targetBindingId=QStringLiteral("binding-%1").arg(index+1);set.targets.append(t);}
    set.scenes={{"three","三步模拟",true,{{"breaker-open",{}},{"target-1",{}},{"target-2",{}}}}};const QString run(32,'9');
    for(int step=0;step<2;++step){auto command=h.service->requestSceneStep(u"project-1",u"revision-1",u"three",run,step,now.addSecs(120),requester(),now);
        QVERIFY(command.succeeded());auto dispatched=h.service->dispatch(u"project-1",command.command->commandId,command.command->rowVersion,now.addSecs(2));QVERIFY(dispatched.succeeded());
        QVERIFY(h.service->receipt(u"project-1",command.command->commandId,9,ControlStatus::ProtocolCompleted,"CONTROL_SIMULATION_COMPLETED",now.addSecs(3)).succeeded());}
    auto last=h.service->requestSceneStep(u"project-1",u"revision-1",u"three",run,2,now.addSecs(120),requester(),now.addSecs(4));QVERIFY(last.succeeded());
    h.repository.commands[controlSceneCommandId(u"three",run,0)].archived=true;
    auto blocked=h.service->dispatch(u"project-1",last.command->commandId,last.command->rowVersion,now.addSecs(5));
    QVERIFY(blocked.succeeded());QCOMPARE(blocked.command->status,ControlStatus::Rejected);QCOMPARE(h.dispatches,2);
}

void TestControl::protocolFeedbackWindowEndsBeforeLaterPhase(){
    {
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
        QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());
        h.repository.afterIntent=[&]{h.clockTime=now.addSecs(7);};
        auto result=h.dispatch();QVERIFY(result.succeeded());QCOMPARE(result.command->status,ControlStatus::Rejected);
        QCOMPARE(result.command->reasonCode,QStringLiteral("CONTROL_CHANGED_BEFORE_SEND"));QCOMPARE(h.dispatches,0);
    }
    for(int phase=0;phase<3;++phase){
        Harness h(true,ProtocolExecutionPolicy::HumanDiscrete);prepareProtocolFeedback(h);
        QVERIFY(h.create().succeeded());QVERIFY(h.approve().succeeded());bool selected=false,executed=false;QString reason;
        h.onDispatch=[&](const ControlCommand &c){
            ProtocolControlAuthorization phases(c,"instance-1",11,[&]{return h.clockTime;});
            const auto &p=*c.target.protocolControl;
            PowerComm::ControlWire::Execution e{c.projectId,c.commandId,c.target.nodeId,p.channelId,c.target.configRevision,c.target.targetBindingId,
                c.target.sourceGeneration,c.executionGeneration,11,p.commonAddress,p.ioa,p.close,c.deadlineUtc,controlCommandToJson(c)};
            auto authorize=[&](const ControlCommand &bound){reason=h.service->dispatchAuthorizationBlockReason(bound,now.addSecs(2));return reason.isEmpty();};
            const auto expiry=c.feedbackEvidence->deadlineUtc;
            if(phase==0)h.clockTime=expiry;
            auto challenge=PowerComm::ControlWire::challenge(e,"instance-1","select",QString::fromLatin1(c.requestSha256));
            selected=phases.respond(challenge,authorize)["authorized"].toBool();
            if(!selected)return ControlDispatchOutcome::ResultUnknown;
            if(phase==1)h.clockTime=expiry;
            // The fresh clock must also win when expiry occurs inside authorization.
            if(phase==2)h.onAuthorize=[&,expiry]{h.clockTime=expiry;};
            challenge=PowerComm::ControlWire::challenge(e,"instance-1","execute",QString::fromLatin1(c.requestSha256));
            executed=phases.respond(challenge,authorize)["authorized"].toBool();
            return executed?ControlDispatchOutcome::Sent:ControlDispatchOutcome::ResultUnknown;
        };
        auto result=h.dispatch();QVERIFY2(result.succeeded(),qPrintable(result.reasonCode));
        QCOMPARE(selected,phase!=0);QVERIFY(!executed);QCOMPARE(reason,QStringLiteral("CONTROL_FEEDBACK_TIMEOUT"));
        QCOMPARE(result.command->status,ControlStatus::ResultUnknown);QCOMPARE(h.dispatches,1);
        QVERIFY(!h.dispatch().succeeded());QCOMPARE(h.dispatches,1);
    }
}

QTEST_GUILESS_MAIN(TestControl)
#include "test_control.moc"
