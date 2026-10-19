#include "powercommscada/app/ControlHttpApi.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/Session.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QTest>
#include <QThread>
#include <atomic>

using namespace powercommscada;
using namespace powercommscada::control;
namespace {
template<typename T>persistence::DbResult<T> okay(T value){return persistence::DbResult<T>::success(std::move(value));}
template<typename T>persistence::DbResult<T> error(persistence::DbErrorCode code){return persistence::DbResult<T>::failure({code,"private SQL /secret/connection",{},false});}
identity::RoleBinding binding(QString actor,QStringList permissions,identity::ScopeType scope=identity::ScopeType::Project,QString id="project-1"){
    identity::RoleBinding result;result.subjectId=actor;result.roleId="operator";result.projectId="project-1";result.scopeType=scope;result.scopeId=id;
    for(const auto&permission:permissions)result.permissions.insert(permission);return result;
}
QStringList permissions(){return {"workspace.ops.enter","workspace.engineering.enter","project.edit","point.read","control.read","control.edit","control.request","control.approve","control.cancel"};}
ControlTarget target(){ControlTarget t;t.targetId="breaker-open";t.nodeId="node-1";t.pointId="point-1";t.targetBindingId="binding-1";t.configRevision="revision-live";t.sourceGeneration="7";t.enabled=true;return t;}
struct State {
    QMutex mutex;
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::IssuedSession session;
    ControlTargetSet set;
    QHash<QString,ControlCommand> commands;
    bool revokeDuringRead=false,failAudit=false,unknownCommit=false,failRejectedAudit=false;
    int revokeOnForwardCheck=0;
    int blockOnForwardCheck=0;
    bool permitValue=true;
    bool feedbackAvailable=true,feedbackHealthy=true;
    bool supportsSimulation=true;QString runtimeGeneration=QStringLiteral("7");
    std::atomic<bool> revoked{false},wrongThread{false};
    std::atomic<int> factories{0},saves{0},authentications{0},dispatches{0},rejectedAudits{0},forwardChecks{0};
    QThread *owner=QThread::currentThread();
};
std::shared_ptr<State> initial(){
    auto state=std::make_shared<State>();auto now=QDateTime::currentDateTimeUtc();
    state->user.userId="user-1";state->user.username="operator";state->user.normalizedUsername="operator";state->user.displayName="Operator";
    state->user.authzVersion=3;state->authorization.authzVersion=3;state->authorization.bindings={binding("user-1",permissions())};
    state->session=*identity::SessionTokenService{}.issue(state->user,now);
    state->set.projectId="project-1";state->set.revisionId="revision-live";state->set.rowVersion=1;state->set.revisionRowVersion=4;state->set.targets={target()};
    return state;
}
class IdentityBackend final:public identity::IIdentityBackend {
public:
    explicit IdentityBackend(std::shared_ptr<State>s):state(std::move(s)){}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}
    identity::LogoutResult logout(identity::LogoutRequest)override{return {};}
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request)override{
        ++state->authentications;QMutexLocker lock(&state->mutex);
        if(state->revoked||request.rawToken!=state->session.rawToken)return {identity::CurrentSessionOutcome::InvalidSession,identity::CurrentSessionDiagnostic::SessionNotFound,{}};
        identity::CurrentSessionSuccess success;success.user=state->user;success.session=state->session.record;success.authorization=state->authorization;
        return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,success,request.nowUtc};
    }
