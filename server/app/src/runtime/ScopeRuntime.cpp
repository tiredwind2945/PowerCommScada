#include "powercommscada/app/ScopeRuntime.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include "powercommscada/identity/Session.h"
#include "powercommscada/transport/IHttpTransport.h"
#include <QCryptographicHash>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QPromise>
#include <QUrlQuery>
#include <QDeadlineTimer>
#include <QThread>

namespace powercommscada::app {
using identity::ScopeGraphStamp;
ScopeRuntime::ScopeRuntime(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets,QObject *parent)
    :QObject(parent),m_settings(std::move(settings)),m_secrets(std::move(secrets)) {
    m_pool.setMaxThreadCount(1);m_leaseTimer.setInterval(250);
    connect(&m_leaseTimer,&QTimer::timeout,this,[this]{
        bool lost=false;{QMutexLocker lock(&m_mutex);lost=!m_stopping&&(!m_leaseProof||!m_leaseProof->usable());}
        if(lost)invalidateLease();
    });
}
ScopeRuntime::~ScopeRuntime(){stop();}
void ScopeRuntime::setAuthorizationLeaseProof(std::shared_ptr<const identity::AuthorizationLeaseProof> proof){QMutexLocker lock(&m_mutex);m_leaseProof=std::move(proof);}
void ScopeRuntime::invalidateLease(){
    {QMutexLocker lock(&m_mutex);if(m_leaseFailed)return;m_leaseFailed=true;++m_generation;++m_loadGeneration;for(auto &view:m_views)view.open=false;}
    const auto self=shared_from_this();auto signal=[self]{emit self->invalidated({});emit self->leaseLost();};
    if(QThread::currentThread()==thread())signal();else QMetaObject::invokeMethod(this,std::move(signal),Qt::QueuedConnection);
}
ScopeRuntime::Loaded ScopeRuntime::load() const {
    Loaded loaded;
    QString password;
    if(!m_settings.mysql.allowEmptyPassword){
        auto secret=m_secrets?m_secrets->resolve(m_settings.mysql.passwordSecretRef):SecretResolution{};
        if(!secret.succeeded()||!secret.value)return loaded;
        const auto bytes=secret.value->bytes();password=QString::fromUtf8(bytes.data(),bytes.size());
    }
    persistence::mysql::MySqlProbeConfig config;
    config.host=m_settings.mysql.host;config.port=m_settings.mysql.port;config.databaseName=m_settings.mysql.databaseName;
    config.username=m_settings.mysql.username;config.connectOptions=m_settings.mysql.connectOptions;
    auto repository=persistence::mysql::MySqlEquipmentScopeRepository::connect(config,password);
    auto directories=persistence::mysql::MySqlEquipmentRepository::connect(config,password);
    session_http::wipe(password);
    if(!repository||!directories)return loaded;
    auto graphs=repository.value()->loadAllCurrent();if(!graphs)return loaded;
    for(const auto &record:graphs.value()){
        identity::ScopeGraph graph;
        if(!equipment::validateSecurityGraph(record)||!identity::decodeScopeGraph(record.graphJson,&graph))return {};
        graph.iamVersion=record.iamVersion;
        auto index=identity::compileScopeGraph(graph);if(!index)return {};
        View view{std::move(graph),std::move(index),record.sha256,record.pendingPublicationId,false};
        auto directory=directories.value()->find(record.projectId,record.revisionId);if(!directory)return {};
        if(directory.value()){
            equipment::EquipmentDirectory model;
            if(directory.value()->rowVersion!=view.graph.directoryRowVersion||!equipment::decodeEquipmentDirectory(directory.value()->directoryJson,&model))return {};
            for(const auto &device:model.equipment)view.activeEquipmentIds.append(device.equipmentId);
        }else if(view.graph.directoryRowVersion)return {};
        loaded.views.insert(record.projectId,std::move(view));
    }
    auto heads=repository.value()->allSecurityHeads();if(!heads)return {};
    for(const auto &head:heads.value())if(!loaded.views.contains(head.projectId)){
        // Preserve the historical graph while holding live reads closed until activation.
        if(head.graphVersion&&!head.awaitingActivation)return {};
        View view;view.graph.projectId=head.projectId;
        view.graph.iamVersion=head.iamVersion;view.pendingPublicationId=head.pendingPublicationId;
        loaded.views.insert(head.projectId,std::move(view));
    }
    loaded.ok=true;return loaded;
}
bool ScopeRuntime::start(QString *error){
    stop();{QMutexLocker lock(&m_mutex);m_stopping=false;m_startup=true;m_leaseFailed=false;m_publicationClosed.clear();m_bindingReady.clear();m_partitionReadiness.clear();++m_generation;}
    auto promise=std::make_shared<QPromise<Loaded>>();promise->start();auto future=promise->future();
    m_pool.start([this,promise]{promise->addResult(load());promise->finish();});
    future.waitForFinished();const auto loaded=future.result();
    if(!loaded.ok||!m_leaseProof||!m_leaseProof->usable()){if(error)*error=QStringLiteral("可信范围目录或独占运行租约初始化失败，拒绝开放运行读取");stop();return false;}
    QMutexLocker lock(&m_mutex);m_views=loaded.views;m_lastLoadOk=true;m_leaseTimer.start();return true;
}
void ScopeRuntime::stop(){
    m_leaseTimer.stop();
    {QMutexLocker lock(&m_mutex);m_stopping=true;m_startup=true;++m_generation;++m_loadGeneration;for(auto &view:m_views)view.open=false;}
    m_pool.waitForDone();
    // Completed watchers must not reopen an earlier generation after restart.
    for(auto *watcher:findChildren<QFutureWatcherBase*>())delete watcher;
    QMutexLocker lock(&m_mutex);m_loading=false;m_reloadRequested=false;m_lastLoadOk=false;
}
void ScopeRuntime::allowStartup(){QMutexLocker lock(&m_mutex);m_startup=false;for(auto &view:m_views)view.open=bool(view.index)&&view.graph.graphVersion>0&&!m_stopping&&!m_mutations&&view.pendingPublicationId.isEmpty()&&!m_publicationClosed.contains(view.graph.projectId);}
void ScopeRuntime::closeProject(QStringView project){
    const auto id=project.toString();{QMutexLocker lock(&m_mutex);++m_generation;++m_loadGeneration;m_publicationClosed.insert(id);m_bindingReady.remove(id);if(m_partitionReadiness.contains(id))m_partitionReadiness[id].current={};if(m_views.contains(id))m_views[id].open=false;}
    emit invalidated(id);
}
void ScopeRuntime::reload(QString project,bool bindingsReady,QString expectedRevision){
    quint64 ticket=0;{QMutexLocker lock(&m_mutex);if(m_stopping)return;
        if(bindingsReady&&!project.isEmpty()&&!expectedRevision.isEmpty())m_bindingReady.insert(project,expectedRevision);
        if(m_loading){m_reloadRequested=true;return;}m_loading=true;ticket=++m_loadGeneration;}
    auto promise=std::make_shared<QPromise<Loaded>>();promise->start();auto future=promise->future();
    auto *watcher=new QFutureWatcher<Loaded>(this);
    connect(watcher,&QFutureWatcher<Loaded>::finished,this,[this,watcher,ticket,project,bindingsReady,expectedRevision]{
        const auto loaded=watcher->result();watcher->deleteLater();bool ready=false,again=false;
        {QMutexLocker lock(&m_mutex);m_loading=false;if(m_stopping)return;
            again=m_reloadRequested;m_reloadRequested=false;
            if(ticket!=m_loadGeneration){if(again)QMetaObject::invokeMethod(this,[this]{reload();},Qt::QueuedConnection);return;}
            m_lastLoadOk=loaded.ok;
            if(loaded.ok){
                for(auto it=m_bindingReady.begin();it!=m_bindingReady.end();){
                    if(loaded.views.contains(it.key())&&loaded.views[it.key()].graph.revisionId==it.value()&&loaded.views[it.key()].pendingPublicationId.isEmpty()){
                        m_publicationClosed.remove(it.key());it=m_bindingReady.erase(it);
                    }else ++it;
                }
                m_views=loaded.views;
                for(auto &view:m_views)view.open=bool(view.index)&&view.graph.graphVersion>0&&!m_startup&&!m_mutations&&view.pendingPublicationId.isEmpty()&&!m_publicationClosed.contains(view.graph.projectId);
                ready=project.isEmpty()?true:(m_views.contains(project)&&m_views[project].open);
            }else for(auto &view:m_views)view.open=false;
        }
        emit refreshed(project,ready);
        if(again)reload();
    });watcher->setFuture(future);
    m_pool.start([this,promise]{promise->addResult(load());promise->finish();});
}
void ScopeRuntime::observeBoundary(QStringView project,QStringView revision){
    {QMutexLocker lock(&m_mutex);if(!m_publicationClosed.contains(project.toString()))return;}
    reload(project.toString(),true,revision.toString());
}
std::shared_ptr<void> ScopeRuntime::authorizationMutation(){
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_leaseFailed||!m_leaseProof||!m_leaseProof->usable())return {};++m_mutations;++m_generation;++m_loadGeneration;for(auto &view:m_views)view.open=false;for(auto &readiness:m_partitionReadiness)readiness.current={};}
    auto self=shared_from_this();
    if(QThread::currentThread()==thread())emit invalidated({});
    else {
        auto barrier=std::make_shared<QPromise<bool>>();barrier->start();auto done=barrier->future();
        const bool queued=QMetaObject::invokeMethod(this,[self,barrier]{emit self->invalidated({});barrier->addResult(true);barrier->finish();},Qt::QueuedConnection);
        QDeadlineTimer deadline(2000);while(queued&&!done.isFinished()&&!deadline.hasExpired())QThread::msleep(1);
        if(!queued||!done.isFinished()){endMutation();return {};}
    }
    return std::shared_ptr<void>(new int(0),[self](void *value){delete static_cast<int*>(value);self->endMutation();});
}
void ScopeRuntime::endMutation(){
    {QMutexLocker lock(&m_mutex);if(m_mutations>0)--m_mutations;}
    const auto self=shared_from_this();QMetaObject::invokeMethod(this,[self]{self->reload();},Qt::QueuedConnection);
}
quint64 ScopeRuntime::generation()const{QMutexLocker lock(&m_mutex);return m_generation;}
bool ScopeRuntime::isOpen(QStringView project)const{QMutexLocker lock(&m_mutex);return !m_stopping&&!m_startup&&!m_mutations&&!m_leaseFailed&&m_leaseProof&&m_leaseProof->usable()&&m_views.contains(project.toString())&&m_views[project.toString()].open&&([&]{const auto r=m_partitionReadiness.constFind(project.toString());return r==m_partitionReadiness.cend()||(r->revision==m_views[project.toString()].graph.revisionId&&r->current&&r->current());})();}
QJsonObject ScopeRuntime::installation(QStringView project)const{
    QMutexLocker lock(&m_mutex);const auto found=m_views.constFind(project.toString());
    return {{"schemaVersion",2},{"projectId",project.toString()},{"revisionId",found==m_views.cend()?QString{}:found->graph.revisionId},
        {"scopeGraphVersion",QString::number(found==m_views.cend()?0:found->graph.graphVersion)},
        {"iamVersion",QString::number(found==m_views.cend()?0:found->graph.iamVersion)},
        {"state",(found==m_views.cend()||(found->graph.graphVersion==0&&found->pendingPublicationId.isEmpty()))?QStringLiteral("awaiting_publication"):isOpen(project)?QStringLiteral("ready"):found->pendingPublicationId.isEmpty()?QStringLiteral("closed"):QStringLiteral("actual_unknown")},
        {"runtimeReady",isOpen(project)},{"pendingPublicationId",found==m_views.cend()?QString{}:found->pendingPublicationId}};
}
std::optional<identity::ResourceContext> ScopeRuntime::resolve(QStringView project,identity::ScopeType type,QStringView id)const{
    QMutexLocker lock(&m_mutex);const auto view=m_views.constFind(project.toString());
    if(!isOpen(project)||view==m_views.cend())return {};
    return view->index?view->index->resolve(type,id):std::nullopt;
}
std::optional<ScopeGraphStamp> ScopeRuntime::currentStamp(QStringView project)const{
    quint64 directoryRowVersion = 0;
    return currentEquipmentStamp(project,directoryRowVersion);
}
std::optional<ScopeGraphStamp> ScopeRuntime::currentEquipmentStamp(QStringView project,quint64 &directoryRowVersion)const{
    QMutexLocker lock(&m_mutex);const auto view=m_views.constFind(project.toString());
    if(!isOpen(project)||view==m_views.cend())return {};
    directoryRowVersion=view->graph.directoryRowVersion;
    return ScopeGraphStamp{view->graph.projectId,view->graph.revisionId,view->graph.graphVersion,view->graph.iamVersion};
}
bool ScopeRuntime::stillCurrent(const ScopeGraphStamp &stamp)const{const auto current=currentStamp(stamp.projectId);return current&&*current==stamp;}
transport::OutboundGuard ScopeRuntime::guard(quint64 ticket,QString project,bool requireOpen)const{
    QMutexLocker lock(&m_mutex);const auto epoch=m_leaseProof?m_leaseProof->stamp():0;
    auto self=shared_from_this();return [self,ticket,epoch,project=std::move(project),requireOpen](const std::function<void()> &enqueue){
        QMutexLocker lock(&self->m_mutex);
        if(self->m_stopping||self->m_leaseFailed||!self->m_leaseProof||!self->m_leaseProof->usable(epoch)||ticket!=self->m_generation||self->m_mutations)return false;
        if(requireOpen&&!self->isOpen(project))return false;
        enqueue();return true;
    };
}
void ScopeRuntime::notifyPartitionReadiness(QStringView project){
    const auto id=project.toString();
    if(isOpen(id))emit refreshed(id,true);else emit invalidated(id);
}
void ScopeRuntime::setPartitionReadiness(QString project,QString revision,std::function<bool()> current){
    QMutexLocker lock(&m_mutex);m_partitionReadiness.insert(std::move(project),Readiness{std::move(revision),std::move(current)});
}
transport::OutboundGuard ScopeRuntime::guardCommittedRevision(QStringView project,QStringView revision)const{
    QMutexLocker lock(&m_mutex);const auto view=m_views.constFind(project.toString());
    if(m_stopping||m_startup||m_loading||!m_lastLoadOk||m_mutations||m_leaseFailed||!m_leaseProof||!m_leaseProof->usable()
        ||view==m_views.cend()||!view->index||!view->graph.graphVersion||view->graph.revisionId!=revision)return {};
    const auto graph=view->sha256;const auto iam=view->graph.iamVersion;const auto ticket=m_generation;const auto epoch=m_leaseProof->stamp();
    const auto self=shared_from_this();return [self,project=project.toString(),revision=revision.toString(),graph,iam,ticket,epoch](const std::function<void()> &enqueue){
        QMutexLocker lock(&self->m_mutex);const auto view=self->m_views.constFind(project);
        if(self->m_stopping||self->m_startup||!self->m_lastLoadOk||self->m_mutations||self->m_leaseFailed
            ||!self->m_leaseProof||!self->m_leaseProof->usable(epoch)||ticket!=self->m_generation
            ||view==self->m_views.cend()||view->sha256!=graph||view->graph.revisionId!=revision||view->graph.iamVersion!=iam)return false;
        enqueue();return true;
    };
}
transport::OutboundGuard ScopeRuntime::guardRevision(QStringView project,QStringView revision)const{
    QMutexLocker lock(&m_mutex);
    const auto stamp=currentStamp(project);
    if(!stamp||stamp->revisionId!=revision||!m_leaseProof||!m_leaseProof->usable())return {};
    const auto ticket=m_generation;
    const auto epoch=m_leaseProof->stamp();
    auto self=shared_from_this();
    return [self,stamp=*stamp,ticket,epoch](const std::function<void()> &enqueue){
        QMutexLocker lock(&self->m_mutex);
        if(self->m_stopping||self->m_leaseFailed||!self->m_leaseProof
            ||!self->m_leaseProof->usable(epoch)||self->m_mutations||ticket!=self->m_generation
            ||!self->stillCurrent(stamp))return false;
        enqueue();return true;
    };
}
transport::OutboundGuard ScopeRuntime::guardPendingPublicationScopeForTests(
    const ScopeGraphStamp &baseline,QStringView publication)const{
    QMutexLocker lock(&m_mutex);
    const auto id=publication.toString();
    const auto matches=[&](const ScopeRuntime &runtime){
        const auto view=runtime.m_views.constFind(baseline.projectId);
        return !baseline.projectId.isEmpty()&&!id.isEmpty()&&!runtime.m_stopping&&!runtime.m_startup
            &&!runtime.m_loading&&runtime.m_lastLoadOk&&!runtime.m_mutations&&!runtime.m_leaseFailed
            &&runtime.m_publicationClosed.contains(baseline.projectId)&&view!=runtime.m_views.cend()
            &&!view->open&&view->pendingPublicationId==id
            &&view->graph.projectId==baseline.projectId&&view->graph.revisionId==baseline.revisionId
            &&view->graph.graphVersion==baseline.graphVersion&&view->graph.iamVersion==baseline.iamVersion;
    };
    if(!matches(*this)||!m_leaseProof||!m_leaseProof->usable())return {};
    const auto ticket=m_generation,loadTicket=m_loadGeneration;
    const auto epoch=m_leaseProof->stamp();
    auto self=shared_from_this();
    return [self,baseline,id,ticket,loadTicket,epoch](const std::function<void()> &enqueue){
        QMutexLocker lock(&self->m_mutex);
        const auto view=self->m_views.constFind(baseline.projectId);
        if(self->m_stopping||self->m_startup||self->m_loading||!self->m_lastLoadOk||self->m_mutations
            ||self->m_leaseFailed||!self->m_leaseProof||!self->m_leaseProof->usable(epoch)
            ||ticket!=self->m_generation||loadTicket!=self->m_loadGeneration
            ||!self->m_publicationClosed.contains(baseline.projectId)||view==self->m_views.cend()
            ||view->open||view->pendingPublicationId!=id||view->graph.projectId!=baseline.projectId
            ||view->graph.revisionId!=baseline.revisionId||view->graph.graphVersion!=baseline.graphVersion
            ||view->graph.iamVersion!=baseline.iamVersion)return false;
        enqueue();return true;
    };
}
ScopeReadAccess ScopeRuntime::readAccess(){
    auto self=shared_from_this();return {self,[self](const identity::CurrentSessionResult &session,const QVector<ScopeGraphStamp> &stamps){
        QMutexLocker lock(&self->m_mutex);const auto ticket=self->m_generation;const auto epoch=self->m_leaseProof?self->m_leaseProof->stamp():0;
        return transport::OutboundGuard([self,session,stamps,ticket,epoch](const std::function<void()> &enqueue){
            QMutexLocker lock(&self->m_mutex);
            if(self->m_stopping||self->m_leaseFailed||!self->m_leaseProof||!self->m_leaseProof->usable(epoch)||self->m_mutations||ticket!=self->m_generation||!session.succeeded())return false;
            const auto now=QDateTime::currentDateTimeUtc();
            if(!session.success->authorization.authzVersion||session.success->authorization.authzVersion!=session.success->user.authzVersion
                ||identity::SessionTokenService{}.evaluate(session.success->session,session.success->user,now)!=identity::SessionState::Active)return false;
            for(const auto &binding:session.success->authorization.bindings)
                if(binding.enabled&&binding.subjectId==session.success->user.userId&&!binding.roleId.isEmpty()
                    &&binding.validUntil.isValid()&&session.evaluatedAtUtc<binding.validUntil
                    &&(!binding.validFrom.isValid()||binding.validFrom<=session.evaluatedAtUtc)
                    &&binding.validUntil<=now)return false;
            for(const auto &stamp:stamps)if(!self->stillCurrent(stamp))return false;
            enqueue();return true;
        });
    },[self](QStringView project){
        QMutexLocker lock(&self->m_mutex);const auto view=self->m_views.constFind(project.toString());
        return self->isOpen(project)&&view!=self->m_views.cend()?view->activeEquipmentIds:QStringList{};
    }};
}
namespace {
QString requestProject(const transport::HttpRequest &request){
    const auto query=QUrlQuery(request.query);auto project=query.queryItemValue(QStringLiteral("projectId"));
    if(project.isEmpty()&&!request.body.isEmpty())project=QJsonDocument::fromJson(request.body).object().value("projectId").toString();
    return project;
}
bool requiresOpen(const QString &path){
    if(path=="/api/v1/control/targets"||path=="/api/v1/control/target-operations")return false;
    // History selection edits a draft, including before its first publication;
    // it does not read the published runtime security graph.
    if(path=="/api/v1/history/selection")return false;
    if(path.contains("/scope-")||path.contains("/point-assignments")||path.endsWith("/operations"))return false;
    return path.contains("/realtime/")||path.contains("/history/")||path.contains("/runtime/catalog/")
        ||path.contains("/control/")||(path=="/api/v1/screens/published"||path=="/api/v1/screens/subscribe")
        ||path=="/api/v1/auxiliary/site-models/published"||path=="/api/v1/auxiliary/locations/published"||path=="/api/v1/equipment/published";
}
class GuardedTransport final:public transport::IHttpTransport {
public:
    GuardedTransport(std::unique_ptr<transport::IHttpTransport> inner,std::shared_ptr<ScopeRuntime> runtime,identity::BoundedAuthenticationWorker &auth):m_inner(std::move(inner)),m_runtime(std::move(runtime)),m_auth(auth){}
    bool listen(const QString&a,quint16 p,QString*e)override{return m_inner->listen(a,p,e);}
    void stop()override{m_inner->stop();}
    quint16 boundPort()const override{return m_inner->boundPort();}
    void addRoute(const QString&m,const QString&p,Handler h)override{m_inner->addRoute(m,p,[this,h=std::move(h)](const auto&r){const auto ticket=m_runtime->generation();return protect(r,h(r),ticket);});}
    void addAsyncRoute(const QString&m,const QString&p,AsyncHandler h)override{
        m_inner->addAsyncRoute(m,p,[this,h=std::move(h)](const transport::HttpRequest&r){
            const auto ticket=m_runtime->generation();
            if(!r.path.startsWith("/api/")||r.path.contains("/auth/")||r.path=="/api/v1/web/host")
                return h(r);
            auto raw=session_http::cookie(r,session_http::kSessionCookieName);
            if(raw.state!=session_http::CookieState::Found||!session_http::canonicalToken(raw.value)){
                session_http::wipe(raw.value);return h(r);
            }
            QString token=QString::fromLatin1(raw.value);session_http::wipe(raw.value);
            auto submitted=m_auth.submit(identity::CurrentSessionRequest{token,{},false});session_http::wipe(token);
            if(!submitted.accepted())return session_http::ready(session_http::unavailableResponse(r,true));
            return submitted.result.then(m_runtime.get(),[this,r,ticket,h](const identity::CurrentSessionResult &session){
                return h(r).then([this,r,ticket,session](transport::HttpResponse result){
                    auto response=protect(r,std::move(result),ticket);
                    if(session.succeeded()&&response.status<400){
                        auto outer=m_runtime->readAccess().guardFactory(session,{});auto inner=std::move(response.outboundGuard);
                        response.outboundGuard=[outer,inner](const auto&enqueue){bool accepted=false;const bool valid=outer([&]{accepted=inner?inner(enqueue):(enqueue(),true);});return valid&&accepted;};
                    }
                    return response;
                });
            }).unwrap();
        });
    }
    void addWebSocketRoute(const QString&p,WebSocketGuard g,WebSocketHandler h)override{m_inner->addWebSocketRoute(p,std::move(g),std::move(h));}
private:
    transport::HttpResponse protect(const transport::HttpRequest&r,transport::HttpResponse response,quint64 ticket){
        if(!r.path.startsWith("/api/")||r.path.contains("/auth/")||r.path=="/api/v1/health"||r.path=="/api/v1/web/host")return response;
        // Draft v2 targets are also available during first setup, before a published scope exists.
        // Keep the generation guard and the control API's project/point authorization on every page.
        const bool draftPage = r.path=="/api/v2/control/targets"
            && !QUrlQuery(r.query).queryItemValue("revisionId",QUrl::FullyDecoded).isEmpty();
        const auto project=requestProject(r);
        const auto base=m_runtime->guard(ticket,project,requiresOpen(r.path)&&!draftPage&&!project.isEmpty());
        auto inner=std::move(response.outboundGuard);
        response.outboundGuard=[base,inner](const auto &enqueue){bool accepted=false;const bool current=base([&]{accepted=inner?inner(enqueue):(enqueue(),true);});return current&&accepted;};return response;
    }
    std::unique_ptr<transport::IHttpTransport>m_inner;std::shared_ptr<ScopeRuntime>m_runtime;identity::BoundedAuthenticationWorker &m_auth;
};
}
std::unique_ptr<transport::IHttpTransport> guardScopeTransport(std::unique_ptr<transport::IHttpTransport> inner,std::shared_ptr<ScopeRuntime> runtime,identity::BoundedAuthenticationWorker &auth){return std::make_unique<GuardedTransport>(std::move(inner),std::move(runtime),auth);}
}
