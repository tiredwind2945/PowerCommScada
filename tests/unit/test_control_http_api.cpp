#include "powercommscada/app/ControlHttpApi.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/Session.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QTest>
#include <QThread>
#include <atomic>
#include <powercomm/controlwire/ProtocolRecovery.h>

using namespace powercommscada;
using namespace powercommscada::control;
namespace {
template<typename T>persistence::DbResult<T> okay(T value){return persistence::DbResult<T>::success(std::move(value));}
template<typename T>persistence::DbResult<T> error(persistence::DbErrorCode code){return persistence::DbResult<T>::failure({code,"private SQL /secret/connection",{},false});}
identity::RoleBinding binding(QString actor,QStringList permissions,identity::ScopeType scope=identity::ScopeType::Project,QString id="project-1"){
    identity::RoleBinding result;result.subjectId=actor;result.roleId="operator";result.projectId="project-1";result.scopeType=scope;result.scopeId=id;
    for(const auto&permission:permissions)result.permissions.insert(permission);return result;
}
QStringList permissions(){return {"workspace.ops.enter","workspace.engineering.enter","project.edit","point.read","control.read","control.edit","control.request","control.approve","control.cancel","control.release","control.release.approve"};}
ControlTarget target(){ControlTarget t;t.targetId="breaker-open";t.nodeId="node-1";t.pointId="point-1";t.targetBindingId="binding-1";t.configRevision="revision-live";t.sourceGeneration="7";t.enabled=true;return t;}
struct State {
    QMutex mutex;
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::IssuedSession session;
    identity::UserAccount reviewer;
    identity::AuthorizationSnapshot reviewerAuthorization;
    identity::IssuedSession reviewerSession;
    ControlTargetSet set;
    QHash<QString,ControlCommand> commands;
    std::optional<ControlConfigurationReceipt> patchReceipt;
    QString patchActor;
    QHash<QString,ControlRecoveryRecord> recovery;
    QJsonObject journal,lastReleaseReceipt;
    bool requesterReleaseRevoked=false,reviewerReleaseRevoked=false,revokeAtRelease=false,releaseSupported=true;
    bool dropReleaseReceipt=false,revokeAfterNodeRelease=false;
    int releaseReceiptVariant=0;
    QString failRecoveryStatusOnce;
    std::atomic<int> recoveryWrites{0},journalQueries{0},releaseCalls{0},releaseMutations{0};
    bool revokeDuringRead=false,failAudit=false,unknownCommit=false,failRejectedAudit=false;
    int revokeOnForwardCheck=0;
    int blockOnForwardCheck=0;
    bool permitValue=true;
    bool feedbackAvailable=true,feedbackHealthy=true;
    bool supportsSimulation=true,supportsTyped=false,supportsManagedDirect=false;QString runtimeGeneration=QStringLiteral("7");
    std::atomic<bool> revoked{false},wrongThread{false};
    std::atomic<int> factories{0},saves{0},authentications{0},dispatches{0},rejectedAudits{0},forwardChecks{0};
    QThread *owner=QThread::currentThread();
};
std::shared_ptr<State> initial(){
    auto state=std::make_shared<State>();auto now=QDateTime::currentDateTimeUtc();
    state->user.userId="user-1";state->user.username="operator";state->user.normalizedUsername="operator";state->user.displayName="Operator";
    state->user.authzVersion=3;state->authorization.authzVersion=3;state->authorization.bindings={binding("user-1",permissions())};
    state->session=*identity::SessionTokenService{}.issue(state->user,now);
    state->reviewer=state->user;state->reviewer.userId="user-2";state->reviewer.username=state->reviewer.normalizedUsername="reviewer";state->reviewer.authzVersion=4;
    state->reviewerAuthorization.authzVersion=4;state->reviewerAuthorization.bindings={binding("user-2",permissions())};state->reviewerSession=*identity::SessionTokenService{}.issue(state->reviewer,now);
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
        if(state->revoked||(request.rawToken!=state->session.rawToken&&request.rawToken!=state->reviewerSession.rawToken))return {identity::CurrentSessionOutcome::InvalidSession,identity::CurrentSessionDiagnostic::SessionNotFound,{}};
        const bool second=request.rawToken==state->reviewerSession.rawToken;
        identity::CurrentSessionSuccess success;success.user=second?state->reviewer:state->user;success.session=second?state->reviewerSession.record:state->session.record;success.authorization=second?state->reviewerAuthorization:state->authorization;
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
    persistence::DbResult<ControlTargetPage> targetPage(QStringView p,QStringView r,QStringView equipment,QStringView after,
        quint64 version,int limit,std::function<bool(const ControlTarget&)>visible)override{
        auto found=findTargets(p,r.isEmpty()?QStringView(state->set.revisionId):r);
        if(!found||!found.value())return error<ControlTargetPage>(persistence::DbErrorCode::NotFound);
        auto set=*found.value();if(version&&version!=set.rowVersion)return error<ControlTargetPage>(persistence::DbErrorCode::Conflict);
        ControlTargetPage page{set.projectId,set.revisionId,set.rowVersion,set.revisionRowVersion,{}, {}};
        std::sort(set.targets.begin(),set.targets.end(),[](const auto&a,const auto&b){return a.targetId<b.targetId;});
        for(const auto&t:set.targets){if((!equipment.isEmpty()&&t.equipmentId!=equipment)||t.targetId<=after||!visible(t))continue;
            if(page.targets.size()==limit){page.nextAfter=page.targets.last().targetId;break;}page.targets.append(t);}
        return okay(page);
    }
    persistence::DbResult<ControlConfigurationReceipt> patchDraft(const ControlConfigurationPatch &p,QStringView actor,
        std::function<bool()>authorize,std::function<bool(const ControlTarget&)>authorizeTarget)override{
        if(!authorize||!authorize())return error<ControlConfigurationReceipt>(persistence::DbErrorCode::PermissionDenied);
        for(const auto&t:p.upsertTargets)if(!authorizeTarget(t))return error<ControlConfigurationReceipt>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&state->mutex);
        if(p.expectedRowVersion!=state->set.rowVersion||p.expectedRevisionRowVersion!=state->set.revisionRowVersion)return error<ControlConfigurationReceipt>(persistence::DbErrorCode::Conflict);
        ControlConfigurationReceipt receipt;receipt.projectId=p.projectId;receipt.revisionId=p.revisionId;receipt.operationId=p.operationId;
        receipt.rowVersion=++state->set.rowVersion;receipt.revisionRowVersion=++state->set.revisionRowVersion;
        receipt.targetCount=state->set.targets.size();receipt.configurationSha256=QByteArray(64,'a');for(const auto&t:p.upsertTargets)receipt.changedTargetIds.append(t.targetId);
        state->patchReceipt=receipt;state->patchActor=actor.toString();++state->saves;return okay(receipt);
    }
    persistence::DbResult<std::optional<ControlConfigurationReceipt>> findPatchOperation(QStringView project,QStringView operation,QStringView actor)override{
        QMutexLocker lock(&state->mutex);
        return okay(state->patchReceipt&&state->patchActor==actor&&state->patchReceipt->projectId==project&&state->patchReceipt->operationId==operation?state->patchReceipt:std::optional<ControlConfigurationReceipt>{});
    }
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
    persistence::DbResult<QVector<ControlRecoveryRecord>> recoveryRecords(QStringView p,QStringView command)override{
        QMutexLocker lock(&state->mutex);QVector<ControlRecoveryRecord> out;for(const auto &r:state->recovery)if(r.projectId==p&&r.commandId==command)out.append(r);return okay(out);
    }
    persistence::DbResult<std::optional<ControlRecoveryRecord>> findRelease(QStringView p,QStringView id)override{
        QMutexLocker lock(&state->mutex);const auto found=state->recovery.constFind(id.toString());
        return okay(found!=state->recovery.cend()&&found->projectId==p&&found->kind=="release"?std::optional<ControlRecoveryRecord>{*found}:std::nullopt);
    }
    persistence::DbResult<ControlRecoveryRecord> saveRecoveryRecord(const ControlRecoveryRecord &r,quint64 expected,std::function<bool()> authorize)override{
        if(!authorize||!authorize())return error<ControlRecoveryRecord>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&state->mutex);if(state->failAudit)return error<ControlRecoveryRecord>(persistence::DbErrorCode::Unavailable);
        if(!state->failRecoveryStatusOnce.isEmpty()&&r.payload["status"]==state->failRecoveryStatusOnce){state->failRecoveryStatusOnce.clear();return error<ControlRecoveryRecord>(persistence::DbErrorCode::Unavailable);}
        const auto old=state->recovery.constFind(r.recordId);
        if(!validateControlRecoveryRecord(r)||r.archived||r.rowVersion!=expected+1||(expected?(old==state->recovery.cend()||old->rowVersion!=expected):old!=state->recovery.cend()))return error<ControlRecoveryRecord>(persistence::DbErrorCode::Conflict);
        state->recovery[r.recordId]=r;++state->recoveryWrites;
        if(r.kind=="release"&&r.payload["status"]==QJsonValue("completed"))for(auto &entry:state->recovery)if(entry.kind=="occupancy"&&entry.commandId==r.commandId)entry.occupied=false;
        return okay(r);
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
        const bool second=a.actorId==state->reviewer.userId;const auto &user=second?state->reviewer:state->user;
        const auto &session=second?state->reviewerSession.record:state->session.record;
        if(state->revoked||a.actorId!=user.userId||a.sessionId!=session.sessionId||a.authzVersion!=user.authzVersion
            ||(!second&&state->requesterReleaseRevoked&&action==u"control.release")||(second&&state->reviewerReleaseRevoked&&action==u"control.release.approve"))return false;
        identity::ResourceContext resource;resource.projectId=project.toString();if(!t.pointId.isEmpty())resource.scopeIds.insert(identity::ScopeType::Point,t.pointId);
        const QString workspace=action==u"control.edit"?QStringLiteral("workspace.engineering.enter"):QStringLiteral("workspace.ops.enter");
        for(const auto&b:(second?state->reviewerAuthorization:state->authorization).bindings){QVector<identity::RoleBinding>one{b};identity::AuthorizationEvaluator e;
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
    explicit Harness(bool enabled=true,bool protocol=false,bool release=false,bool typed=false,bool managedDirect=false):api(auth,policy,[state=state]{return std::make_unique<Backend>(state);},
        [state=state](QStringView,const ControlTarget&t){
            ControlRuntimeState result{"revision-live",state->runtimeGeneration,9,true,true,true,state->supportsSimulation};
            result.supportsProtocol=true;result.supportsProtocolFeedback=state->supportsTyped||state->supportsManagedDirect;
            result.supportsManagedFloatSetpoint=state->supportsTyped;result.supportsManagedDirect=state->supportsManagedDirect;
            result.feedbackMonitoring=state->feedbackHealthy;result.streamId="stream-1";
            if(t.pointId=="remote-point"||(t.pointId=="feedback"&&state->feedbackAvailable)) {realtime::PointState p;p.pointId=t.pointId;p.bindingId=t.targetBindingId;p.sourceGeneration=7;p.value=state->supportsTyped&&t.pointId=="feedback"?realtime::TypedValue(18.0):realtime::TypedValue(state->permitValue);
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
        },enabled,protocol,false,release,[state=state](const ControlCommand &command,const QJsonObject &release,std::function<bool()> authorize){
            namespace wire=PowerComm::ControlWire;
            QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlJournalQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
                {"projectId",command.projectId},{"commandId",command.commandId},{"nodeId",command.target.nodeId},{"instanceId","instance-1"},{"sessionEpoch","9"},{"requestSha256",QString::fromLatin1(command.requestSha256)}};
            if(release.isEmpty()){++state->journalQueries;if(!authorize||!authorize())return QJsonObject{};auto result=wire::journalResult(query,true,state->journal);result["releaseSupported"]=state->releaseSupported;return result;}
            ++state->releaseCalls;if(state->revokeAtRelease)state->requesterReleaseRevoked=true;
            auto request=query;request["messageType"]="ProtocolControlReleaseRequest";for(auto i=release.begin();i!=release.end();++i)request[i.key()]=i.value();
            if(!wire::validReleaseRequest(request)||!authorize||!authorize())return QJsonObject{};
            auto record=state->journal;record["released"]=true;record["releaseId"]=release["releaseId"];record["releaseSha256"]=release["releaseSha256"];record["releaseReviewVersion"]=release["reviewVersion"];
            record["releasedAt"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);record["version"]=QString::number(record["version"].toString().toULongLong()+1);
            if(!wire::validJournalRecord(record))return QJsonObject{};state->journal=record;++state->releaseMutations;
            if(state->revokeAfterNodeRelease)state->requesterReleaseRevoked=true;
            if(state->dropReleaseReceipt)return QJsonObject{};
            if(state->releaseReceiptVariant==1)record["journalId"]="66666666-6666-4666-8666-666666666666";
            if(state->releaseReceiptVariant==2)record["endpointKey"]=wire::protocolEndpointKey("127.0.0.2",2404,1,500);
            if(state->releaseReceiptVariant==3)record["releaseReviewVersion"]="2";
            if(state->releaseReceiptVariant==4)record["version"]=QString::number(record["version"].toString().toULongLong()+1);
            if(state->releaseReceiptVariant==5){
                auto routed=record["command"].toObject();routed["channelGeneration"]="8";record["command"]=routed;
                auto payload=QJsonDocument::fromJson(QByteArray::fromBase64(record["payloadBase64"].toString().toLatin1())).object();payload["command"]=routed;
                const auto bytes=QJsonDocument(payload).toJson(QJsonDocument::Compact);record["payloadBase64"]=QString::fromLatin1(bytes.toBase64());record["payloadSha256"]=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
            }
            if(!wire::validJournalRecord(record))return QJsonObject{};
            state->lastReleaseReceipt={{"record",record},{"journalVersion",record["version"]},{"journalSha256",QString::fromLatin1(wire::journalRecordDigest(record))}};
            return state->lastReleaseReceipt;
        },typed,managedDirect){if(!auth.start())qFatal("identity worker failed");}
    ~Harness(){api.stop();auth.stop();}
    transport::HttpRequest get(QString path="/api/v1/control/commands",QString query="projectId=project-1"){
        transport::HttpRequest r;r.method="GET";r.path=path;r.query=query;
        r.headers.insert("cookie",QString::fromLatin1(app::session_http::kSessionCookieName)+u'='+state->session.rawToken);
        r.headers.insert("origin","https://scada.example.com");r.headers.insert("content-type","application/json");
        r.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(state->session.rawToken.toLatin1())));return r;
    }
    transport::HttpRequest post(QJsonObject body){auto r=get();r.method="POST";r.query.clear();r.body=QJsonDocument(body).toJson(QJsonDocument::Compact);return r;}
    transport::HttpRequest asReviewer(transport::HttpRequest r){r.headers["cookie"]=QString::fromLatin1(app::session_http::kSessionCookieName)+u'='+state->reviewerSession.rawToken;r.headers["x-csrf-token"]=QString::fromLatin1(app::session_http::csrfToken(state->reviewerSession.rawToken.toLatin1()));return r;}
    transport::HttpRequest commandRequest(){return post({{"schemaVersion",1},{"projectId","project-1"},{"commandId","command-1"},{"idempotencyKey","key-1"},{"targetId","breaker-open"},{"parameter",QJsonObject{{"type","none"},{"value",""}}},{"configRevision","revision-live"},{"sourceGeneration","7"},{"deadline",QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODateWithMs)}});}
    transport::HttpRequest save(){return post({{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-live"},{"expectedRowVersion","1"},{"expectedRevisionRowVersion","4"},{"operationId","save-1"},{"targetSet",controlTargetSetToJson(state->set)}});}
};
bool prepareRecovery(Harness &h){
    namespace wire=PowerComm::ControlWire;
    auto &state=*h.state;const auto now=QDateTime::currentDateTimeUtc();ControlCommand original;
    original.projectId="project-1";original.commandId="unknown-command";original.idempotencyKey="unknown-key";original.target=target();
    auto &t=original.target;t.equipmentId="fan-1";t.approvalRequired=false;t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};
    original.actor={state.user.userId,state.session.record.sessionId,state.user.authzVersion};original.createdAtUtc=now.addSecs(-60);original.updatedAtUtc=original.createdAtUtc.addSecs(1);
    original.deadlineUtc=now.addSecs(-2);original.status=ControlStatus::Dispatching;original.executionGeneration=9;original.rowVersion=2;original.requestSha256=controlCommandDigest(original);
    if(!validateControlCommand(original))return false;
    wire::Execution execution{original.projectId,original.commandId,t.nodeId,"channel-1",t.configRevision,t.targetBindingId,t.sourceGeneration,9,7,1,500,true,original.deadlineUtc,controlCommandToJson(original)};
    const QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",original.projectId},{"commandId",original.commandId},{"nodeId",t.nodeId},
        {"instanceId","instance-1"},{"sessionEpoch","9"},{"channelGeneration","7"},{"executionSha256",QString::fromLatin1(execution.digest().toHex())},{"command",controlCommandToJson(original)}};
    if(!wire::requestExecution(request))return false;
    ControlRecoveryRecord evidence;evidence.projectId=original.projectId;evidence.commandId=original.commandId;evidence.kind="execution";evidence.recordId=recoveryRecordId(u"execution",original.commandId);
    evidence.payload={{"request",request},{"executionSha256",request["executionSha256"]}};state.recovery.insert(evidence.recordId,evidence);
    ControlRecoveryRecord claim;claim.projectId=original.projectId;claim.commandId=original.commandId;claim.kind="occupancy";
    const QJsonArray resource{"iec104","127.0.0.1",2404,1,500};claim.payload={{"resource",resource}};claim.resourceKey=recoveryDigest(claim.payload);
    claim.recordId=recoveryRecordId(u"occupancy",original.commandId,claim.resourceKey);claim.occupied=true;state.recovery.insert(claim.recordId,claim);
    const QJsonObject payload{{"schemaVersion",1},{"projectId",original.projectId},{"commandId",original.commandId},{"targetKey",execution.targetKey()},
        {"deadline",original.deadlineUtc.toString(Qt::ISODateWithMs)},{"command",execution.routedCommand()}};
    const auto bytes=QJsonDocument(payload).toJson(QJsonDocument::Compact);
    state.journal={{"schemaVersion",2},{"projectId",original.projectId},{"commandId",original.commandId},{"targetKey",execution.targetKey()},{"deadline",original.deadlineUtc.toString(Qt::ISODateWithMs)},
        {"command",execution.routedCommand()},{"payloadBase64",QString::fromLatin1(bytes.toBase64())},{"payloadSha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},
        {"state","result_unknown"},{"version","2"},{"selectionRequestId","1"},{"reasonCode","COMMAND_RESULT_UNKNOWN"},{"endpointKey",wire::protocolEndpointKey("127.0.0.1",2404,1,500)},
        {"equipmentKey",wire::protocolEquipmentKey(original.projectId,t.equipmentId)},{"legacyUnmapped",false},{"released",false},{"releaseId",""},{"releaseSha256",""},{"releaseReviewVersion","0"},{"releasedAt",""},
        {"journalId","56bb69e5-a23f-4152-af76-54fe7fa7c1a7"}};
    auto unknown=original;unknown.status=ControlStatus::ResultUnknown;unknown.reasonCode="COMMAND_RESULT_UNKNOWN";unknown.rowVersion=5;unknown.updatedAtUtc=now;
    state.commands.insert(unknown.commandId,unknown);return validateControlCommand(unknown)&&wire::validJournalRecord(state.journal);
}
QJsonObject releaseRequestBody(){return {{"schemaVersion",1},{"projectId","project-1"},{"commandId","unknown-command"},{"operationId","release-1"},{"expectedCommandRowVersion","5"},
    {"verificationMethod","on_site_check"},{"observedState","风机停止"},{"evidenceReference","isolated-check-1"},{"reason","现场隔离检查完成，申请解除占用"}};}
QJsonObject releaseApprovalBody(const QJsonObject &response){const auto operation=response["operation"].toObject();return {{"schemaVersion",1},{"projectId","project-1"},{"operationId",operation["operationId"]},
    {"expectedRowVersion",operation["rowVersion"]},{"reviewVersion",operation["reviewVersion"]}};}
transport::HttpResponse wait(QFuture<transport::HttpResponse>future){future.waitForFinished();return future.result();}
QJsonObject json(const transport::HttpResponse&r){return QJsonDocument::fromJson(r.body).object();}
}
class TestControlHttpApi final:public QObject{
    Q_OBJECT
private slots:
    void deviceTargetPagesAndLegacyIsolation();
    void partialConfigurationSecurityAndReceipt();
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
    void recoveryInvestigationIsReadOnlyAndDefaultDisabled();
    void recoveryInvestigationReportsSafeCorrelationFailures();
    void releaseRequiresIndependentCurrentHumanAndKeepsOriginalUnknown();
    void releaseRevocationExpiryAndJournalChangesNeverMutateNode();
    void releaseRequiresNodeCapability();
    void releaseAdapterRejectsNonTextVersions();
    void releaseReceiptMustMatchApprovedJournalAndExecution();
    void releaseReconcilesPersistedNodeReceiptAfterFreshTwoPersonReview();
    void archivedRecoveryNeverCreatesLiveRelease();
    void publishedTypedRuntimeIsAuthorizedAndCapabilityBound();
};
#include "device_control_http_cases.inc"

void TestControlHttpApi::publishedTypedRuntimeIsAuthorizedAndCapabilityBound(){
    Harness h(true,true,false,true,true);
    h.state->set.schemaVersion=2;
    auto &t=h.state->set.targets[0];t.equipmentId="fan";t.action=ControlAction::Setpoint;t.executionMode="protocol";
    t.parameterType=ControlParameterType::Decimal;t.minimum="16";t.maximum="30";
    t.operation=ControlOperation{"温度","kV","0.5",{},0};
    t.protocolControl=ControlProtocol{"channel-1",1,500,false,ControlEncoding{50,"parameter","","1","0"},false};
    t.feedback=ControlFeedback{"feedback","feedback-binding","7",false,5000,ControlPredicate{"range","","0.1","0.1"},true};
    const auto get=[&] {return wait(h.api.published(h.get()));};
    const auto verify=[&](QJsonObject body,bool ready){
        QCOMPARE(body["schemaVersion"],QJsonValue(4));
        QCOMPARE(body["targetSet"].toObject()["schemaVersion"],QJsonValue(2));
        QCOMPARE(body["capabilities"].toObject()["typedProtocol"],QJsonValue(ready));
        QCOMPARE(body["capabilities"].toObject()["managedDirect"],QJsonValue(ready));
        const auto rows=body["runtime"].toArray();QCOMPARE(rows.size(),1);
        QCOMPARE(rows.first().toObject()["current"],QJsonValue(ready));
    };
    auto response=get();QCOMPARE(response.status,200);verify(json(response),false);
    h.state->supportsTyped=true;
    response=get();QCOMPARE(response.status,200);verify(json(response),false);
    h.state->supportsManagedDirect=true;
    response=get();QCOMPARE(response.status,200);verify(json(response),true);
    QCOMPARE(json(response)["runtime"].toArray().first().toObject()["reasonCode"],QJsonValue(""));
    auto reviewPermissions=permissions();reviewPermissions.removeAll("control.request");
    h.state->reviewerAuthorization.bindings={binding("user-2",reviewPermissions)};
    const auto reviewer=wait(h.api.published(h.asReviewer(h.get())));QCOMPARE(reviewer.status,200);
    const auto reviewBody=json(reviewer);const auto reviewRow=reviewBody["runtime"].toArray().first().toObject();
    QVERIFY(reviewBody["capabilities"].toObject()["typedProtocol"].toBool());
    QVERIFY(reviewBody["capabilities"].toObject()["managedDirect"].toBool());
    QVERIFY(!reviewRow["current"].toBool());
    QVERIFY(!reviewRow["availableActions"].toArray().contains(QJsonValue("control.request")));
    QVERIFY(reviewRow["availableActions"].toArray().contains(QJsonValue("control.approve")));

    QCOMPARE(h.state->dispatches.load(),0);QVERIFY(h.state->commands.isEmpty());
    auto expanded=h.state->set.targets[0];
    expanded.equipmentId="other-device";
    for(int i=0;i<32;++i){expanded.targetId="copy-"+QString::number(i);h.state->set.targets.append(expanded);}
    response=get();QCOMPARE(response.status,422);
    QVERIFY(response.body.contains("CONTROL_PUBLISHED_RUNTIME_PAGE_REQUIRED"));
    const auto scoped=wait(h.api.published(h.get("/api/v1/control/published-targets","projectId=project-1&equipmentId=fan")));
    QCOMPARE(scoped.status,200);verify(json(scoped),true);
    const auto scenes=wait(h.api.published(h.get("/api/v1/control/published-targets","projectId=project-1&scenesOnly=1")));
    QCOMPARE(scenes.status,200);
    QVERIFY(json(scenes)["targetSet"].toObject()["targets"].toArray().isEmpty());
    QCOMPARE(wait(h.api.published(h.get("/api/v1/control/published-targets","projectId=project-1&scenesOnly=1&equipmentId=fan"))).status,400);
    QCOMPARE(h.state->dispatches.load(),0);
}

void TestControlHttpApi::deviceTargetPagesAndLegacyIsolation(){
    Harness h;h.state->set.schemaVersion=2;
    auto &first=h.state->set.targets[0];first.equipmentId="fan";first.operation=ControlOperation{"启动",{},{},{},0};
    auto second=first;second.targetId="hidden-target";second.pointId="private-point";h.state->set.targets.append(second);
    h.state->authorization.bindings={binding("user-1",permissions(),identity::ScopeType::Point,"point-1")};
    auto query=h.get("/api/v2/control/targets","schemaVersion=2&projectId=project-1&equipmentId=fan&limit=1");
    auto response=wait(h.api.targetPage(query));QCOMPARE(response.status,200);
    auto body=json(response);QCOMPARE(body["schemaVersion"].toInt(),2);QCOMPARE(body["targets"].toArray().size(),1);
    QCOMPARE(body["targets"].toArray()[0].toObject()["targetId"].toString(),QString("breaker-open"));
    QVERIFY(body["nextAfter"].toString().isEmpty());QVERIFY(!body["capabilities"].toObject()["deviceOperations"].toBool());
    for(const auto &suffix:{"&limit=2","&approved=true","&expectedRowVersion=01","&afterTargetId=breaker-open","&schemaVersion=1"}){
        auto invalid=query;invalid.query+=suffix;QCOMPARE(wait(h.api.targetPage(invalid)).status,400);
    }
    auto changed=h.get("/api/v2/control/targets","projectId=project-1&expectedRowVersion=2");QCOMPARE(wait(h.api.targetPage(changed)).status,409);
    const auto published=wait(h.api.published(h.get()));QCOMPARE(published.status,200);
    QCOMPARE(json(published)["targetSet"].toObject()["schemaVersion"],QJsonValue(2));
    QCOMPARE(json(published)["runtime"].toArray().size(),1);
    QVERIFY(!json(published)["runtime"].toArray()[0].toObject()["current"].toBool());
    const auto legacyDraft=h.get("/api/v1/control/targets","projectId=project-1&revisionId=revision-live");
    QCOMPARE(wait(h.api.targets(legacyDraft)).status,403); // Point scope cannot read an engineering draft.
    const auto pointScope=h.state->authorization.bindings;
    h.state->authorization.bindings={binding("user-1",permissions())};
    QCOMPARE(wait(h.api.targets(legacyDraft)).status,422); // Authorized editors must still use v2 for editing.
    h.state->authorization.bindings=pointScope;
    QCOMPARE(h.state->dispatches.load(),0);
    h.state->revokeDuringRead=true;QCOMPARE(wait(h.api.targetPage(query)).status,403);
    h.state->revokeDuringRead=false;h.state->authorization.bindings={binding("user-1",permissions())};
    QCOMPARE(wait(h.api.saveTargets(h.save())).status,400);QCOMPARE(h.state->saves.load(),0);
    QVERIFY(wait(h.api.request(h.commandRequest())).status!=200);QCOMPARE(h.state->dispatches.load(),0);
}

void TestControlHttpApi::protocolRequiresExplicitHostPolicy(){
    for(bool enabled:{false,true}){
        Harness h(true,enabled);auto &t=h.state->set.targets[0];t.executionMode="protocol";t.protocolControl=ControlProtocol{"channel-1",1,500,true};t.equipmentId="fan-1";t.approvalRequired=false;
        auto view=wait(h.api.published(h.get()));QCOMPARE(view.status,200);const auto body=json(view);
        QCOMPARE(body["schemaVersion"].toInt(),4);QCOMPARE(body["simulationOnly"].toBool(),!enabled);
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

void TestControlHttpApi::recoveryInvestigationIsReadOnlyAndDefaultDisabled(){
    for(bool enabled:{false,true}){Harness h(true,true,enabled);QVERIFY(prepareRecovery(h));const auto original=encodeControlCommand(h.state->commands["unknown-command"]);
        const auto query=h.get("/api/v1/control/investigation","projectId=project-1&commandId=unknown-command");
        const auto response=wait(h.api.investigation(query));QCOMPARE(response.status,200);QVERIFY(json(response)["matched"].toBool());QCOMPARE(json(response)["releaseEligible"].toBool(),enabled);
        QCOMPARE(h.state->journalQueries.load(),1);QCOMPARE(h.state->recoveryWrites.load(),0);QCOMPARE(h.state->releaseCalls.load(),0);QCOMPARE(h.state->dispatches.load(),0);
        QCOMPARE(encodeControlCommand(h.state->commands["unknown-command"]),original);QVERIFY(!json(response)["evidence"].toObject().contains("record"));
        if(!enabled){QCOMPARE(wait(h.api.releaseRequest(h.post(releaseRequestBody()))).status,403);QCOMPARE(h.state->recoveryWrites.load(),0);}
        auto bad=h.post(releaseRequestBody());bad.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.releaseRequest(bad)).status,403);QCOMPARE(h.state->recoveryWrites.load(),0);
    }
}
void TestControlHttpApi::recoveryInvestigationReportsSafeCorrelationFailures(){
    const QStringList reasons{"CONTROL_JOURNAL_COMMAND_NOT_FOUND","CONTROL_JOURNAL_RECORD_INVALID","CONTROL_JOURNAL_LEGACY_UNMAPPED",
        "CONTROL_JOURNAL_GENERATION_MISMATCH","CONTROL_JOURNAL_ENDPOINT_MISMATCH","CONTROL_JOURNAL_ENDPOINT_MISSING"};
    for(int variant=0;variant<reasons.size();++variant){
        Harness h(true,true,true);QVERIFY(prepareRecovery(h));
        if(variant==0)h.state->journal={};
        if(variant==1)h.state->journal["version"]="0";
        if(variant==2)h.state->journal["legacyUnmapped"]=true;
        if(variant==3)h.state->commands["unknown-command"].executionGeneration=8;
        if(variant>=4)for(auto it=h.state->recovery.begin();it!=h.state->recovery.end();){
            if(it->kind!="occupancy"){++it;continue;}
            if(variant==4){it->payload={{"resource",QJsonArray{"iec104","127.0.0.2",2404,1,500}}};++it;}
            else it=h.state->recovery.erase(it);
        }
        const auto response=wait(h.api.investigation(h.get("/api/v1/control/investigation","projectId=project-1&commandId=unknown-command")));
        QCOMPARE(response.status,200);const auto result=json(response);
        QCOMPARE(result["reasonCode"].toString(),reasons[variant]);QVERIFY(!result["matched"].toBool());QVERIFY(!result["releaseEligible"].toBool());
        QVERIFY(result["evidence"].isNull());QCOMPARE(h.state->recoveryWrites.load(),0);QCOMPARE(h.state->releaseCalls.load(),0);QCOMPARE(h.state->dispatches.load(),0);
    }
}
void TestControlHttpApi::releaseRequiresIndependentCurrentHumanAndKeepsOriginalUnknown(){
    Harness h(true,true,true);QVERIFY(prepareRecovery(h));const auto original=encodeControlCommand(h.state->commands["unknown-command"]);
    const auto created=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(created.status,200);
    QCOMPARE(json(created)["operation"].toObject()["status"],QJsonValue("awaiting_approval"));QCOMPARE(h.state->recoveryWrites.load(),1);
    const auto same=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(same.status,200);QCOMPARE(json(same),json(created));QCOMPARE(h.state->recoveryWrites.load(),1);
    auto conflicting=releaseRequestBody();conflicting["reason"]="different evidence";QCOMPARE(wait(h.api.releaseRequest(h.post(conflicting))).status,409);
    const auto reads=h.state->journalQueries.load();for(int n=0;n<2;++n){const auto read=wait(h.api.releaseOperation(h.get("/api/v1/control/release-operation","projectId=project-1&operationId=release-1")));QCOMPARE(read.status,200);QCOMPARE(json(read),json(created));}
    QCOMPARE(h.state->journalQueries.load(),reads);QCOMPARE(h.state->recoveryWrites.load(),1);QCOMPARE(h.state->releaseCalls.load(),0);
    QCOMPARE(wait(h.api.releaseApprove(h.post(releaseApprovalBody(json(created))))).status,403);QCOMPARE(h.state->releaseMutations.load(),0);
    const auto approved=wait(h.api.releaseApprove(h.asReviewer(h.post(releaseApprovalBody(json(created))))));QVERIFY2(approved.status==200,approved.body.constData());
    const auto operation=json(approved)["operation"].toObject();QCOMPARE(operation["status"],QJsonValue("completed"));QCOMPARE(operation["approvedBy"],QJsonValue("user-2"));
    QCOMPARE(operation["reasonCode"],QJsonValue("CONTROL_INTERLOCK_RELEASED_ORIGINAL_UNKNOWN"));QCOMPARE(h.state->releaseMutations.load(),1);QCOMPARE(h.state->releaseCalls.load(),1);QCOMPARE(h.state->dispatches.load(),0);
    QCOMPARE(encodeControlCommand(h.state->commands["unknown-command"]),original);
    for(const auto &record:h.state->recovery)if(record.kind=="occupancy")QVERIFY(!record.occupied);
    const auto writes=h.state->recoveryWrites.load(),queries=h.state->journalQueries.load();
    const auto read=wait(h.api.releaseOperation(h.get("/api/v1/control/release-operation","projectId=project-1&operationId=release-1")));QCOMPARE(read.status,200);QCOMPARE(json(read)["operation"].toObject()["status"],QJsonValue("completed"));
    QCOMPARE(h.state->recoveryWrites.load(),writes);QCOMPARE(h.state->journalQueries.load(),queries);QCOMPARE(h.state->releaseMutations.load(),1);QVERIFY(!h.state->wrongThread);
}
void TestControlHttpApi::releaseRevocationExpiryAndJournalChangesNeverMutateNode(){
    for(int mode=0;mode<6;++mode){Harness h(true,true,true);QVERIFY(prepareRecovery(h));const auto original=encodeControlCommand(h.state->commands["unknown-command"]);
        const auto created=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(created.status,200);
        if(mode==0)h.state->requesterReleaseRevoked=true;
        if(mode==1)h.state->reviewerReleaseRevoked=true;
        if(mode==2)h.state->recovery["release-1"].payload["deadline"]=QDateTime::currentDateTimeUtc().addSecs(-1).toString(Qt::ISODateWithMs);
        if(mode==3)h.state->journal["version"]="3";
        if(mode==4)h.state->revokeAtRelease=true;
        if(mode==5)h.state->failAudit=true;
        const auto response=wait(h.api.releaseApprove(h.asReviewer(h.post(releaseApprovalBody(json(created))))));QVERIFY2(response.status>=400,qPrintable(QString::number(mode)));
        QCOMPARE(h.state->releaseMutations.load(),0);QCOMPARE(h.state->dispatches.load(),0);QCOMPARE(encodeControlCommand(h.state->commands["unknown-command"]),original);
        for(const auto &record:h.state->recovery)if(record.kind=="occupancy")QVERIFY(record.occupied);
        const auto queries=h.state->journalQueries.load(),writes=h.state->recoveryWrites.load();
        const auto read=wait(h.api.releaseOperation(h.get("/api/v1/control/release-operation","projectId=project-1&operationId=release-1")));QCOMPARE(read.status,200);
        QCOMPARE(h.state->journalQueries.load(),queries);QCOMPARE(h.state->recoveryWrites.load(),writes);QCOMPARE(h.state->releaseMutations.load(),0);
    }
}
void TestControlHttpApi::releaseRequiresNodeCapability(){
    Harness h(true,true,true);QVERIFY(prepareRecovery(h));h.state->releaseSupported=false;
    auto query=h.get("/api/v1/control/investigation","projectId=project-1&commandId=unknown-command");
    const auto read=wait(h.api.investigation(query));QCOMPARE(read.status,200);QVERIFY(json(read)["matched"].toBool());QVERIFY(!json(read)["releaseEligible"].toBool());
    QCOMPARE(wait(h.api.releaseRequest(h.post(releaseRequestBody()))).status,409);QCOMPARE(h.state->recoveryWrites.load(),0);QCOMPARE(h.state->releaseCalls.load(),0);
    h.state->releaseSupported=true;const auto request=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(request.status,200);
    h.state->releaseSupported=false;const auto response=wait(h.api.releaseApprove(h.asReviewer(h.post(releaseApprovalBody(json(request))))));QCOMPARE(response.status,409);
    QCOMPARE(h.state->releaseCalls.load(),0);QCOMPARE(h.state->releaseMutations.load(),0);QCOMPARE(h.state->recoveryWrites.load(),1);
    QCOMPARE(h.state->recovery["release-1"].payload["status"],QJsonValue("awaiting_approval"));
}
void TestControlHttpApi::releaseAdapterRejectsNonTextVersions(){
    Harness h(true,true,true);QVERIFY(prepareRecovery(h));
    for(const auto value:{QJsonValue(false),QJsonValue(1),QJsonValue("01"),QJsonValue("18446744073709551615")}){
        auto body=releaseRequestBody();body["expectedCommandRowVersion"]=value;QCOMPARE(wait(h.api.releaseRequest(h.post(body))).status,400);
        body=releaseRequestBody();body["expectedReviewVersion"]=value;QCOMPARE(wait(h.api.releaseRequest(h.post(body))).status,409);
    }
    auto zero=releaseRequestBody();zero["expectedCommandRowVersion"]="0";QCOMPARE(wait(h.api.releaseRequest(h.post(zero))).status,400);
    zero=releaseRequestBody();zero["expectedReviewVersion"]="0";QCOMPARE(wait(h.api.releaseRequest(h.post(zero))).status,409);
    const auto created=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(created.status,200);
    for(const auto value:{QJsonValue(false),QJsonValue(1),QJsonValue("01"),QJsonValue("18446744073709551615"),QJsonValue("0")}){
        auto body=releaseApprovalBody(json(created));body["expectedRowVersion"]=value;QCOMPARE(wait(h.api.releaseApprove(h.asReviewer(h.post(body)))).status,409);
    }
    QCOMPARE(h.state->recoveryWrites.load(),1);QCOMPARE(h.state->releaseCalls.load(),0);QCOMPARE(h.state->dispatches.load(),0);
}
void TestControlHttpApi::releaseReceiptMustMatchApprovedJournalAndExecution(){
    for(int variant=1;variant<=5;++variant){
        Harness h(true,true,true);QVERIFY(prepareRecovery(h));h.state->releaseReceiptVariant=variant;
        const auto original=encodeControlCommand(h.state->commands["unknown-command"]);
        const auto created=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(created.status,200);
        const auto response=wait(h.api.releaseApprove(h.asReviewer(h.post(releaseApprovalBody(json(created))))));
        QVERIFY2(response.status==200,response.body.constData());
        QCOMPARE(json(response)["operation"].toObject()["status"],QJsonValue("reconciliation_required"));
        QVERIFY(PowerComm::ControlWire::validJournalRecord(h.state->lastReleaseReceipt["record"].toObject()));
        QCOMPARE(h.state->releaseMutations.load(),1);QCOMPARE(h.state->releaseCalls.load(),1);QCOMPARE(h.state->dispatches.load(),0);
        QCOMPARE(encodeControlCommand(h.state->commands["unknown-command"]),original);
        for(const auto &record:h.state->recovery)if(record.kind=="occupancy")QVERIFY(record.occupied);
    }
}
void TestControlHttpApi::releaseReconcilesPersistedNodeReceiptAfterFreshTwoPersonReview(){
    // Each HTTP operation constructs another backend/service, so only the
    // persisted records survive the failed center phase and the next request.
    for(int failure=0;failure<4;++failure){
        Harness h(true,true,true);QVERIFY(prepareRecovery(h));
        const auto original=encodeControlCommand(h.state->commands["unknown-command"]);
        const auto created=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(created.status,200);
        if(failure==0)h.state->failRecoveryStatusOnce="node_released";
        if(failure==1)h.state->failRecoveryStatusOnce="completed";
        if(failure==2)h.state->dropReleaseReceipt=true;
        if(failure==3)h.state->revokeAfterNodeRelease=true;
        const auto first=wait(h.api.releaseApprove(h.asReviewer(h.post(releaseApprovalBody(json(created))))));
        if(failure==2){QCOMPARE(first.status,200);QCOMPARE(json(first)["operation"].toObject()["status"],QJsonValue("reconciliation_required"));}
        else QVERIFY2(first.status>=400,first.body.constData());
        QVERIFY(h.state->journal["released"].toBool());QCOMPARE(h.state->releaseMutations.load(),1);
        QCOMPARE(encodeControlCommand(h.state->commands["unknown-command"]),original);
        for(const auto &record:h.state->recovery)if(record.kind=="occupancy")QVERIFY(record.occupied);
        const auto writes=h.state->recoveryWrites.load(),queries=h.state->journalQueries.load(),calls=h.state->releaseCalls.load();
        const auto persisted=wait(h.api.releaseOperation(h.get("/api/v1/control/release-operation","projectId=project-1&operationId=release-1")));QCOMPARE(persisted.status,200);
        QVERIFY(json(persisted)["operation"].toObject()["status"]!=QJsonValue("completed"));
        QCOMPARE(h.state->recoveryWrites.load(),writes);QCOMPARE(h.state->journalQueries.load(),queries);QCOMPARE(h.state->releaseCalls.load(),calls);
        h.state->requesterReleaseRevoked=false;h.state->revokeAfterNodeRelease=false;h.state->dropReleaseReceipt=false;
        // Reposting the original request can only inspect the old operation;
        // progression requires a fresh explicit review and another person.
        const auto unchanged=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(unchanged.status,200);
        auto unchangedOperation=json(unchanged)["operation"].toObject(),persistedOperation=json(persisted)["operation"].toObject();
        unchangedOperation.remove("availableActions");persistedOperation.remove("availableActions");
        QCOMPARE(unchangedOperation,persistedOperation);QCOMPARE(h.state->recoveryWrites.load(),writes);
        auto review=releaseRequestBody();review["expectedReviewVersion"]="1";
        const auto reviewed=wait(h.api.releaseRequest(h.post(review)));QVERIFY2(reviewed.status==200,reviewed.body.constData());
        QCOMPARE(json(reviewed)["operation"].toObject()["reviewVersion"],QJsonValue("2"));
        QCOMPARE(wait(h.api.releaseApprove(h.post(releaseApprovalBody(json(reviewed))))).status,403);
        const auto completed=wait(h.api.releaseApprove(h.asReviewer(h.post(releaseApprovalBody(json(reviewed))))));QVERIFY2(completed.status==200,completed.body.constData());
        QCOMPARE(json(completed)["operation"].toObject()["status"],QJsonValue("completed"));
        QCOMPARE(h.state->releaseMutations.load(),1);QCOMPARE(h.state->releaseCalls.load(),calls);QCOMPARE(h.state->dispatches.load(),0);
        QCOMPARE(encodeControlCommand(h.state->commands["unknown-command"]),original);
        for(const auto &record:h.state->recovery)if(record.kind=="occupancy")QVERIFY(!record.occupied);
    }
}
void TestControlHttpApi::archivedRecoveryNeverCreatesLiveRelease(){
    Harness h(true,true,true);QVERIFY(prepareRecovery(h));
    const auto created=wait(h.api.releaseRequest(h.post(releaseRequestBody())));QCOMPARE(created.status,200);
    h.state->commands["unknown-command"].archived=true;
    for(auto &record:h.state->recovery){record.archived=true;record.occupied=false;}
    const auto writes=h.state->recoveryWrites.load(),calls=h.state->releaseCalls.load();
    const auto investigation=wait(h.api.investigation(h.get("/api/v1/control/investigation","projectId=project-1&commandId=unknown-command")));QCOMPARE(investigation.status,200);
    QVERIFY(!json(investigation)["releaseEligible"].toBool());
    QCOMPARE(wait(h.api.releaseOperation(h.get("/api/v1/control/release-operation","projectId=project-1&operationId=release-1"))).status,409);
    QCOMPARE(wait(h.api.releaseApprove(h.asReviewer(h.post(releaseApprovalBody(json(created)))))).status,409);
    auto request=releaseRequestBody();request["operationId"]="fresh-release-after-restore";
    QCOMPARE(wait(h.api.releaseRequest(h.post(request))).status,409);
    QCOMPARE(h.state->recoveryWrites.load(),writes);QCOMPARE(h.state->releaseCalls.load(),calls);QCOMPARE(h.state->dispatches.load(),0);
}
QTEST_GUILESS_MAIN(TestControlHttpApi)
#include "test_control_http_api.moc"