private:std::shared_ptr<State>state;
};
class Repository final:public IControlRepository {
public:
    explicit Repository(std::shared_ptr<State>s):state(std::move(s)){}
    persistence::DbResult<std::optional<ControlTargetSet>>findTargets(QStringView p,QStringView r)override{
        QMutexLocker lock(&state->mutex);if(state->revokeDuringRead)state->authorization.bindings.clear();
        return okay(p==state->set.projectId&&r==state->set.revisionId?std::optional<ControlTargetSet>{state->set}:std::nullopt);
    }
    persistence::DbResult<std::optional<ControlTargetSet>>findPublishedTargets(QStringView p)override{return findTargets(p,state->set.revisionId);}
    persistence::DbResult<ControlTargetSet>saveDraft(const ControlTargetSet&set,quint64 expectedSet,quint64 expectedRevision,QStringView,QStringView,std::function<bool()>authorize)override{
        if(!authorize||!authorize())return error<ControlTargetSet>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&state->mutex);if(state->failAudit)return error<ControlTargetSet>(persistence::DbErrorCode::Unavailable);
        if(set.projectId!=state->set.projectId||expectedSet!=state->set.rowVersion||expectedRevision!=state->set.revisionRowVersion)return error<ControlTargetSet>(persistence::DbErrorCode::Conflict);
        state->set=set;state->set.rowVersion=expectedSet+1;state->set.revisionRowVersion=expectedRevision+1;++state->saves;
        if(state->unknownCommit)return error<ControlTargetSet>(persistence::DbErrorCode::CommitResultUnknown);return okay(state->set);
    }
    persistence::DbResult<std::optional<ControlCommand>>findCommand(QStringView p,QStringView id)override{
        QMutexLocker lock(&state->mutex);if(state->revokeDuringRead)state->authorization.bindings.clear();
        return okay(state->commands.contains(id.toString())&&state->commands[id.toString()].projectId==p?std::optional<ControlCommand>{state->commands[id.toString()]}:std::nullopt);
    }
    persistence::DbResult<std::optional<ControlCommand>>findByIdempotency(QStringView p,QStringView actor,QStringView key)override{
        QMutexLocker lock(&state->mutex);for(const auto&command:state->commands)if(command.projectId==p&&command.actor.actorId==actor&&command.idempotencyKey==key)return okay(std::optional<ControlCommand>{command});
        return okay(std::optional<ControlCommand>{});
    }
    persistence::DbResult<QVector<ControlCommand>>listCommands(QStringView p,int limit)override{
        QMutexLocker lock(&state->mutex);if(state->revokeDuringRead)state->authorization.bindings.clear();
        QVector<ControlCommand>results;for(const auto&command:state->commands)if(command.projectId==p&&results.size()<limit)results.append(command);return okay(results);
    }
    persistence::DbResult<ControlCommand>createCommand(const ControlCommand&command,int maximum,std::function<bool()>authorize)override{
        if(!authorize||!authorize())return error<ControlCommand>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&state->mutex);if(state->failAudit)return error<ControlCommand>(persistence::DbErrorCode::Unavailable);
        if(state->commands.size()>=maximum)return error<ControlCommand>(persistence::DbErrorCode::CapacityExceeded);
        if(state->commands.contains(command.commandId))return error<ControlCommand>(persistence::DbErrorCode::Conflict);
        state->commands[command.commandId]=command;++state->saves;
        if(state->unknownCommit)return error<ControlCommand>(persistence::DbErrorCode::CommitResultUnknown);return okay(command);
    }
    persistence::DbResult<ControlCommand>transitionCommand(const ControlCommand&next,quint64 expected,std::function<bool()>authorize)override{
        if(authorize&&!authorize())return error<ControlCommand>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&state->mutex);if(state->failAudit)return error<ControlCommand>(persistence::DbErrorCode::Unavailable);
        auto found=state->commands.constFind(next.commandId);if(found==state->commands.cend()||found->rowVersion!=expected)return error<ControlCommand>(persistence::DbErrorCode::Conflict);
        if(!sameControlCommandIdentity(*found,next)||!controlTransitionAllowed(found->status,next.status))return error<ControlCommand>(persistence::DbErrorCode::InvalidData);
        state->commands[next.commandId]=next;++state->saves;return okay(next);
    }
    persistence::DbResult<quint64>reconcileInterrupted(const QDateTime&)override{return okay(quint64(0));}
