#include "powercommscada/app/BusinessSelectionHttpApi.h"
#include "powercommscada/app/DeploymentBusinessGrant.h"
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QPromise>
#include <QRunnable>
#include <QThread>
#include <QRegularExpression>
#include <QUuid>

namespace powercommscada::app {
using namespace session_http;
namespace {
using Store = DeploymentBusinessStore;
QJsonObject setting(const Store::Result &s) {
    return {{"schemaVersion","1"},{"state",s.version ? "fixed":"unconfigured"},
        {"business",s.version ? QJsonValue(s.business):QJsonValue(QJsonValue::Null)},
        {"writable",s.version==0},{"version",QString::number(s.version)}};
}
bool id(const QString &s) { return QRegularExpression("^[A-Za-z0-9][A-Za-z0-9._:-]{0,127}$").match(s).hasMatch(); }
}
BusinessSelectionHttpApi::BusinessSelectionHttpApi(identity::BoundedAuthenticationWorker &auth,AuthenticationHttpPolicy policy,
    QString directory,QString instanceId,std::shared_ptr<std::mutex> gate,
    QString runtimeBusiness,std::function<void(const QString &)> activationRequested)
    :m_auth(auth),m_policy(std::move(policy)),m_store(std::move(directory),instanceId),m_instanceId(std::move(instanceId)),m_commitGate(std::move(gate)),
     m_runtimeBusiness(std::move(runtimeBusiness)),m_activationRequested(std::move(activationRequested)) {m_pool.setMaxThreadCount(1);}
BusinessSelectionHttpApi::~BusinessSelectionHttpApi(){stop();}
void BusinessSelectionHttpApi::stop(){m_stopping=true;m_pool.waitForDone();}
QString BusinessSelectionHttpApi::fixedBusiness()const{const auto s=m_store.read();return s.status==Store::Status::Ok ? (s.version ? s.business:QStringLiteral("unconfigured")):QStringLiteral("unavailable");}
QFuture<transport::HttpResponse> BusinessSelectionHttpApi::read(const transport::HttpRequest &r){return handle(r,0);}
QFuture<transport::HttpResponse> BusinessSelectionHttpApi::initialize(const transport::HttpRequest &r){return handle(r,1);}
QFuture<transport::HttpResponse> BusinessSelectionHttpApi::operation(const transport::HttpRequest &r){return handle(r,2);}
QFuture<transport::HttpResponse> BusinessSelectionHttpApi::handle(const transport::HttpRequest &r,int mode){
    const auto context=responseContext(r);
    const auto invalid=[&]{return ready(publicError(context,400,"WEB_BUSINESS_INVALID",QStringLiteral("业务选择参数无效")));};
    QString token,operationId,business;
    if(mode==1&&!originAllowed(r,m_policy))return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    if(mode){
        auto c=cookie(r,kSessionCookieName);
        if(c.state!=CookieState::Found||!canonicalToken(c.value)){wipe(c.value);return ready(publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("请先登录")));}
        if(mode==1){auto supplied=r.headers.value("x-csrf-token").toLatin1(),expected=csrfToken(c.value);const bool ok=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);
            if(!ok){wipe(c.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
        token=QString::fromLatin1(c.value);wipe(c.value);
    }
    if(mode==1){
        const auto j=QJsonDocument::fromJson(r.body).object();
        business=j.value("business").toString();operationId=j.value("operationId").toString();
        if(!r.query.isEmpty()||r.body.size()>1024||!contentTypeIsJson(r)||j.size()!=4||j.value("schemaVersion")!="1"||j.value("expectedVersion")!="0"
            ||!QSet<QString>{"forward","auxiliary","central"}.contains(business)||!id(operationId)){wipe(token);return invalid();}
    }else if(mode==2){
        if(!r.body.isEmpty()||!r.query.startsWith("operationId=")||!id(operationId=r.query.mid(12))){wipe(token);return invalid();}
    }else if(!r.query.isEmpty()||!r.body.isEmpty())return invalid();
    if(m_stopping){++m_rejected;wipe(token);return ready(unavailableResponse(context,false));}
    if(m_inFlight.fetch_add(1)>=4){++m_rejected;--m_inFlight;wipe(token);return ready(unavailableResponse(context,true));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    m_pool.start(QRunnable::create([this,promise,context,mode,operationId,business,token=std::move(token),deadline=QDeadlineTimer(10000)]()mutable{
        struct Done {BusinessSelectionHttpApi *self;QString &token;~Done(){wipe(token);--self->m_inFlight;}} done{this,token};
        const auto unavailable=[&]{return publicError(context,503,"WEB_BUSINESS_UNAVAILABLE",QStringLiteral("业务设置暂时无法核验，请重试；不会更改已选业务"));};
        const auto denied=[&]{return publicError(context,403,"WEB_BUSINESS_DENIED",QStringLiteral("当前账号没有本实例的首次业务设置授权"));};
        auto current=[&]{
            if(m_stopping||deadline.hasExpired())return identity::CurrentSessionResult{};
            auto s=m_auth.submit(identity::CurrentSessionRequest{token,{},false});if(!s.accepted())return identity::CurrentSessionResult{};
            while(!s.result.isFinished()&&!deadline.hasExpired()&&!m_stopping)QThread::msleep(2);
            return s.result.isFinished()?s.result.result():identity::CurrentSessionResult{};
        };
        auto execute=[&]()->transport::HttpResponse{
            if(m_stopping||deadline.hasExpired())return unavailable();
            auto session=mode ? current():identity::CurrentSessionResult{};
            const auto lease=m_auth.authorizationLeaseProof();const auto epoch=lease->stamp();
            auto grantFor=[&](const auto &s){return authorizeDeploymentBusinessGrant(m_store.grants(),m_instanceId,s,QDateTime::currentDateTimeUtc());};
            auto grant=mode ? grantFor(session):std::optional<QString>{};
            if(mode){
                if(session.outcome==identity::CurrentSessionOutcome::InvalidSession)return publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录已失效"));
                if(!session.succeeded()||!lease->usable(epoch))return unavailable();
                if(!grant)return denied();
            }
            Store::Result result;
            if(mode==0)result=m_store.read();
            else if(mode==2){
                result=m_store.lookup(operationId);
                if(result.status==Store::Status::NotFound)return publicError(context,404,"WEB_BUSINESS_OPERATION_NOT_FOUND",QStringLiteral("未找到该业务选择操作，可重新登录读取当前设置"));
                if(result.operation&&result.operation->actorId!=session.success->user.userId)return denied();
            }else{
                // Nonblocking barrier also guards logout, password and IAM changes.
                // Mutation workers must fail rather than wait on this lock, so identity
                // rechecks under the store's cross-process lock cannot deadlock.
                std::unique_lock<std::mutex> guard(*m_commitGate,std::try_to_lock);
                if(!guard.owns_lock())return unavailable();
                Store::Operation op;op.operationId=operationId;op.business=business;op.actorId=session.success->user.userId;
                op.grantId=*grant;op.sessionId=session.success->session.sessionId;op.authzVersion=QString::number(session.success->user.authzVersion);
                op.requestId=id(context.requestId)?context.requestId:QUuid::createUuid().toString(QUuid::WithoutBraces);op.timeUtc=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
                result=m_store.write(op,[&]{const auto fresh=current();const auto g=grantFor(fresh);return !deadline.hasExpired()&&!m_stopping&&lease->usable(epoch)&&fresh.succeeded()
                    &&fresh.success->user.userId==op.actorId&&fresh.success->session.sessionId==op.sessionId&&QString::number(fresh.success->user.authzVersion)==op.authzVersion&&g&&*g==op.grantId;});
            }
            if(result.status==Store::Status::Denied)return denied();
            if(result.status==Store::Status::Conflict||result.status==Store::Status::DuplicateMismatch)return publicError(context,409,"WEB_BUSINESS_FIXED",QStringLiteral("此服务业务已选定，请重新登录进入既定业务"));
            if(result.status!=Store::Status::Ok)return unavailable();
            const bool runtimeReady=result.version && result.business==m_runtimeBusiness;
            if(result.version&&!runtimeReady&&m_activationRequested&&!m_stopping)m_activationRequested(result.business);
            auto body=setting(result);body.insert("runtimeReady",runtimeReady);
            if(mode&&result.operation)body.insert("operationId",result.operation->operationId);
            auto response=transport::HttpResponse::json(body);disableCaching(&response);return response;
        };
        try {promise->addResult(execute());}catch(...){promise->addResult(unavailable());}promise->finish();
    }));
    return future;
}
}
