#include "powercommscada/app/ControlHttpApi.h"
#include "powercommscada/control/ControlRecoveryService.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/persistence/mysql/MySqlControlRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMutexLocker>
#include <QPromise>
#include <QRunnable>
#include <QThread>
#include <QUrlQuery>
#include <limits>
#include <algorithm>
namespace powercommscada::app {
using namespace session_http;
using namespace control;
namespace {
bool number(const QJsonValue &v,quint64 *out) {
    if(!v.isString())return false; const auto s=v.toString();
    if(s.isEmpty() || (s.size()>1&&s.startsWith('0')))return false;
    for(auto c:s)if(c<'0'||c>'9')return false;
    bool ok=false;*out=s.toULongLong(&ok);return ok&&*out<std::numeric_limits<quint64>::max();
}
bool exact(const QJsonObject &o,const QSet<QString>&keys) {
    if(o.size()!=keys.size())return false;
    for(auto i=o.begin();i!=o.end();++i)if(!keys.contains(i.key()))return false;return true;
}
QJsonObject view(const ControlCommand &c) {
    auto o=controlCommandToJson(c);for(const auto &key:{QStringLiteral("actor"),QStringLiteral("approver")}){auto actor=o.value(key).toObject();actor.remove("sessionId");o[key]=actor;}return o;
}
transport::HttpResponse storage(const transport::HttpRequest &r,const persistence::DbError &e) {
    using persistence::DbErrorCode;
    int code=e.code==DbErrorCode::Conflict?409:e.code==DbErrorCode::NotFound?404:e.code==DbErrorCode::PermissionDenied?403:e.code==DbErrorCode::InvalidData?400:503;
    return publicError(r,code,e.code==DbErrorCode::CommitResultUnknown?"CONTROL_COMMIT_UNKNOWN":"CONTROL_STORAGE_ERROR",
        code==409?QStringLiteral("版本或原操作内容已变化，请核对"):
        code==503?QStringLiteral("控制记录不可用；提交可能未知，请按原 ID 查证"):QStringLiteral("控制请求未通过核验"));
}
transport::HttpResponse domain(const transport::HttpRequest &r,const ControlResult &v,const QJsonArray &actions={}) {
    if(v.succeeded()){auto c=view(*v.command);c["availableActions"]=actions;return transport::HttpResponse::json({{"schemaVersion",1},{"command",c}});}
    int status=503;
    switch(v.outcome){case ControlOutcome::InvalidRequest:status=400;break;case ControlOutcome::Forbidden:case ControlOutcome::Disabled:status=403;break;
    case ControlOutcome::NotFound:status=404;break;case ControlOutcome::Conflict:case ControlOutcome::UnsafeState:case ControlOutcome::Expired:status=409;break;
    case ControlOutcome::Unsupported:status=422;break;default:break;}
    return publicError(r,status,v.reasonCode.isEmpty()?QStringLiteral("CONTROL_REJECTED"):v.reasonCode,
        status==503?QStringLiteral("结果尚未确定，请按原命令 ID 查询"):QStringLiteral("控制未满足当前授权、版本、期限或状态条件"));
}
using EquipmentRepository=persistence::mysql::MySqlEquipmentRepository;
using EquipmentConnection=persistence::DbResult<std::unique_ptr<EquipmentRepository>>;

std::optional<ControlFeedbackReviewLocation> equipmentFloor(const equipment::EquipmentDirectory &directory,
                                                            const QString &equipmentId) {
    const auto device=std::find_if(directory.equipment.cbegin(),directory.equipment.cend(),
        [&](const auto &entry){return entry.equipmentId==equipmentId;});
    if(device==directory.equipment.cend())return {};
    auto areaId=device->areaId;
    for(int depth=0;!areaId.isEmpty()&&depth<equipment::MaximumEquipmentAreaDepth;++depth){
        const auto area=std::find_if(directory.areas.cbegin(),directory.areas.cend(),
            [&](const auto &entry){return entry.areaId==areaId&&entry.stationId==device->stationId;});
        if(area==directory.areas.cend())return {};
        if(area->type==equipment::AreaType::Floor)return ControlFeedbackReviewLocation{device->name,area->areaId,area->name};
        areaId=area->parentAreaId;
    }
    return {};
}

class MySqlBackend final:public IControlHttpBackend {
public:
    std::unique_ptr<IControlRepository> control;
    std::unique_ptr<identity::IIdentityRepository> users;
    std::unique_ptr<identity::IAuthorizationRepository> roles;
    std::unique_ptr<identity::ISessionRepository> sessions;
    std::unique_ptr<persistence::mysql::MySqlAuditRepository> audit;
    std::function<EquipmentConnection()> openEquipment;
    IControlRepository &repository()override{return *control;}
    persistence::DbResult<void> recordRejected(const ControlActor &actor,QStringView project,QStringView targetId,QStringView commandId,QStringView action,QStringView reason,QStringView requestId)override {
        std::optional<ControlTarget> target;
        if(isControlIdentifier(targetId)){
            const auto published=control->findPublishedTarget(project,targetId);
            if(published)target=published.value();
        }
        return writeRejection(actor,project,target?&*target:nullptr,commandId,action,reason,requestId);
    }
    persistence::DbResult<void> recordSceneStepRejected(const ControlActor &actor,QStringView project,
        const ControlTarget &originalTarget,QStringView commandId,QStringView reason,QStringView sceneId) override {
        return writeRejection(actor,project,&originalTarget,commandId,u"control.request",reason,sceneId);
    }
private:
    persistence::DbResult<void> writeRejection(const ControlActor &actor,QStringView project,const ControlTarget *target,
        QStringView commandId,QStringView action,QStringView reason,QStringView requestId) {
        identity::audit::AuditEvent event;event.projectId=project.toString();event.actorId=actor.actorId;event.action=action.toString();event.moduleId=QStringLiteral("control");
        event.subjectType=QStringLiteral("project");event.subjectId=project.toString();event.outcome=QStringLiteral("denied");event.occurredAtUtc=QDateTime::currentDateTimeUtc();
        event.context.requestId=requestId.toString();event.context.sessionId=actor.sessionId;event.context.authzVersion=actor.authzVersion;event.context.sourceId=actor.system?QStringLiteral("rules.automatic"):QStringLiteral("control.http");event.context.reasonCode=reason.toString();
        if(isControlIdentifier(commandId))event.context.commandId=commandId.toString();
        if(target){event.subjectType=QStringLiteral("point");event.subjectId=target->pointId;event.context.configRevision=target->configRevision;}
        auto written=audit->append(event);if(!written)return persistence::DbResult<void>::failure(written.error());return persistence::DbResult<void>::success();
    }

public:
    std::optional<ControlActor> systemActor(QStringView id,QStringView project)override {
        auto snapshot=roles->loadForInternalSystem(id,project);if(!snapshot||!snapshot.value().authzVersion)return {};
        return ControlActor{id.toString(),{},snapshot.value().authzVersion,true};
    }
    bool beginAuthorizationSnapshot(const ControlActor &actor,QStringView project,const QDateTime &now)override {
        authorizationSnapshot.reset();snapshotProject.clear();
        authorizationSnapshot=humanAuthorization(actor,now);
        if(!authorizationSnapshot)return false;
        snapshotActor=actor;snapshotProject=project.toString();snapshotTime=now;return true;
    }
    persistence::DbResult<std::optional<ControlFeedbackReviewLocation>> feedbackReviewLocation(
        const ControlActor &actor,const ControlCommand &command) override {
        using Result=persistence::DbResult<std::optional<ControlFeedbackReviewLocation>>;
        if(command.archived||command.target.equipmentId.isEmpty()||!directoryVisible(actor,command.projectId))
            return Result::success(std::nullopt);
        auto repository=openEquipment();
        if(!repository)return Result::failure(repository.error());
        auto published=repository.value()->findPublished(command.projectId);
        if(!published)return Result::failure(published.error());
        if(!published.value()||published.value()->revisionId!=command.target.configRevision)return Result::success(std::nullopt);
        equipment::EquipmentDirectory directory;
        if(!equipment::decodeEquipmentDirectory(published.value()->directoryJson,&directory)||directory.projectId!=command.projectId)
            return Result::failure({persistence::DbErrorCode::InvalidData,QStringLiteral("正式设备目录无效"),QStringLiteral("CONTROL_REVIEW_DIRECTORY_INVALID")});
        auto location=equipmentFloor(directory,command.target.equipmentId);
        if(!location)return Result::success(std::nullopt);
        // Published revisions are immutable. Recheck the active revision before disclosing names.
        const auto target=control->findPublishedTarget(command.projectId,command.target.targetId);
        if(!target)return Result::failure(target.error());
        if(!target.value()||target.value()->configRevision!=command.target.configRevision
            ||target.value()->equipmentId!=command.target.equipmentId||!directoryVisible(actor,command.projectId))
            return Result::success(std::nullopt);
        return Result::success(std::move(location));
    }
    bool authorize(const ControlActor &actor,QStringView permission,const ControlTarget &target,QStringView project,const QDateTime &now)override {
        if(actor.system){
            auto snapshot=roles->loadForInternalSystem(actor.actorId,project);
            if(!actor.sessionId.isEmpty()||!snapshot||snapshot.value().authzVersion!=actor.authzVersion)return false;
            identity::ResourceContext resource;resource.projectId=project.toString();resource.scopeIds.insert(identity::ScopeType::Point,target.pointId);
            return identity::AuthorizationEvaluator{}.allows(actor.actorId,snapshot.value().bindings,permission,resource,now);
        }
        identity::AuthorizationSnapshot current;
        if(authorizationSnapshot){
            if(snapshotProject!=project||snapshotActor.actorId!=actor.actorId||snapshotActor.sessionId!=actor.sessionId
                ||snapshotActor.authzVersion!=actor.authzVersion||now<snapshotTime||now>snapshotTime.addSecs(15))return false;
        }else{
            const auto authorization=humanAuthorization(actor,now);
            if(!authorization)return false;
            current=*authorization;
        }
        identity::ResourceContext resource;resource.projectId=project.toString();
        // Equipment/ancestor scope cannot be inferred from a display reference.
        if(!target.pointId.isEmpty())resource.scopeIds.insert(identity::ScopeType::Point,target.pointId);
        const auto workspace=permission==QStringLiteral("control.edit")?QStringLiteral("workspace.engineering.enter"):QStringLiteral("workspace.ops.enter");
        for(const auto &binding:(authorizationSnapshot?authorizationSnapshot->bindings:current.bindings)) {
            QVector<identity::RoleBinding> one{binding};identity::AuthorizationEvaluator evaluator;
            if(evaluator.allows(actor.actorId,one,permission,resource,now)&&evaluator.allows(actor.actorId,one,workspace,resource,now)
                &&(permission!=QStringLiteral("control.edit")||(evaluator.allows(actor.actorId,one,QStringLiteral("project.edit"),resource,now)&&evaluator.allows(actor.actorId,one,QStringLiteral("point.read"),resource,now))))return true;
        }return false;
    }
private:
    std::optional<identity::AuthorizationSnapshot> humanAuthorization(const ControlActor &actor,const QDateTime &now) {
        if(actor.system)return {};
        auto user=users->findById(actor.actorId);auto session=sessions->findById(actor.sessionId);auto authorization=roles->loadForHumanUser(actor.actorId);
        if(!user||!user.value()||!session||!session.value()||!authorization
            ||user.value()->user.authzVersion!=actor.authzVersion||authorization.value().authzVersion!=actor.authzVersion
            ||session.value()->userId!=actor.actorId
            ||identity::SessionTokenService{}.evaluate(*session.value(),user.value()->user,now)!=identity::SessionState::Active)return {};
        return authorization.takeValue();
    }
    bool directoryVisible(const ControlActor &actor,QStringView project) {
        const auto now=QDateTime::currentDateTimeUtc();
        const auto authorization=humanAuthorization(actor,now);
        if(!authorization)return false;
        identity::ResourceContext resource;resource.projectId=project.toString();
        const identity::AuthorizationEvaluator evaluator;
        for(const auto &binding:authorization->bindings){
            const QVector<identity::RoleBinding> one{binding};
            if(evaluator.allows(actor.actorId,one,u"workspace.ops.enter",resource,now)
                &&evaluator.allows(actor.actorId,one,u"equipment.read",resource,now)
                &&evaluator.allows(actor.actorId,one,u"point.read",resource,now))return true;
        }
        return false;
    }
    std::optional<identity::AuthorizationSnapshot> authorizationSnapshot;
    ControlActor snapshotActor;QString snapshotProject;QDateTime snapshotTime;
};
}
#include "ControlRecoveryHttpPrivate.h"

ControlHttpBackendFactory createMySqlControlHttpBackendFactory(AppConfig::IdentitySettings s,std::shared_ptr<const ISecretProvider> secrets) {
    return [s=std::move(s),secrets=std::move(secrets)]()->std::unique_ptr<IControlHttpBackend>{
        if(!s.enabled||!secrets)return {};QString password;
        if(!s.mysql.allowEmptyPassword){auto value=secrets->resolve(s.mysql.passwordSecretRef);if(!value.succeeded()||!value.value)return {};auto bytes=value.value->bytes();password=QString::fromUtf8(bytes.data(),bytes.size());}
        struct Wipe{QString&p;~Wipe(){wipe(p);}}guard{password};
        persistence::mysql::MySqlProbeConfig c;c.host=s.mysql.host;c.port=s.mysql.port;c.databaseName=s.mysql.databaseName;c.username=s.mysql.username;c.connectOptions=s.mysql.connectOptions;
        auto commands=persistence::mysql::MySqlControlRepository::connect(c,password);
        auto users=persistence::mysql::MySqlIdentityRepository::connect(c,password);
        auto roles=persistence::mysql::MySqlAuthorizationRepository::connect(c,password);
        auto sessions=persistence::mysql::MySqlSessionRepository::connect(c,password);
        auto audit=persistence::mysql::MySqlAuditRepository::connect(c,password);
        if(!commands||!users||!roles||!sessions||!audit)return {};
        auto backend=std::make_unique<MySqlBackend>();backend->control=commands.takeValue();backend->users=users.takeValue();backend->roles=roles.takeValue();backend->sessions=sessions.takeValue();backend->audit=audit.takeValue();
        backend->openEquipment=[c,secrets,empty=s.mysql.allowEmptyPassword,reference=s.mysql.passwordSecretRef] {
            QString password;Wipe clear{password};
            if(!empty){
                auto secret=secrets->resolve(reference);
                if(!secret.succeeded()||!secret.value)return EquipmentConnection::failure({persistence::DbErrorCode::Unavailable,
                    QStringLiteral("设备目录连接不可用"),QStringLiteral("CONTROL_REVIEW_DIRECTORY_UNAVAILABLE")});
                const auto bytes=secret.value->bytes();
                password=QString::fromUtf8(bytes.data(),bytes.size());
            }
            return EquipmentRepository::connect(c,password);
        };
        return backend;
    };
}
ControlHttpApi::ControlHttpApi(identity::BoundedAuthenticationWorker&a,AuthenticationHttpPolicy p,ControlHttpBackendFactory b,RuntimeProvider r,Dispatch d,bool enabled,bool protocolEnabled,bool automaticProtocolEnabled,bool releaseEnabled,RecoveryExchange recovery,bool typedProtocolEnabled,bool managedDirectEnabled)
    :m_auth(a),m_policy(std::move(p)),m_backend(std::move(b)),m_runtime(std::move(r)),m_dispatch(std::move(d)),m_recovery(std::move(recovery)),m_automaticProtocolEnabled(enabled&&protocolEnabled&&automaticProtocolEnabled),m_releaseEnabled(enabled&&protocolEnabled&&releaseEnabled),m_enabled(enabled),m_protocolEnabled(enabled&&protocolEnabled),m_typedProtocolEnabled(enabled&&protocolEnabled&&typedProtocolEnabled),m_managedDirectEnabled(enabled&&protocolEnabled&&managedDirectEnabled){m_pool.setMaxThreadCount(2);m_pool.setExpiryTimeout(-1);}
ControlHttpApi::~ControlHttpApi(){stop();}
void ControlHttpApi::resume(){QMutexLocker l(&m_mutex);m_stopping=false;}
void ControlHttpApi::stop(){{QMutexLocker l(&m_mutex);m_stopping=true;}m_pool.waitForDone();}
qsizetype ControlHttpApi::inFlight()const{QMutexLocker l(&m_mutex);return m_inFlight;}
quint64 ControlHttpApi::rejectedCount()const{QMutexLocker l(&m_mutex);return m_rejected;}
#define CONTROL_ROUTE(method,mode) QFuture<transport::HttpResponse> ControlHttpApi::method(const transport::HttpRequest&r){return handle(r,Mode::mode);}
CONTROL_ROUTE(targets,Targets) CONTROL_ROUTE(saveTargets,Save) CONTROL_ROUTE(targetOperation,Operation) CONTROL_ROUTE(published,Published)
CONTROL_ROUTE(targetPage,TargetPage) CONTROL_ROUTE(patchTargets,PatchTargets) CONTROL_ROUTE(patchOperation,PatchOperation)
CONTROL_ROUTE(commands,Commands) CONTROL_ROUTE(request,Request) CONTROL_ROUTE(sceneStep,SceneStep) CONTROL_ROUTE(approve,Approve) CONTROL_ROUTE(cancel,Cancel)
CONTROL_ROUTE(investigation,Investigation) CONTROL_ROUTE(releaseRequest,ReleaseRequest) CONTROL_ROUTE(releaseApprove,ReleaseApprove) CONTROL_ROUTE(releaseOperation,ReleaseOperation)
#undef CONTROL_ROUTE
bool ControlHttpApi::reconcile(QString *error){
    // Repositories must be owned by a worker, including startup reconciliation.
    auto promise=std::make_shared<QPromise<bool>>();promise->start();auto future=promise->future();
    m_pool.start([this,promise]{auto b=m_backend?m_backend():nullptr;bool ok=false;if(b)ok=bool(b->repository().reconcileInterrupted(QDateTime::currentDateTimeUtc()));promise->addResult(ok);promise->finish();});
    future.waitForFinished();if(!future.result()&&error)*error=QStringLiteral("控制命令恢复核对失败");return future.result();
}
QFuture<transport::HttpResponse> ControlHttpApi::handle(const transport::HttpRequest &r,Mode mode) {
    const auto context=responseContext(r);const bool write=mode==Mode::PatchTargets||mode==Mode::Save||mode==Mode::Request||mode==Mode::SceneStep||mode==Mode::Approve||mode==Mode::Cancel||mode==Mode::ReleaseRequest||mode==Mode::ReleaseApprove;
    if(write&&!originAllowed(r,m_policy))return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto cookieValue=cookie(r,kSessionCookieName);
    if(cookieValue.state!=CookieState::Found||!canonicalToken(cookieValue.value)){wipe(cookieValue.value);return ready(publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效")));}
    if(write){auto supplied=r.headers.value("x-csrf-token").toLatin1();auto expected=csrfToken(cookieValue.value);bool valid=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);
        if(!valid){wipe(cookieValue.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
    QJsonObject body;QString project,revision,commandId,operationId,equipmentId,afterTargetId;
    quint64 pageVersion=0;int pageLimit=100;
    bool includeFeedbackReview=false,scenesOnly=false;
    bool valid=true;
    if(write){QJsonParseError e;auto doc=QJsonDocument::fromJson(r.body,&e);valid=r.query.isEmpty()&&contentTypeIsJson(r)&&!r.body.isEmpty()&&r.body.size()<=(mode==Mode::PatchTargets?MaximumControlPatchBytes:mode==Mode::Save?MaximumControlTargetSetBytes+4096:MaximumControlCommandBytes)&&e.error==QJsonParseError::NoError&&doc.isObject();body=doc.object();project=body.value("projectId").toString();}
    else if(mode==Mode::TargetPage){
        valid=r.body.isEmpty()&&r.query.size()<=768;QSet<QString> keys;
        for(const auto &pair:QUrlQuery(r.query).queryItems(QUrl::FullyDecoded)){
            if(keys.contains(pair.first)||pair.second.isEmpty())valid=false;keys.insert(pair.first);
            if(pair.first=="schemaVersion")valid=valid&&pair.second=="2";
            else if(pair.first=="projectId")project=pair.second;
            else if(pair.first=="revisionId")revision=pair.second;
            else if(pair.first=="equipmentId")equipmentId=pair.second;
            else if(pair.first=="afterTargetId")afterTargetId=pair.second;
            else if(pair.first=="expectedRowVersion")valid=valid&&number(QJsonValue(pair.second),&pageVersion);
            else if(pair.first=="limit"){bool ok=false;pageLimit=pair.second.toInt(&ok);valid=valid&&ok&&QString::number(pageLimit)==pair.second&&pageLimit>=1&&pageLimit<=100;}
            else valid=false;
        }
        valid=valid&&(revision.isEmpty()||isControlIdentifier(revision))&&(equipmentId.isEmpty()||isControlIdentifier(equipmentId))
            &&(afterTargetId.isEmpty()||(isControlIdentifier(afterTargetId)&&pageVersion>0));
    }
    else{valid=r.body.isEmpty()&&r.query.size()<=512;QSet<QString>keys;for(auto pair:QUrlQuery(r.query).queryItems(QUrl::FullyDecoded)){if(keys.contains(pair.first)||!isControlIdentifier(pair.second))valid=false;keys.insert(pair.first);
        if(mode==Mode::Published&&pair.first=="scenesOnly"){scenesOnly=true;valid=valid&&pair.second==u"1";continue;}
        if(mode==Mode::Commands&&pair.first=="includeFeedbackReview"){includeFeedbackReview=true;valid=valid&&pair.second==u"1";continue;}
        if(pair.first=="schemaVersion"){if(pair.second!=(mode==Mode::PatchOperation?"2":"1"))valid=false;}else if(pair.first=="projectId")project=pair.second;else if(mode==Mode::Published&&pair.first=="equipmentId")equipmentId=pair.second;else if(mode==Mode::Targets&&pair.first=="revisionId")revision=pair.second;else if((mode==Mode::Commands||mode==Mode::Investigation)&&pair.first=="commandId")commandId=pair.second;else if((mode==Mode::PatchOperation||mode==Mode::Operation||mode==Mode::ReleaseOperation)&&pair.first=="operationId")operationId=pair.second;else valid=false;}}
    if(includeFeedbackReview&&commandId.isEmpty())valid=false;
    if(scenesOnly&&!equipmentId.isEmpty())valid=false;
    valid=valid&&isControlIdentifier(project)&&(mode!=Mode::Targets||isControlIdentifier(revision))&&(mode!=Mode::PatchOperation&&mode!=Mode::Operation&&mode!=Mode::ReleaseOperation||isControlIdentifier(operationId))&&(mode!=Mode::Investigation||isControlIdentifier(commandId));
    if(!valid){wipe(cookieValue.value);return ready(publicError(context,400,"CONTROL_INVALID_REQUEST",QStringLiteral("控制请求字段无效")));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    {QMutexLocker l(&m_mutex);if(m_stopping||m_inFlight>=MaximumInFlight){++m_rejected;wipe(cookieValue.value);return ready(unavailableResponse(context,!m_stopping));}++m_inFlight;}
    QString token=QString::fromLatin1(cookieValue.value);wipe(cookieValue.value);
    m_pool.start([this,promise,context,mode,body,project,revision,commandId,operationId,equipmentId,afterTargetId,pageVersion,pageLimit,includeFeedbackReview,scenesOnly,token=std::move(token)]()mutable{
        struct End{ControlHttpApi*self;QString&t;~End(){wipe(t);QMutexLocker l(&self->m_mutex);--self->m_inFlight;}}guard{this,token};
        auto execute=[&]()->transport::HttpResponse {
            QDeadlineTimer deadline(15000);
            auto auth=m_auth.submit(identity::CurrentSessionRequest{token,{},false});if(!auth.accepted())return unavailableResponse(context,true);
            while(!auth.result.isFinished()&&!deadline.hasExpired())QThread::msleep(2);
            if(!auth.result.isFinished())return unavailableResponse(context,false);auto session=auth.result.result();
            if(!session.succeeded())return publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));
            const ControlActor actor{session.success->user.userId,session.success->session.sessionId,session.success->user.authzVersion};
            auto backend=m_backend?m_backend():nullptr;if(!backend)return unavailableResponse(context,false);
            auto authorize=[&](const ControlActor&a,QStringView action,const ControlTarget&t,QStringView p,const QDateTime&now){
                if(deadline.hasExpired()||!backend->authorize(a,action,t,p,now))return false;
                for(const auto &condition:t.permissives){auto source=t;source.pointId=condition.pointId;source.targetBindingId=condition.bindingId;source.permissives.clear();
                    if(!backend->authorize(a,u"point.read",source,p,now))return false;}
                if(t.feedback){auto source=t;source.pointId=t.feedback->pointId;source.targetBindingId=t.feedback->bindingId;source.permissives.clear();source.feedback.reset();
                    if(!backend->authorize(a,u"point.read",source,p,now))return false;}
                return true;
            };
            auto denied=[&](){return publicError(context,403,"CONTROL_ACCESS_DENIED",QStringLiteral("无权访问该工程操作目标或命令"));};
            const bool v2=mode==Mode::TargetPage||mode==Mode::PatchTargets||mode==Mode::PatchOperation;
            if(v2&&!backend->beginAuthorizationSnapshot(actor,project,QDateTime::currentDateTimeUtc()))return denied();
            ControlTarget empty;const bool engineering=mode==Mode::PatchTargets||mode==Mode::PatchOperation||mode==Mode::Targets||mode==Mode::Save||mode==Mode::Operation||(mode==Mode::TargetPage&&!revision.isEmpty());
            if(engineering&&!authorize(actor,QStringLiteral("control.edit"),empty,project,QDateTime::currentDateTimeUtc()))return denied();
            auto &repo=backend->repository();QJsonObject nodeResult;
            if(mode==Mode::TargetPage){
                const auto permission=engineering?QStringLiteral("control.edit"):QStringLiteral("control.read");
                const auto visible=[&](const ControlTarget &t){return authorize(actor,permission,t,project,QDateTime::currentDateTimeUtc());};
                auto page=repo.targetPage(project,revision,equipmentId,afterTargetId,pageVersion,pageLimit,visible);
                if(!page)return storage(context,page.error());
                if(deadline.hasExpired())return unavailableResponse(context,false);
                if(page.value().projectId!=project||(!revision.isEmpty()&&page.value().revisionId!=revision)||page.value().targets.size()>pageLimit)return unavailableResponse(context,false);
                if(!backend->beginAuthorizationSnapshot(actor,project,QDateTime::currentDateTimeUtc()))return denied();
                QJsonArray targets;
                for(const auto &t:page.value().targets){if(!visible(t))return denied();targets.append(controlTargetToJson(t));}
                if(targets.isEmpty()&&!authorize(actor,permission,empty,project,QDateTime::currentDateTimeUtc()))return denied();
                return transport::HttpResponse::json({{"schemaVersion",2},{"projectId",project},{"revisionId",page.value().revisionId},
                    {"rowVersion",QString::number(page.value().rowVersion)},{"revisionRowVersion",QString::number(page.value().revisionRowVersion)},
                    {"targets",targets},{"nextAfter",page.value().nextAfter},{"capabilities",QJsonObject{{"deviceOperations",false}}}});
            }
            if(mode==Mode::PatchTargets||mode==Mode::PatchOperation){
                const auto allowed=[&]{return backend->beginAuthorizationSnapshot(actor,project,QDateTime::currentDateTimeUtc())
                    &&authorize(actor,u"control.edit",empty,project,QDateTime::currentDateTimeUtc());};
                const auto allowedTarget=[&](const ControlTarget &t){return authorize(actor,u"control.edit",t,project,QDateTime::currentDateTimeUtc());};
                if(mode==Mode::PatchOperation){
                    auto found=repo.findPatchOperation(project,operationId,actor.actorId);
                    if(!found)return storage(context,found.error());
                    if(!found.value())return publicError(context,404,"CONTROL_OPERATION_NOT_FOUND",QStringLiteral("原操作尚无已提交证据"));
                    if(!allowed())return denied();
                    return transport::HttpResponse::json(controlConfigurationReceiptToJson(*found.value()));
                }
                ControlConfigurationPatch patch;
                if(!decodeControlConfigurationPatch(body,&patch))return publicError(context,400,"CONTROL_PATCH_INVALID",QStringLiteral("设备动作局部草稿无效"));
                patch.auditContext.requestId=context.requestId;patch.auditContext.sessionId=actor.sessionId;patch.auditContext.authzVersion=actor.authzVersion;
                auto saved=repo.patchDraft(patch,actor.actorId,allowed,allowedTarget);
                if(!saved)return storage(context,saved.error());
                return transport::HttpResponse::json(controlConfigurationReceiptToJson(saved.value()));
            }
            if(mode==Mode::Investigation||mode==Mode::ReleaseRequest||mode==Mode::ReleaseApprove||mode==Mode::ReleaseOperation){
                const auto recoveryMode=mode==Mode::Investigation?"investigation":mode==Mode::ReleaseRequest?"request":mode==Mode::ReleaseApprove?"approve":"operation";
                const auto id=mode==Mode::ReleaseRequest?body["commandId"].toString():commandId;
                const auto op=mode==Mode::ReleaseRequest||mode==Mode::ReleaseApprove?body["operationId"].toString():operationId;
                return controlRecoveryHttp(context,recoveryMode,body,project,id,op,actor,*backend,m_recovery,m_releaseEnabled,authorize);
            }
            ControlService service(repo,authorize,m_runtime,[&](const ControlCommand&c){if(!authorize(c.actor,QStringLiteral("control.request"),c.target,c.projectId,QDateTime::currentDateTimeUtc()) || (c.target.approvalRequired&&!authorize(c.approver,QStringLiteral("control.approve"),c.target,c.projectId,QDateTime::currentDateTimeUtc()))) {nodeResult={{"notSent",true}};return ControlDispatchOutcome::NotSent;} auto finalAuthorize=[&]{
                    return service.dispatchAuthorizationBlockReason(c,QDateTime::currentDateTimeUtc()).isEmpty();
                };nodeResult=m_dispatch?m_dispatch(c,finalAuthorize):QJsonObject{};
                if(nodeResult.value("notSent").toBool())return ControlDispatchOutcome::NotSent;
                return nodeResult.isEmpty()||nodeResult.value("state")==QJsonValue("result_unknown")?ControlDispatchOutcome::ResultUnknown:ControlDispatchOutcome::Sent;},m_enabled,{},m_typedProtocolEnabled?ProtocolExecutionPolicy::HumanDiscreteScenesAndFloatSetpoint:
                    m_protocolEnabled?ProtocolExecutionPolicy::HumanDiscreteAndScenes:ProtocolExecutionPolicy::Disabled,m_managedDirectEnabled);
            if(mode==Mode::Targets||mode==Mode::Published||mode==Mode::Operation){
                auto result=mode==Mode::Targets?repo.findTargets(project,revision):mode==Mode::Operation?repo.findTargetOperation(project,operationId,actor.actorId):repo.findPublishedTargets(project);
                if(!result)return storage(context,result.error());if(!result.value()) {
                    if(mode==Mode::Operation)return publicError(context,404,"CONTROL_OPERATION_NOT_FOUND",QStringLiteral("原操作尚无已提交证据"));
                    ControlTargetSet set;set.projectId=project;set.revisionId=revision;
                    if(mode==Mode::Published)return publicError(context,404,"CONTROL_TARGETS_NOT_FOUND",QStringLiteral("尚无已发布操作目标"));
                    // Repository exposes draft revision version even for an empty set.
                    return transport::HttpResponse::json({{"schemaVersion",4},{"capabilities",QJsonObject{{"protocolScenes",m_protocolEnabled},{"automaticProtocolScenes",m_automaticProtocolEnabled},{"investigation",bool(m_recovery)},{"release",m_releaseEnabled}}},{"enabled",m_enabled},{"simulationOnly",!m_protocolEnabled},{"targetSet",controlTargetSetToJson(set)}});
                }
                auto set=*result.value();
                if(set.schemaVersion!=1&&(set.schemaVersion!=2||mode!=Mode::Published))
                    return publicError(context,422,"CONTROL_V2_REQUIRED",QStringLiteral("此配置需要设备操作 v2 接口"));
                QJsonArray states;
                QJsonObject capabilities{{"protocolScenes",m_protocolEnabled},{"automaticProtocolScenes",m_automaticProtocolEnabled},
                    {"investigation",bool(m_recovery)},{"release",m_releaseEnabled}};
                if(mode==Mode::Published){
                    QVector<ControlTarget>allowed;
                    bool advanced=set.schemaVersion==2,typedReady=false,directReady=false;
                    if(set.projectId!=project)return unavailableResponse(context,false);
                    if(!backend->beginAuthorizationSnapshot(actor,project,QDateTime::currentDateTimeUtc()))return denied();
                    QSet<QString> sceneTargets;
                    if(scenesOnly) for(const auto &scene:set.scenes)
                        for(const auto &step:scene.steps)sceneTargets.insert(step.targetId);
                    for(const auto&t:set.targets){
                        if(scenesOnly&&!sceneTargets.contains(t.targetId))continue;
                        if(deadline.hasExpired())return unavailableResponse(context,false);
                        if((!equipmentId.isEmpty()&&t.equipmentId!=equipmentId)
                            ||!authorize(actor,u"control.read",t,project,QDateTime::currentDateTimeUtc()))continue;
                        allowed.append(t);
                        advanced=advanced||(t.protocolControl&&!t.protocolControl->selectBeforeExecute);
                    }
                    // Existing legacy lists keep their shape. Advanced probes
                    // inspect a bounded number of live targets; never truncate.
                    constexpr qsizetype MaximumAdvancedPublishedTargets=32;
                    if(advanced&&allowed.size()>MaximumAdvancedPublishedTargets)
                        return publicError(context,422,"CONTROL_PUBLISHED_RUNTIME_PAGE_REQUIRED",
                            QStringLiteral("可见设备操作目标超过单次运行核对上限"));
                    for(const auto&t:allowed){
                        if(deadline.hasExpired())return unavailableResponse(context,false);
                        const auto current=m_runtime?m_runtime(project,t):std::nullopt;
                        auto blocked=service.requestBlockReason(t,project,actor,QDateTime::currentDateTimeUtc());
                        // Don't combine a successful policy probe with stale or
                        // mismatched observation metadata from a different cut.
                        if(blocked.isEmpty()&&(!current||!current->current||!current->goodQuality||!current->nodeOnline
                            ||!current->sessionEpoch||current->configRevision!=t.configRevision||current->sourceGeneration!=t.sourceGeneration))
                            blocked="CONTROL_STATE_UNAVAILABLE";
                        const bool typed=t.operation&&t.action==ControlAction::Setpoint&&t.protocolControl
                            &&t.protocolControl->encoding&&t.protocolControl->encoding->typeId==50;
                        const bool direct=t.protocolControl&&!t.protocolControl->selectBeforeExecute;
                        if(blocked.isEmpty()&&typed&&(!m_typedProtocolEnabled||!current->supportsManagedFloatSetpoint))
                            blocked="CONTROL_PROTOCOL_UNSUPPORTED";
                        if(blocked.isEmpty()&&direct&&(!m_managedDirectEnabled||!current->supportsManagedDirect))
                            blocked="CONTROL_PROTOCOL_UNSUPPORTED";
                        QJsonArray actions;
                        for(const auto &permission:{QStringLiteral("control.read"),QStringLiteral("control.request"),
                            QStringLiteral("control.approve"),QStringLiteral("control.cancel"),QStringLiteral("control.release"),
                            QStringLiteral("control.release.approve")})
                            if(authorize(actor,permission,t,project,QDateTime::currentDateTimeUtc()))actions.append(permission);
                        if(blocked.isEmpty()&&!actions.contains(QJsonValue("control.request")))blocked="CONTROL_FORBIDDEN";
                        // Capability reflects a visible target on a current
                        // compatible node, independent of the viewer's request
                        // privilege. Only per-target current/actions authorize
                        // showing request controls; approval-only users retain
                        // their command action without gaining request access.
                        const bool live=t.enabled&&current&&current->current&&current->goodQuality&&current->nodeOnline
                            &&current->sessionEpoch&&current->configRevision==t.configRevision
                            &&current->sourceGeneration==t.sourceGeneration&&current->supportsProtocol&&current->supportsProtocolFeedback;
                        ControlCommand shape;shape.projectId=project;shape.target=t;shape.actor=actor;
                        const bool typedAvailable=typed&&live&&m_typedProtocolEnabled&&current->supportsManagedFloatSetpoint;
                        const bool directAvailable=direct&&live&&m_managedDirectEnabled&&current->supportsManagedDirect
                            &&isManagedHumanDirect(shape)&&(!typed||typedAvailable);
                        typedReady=typedReady||(typedAvailable&&(isManagedHumanFloatSetpoint(shape)||directAvailable));
                        directReady=directReady||directAvailable;
                        states.append(QJsonObject{{"targetId",t.targetId},{"availableActions",actions},{"current",blocked.isEmpty()},
                            {"configRevision",current?current->configRevision:QString{}},{"sourceGeneration",current?current->sourceGeneration:QString{}},
                            {"executionGeneration",current?QString::number(current->sessionEpoch):QStringLiteral("0")},{"reasonCode",blocked}});
                    }
                    set.targets=allowed;
                    set.scenes.erase(std::remove_if(set.scenes.begin(),set.scenes.end(),[&](const auto &scene){
                        for(const auto &step:scene.steps)if(std::none_of(allowed.cbegin(),allowed.cend(),[&](const auto &t){return t.targetId==step.targetId;}))return true;
                        if(scene.trigger){ControlTarget source;source.pointId=scene.trigger->pointId;source.nodeId=scene.trigger->nodeId;if(!authorize(actor,u"point.read",source,project,QDateTime::currentDateTimeUtc()))return true;}
                        return false;
                    }),set.scenes.end());
                    if(deadline.hasExpired())return unavailableResponse(context,false);
                    if(advanced){
                        if(!backend->beginAuthorizationSnapshot(actor,project,QDateTime::currentDateTimeUtc()))return denied();
                        for(const auto &t:allowed){
                            if(!authorize(actor,u"control.read",t,project,QDateTime::currentDateTimeUtc()))return denied();
                            const auto row=std::find_if(states.constBegin(),states.constEnd(),[&](const auto &v){return v.toObject()["targetId"]==t.targetId;});
                            if(row!=states.constEnd()&&(*row).toObject()["current"].toBool()
                                &&!authorize(actor,u"control.request",t,project,QDateTime::currentDateTimeUtc()))return denied();
                        }
                        capabilities["typedProtocol"]=typedReady;
                        capabilities["managedDirect"]=directReady;
                    }
                    if(!authorize(actor,u"control.read",empty,project,QDateTime::currentDateTimeUtc())&&allowed.isEmpty())return denied();
                }else if(!authorize(actor,u"control.edit",empty,project,QDateTime::currentDateTimeUtc()))return denied();
                return transport::HttpResponse::json({{"schemaVersion",4},{"capabilities",capabilities},{"enabled",m_enabled},
                    {"simulationOnly",!m_protocolEnabled},{"targetSet",controlTargetSetToJson(set)},{"runtime",states}});
            }
            if(mode==Mode::Save){
                const QSet<QString>keys{"schemaVersion","projectId","revisionId","expectedRowVersion","expectedRevisionRowVersion","operationId","targetSet"};quint64 setVersion=0,revisionVersion=0;ControlTargetSet set;
                if(!exact(body,keys)||body.value("schemaVersion")!=QJsonValue(1)||!number(body.value("expectedRowVersion"),&setVersion)||!number(body.value("expectedRevisionRowVersion"),&revisionVersion)||!revisionVersion
                    ||!isControlIdentifier(body.value("operationId").toString())||!decodeControlTargetSet(QJsonDocument(body.value("targetSet").toObject()).toJson(QJsonDocument::Compact),&set)
                    ||set.schemaVersion!=1||set.projectId!=project||set.revisionId!=body.value("revisionId").toString())return publicError(context,400,"CONTROL_INVALID_TARGETS",QStringLiteral("操作目标草稿无效"));
                set.rowVersion=setVersion+1;set.revisionRowVersion=revisionVersion;set.auditContext.requestId=context.requestId;set.auditContext.sessionId=actor.sessionId;set.auditContext.authzVersion=actor.authzVersion;
                auto saved=repo.saveDraft(set,setVersion,revisionVersion,body.value("operationId").toString(),actor.actorId,[&]{return authorize(actor,QStringLiteral("control.edit"),empty,project,QDateTime::currentDateTimeUtc());});
                if(!saved)return storage(context,saved.error());return transport::HttpResponse::json({{"schemaVersion",4},{"capabilities",QJsonObject{{"protocolScenes",m_protocolEnabled},{"automaticProtocolScenes",m_automaticProtocolEnabled},{"investigation",bool(m_recovery)},{"release",m_releaseEnabled}}},{"enabled",m_enabled},{"simulationOnly",!m_protocolEnabled},{"targetSet",controlTargetSetToJson(saved.value())}});
            }
            if(mode==Mode::Commands){
                QVector<ControlCommand> rows;if(commandId.isEmpty()){auto found=repo.listCommands(project,50);if(!found)return storage(context,found.error());rows=found.value();}
                else{auto found=repo.findCommand(project,commandId);if(!found)return storage(context,found.error());if(!found.value())return publicError(context,404,"CONTROL_COMMAND_NOT_FOUND",QStringLiteral("命令尚无已提交证据"));rows.append(*found.value());}
                QJsonArray commands;
                for(auto &c:rows){
                    if(!authorize(actor,u"control.read",c.target,project,QDateTime::currentDateTimeUtc())){
                        if(includeFeedbackReview)return denied();
                        continue;
                    }
                    if(!includeFeedbackReview&&c.deadlineUtc<=QDateTime::currentDateTimeUtc()&&(c.status==ControlStatus::AwaitingApproval||c.status==ControlStatus::Ready)){
                        auto expired=service.expire(project,c.commandId,QDateTime::currentDateTimeUtc());
                        if(!expired.succeeded())return domain(context,expired);
                        c=*expired.command;
                    }
                    auto v=view(c);
                    QJsonArray actions;
                    for(const auto &permission:{QStringLiteral("control.read"),QStringLiteral("control.request"),QStringLiteral("control.approve"),QStringLiteral("control.cancel"),QStringLiteral("control.release"),QStringLiteral("control.release.approve")})
                        if(authorize(actor,permission,c.target,project,QDateTime::currentDateTimeUtc()))actions.append(permission);
                    v["availableActions"]=actions;
                    if(includeFeedbackReview){
                        auto review=feedbackReview(c,actor,*backend);
                        if(!review)return storage(context,review.error());
                        if(!authorize(actor,u"control.read",c.target,project,QDateTime::currentDateTimeUtc()))return denied();
                        if(!review.value().isEmpty())v["feedbackReview"]=review.value();
                    }
                    commands.append(v);
                }
                if(commands.isEmpty()&&!authorize(actor,QStringLiteral("control.read"),empty,project,QDateTime::currentDateTimeUtc()))return denied();
                return transport::HttpResponse::json({{"schemaVersion",1},{"commands",commands}});
            }
            ControlResult result;
            if(mode==Mode::SceneStep){
                const QSet<QString> keys{"schemaVersion","projectId","sceneId","runId","stepIndex","configRevision","deadline"};
                const auto step=body["stepIndex"];
                if(!exact(body,keys)||body["schemaVersion"]!=QJsonValue(1)||!step.isDouble()||step.toDouble()!=step.toInt(-1)||step.toInt(-1)<0||step.toInt()>7)
                    return publicError(context,400,"CONTROL_SCENE_INVALID",QStringLiteral("场景步骤请求无效"));
                result=service.requestSceneStep(project,body["configRevision"].toString(),body["sceneId"].toString(),body["runId"].toString(),step.toInt(),QDateTime::fromString(body["deadline"].toString(),Qt::ISODateWithMs),actor,QDateTime::currentDateTimeUtc());
            }else if(mode==Mode::Request){
                QSet<QString>keys{"schemaVersion","projectId","commandId","idempotencyKey","targetId","parameter","configRevision","sourceGeneration","deadline"};ControlRequest q;
                if(body.contains("engineeringUnit")){
                    const auto unit=body.value("engineeringUnit");
                    if(!m_typedProtocolEnabled||!unit.isString()||unit.toString().trimmed().isEmpty()||unit.toString().size()>32)
                        return publicError(context,400,"CONTROL_SETPOINT_UNIT_INVALID",QStringLiteral("遥调单位无效"));
                    q.expectedEngineeringUnit=unit.toString();keys.insert("engineeringUnit");
                }
                auto p=body.value("parameter").toObject();q.projectId=project;q.commandId=body.value("commandId").toString();q.idempotencyKey=body.value("idempotencyKey").toString();q.targetId=body.value("targetId").toString();q.configRevision=body.value("configRevision").toString();q.sourceGeneration=body.value("sourceGeneration").toString();q.deadlineUtc=QDateTime::fromString(body.value("deadline").toString(),Qt::ISODateWithMs);
                if(!exact(body,keys)||body.value("schemaVersion")!=QJsonValue(1)||!exact(p,{"type","value"})||!p.value("value").isString()||!parseControlParameterType(p.value("type").toString(),&q.parameter.type))return publicError(context,400,"CONTROL_INVALID_REQUEST",QStringLiteral("控制命令字段无效"));q.parameter.value=p.value("value").toString();result=service.request(q,actor,QDateTime::currentDateTimeUtc());
            }else{
                quint64 version=0;if(!exact(body,{"schemaVersion","projectId","commandId","expectedRowVersion"})||body.value("schemaVersion")!=QJsonValue(1)||!number(body.value("expectedRowVersion"),&version)||!version)return publicError(context,400,"CONTROL_INVALID_REQUEST",QStringLiteral("审批或取消版本无效"));
                result=mode==Mode::Approve?service.approve(project,body.value("commandId").toString(),version,actor,QDateTime::currentDateTimeUtc()):service.cancel(project,body.value("commandId").toString(),version,actor,QDateTime::currentDateTimeUtc());
            }
            if(result.succeeded()&&result.command->status==ControlStatus::Ready&&mode!=Mode::Cancel){
                const auto id=result.command->commandId;result=service.dispatch(project,id,result.command->rowVersion,QDateTime::currentDateTimeUtc());
                if(result.succeeded()&&result.command->status==ControlStatus::Sent&&!nodeResult.isEmpty()){
                    ControlStatus state;auto name=nodeResult.value("state").toString();if(!parseControlStatus(name,&state))state=ControlStatus::ResultUnknown;
                    result=service.receipt(project,id,result.command->executionGeneration,state,nodeResult.value("reasonCode").toString(),QDateTime::currentDateTimeUtc());
                }
            }
            if(!result.succeeded()&&!result.command){
                auto audited=backend->recordRejected(actor,project,body.value("targetId").toString(),body.value("commandId").toString(),
                    (mode==Mode::Request||mode==Mode::SceneStep)?QStringLiteral("control.request"):mode==Mode::Approve?QStringLiteral("control.approve"):QStringLiteral("control.cancel"),result.reasonCode,context.requestId);
                if(!audited)return storage(context,audited.error());
            }
            QJsonArray actions;if(result.command)for(const auto &permission:{QStringLiteral("control.read"),QStringLiteral("control.request"),QStringLiteral("control.approve"),QStringLiteral("control.cancel"),QStringLiteral("control.release"),QStringLiteral("control.release.approve")})if(authorize(actor,permission,result.command->target,project,QDateTime::currentDateTimeUtc()))actions.append(permission);return domain(context,result,actions);
        };
        auto response=execute();disableCaching(&response);promise->addResult(std::move(response));promise->finish();
    });return future;
}
}