private:std::shared_ptr<State>state;
};
class Backend final:public app::IControlHttpBackend {
public:
    explicit Backend(std::shared_ptr<State>s):state(std::move(s)),repo(state),thread(QThread::currentThread()){
        ++state->factories;if(thread==state->owner)state->wrongThread=true;
    }
    ~Backend()override{if(thread!=QThread::currentThread())state->wrongThread=true;}
    IControlRepository&repository()override{return repo;}
    persistence::DbResult<void> recordRejected(const ControlActor&,QStringView,QStringView,QStringView,
        QStringView,QStringView,QStringView)override {
        if(state->failRejectedAudit)return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,"private SQL /secret/connection",{},false});
        ++state->rejectedAudits;return persistence::DbResult<void>::success();
    }
    bool authorize(const ControlActor&a,QStringView action,const ControlTarget&t,QStringView project,const QDateTime&now)override{
        QMutexLocker lock(&state->mutex);
        if(state->revoked||a.actorId!=state->user.userId||a.sessionId!=state->session.record.sessionId||a.authzVersion!=state->user.authzVersion)return false;
        identity::ResourceContext resource;resource.projectId=project.toString();if(!t.pointId.isEmpty())resource.scopeIds.insert(identity::ScopeType::Point,t.pointId);
        const QString workspace=action==u"control.edit"?QStringLiteral("workspace.engineering.enter"):QStringLiteral("workspace.ops.enter");
        for(const auto&b:state->authorization.bindings){QVector<identity::RoleBinding>one{b};identity::AuthorizationEvaluator e;
            if(e.allows(a.actorId,one,action,resource,now)&&e.allows(a.actorId,one,workspace,resource,now)
                &&(action!=u"control.edit"||(e.allows(a.actorId,one,u"project.edit",resource,now)&&e.allows(a.actorId,one,u"point.read",resource,now))))return true;
        }return false;
    }
