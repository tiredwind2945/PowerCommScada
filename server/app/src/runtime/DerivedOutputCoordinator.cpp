#include "powercommscada/app/DerivedOutputCoordinator.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/persistence/mysql/MySqlCalculationRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include <powercomm/forwardwire/DerivedPoint.h>
#include <QFutureWatcher>
#include <QPromise>
#include <QRunnable>
#include <QUuid>
#include <QJsonArray>
#include <QJsonDocument>
#include <limits>
namespace powercommscada::app {
namespace {
using Result=persistence::DbResult<QVector<DerivedOutputRoute>>;
Result unavailable(){return Result::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("派生输出来源不可用"),"DERIVED_OUTPUT_UNAVAILABLE",false});}
QString key(const DerivedOutputRoute &r){return r.projectId+QLatin1Char('/')+r.nodeId+QLatin1Char('/')+r.routeId;}
struct WorkerRepositories {
    std::unique_ptr<persistence::mysql::MySqlCalculationRepository> calculations;
    std::unique_ptr<persistence::mysql::MySqlAuthorizationRepository> authorizations;
    std::unique_ptr<persistence::mysql::MySqlIdentityRepository> identities;
    void reset(){identities.reset();authorizations.reset();calculations.reset();}
};
}
DerivedOutputCoordinator::Loader createMySqlDerivedOutputLoader(const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets){
    auto repositories=std::make_shared<WorkerRepositories>();
    return {[settings,secrets=std::move(secrets),repositories]()->Result{
      auto result=[&]()->Result{
        if(!settings.enabled||!secrets)return unavailable();QString password;struct Wipe{QString&p;~Wipe(){p.fill(QChar{});}}wipe{password};
        bool resolved=false;
        const auto resolvePassword=[&]{if(resolved)return true;resolved=true;
            if(settings.mysql.allowEmptyPassword)return true;
            auto secret=secrets->resolve(settings.mysql.passwordSecretRef);if(!secret.succeeded()||!secret.value)return false;
            password=QString::fromUtf8(secret.value->bytes());return true;};
        persistence::mysql::MySqlProbeConfig connection;connection.host=settings.mysql.host;connection.port=settings.mysql.port;connection.databaseName=settings.mysql.databaseName;connection.username=settings.mysql.username;connection.connectOptions=settings.mysql.connectOptions;
        if(!repositories->calculations){if(!resolvePassword())return unavailable();
            auto connected=persistence::mysql::MySqlCalculationRepository::connect(connection,password);
            if(!connected)return Result::failure(connected.error());repositories->calculations=connected.takeValue();}
        const auto artifacts=repositories->calculations->publishedDerivedArtifacts();if(!artifacts)return Result::failure(artifacts.error());
        QVector<DerivedOutputRoute>routes;QHash<QString,identity::AuthorizationSnapshot> grants;
        for(const auto &artifact:artifacts.value()){
        const QJsonValue extension=QJsonDocument::fromJson(artifact.modelJson).object().value("scadaDerivedInputs");
            if(!PowerComm::ForwardWire::derivedModelEnvelope(extension))return unavailable();
            if(extension.toObject()["routes"].toArray().isEmpty())continue;
            if(!repositories->authorizations||!repositories->identities){if(!resolvePassword())return unavailable();
                auto authorizations=persistence::mysql::MySqlAuthorizationRepository::connect(connection,password);
                auto identities=persistence::mysql::MySqlIdentityRepository::connect(connection,password);
                if(!authorizations||!identities)return unavailable();
                repositories->authorizations=authorizations.takeValue();repositories->identities=identities.takeValue();}
            if(!grants.contains(artifact.actorUserId)){
                auto user=repositories->identities->findById(artifact.actorUserId);auto auth=repositories->authorizations->loadForHumanUser(artifact.actorUserId);
                if(!user||!auth)return unavailable();
                if(!user.value()||!user.value()->user.enabled||user.value()->user.authzVersion!=auth.value().authzVersion)continue;
                grants.insert(artifact.actorUserId,auth.takeValue());
            }
            for(const auto &entry:extension.toObject()["routes"].toArray()){
                if(routes.size()>=128)return unavailable();const auto object=entry.toObject();routes.append({artifact.projectId,artifact.revisionId,artifact.nodeId,object["routeId"].toString(),object["pointId"].toString(),object["definitionSha256"].toString(),artifact.publicationId,artifact.actorUserId,grants.value(artifact.actorUserId)});
            }
        }return Result::success(std::move(routes));
      }();
      if(!result)repositories->reset();
      return result;
    },[repositories]{repositories->reset();}};
}
DerivedOutputCoordinator::DerivedOutputCoordinator(CalculationRuntime &runtime,ForwardIngress *ingress,std::shared_ptr<ScopeRuntime>scopes,Loader loader,QObject *parent)
    :QObject(parent),m_runtime(runtime),m_ingress(ingress),m_scopes(std::move(scopes)),m_loader(std::move(loader)){
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);m_reload.setInterval(500);m_tick.setInterval(250);
    connect(&m_reload,&QTimer::timeout,this,&DerivedOutputCoordinator::reload);connect(&m_tick,&QTimer::timeout,this,&DerivedOutputCoordinator::tick);
}
DerivedOutputCoordinator::~DerivedOutputCoordinator(){stop();m_pool.waitForDone();}
void DerivedOutputCoordinator::start(){if(m_running)return;m_running=true;m_loaded=false;++m_generation;m_reload.start();m_tick.start();reload();}
void DerivedOutputCoordinator::stop(){m_running=false;m_loaded=false;++m_generation;m_reload.stop();m_tick.stop();invalidate();m_routes.clear();
    if(m_workerStateUsed)m_pool.start([loader=m_loader]{loader.resetWorkerState();});
    m_pool.waitForDone();m_workerStateUsed=false;m_loading=false;
}
void DerivedOutputCoordinator::invalidate(QStringView project){
    for(auto it=m_streams.begin();it!=m_streams.end();++it){if(!project.isEmpty()&&!it.key().startsWith(project.toString()+QLatin1Char('/')))continue;
        // Explicit invalidation is always allowed to remove an old value; a
        // failed network write still expires on the node's monotonic lease.
        if(!it->blocked&&it->session&&!it->pending&&!it->last.isEmpty()&&it->sequence<std::numeric_limits<quint64>::max()){
            auto invalid=it->last;invalid["sequence"]=QString::number(++it->sequence);invalid["value"]=QJsonValue::Null;
            auto quality=invalid["quality"].toObject();quality["validity"]="bad";quality["freshness"]="unknown";invalid["quality"]=quality;
            it->pending=it->session->sendDerivedPoint(invalid);
            it->last=invalid;
        }it->blocked=true;
    }
}
void DerivedOutputCoordinator::reload(){
    if(!m_running||m_loading||!m_scopes)return;m_loading=true;const auto generation=m_generation,scopeGeneration=m_scopes->generation();
    auto promise=std::make_shared<QPromise<Result>>();promise->start();auto *watcher=new QFutureWatcher<Result>(this);
    connect(watcher,&QFutureWatcher<Result>::finished,this,[this,watcher,generation,scopeGeneration]{
        auto result=watcher->result();watcher->deleteLater();if(!m_running||generation!=m_generation)return;m_loading=false;
        if(!result||!m_scopes||m_scopes->generation()!=scopeGeneration){m_loaded=false;invalidate();return;}
        QSet<QString> keys;for(const auto &route:result.value())keys.insert(key(route));
        for(auto it=m_streams.begin();it!=m_streams.end();)if(!keys.contains(it.key())){if(it->session&&!it->pending&&!it->last.isEmpty()){
            auto invalid=it->last;invalid["value"]=QJsonValue::Null;invalid["sequence"]=QString::number(it->sequence+1);it->session->sendDerivedPoint(invalid);}it=m_streams.erase(it);}else ++it;
        m_routes=result.takeValue();m_scopeGeneration=scopeGeneration;m_loadedAt.restart();m_loaded=true;++m_authorizationRound;tick();
    });watcher->setFuture(promise->future());m_workerStateUsed=true;m_pool.start(QRunnable::create([promise,loader=m_loader]{promise->addResult(loader?loader():unavailable());promise->finish();}));
}
void DerivedOutputCoordinator::tick(){
    if(!m_running)return;if(!m_loaded||!m_loadedAt.isValid()||m_loadedAt.elapsed()>=1000||!m_scopes||m_scopes->generation()!=m_scopeGeneration){invalidate();return;}
    for(const auto &route:m_routes){
        const auto session=m_ingress?m_ingress->activeSession(route.nodeId):nullptr;const auto *welcome=session?session->welcome():nullptr;
        if(!welcome||!welcome->negotiatedCapabilities.contains("derivedPointInputV1")||welcome->expectedConfigRevisions.value(route.projectId)!=route.revisionId||session->reportedActualRevision()!=route.revisionId)continue;
        auto &stream=m_streams[key(route)];
        if(stream.session!=session||stream.revisionId!=route.revisionId){stream={session,QUuid::createUuid().toString(QUuid::WithoutBraces),route.revisionId};
            connect(session,&integration::forward_::ForwardTlsSession::derivedPointResultReceived,this,[this,id=key(route),session](const QJsonObject &receipt){
                auto found=m_streams.find(id);if(found==m_streams.end()||found->session!=session||receipt["executionId"]!=QJsonValue(found->executionId)||receipt["sequence"]!=QJsonValue(QString::number(found->sequence)))return;
                found->pending=false;if(receipt["status"]!=QJsonValue("accepted")){found->blocked=true;if(receipt["status"]==QJsonValue("rejected"))++m_rejected;}
            });
        }
        if(stream.pending)continue;
        if(stream.authorizationRound==m_authorizationRound)continue;
        const auto view=m_runtime.point(route.projectId,route.pointId);bool allowed=view&&view->revisionId==route.revisionId&&view->result.definitionSha256==route.definitionSha256&&m_scopes->isOpen(route.projectId);
        const auto access=m_scopes->readAccess();const auto now=QDateTime::currentDateTimeUtc();QDateTime grantUntil;bool sameGrant=false;
        if(allowed)for(const auto &binding:route.authorization.bindings){
            identity::ResourceContext project;project.projectId=route.projectId;
            if(!identity::AuthorizationEvaluator{}.allows(route.actorUserId,{binding},u"project.publish",project,now))continue;
            bool all=true;for(const auto &dependency:view->result.dependencies)all=all&&access.allows(route.actorUserId,{binding},u"point.read",route.projectId,dependency,now);
            if(all){sameGrant=true;grantUntil=binding.validUntil;break;}
        }
        allowed=allowed&&sameGrant;
        const auto executionGuard=view?m_runtime.executionGuard(route.projectId,route.revisionId,view->executionId,route.pointId):std::function<bool()>{};
        allowed=allowed&&executionGuard&&executionGuard();
        // A source can reconnect while the output node's TLS session stays
        // unchanged. Explicit scope reconciliation and a new complete input
        // baseline create a new calculation execution; the old output lease
        // must remain closed, but must not permanently block that new proof.
        // A cached grant, unchanged execution or late old receipt cannot reopen it.
        const bool replacement=allowed&&view->result.succeeded()&&!stream.last.isEmpty()
            &&stream.last["calculationExecutionId"]!=QJsonValue(view->executionId);
        if(stream.blocked&&!replacement)continue;
        if(replacement){
            stream.executionId=QUuid::createUuid().toString(QUuid::WithoutBraces);
            stream.sequence=0;stream.blocked=false;stream.last={};
        }
        if(!view&&!stream.last.isEmpty()){stream.authorizationRound=m_authorizationRound;auto invalid=stream.last;invalid["value"]=QJsonValue::Null;invalid["sequence"]=QString::number(++stream.sequence);stream.pending=session->sendDerivedPoint(invalid);stream.blocked=true;continue;}
        if(!view)continue;
        // An unavailable initial calculation has no accepted value to revoke.
        // Wait for its first complete baseline before opening a lease stream.
        if(stream.last.isEmpty()&&!view->result.succeeded())continue;
        if(stream.last.isEmpty()&&!allowed)continue;
        if(stream.sequence==std::numeric_limits<quint64>::max()){stream.blocked=true;++m_rejected;continue;}
        // Each completed fresh authorization read permits at most one send per route.
        // Timer ticks cannot reuse a cached grant to renew a lease.
        stream.authorizationRound=m_authorizationRound;
        const auto encoded=calculatedPointJson(*view);
        QJsonObject input{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DerivedPointInput"},{"nodeId",welcome->nodeId},{"instanceId",welcome->instanceId},{"sessionEpoch",QString::number(welcome->sessionEpoch)},
            {"projectId",route.projectId},{"configRevision",route.revisionId},{"routeId",route.routeId},{"pointId",route.pointId},{"executionId",stream.executionId},{"sequence",QString::number(++stream.sequence)},
            {"leaseMillis",1000},{"definitionSha256",route.definitionSha256},{"calculationExecutionId",view->executionId},{"calculationSequence",QString::number(view->sequence)},
            {"value",allowed?encoded["value"]:QJsonValue::Null},{"quality",encoded["quality"]},{"sourceTime",QJsonValue::Null},{"receivedTime",encoded["calculatedAt"]}};
        if(!allowed){stream.pending=session->sendDerivedPoint(input);stream.last=input;stream.blocked=true;continue;}
        bool sent=false;const auto guard=m_scopes->guard(m_scopeGeneration,route.projectId,true);
        if(guard)guard([&]{if(executionGuard&&executionGuard()&&(!grantUntil.isValid()||QDateTime::currentDateTimeUtc()<grantUntil))sent=session->sendDerivedPoint(input);});
        stream.pending=sent;stream.last=input;if(!sent){stream.blocked=true;++m_rejected;}
    }
}
}
