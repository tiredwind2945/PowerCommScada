#include "powercommscada/app/LocalForwardControlHttpApi.h"
#include <powercomm/controlwire/ForwardControlCapacity.h>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>

namespace powercommscada::app {
namespace {
namespace S=session_http;
using Action=LocalForwardControlConfig::Action;
using transport::HttpResponse;
using transport::HttpRequest;
constexpr qsizetype MaximumRequest=132*1024;
QStringView permission(Action action){
    switch(action){
    case Action::TargetRead:case Action::Read:return u"forward.control.routes.read";
    case Action::Publish:case Action::RetryApply:return u"forward.control.routes.publish";
    case Action::Backup:return u"forward.control.routes.export";
    case Action::JournalBackup:return u"forward.control.journal.export";
    case Action::JournalPreview:case Action::JournalRecover:return u"forward.control.journal.recover";
    default:return u"forward.control.routes.edit";
    }
}
bool authorized(const identity::CurrentSessionResult &result,QStringView action){
    if(!result.succeeded()||!result.success->user.enabled||!result.evaluatedAtUtc.isValid())return false;
    const auto age=result.evaluatedAtUtc.msecsTo(QDateTime::currentDateTimeUtc());
    if(age<0||age>2000)return false;
    const identity::ResourceContext scope{"local-project",{{identity::ScopeType::Project,"local-project"}}};
    const auto &s=*result.success;
    const identity::AuthorizationEvaluator evaluator;
    for(const auto &binding:s.authorization.bindings){
        const QVector<identity::RoleBinding> same{binding};
        if(evaluator.allows(s.user.userId,same,u"forward.control.routes.read",scope,result.evaluatedAtUtc)
            &&evaluator.allows(s.user.userId,same,action,scope,result.evaluatedAtUtc))return true;
    }
    return false;
}
bool targetAction(Action action){
    return action==Action::TargetRead||action==Action::TargetSave||action==Action::TargetRemove||action==Action::TargetBatch;
}
bool targetAuthorized(const identity::CurrentSessionResult &session,Action action){
    if(!authorized(session,permission(action)))return false;
    return !targetAction(action)||action==Action::TargetRead||authorized(session,u"point.edit");
}
bool validInput(const QJsonObject &o,Action action){
    static const QRegularExpression recoveryHash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    if(targetAction(action)&&action!=Action::TargetRead){
        const auto digest=o["expectedCatalogSha256"].toString();
        const bool core=o.size()==4&&o["schemaVersion"]==1&&recoveryHash.match(o["acquisitionSha256"].toString()).hasMatch()
            &&o["expectedCatalogSha256"].isString()&&(digest.isEmpty()||recoveryHash.match(digest).hasMatch());
        if(!core)return false;
        if(action==Action::TargetBatch){
            const auto ops=o["operations"].toArray();
            if(ops.isEmpty()||ops.size()>PowerComm::ControlWire::MaximumForwardControlEditOperations)return false;
            for(const auto &value:ops){
                const auto op=value.toObject();
                if(op.size()!=2||!((op["action"]=="save"&&op["target"].isObject())
                    ||(op["action"]=="remove"&&op["targetId"].isString())
                    ||(op["action"]=="channelMode"&&op["channelMode"].isObject())))return false;
            }
            return true;
        }
        return action==Action::TargetSave?o["target"].isObject():o["targetId"].isString();
    }
    if(action==Action::JournalPreview||action==Action::JournalRecover){
        const bool merge=action==Action::JournalRecover;
        return o.size()==(merge?4:2)&&o["schemaVersion"]==1&&o["archive"].isObject()
            &&(!merge||(o["confirmation"]==QStringLiteral("仅恢复历史")
                &&recoveryHash.match(o["expectedSha256"].toString()).hasMatch()));
    }
    if(action==Action::RetryApply){
        const auto text=o["expectedGeneration"].toString();
        bool ok=false;const auto generation=text.toLongLong(&ok);
        return o.size()==2&&o["schemaVersion"]==1&&ok&&generation>0&&QString::number(generation)==text;
    }
    const bool stage=action==Action::Stage,import=action==Action::Import;
    const bool modes=stage&&o.contains("channelModes");
    const bool policy=action==Action::Publish&&o.contains("activationPolicy");
    if(o.size()!=(stage||import||policy?4:3)+(modes?1:0)||(modes&&!o["channelModes"].isObject())||(policy&&o["activationPolicy"]!="local104OnActivation")
        ||o["schemaVersion"]!=1||!o["expectedGeneration"].isString()
        ||!o["draftSha256"].isString()||(stage&&!o["routes"].isArray())||(import&&!o["package"].isObject()))return false;
    bool ok=false;const auto text=o["expectedGeneration"].toString();const auto generation=text.toLongLong(&ok);
    const auto digest=o["draftSha256"].toString();
    static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return ok&&generation>=0&&QString::number(generation)==text
        &&((digest.isEmpty()&&action!=Action::Publish)||hash.match(digest).hasMatch());
}
HttpResponse response(const HttpRequest &request,int code,QString error){
    return S::publicError(request,code,std::move(error),QStringLiteral("控制路由操作未完成"));
}
struct SessionToken{
    QString value;
    ~SessionToken(){S::wipe(value);}
};
}
LocalForwardControlHttpApi::LocalForwardControlHttpApi(identity::BoundedAuthenticationWorker &auth,
    LocalForwardWorker &worker,AuthenticationHttpPolicy policy,std::shared_ptr<std::mutex> fence)
    :m_auth(auth),m_worker(worker),m_policy(std::move(policy)),m_commitFence(std::move(fence)) {}

QFuture<HttpResponse> LocalForwardControlHttpApi::handle(const HttpRequest &request,Action action){
    const auto context=S::responseContext(request);
    const bool journal=action==Action::JournalBackup||action==Action::JournalPreview||action==Action::JournalRecover;
    const bool write=action!=Action::Read&&action!=Action::TargetRead&&action!=Action::Backup&&action!=Action::JournalBackup;
    if(request.method!=(write?"POST":"GET"))return S::ready(response(context,405,"METHOD_INVALID"));
    if(!request.query.isEmpty())return S::ready(response(context,400,"REQUEST_INVALID"));
    S::CookieResult cookie;
    QJsonObject input;
    const auto routePayload=action==Action::Stage||action==Action::Import;
    const auto requestLimit=journal?qsizetype(34*1024*1024):routePayload
        ?PowerComm::ControlWire::MaximumForwardControlRouteBytes+4096:MaximumRequest;
    if(write){
        if(QUrl(request.headers.value("origin")).scheme()!="https")
            return S::ready(response(context,403,"CONTROL_ROUTE_HTTPS_REQUIRED"));
        if(const auto invalid=S::readMutationSession(request,m_policy,cookie))return S::ready(*invalid);
        if(!S::contentTypeIsJson(request)||request.body.size()>requestLimit
            ||!validInput(input=QJsonDocument::fromJson(request.body).object(),action)){
            S::wipe(cookie.value);return S::ready(response(context,400,"REQUEST_INVALID"));
        }
    }else{
        cookie=S::cookie(request,S::kSessionCookieName);
        if(!request.body.isEmpty()){S::wipe(cookie.value);return S::ready(response(context,400,"REQUEST_INVALID"));}
        if(cookie.state!=S::CookieState::Found||!S::canonicalToken(cookie.value)){
            S::wipe(cookie.value);return S::ready(response(context,401,"AUTH_SESSION_INVALID"));
        }
    }
    const auto token=std::make_shared<SessionToken>();token->value=QString::fromLatin1(cookie.value);S::wipe(cookie.value);
    auto submitted=m_auth.submit(identity::CurrentSessionRequest{token->value,{},false});
    if(!submitted.accepted())return S::ready(S::unavailableResponse(context,false));
    return submitted.result.then(this,[this,context,action,write,input=std::move(input),token](const identity::CurrentSessionResult &first)
        ->QFuture<HttpResponse>{
        if(!first.succeeded())return S::ready(response(context,first.outcome==identity::CurrentSessionOutcome::InvalidSession?401:503,"AUTH_SESSION_INVALID"));
        if(!targetAuthorized(first,action))return S::ready(response(context,403,"CONTROL_ROUTES_FORBIDDEN"));
        LocalForwardWorker::ControlCommitLease lease;
        const auto actor=first.success->user.userId;
        if(write){
            // The worker holds this lock through SQLite commit. Local session
            // revocation uses the same fence and cannot interleave a commit.
            lease=[auth=&m_auth,token,actor,action,fence=m_commitFence]() -> std::shared_ptr<void>{
                if(!fence)return {};
                auto lock=std::make_shared<std::unique_lock<std::mutex>>(*fence,std::try_to_lock);
                if(!lock->owns_lock())return {};
                auto pending=auth->submit(identity::CurrentSessionRequest{token->value,{},false});
                if(!pending.accepted())return {};
                pending.result.waitForFinished();
                if(pending.result.resultCount()!=1)return {};
                const auto &current=pending.result.result();
                if(!targetAuthorized(current,action)||current.success->user.userId!=actor)return {};
                return lock;
            };
        }
        const bool secure=m_policy.allowedOrigins.size()==1&&QUrl(*m_policy.allowedOrigins.cbegin()).scheme()=="https";
        return m_worker.controlRoutes(action,input,actor,std::move(lease)).then(this,[this,context,action,token,secure](const LocalForwardWorker::Reply &reply)
            ->QFuture<HttpResponse>{
            auto checked=m_auth.submit(identity::CurrentSessionRequest{token->value,{},false});
            if(!checked.accepted())return S::ready(S::unavailableResponse(context,false));
            return checked.result.then(this,[context,action,reply,secure](const identity::CurrentSessionResult &current){
                if(!current.succeeded())return response(context,current.outcome==identity::CurrentSessionOutcome::InvalidSession?401:503,"AUTH_SESSION_INVALID");
                if(!targetAuthorized(current,action))return response(context,403,"CONTROL_ROUTES_FORBIDDEN");
                if(reply.controlHttpStatus!=200)return response(context,reply.controlHttpStatus,reply.code);
                auto body=reply.catalog;
                if(targetAction(action)){
                    body["editable"]=secure&&body["available"].toBool()&&targetAuthorized(current,Action::TargetSave);
                }else if(action!=Action::Backup&&action!=Action::JournalBackup
                    &&action!=Action::JournalPreview&&action!=Action::JournalRecover){
                    const bool enabled=body["available"].toBool();
                    body["permissions"]=QJsonObject{{"edit",enabled&&secure&&authorized(current,u"forward.control.routes.edit")},
                        {"publish",enabled&&secure&&authorized(current,u"forward.control.routes.publish")},
                        {"rollback",enabled&&secure&&authorized(current,u"forward.control.routes.edit")},
                        {"export",enabled&&authorized(current,u"forward.control.routes.export")},
                        {"import",enabled&&secure&&authorized(current,u"forward.control.routes.edit")},
                        {"journalExport",enabled&&authorized(current,u"forward.control.journal.export")},
                        {"journalRecover",enabled&&secure&&authorized(current,u"forward.control.journal.recover")}};
                }
                auto out=HttpResponse::json(body);S::disableCaching(&out);return out;
            });
        }).unwrap();
    }).unwrap();
}
}