private:std::shared_ptr<State>state;Repository repo;QThread*thread;
};
struct Harness {
    std::shared_ptr<State>state=initial();
    identity::BoundedAuthenticationWorker auth{[state=state](QString*){return std::make_unique<IdentityBackend>(state);}};
    app::AuthenticationHttpPolicy policy{{"https://scada.example.com"}};
    app::ControlHttpApi api;
    explicit Harness(bool enabled=true,bool protocol=false):api(auth,policy,[state=state]{return std::make_unique<Backend>(state);},
        [state=state](QStringView,const ControlTarget&t){
            ControlRuntimeState result{"revision-live",state->runtimeGeneration,9,true,true,true,state->supportsSimulation};
            result.supportsProtocol=true;result.feedbackMonitoring=state->feedbackHealthy;result.streamId="stream-1";
            if(t.pointId=="remote-point"||(t.pointId=="feedback"&&state->feedbackAvailable)) {realtime::PointState p;p.pointId=t.pointId;p.bindingId=t.targetBindingId;p.sourceGeneration=7;p.value=state->permitValue;
                p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;p.receivedTime={QDateTime::currentSecsSinceEpoch(),0};result.observation=p;}
            return std::optional<ControlRuntimeState>{result};},
        [state=state](const ControlCommand&command,std::function<bool()>authorize){
            for(int check=1;check<=2;++check){
                ++state->forwardChecks;
                if(state->blockOnForwardCheck==check)state->permitValue=false;
                if(state->revokeOnForwardCheck==check){QMutexLocker lock(&state->mutex);state->authorization.bindings.clear();}
                if(!authorize||!authorize())return QJsonObject{{"state","rejected"},{"reasonCode","CONTROL_FINAL_AUTHORIZATION_REJECTED"},{"requestSha256",QString::fromLatin1(command.requestSha256)}};
            }
            ++state->dispatches;return QJsonObject{{"state","protocol_completed"},{"reasonCode","CONTROL_SIMULATION_COMPLETED"},{"requestSha256",QString::fromLatin1(command.requestSha256)}};
        },enabled,protocol){if(!auth.start())qFatal("identity worker failed");}
    ~Harness(){api.stop();auth.stop();}
    transport::HttpRequest get(QString path="/api/v1/control/commands",QString query="projectId=project-1"){
        transport::HttpRequest r;r.method="GET";r.path=path;r.query=query;
        r.headers.insert("cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+u'='+state->session.rawToken);
        r.headers.insert("origin","https://scada.example.com");r.headers.insert("content-type","application/json");
        r.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(state->session.rawToken.toLatin1())));return r;
    }
    transport::HttpRequest post(QJsonObject body){auto r=get();r.method="POST";r.query.clear();r.body=QJsonDocument(body).toJson(QJsonDocument::Compact);return r;}
    transport::HttpRequest commandRequest(){return post({{"schemaVersion",1},{"projectId","project-1"},{"commandId","command-1"},{"idempotencyKey","key-1"},{"targetId","breaker-open"},{"parameter",QJsonObject{{"type","none"},{"value",""}}},{"configRevision","revision-live"},{"sourceGeneration","7"},{"deadline",QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODateWithMs)}});}
    transport::HttpRequest save(){return post({{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-live"},{"expectedRowVersion","1"},{"expectedRevisionRowVersion","4"},{"operationId","save-1"},{"targetSet",controlTargetSetToJson(state->set)}});}
};
transport::HttpResponse wait(QFuture<transport::HttpResponse>future){future.waitForFinished();return future.result();}
QJsonObject json(const transport::HttpResponse&r){return QJsonDocument::fromJson(r.body).object();}
}
class TestControlHttpApi final:public QObject{
    Q_OBJECT
private slots:
    void protocolRequiresExplicitHostPolicy();
    void permissivesFilterAndFinalChallenge();
    void publishedReadinessUsesRequestChecks();
    void sceneStepRequiresPublishedAllowlistAndCsrf();
    void sessionRequiredBeforeBackend();
    void originAndCsrfBeforeAnyMutation();
    void rejectsClientApprovalAndIdentity();
    void queryRejectsUnknownDuplicateAndForeignProject();
    void defaultDisabledNeverCreatesCommand();
    void sameBindingWorkspaceAndPointScope();
    void requestPersistsAwaitingApprovalWithServerActor();
    void readRechecksRevokedPermissionsAndHidesSessions();
    void typedInt64PreservesBeyondDoublePrecision();
    void draftDoubleCasAndUnknownCommit();
    void noWorkspaceCannotUseCommandApi();
    void selfApprovalAndAlreadyDispatchedCancelDenied();
    void unavailableNodeCapabilityAndChangedSourceNeverOfferExecution();
    void commandBodyBoundedBeforeDispatch();
    void initialRejectionNeedsPersistentAudit();
    void freshAuthorizationBeforeForwardExecutionAndCommit();
};
void TestControlHttpApi::protocolRequiresExplicitHostPolicy(){
    for(bool enabled:{false,true}){
        Harness h(true,enabled);auto &t=h.state->set.targets[0];t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};t.equipmentId="fan-1";t.approvalRequired=false;
        auto view=wait(h.api.published(h.get()));QCOMPARE(view.status,200);const auto body=json(view);
        QCOMPARE(body["schemaVersion"].toInt(),enabled?2:1);QCOMPARE(body["simulationOnly"].toBool(),!enabled);
        const auto runtime=body["runtime"].toArray().first().toObject();QCOMPARE(runtime["current"].toBool(),enabled);
        const auto result=wait(h.api.request(h.commandRequest()));
        if(enabled){QCOMPARE(result.status,200);QCOMPARE(json(result)["command"].toObject()["status"].toString(),QStringLiteral("protocol_completed"));QCOMPARE(h.state->dispatches.load(),1);}
        else {QVERIFY(result.status!=200);QCOMPARE(h.state->dispatches.load(),0);}
    }
}
void TestControlHttpApi::publishedReadinessUsesRequestChecks(){
    for(const auto &kind:QStringList{"disabled","target","protocol","feedback","pipeline","permission","ready"}){
        Harness h(kind!="disabled");auto &t=h.state->set.targets[0];QString reason;
        if(kind=="disabled")reason="CONTROL_DISABLED";
        if(kind=="target"){t.enabled=false;reason="CONTROL_TARGET_DISABLED";}
        if(kind=="protocol"){t.executionMode="protocol";reason="CONTROL_PROTOCOL_UNSUPPORTED";}
        if(kind=="feedback"||kind=="pipeline"||kind=="ready"){
            t.equipmentId="fan";t.feedback=ControlFeedback{"feedback","feedback-binding","7",true,5000};
            h.state->feedbackAvailable=kind!="feedback";h.state->feedbackHealthy=kind!="pipeline";
            if(kind!="ready")reason="CONTROL_FEEDBACK_UNAVAILABLE";
        }
        if(kind=="permission"){
            auto grants=permissions();grants.removeAll("control.request");
            h.state->authorization.bindings={binding("user-1",grants)};reason="CONTROL_FORBIDDEN";
        }
        auto response=wait(h.api.published(h.get()));QCOMPARE(response.status,200);
        auto state=json(response)["runtime"].toArray().first().toObject();
        QCOMPARE(state["current"].toBool(),reason.isEmpty());QCOMPARE(state["reasonCode"].toString(),reason);
        QVERIFY(h.state->commands.isEmpty());QCOMPARE(h.state->dispatches.load(),0);QCOMPARE(h.state->rejectedAudits.load(),0);
        if(!reason.isEmpty()){
            response=wait(h.api.request(h.commandRequest()));QVERIFY(response.status>=400);
            QVERIFY(h.state->commands.isEmpty());QCOMPARE(h.state->dispatches.load(),0);
        }
    }
}
void TestControlHttpApi::permissivesFilterAndFinalChallenge(){
    for(int block=0;block<=2;++block){Harness h;auto &t=h.state->set.targets[0];t.equipmentId="fan";t.approvalRequired=false;
        t.permissives={{"remote","remote-point","remote-binding","7",true}};h.state->blockOnForwardCheck=block;
        auto response=wait(h.api.request(h.commandRequest()));QCOMPARE(response.status,200);
        QCOMPARE(json(response)["command"].toObject()["status"].toString(),block?QStringLiteral("rejected"):QStringLiteral("protocol_completed"));
        QCOMPARE(h.state->dispatches.load(),block?0:1);
    }
    Harness h;auto &t=h.state->set.targets[0];t.equipmentId="fan";t.permissives={{"remote","remote-point","remote-binding","7",true}};
    h.state->authorization.bindings={binding("user-1",permissions(),identity::ScopeType::Point,"point-1")};
    auto published=wait(h.api.published(h.get("/api/v1/control/published-targets")));QCOMPARE(published.status,403);
    QCOMPARE(wait(h.api.request(h.commandRequest())).status,403);QCOMPARE(h.state->dispatches.load(),0);
    t.permissives.clear();t.feedback=control::ControlFeedback{"feedback","feedback-binding","7",true,5000};
    QCOMPARE(wait(h.api.published(h.get("/api/v1/control/published-targets"))).status,403);
    QCOMPARE(wait(h.api.request(h.commandRequest())).status,403);QCOMPARE(h.state->dispatches.load(),0);
}
void TestControlHttpApi::sceneStepRequiresPublishedAllowlistAndCsrf(){
    Harness h;h.state->set.targets[0].equipmentId="fan-1";h.state->set.targets[0].approvalRequired=false;
    h.state->set.scenes={{"ventilation","通风",true,{{"breaker-open",{}}}}};
    QJsonObject body{{"schemaVersion",1},{"projectId","project-1"},{"sceneId","ventilation"},{"runId",QString(32,'a')},{"stepIndex",0},{"configRevision","revision-live"},{"deadline",QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODateWithMs)}};
    auto request=h.post(body);request.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.sceneStep(request)).status,403);
    body["targetId"]="unlisted";QCOMPARE(wait(h.api.sceneStep(h.post(body))).status,400);body.remove("targetId");
    h.state->set.scenes[0].enabled=false;QCOMPARE(wait(h.api.sceneStep(h.post(body))).status,409);QCOMPARE(h.state->dispatches.load(),0);
    h.state->set.scenes[0].enabled=true;const auto response=wait(h.api.sceneStep(h.post(body)));QCOMPARE(response.status,200);QCOMPARE(h.state->dispatches.load(),1);
    QCOMPARE(json(response)["command"].toObject()["status"].toString(),QStringLiteral("protocol_completed"));
    QCOMPARE(wait(h.api.sceneStep(h.post(body))).status,200);QCOMPARE(h.state->dispatches.load(),1);
    body["runId"]=QString(32,'b');h.state->authorization.bindings={binding("user-1",{"workspace.ops.enter","control.request"},identity::ScopeType::Point,"point-other")};
    QCOMPARE(wait(h.api.sceneStep(h.post(body))).status,403);QCOMPARE(h.state->dispatches.load(),1);
}
void TestControlHttpApi::sessionRequiredBeforeBackend(){Harness h;auto r=h.get();r.headers.remove("cookie");QCOMPARE(wait(h.api.commands(r)).status,401);QCOMPARE(h.state->factories.load(),0);h.state->revoked=true;QCOMPARE(wait(h.api.commands(h.get())).status,401);QCOMPARE(h.state->factories.load(),0);}
void TestControlHttpApi::originAndCsrfBeforeAnyMutation(){Harness h;auto r=h.commandRequest();r.headers["origin"]="https://attacker.example";QCOMPARE(wait(h.api.request(r)).status,403);r=h.commandRequest();r.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.request(r)).status,403);QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->factories.load(),0);}
void TestControlHttpApi::rejectsClientApprovalAndIdentity(){Harness h;for(const auto&field:{QStringLiteral("approved"),QStringLiteral("actor"),QStringLiteral("authorization"),QStringLiteral("approver")}){auto r=h.commandRequest();auto b=QJsonDocument::fromJson(r.body).object();b[field]=true;r.body=QJsonDocument(b).toJson();QCOMPARE(wait(h.api.request(r)).status,400);}QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->dispatches.load(),0);}
void TestControlHttpApi::queryRejectsUnknownDuplicateAndForeignProject(){Harness h;for(const auto&q:{QStringLiteral("projectId=project-1&projectId=project-1"),QStringLiteral("projectId=project-1&approved=true"),QStringLiteral("projectId=project-1&commandId=../bad")})QCOMPARE(wait(h.api.commands(h.get("/api/v1/control/commands",q))).status,400);QCOMPARE(h.state->factories.load(),0);QCOMPARE(wait(h.api.commands(h.get("/api/v1/control/commands","projectId=project-2"))).status,403);}
void TestControlHttpApi::defaultDisabledNeverCreatesCommand(){Harness h(false);auto response=wait(h.api.request(h.commandRequest()));QCOMPARE(response.status,403);QVERIFY(response.body.contains("CONTROL_DISABLED"));QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->dispatches.load(),0);}
void TestControlHttpApi::sameBindingWorkspaceAndPointScope(){Harness h;
    h.state->authorization.bindings={binding("user-1",{"workspace.ops.enter","control.read"},identity::ScopeType::Point,"point-1"),binding("user-1",{"workspace.ops.enter","control.request"},identity::ScopeType::Point,"point-2")};
    QCOMPARE(wait(h.api.request(h.commandRequest())).status,403);QCOMPARE(h.state->saves.load(),0);
    h.state->authorization.bindings={binding("user-1",{"workspace.ops.enter"}),binding("user-1",{"control.request"})};
    QCOMPARE(wait(h.api.request(h.commandRequest())).status,403);QCOMPARE(h.state->saves.load(),0);
}
void TestControlHttpApi::requestPersistsAwaitingApprovalWithServerActor(){Harness h;const auto response=wait(h.api.request(h.commandRequest()));QCOMPARE(response.status,200);const auto c=json(response)["command"].toObject();QCOMPARE(c["status"].toString(),QStringLiteral("awaiting_approval"));QCOMPARE(c["actor"].toObject()["actorId"].toString(),QStringLiteral("user-1"));QVERIFY(!c["actor"].toObject().contains("sessionId"));QCOMPARE(h.state->dispatches.load(),0);QVERIFY(!h.state->wrongThread.load());}
void TestControlHttpApi::readRechecksRevokedPermissionsAndHidesSessions(){Harness h;QCOMPARE(wait(h.api.request(h.commandRequest())).status,200);auto first=wait(h.api.commands(h.get()));QCOMPARE(first.status,200);QCOMPARE(json(first)["commands"].toArray().size(),1);QVERIFY(!first.body.contains(h.state->session.record.sessionId.toUtf8()));h.state->revokeDuringRead=true;auto revoked=wait(h.api.commands(h.get()));QCOMPARE(revoked.status,403);QVERIFY(!revoked.body.contains("breaker-open"));}
void TestControlHttpApi::typedInt64PreservesBeyondDoublePrecision(){Harness h;auto&t=h.state->set.targets[0];t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Int64;t.minimum="-9223372036854775808";t.maximum="9223372036854775807";auto r=h.commandRequest();auto b=QJsonDocument::fromJson(r.body).object();b["parameter"]=QJsonObject{{"type","int64"},{"value","9007199254740993"}};r.body=QJsonDocument(b).toJson();auto response=wait(h.api.request(r));QCOMPARE(response.status,200);QCOMPARE(json(response)["command"].toObject()["parameter"].toObject()["value"].toString(),QStringLiteral("9007199254740993"));}
void TestControlHttpApi::draftDoubleCasAndUnknownCommit(){Harness h;auto saved=wait(h.api.saveTargets(h.save()));QCOMPARE(saved.status,200);QCOMPARE(json(saved)["targetSet"].toObject()["rowVersion"].toString(),QStringLiteral("2"));auto stale=h.save();auto b=QJsonDocument::fromJson(stale.body).object();b["expectedRowVersion"]="1";b["expectedRevisionRowVersion"]="4";stale.body=QJsonDocument(b).toJson();QCOMPARE(wait(h.api.saveTargets(stale)).status,409);Harness unknown;unknown.state->unknownCommit=true;auto result=wait(unknown.api.saveTargets(unknown.save()));QCOMPARE(result.status,503);QVERIFY(result.body.contains("CONTROL_COMMIT_UNKNOWN"));QVERIFY(!result.body.contains("private SQL"));}
void TestControlHttpApi::noWorkspaceCannotUseCommandApi(){Harness h;h.state->authorization.bindings={binding("user-1",{"control.read","control.request"})};QCOMPARE(wait(h.api.request(h.commandRequest())).status,403);QCOMPARE(wait(h.api.commands(h.get())).status,403);QCOMPARE(h.state->saves.load(),0);}
void TestControlHttpApi::selfApprovalAndAlreadyDispatchedCancelDenied(){Harness h;QCOMPARE(wait(h.api.request(h.commandRequest())).status,200);auto approval=h.post({{"schemaVersion",1},{"projectId","project-1"},{"commandId","command-1"},{"expectedRowVersion","1"}});auto r=wait(h.api.approve(approval));QCOMPARE(r.status,403);QVERIFY(r.body.contains("CONTROL_SELF_APPROVAL_FORBIDDEN"));
    h.state->set.targets[0].approvalRequired=false;auto request=h.commandRequest();auto b=QJsonDocument::fromJson(request.body).object();b["commandId"]="command-2";b["idempotencyKey"]="key-2";request.body=QJsonDocument(b).toJson();auto sent=wait(h.api.request(request));QCOMPARE(sent.status,200);auto c=json(sent)["command"].toObject();QCOMPARE(c["status"].toString(),QStringLiteral("protocol_completed"));auto cancel=h.post({{"schemaVersion",1},{"projectId","project-1"},{"commandId","command-2"},{"expectedRowVersion",c["rowVersion"]}});QCOMPARE(wait(h.api.cancel(cancel)).status,409);QCOMPARE(h.state->dispatches.load(),1);
}
void TestControlHttpApi::commandBodyBoundedBeforeDispatch(){Harness h;auto r=h.commandRequest();r.body.append(QByteArray(40*1024,' '));
    QCOMPARE(wait(h.api.request(r)).status,400);QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->dispatches.load(),0);
}
void TestControlHttpApi::initialRejectionNeedsPersistentAudit(){
    Harness h(false);QCOMPARE(wait(h.api.request(h.commandRequest())).status,403);QCOMPARE(h.state->rejectedAudits.load(),1);
    Harness unavailable(false);unavailable.state->failRejectedAudit=true;const auto response=wait(unavailable.api.request(unavailable.commandRequest()));
    QCOMPARE(response.status,503);QCOMPARE(unavailable.state->saves.load(),0);QCOMPARE(unavailable.state->dispatches.load(),0);QVERIFY(!response.body.contains("private SQL"));
}
void TestControlHttpApi::freshAuthorizationBeforeForwardExecutionAndCommit(){
    for(int boundary=1;boundary<=2;++boundary){
        Harness h;h.state->set.targets[0].approvalRequired=false;h.state->revokeOnForwardCheck=boundary;
        const auto response=wait(h.api.request(h.commandRequest()));QCOMPARE(response.status,200);
        const auto command=json(response)["command"].toObject();QCOMPARE(command["status"].toString(),QStringLiteral("rejected"));
        QCOMPARE(command["reasonCode"].toString(),QStringLiteral("CONTROL_FINAL_AUTHORIZATION_REJECTED"));
        QCOMPARE(h.state->dispatches.load(),0);QCOMPARE(h.state->forwardChecks.load(),boundary);
        QCOMPARE(h.state->commands["command-1"].status,ControlStatus::Rejected);
    }
}
void TestControlHttpApi::unavailableNodeCapabilityAndChangedSourceNeverOfferExecution(){
    Harness oldNode;oldNode.state->supportsSimulation=false;
    auto published=wait(oldNode.api.published(oldNode.get()));QCOMPARE(published.status,200);
    auto runtime=json(published)["runtime"].toArray().first().toObject();QVERIFY(!runtime["current"].toBool());QCOMPARE(runtime["reasonCode"].toString(),QStringLiteral("CONTROL_SIMULATION_UNSUPPORTED"));
    QCOMPARE(wait(oldNode.api.request(oldNode.commandRequest())).status,409);QCOMPARE(oldNode.state->dispatches.load(),0);QVERIFY(oldNode.state->commands.isEmpty());
    Harness changed;changed.state->runtimeGeneration=QStringLiteral("8");
    published=wait(changed.api.published(changed.get()));QCOMPARE(published.status,200);runtime=json(published)["runtime"].toArray().first().toObject();
    QVERIFY(!runtime["current"].toBool());QCOMPARE(runtime["reasonCode"].toString(),QStringLiteral("CONTROL_SOURCE_CHANGED"));
    QCOMPARE(wait(changed.api.request(changed.commandRequest())).status,409);QCOMPARE(changed.state->dispatches.load(),0);QVERIFY(changed.state->commands.isEmpty());
}

QTEST_GUILESS_MAIN(TestControlHttpApi)
#include "test_control_http_api.moc"
