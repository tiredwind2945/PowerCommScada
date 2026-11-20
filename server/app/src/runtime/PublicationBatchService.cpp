#include "powercommscada/app/PublicationBatchService.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/ScopeRuntime.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/persistence/mysql/MySqlPublicationBatchRepository.h"
#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QPromise>
#include <QRunnable>
#include <QThread>
#include <QUuid>
#include <QJsonDocument>
#include <QJsonArray>
#include <algorithm>

namespace powercommscada::app {
using namespace project;
using persistence::DbResult;
namespace {
template<typename T> DbResult<T> failure(QString code,persistence::DbErrorCode kind=persistence::DbErrorCode::Unavailable){return DbResult<T>::failure({kind,QStringLiteral("聚合发布尚未完成，请查询原批次"),std::move(code),false});}
template<typename T,typename F>void observe(QObject *owner,QFuture<T> future,F callback){auto *watcher=new QFutureWatcher<T>(owner);QObject::connect(watcher,&QFutureWatcher<T>::finished,owner,[watcher,callback=std::move(callback)]()mutable{const auto result=watcher->future().result();watcher->deleteLater();callback(result);});watcher->setFuture(std::move(future));}
QString operationId(){return QStringLiteral("batch-op-")+QUuid::createUuid().toString(QUuid::WithoutBraces);}
QJsonObject proof(const PublicationBatch &b,const PublicationBatchNode &n,const integration::forward_::ForwardWelcome &w,QString kind){return {{"kind",kind},{"projectId",b.projectId},{"nodeId",n.task.nodeId},{"instanceId",w.instanceId},{"sessionEpoch",QString::number(w.sessionEpoch)},{"configRevision",b.revisionId},{"publicationId",n.task.publicationId},{"modelSha256",QString::fromLatin1(n.task.modelSha256)},{"committed",true},{"observedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};}
QJsonObject partitionProof(const PublicationBatch &b,const PublicationBatchNode &n,
    const integration::forward_::ForwardWelcome &w,const realtime::PartitionReadinessProof &captured){
    auto p=proof(b,n,w,"partitionVector");p.insert("inputCount",QString::number(n.inputCount));
    p.insert("planSha256",QString::fromLatin1(captured.planSha256));QJsonArray rows;
    auto parts=captured.partitions;std::sort(parts.begin(),parts.end(),[](const auto&a,const auto&b){return a.cursor.partitionId<b.cursor.partitionId;});
    for(const auto &part:parts)rows.append(QJsonArray{part.cursor.partitionId,QString::number(part.cursor.incarnation),part.streamId,part.snapshotId,QString::number(part.nextSequence),QString::number(part.expectedPoints)});
    p.insert("partitions",rows);return p;
}
std::optional<realtime::PartitionReadinessProof> liveProof(
    const std::shared_ptr<realtime::PartitionedPointStore> &store,const PublicationBatchNode &n,bool required){
    if(!store)return {};auto live=store->captureReadiness();if(!live.allReady())return {};
    quint64 points=0;for(const auto &part:live.partitions)points+=part.expectedPoints;if(points!=n.inputCount)return {};
    if(required){const auto &p=n.readyProof;
        if(!validatePartitionReadyProof(p,n.inputCount)||p["planSha256"]!=QJsonValue(QString::fromLatin1(live.planSha256))
            ||p["sessionEpoch"]!=QJsonValue(QString::number(live.sessionEpoch))||p["instanceId"]!=QJsonValue(live.instanceId))return {};
        const auto rows=p["partitions"].toArray();if(rows.size()!=live.partitions.size())return {};
        auto baseline=live;
        for(auto &part:baseline.partitions){bool found=false;for(const auto &row:rows){const auto a=row.toArray();if(a[0]!=QJsonValue(part.cursor.partitionId))continue;
            if(a[5]!=QJsonValue(QString::number(part.expectedPoints)))return {};
            part.cursor.incarnation=a[1].toString().toULongLong();part.streamId=a[2].toString();part.snapshotId=a[3].toString();
            part.nextSequence=a[4].toString().toULongLong();found=true;break;}if(!found)return {};}
        if(!store->validateSessionReadiness(baseline))return {};
    }
    return store->validateReadiness(live)?std::optional<realtime::PartitionReadinessProof>{std::move(live)}:std::nullopt;
}

}
PublicationBatchRepositoryFactory createMySqlPublicationBatchRepositoryFactory(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets,std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget){return [settings=std::move(settings),secrets=std::move(secrets),budget=std::move(budget)]()->std::unique_ptr<IPublicationBatchRepository>{if(!settings.enabled||!secrets)return {};QString password;if(!settings.mysql.allowEmptyPassword){auto secret=secrets->resolve(settings.mysql.passwordSecretRef);if(!secret.succeeded()||!secret.value||secret.value->isEmpty())return {};const auto bytes=secret.value->bytes();password=QString::fromUtf8(bytes.data(),bytes.size());}persistence::mysql::MySqlProbeConfig config;config.host=settings.mysql.host;config.port=settings.mysql.port;config.databaseName=settings.mysql.databaseName;config.username=settings.mysql.username;config.connectOptions=settings.mysql.connectOptions;auto result=persistence::mysql::MySqlPublicationBatchRepository::connect(config,password,budget);session_http::wipe(password);return result?result.takeValue():nullptr;};}
template<typename T,typename Work>QFuture<DbResult<T>> PublicationBatchService::run(QString token,Work work){
    if(m_stopping){session_http::wipe(token);return QtFuture::makeReadyValueFuture(failure<T>("PUBLICATION_BATCH_STOPPED"));}
    if(m_pending.fetch_add(1)>=24){--m_pending;session_http::wipe(token);return QtFuture::makeReadyValueFuture(failure<T>("PUBLICATION_BATCH_BUSY",persistence::DbErrorCode::CapacityExceeded));}
    auto promise=std::make_shared<QPromise<DbResult<T>>>();promise->start();auto future=promise->future();m_pool.start(QRunnable::create([this,promise,token=std::move(token),work=std::move(work)]()mutable{
        struct End{PublicationBatchService *self;QString &token;~End(){session_http::wipe(token);--self->m_pending;}}end{this,token};
        auto result=failure<T>("PUBLICATION_BATCH_STOPPED");
        if(!m_stopping){identity::CurrentSessionResult auth;if(!token.isEmpty()){auto pending=m_auth.submit(identity::CurrentSessionRequest{token,{},false});QDeadlineTimer deadline(5000);while(pending.accepted()&&!pending.result.isFinished()&&!deadline.hasExpired())QThread::msleep(2);if(pending.accepted()&&pending.result.isFinished())auth=pending.result.result();}auto repository=m_factory?m_factory():nullptr;if(repository)result=work(*repository,auth);else result=failure<T>("PUBLICATION_BATCH_REPOSITORY_UNAVAILABLE");}
        promise->addResult(std::move(result));promise->finish();
    }));return future;
}
PublicationBatchService::PublicationBatchService(identity::BoundedAuthenticationWorker &auth,PublicationDispatchService &dispatch,ForwardIngress &ingress,std::shared_ptr<ScopeRuntime> scope,PublicationBatchRepositoryFactory factory,QObject *parent):QObject(parent),m_auth(auth),m_dispatch(dispatch),m_ingress(ingress),m_scope(std::move(scope)),m_factory(std::move(factory)){
    m_pool.setMaxThreadCount(2);m_pool.setExpiryTimeout(-1);m_timer.setInterval(250);
    connect(&m_timer,&QTimer::timeout,this,[this]{for(const auto &b:m_watched)verifyWatched(b);for(const auto &id:m_drives.keys())drive(id);});m_timer.start();
    const auto verifyWatched=[this](const QString &,const QString &project){for(const auto &b:m_watched)if(b.projectId==project)this->verifyWatched(b);};
    connect(&m_ingress,&ForwardIngress::pointStateChanged,this,verifyWatched);
    connect(&m_ingress,&ForwardIngress::pointPartitionChanged,this,verifyWatched);
    connect(&m_dispatch,&PublicationDispatchService::batchMemberApplied,this,[this](const PublicationTask &task,const QJsonObject &proof){for(auto i=m_drives.begin();i!=m_drives.end();++i)if(i->waitingNode==task.nodeId&&i->batch.projectId==task.projectId){i->waitingNode.clear();i->busy=false;persist(i.key(),"applied",task.nodeId,proof);break;}});
    connect(&m_dispatch,&PublicationDispatchService::batchMemberBlocked,this,[this](const QString &id,const QString &code){for(auto i=m_drives.begin();i!=m_drives.end();++i)for(const auto &n:i->batch.nodes)if(n.task.publicationId==id){blocked(i.key(),code);return;}});
}
PublicationBatchService::~PublicationBatchService(){stop();}
void PublicationBatchService::stop(){m_stopping=true;m_timer.stop();m_watched.clear();m_unready.clear();for(auto &d:m_drives)session_http::wipe(d.token);m_drives.clear();m_pool.waitForDone();}
QFuture<DbResult<quint64>> PublicationBatchService::initialize(){return run<quint64>({},[](IPublicationBatchRepository &r,const auto &){return r.recover();});}
QFuture<DbResult<QJsonObject>> PublicationBatchService::sources(QString p,QString revision,QString token){return run<QJsonObject>(std::move(token),[p=std::move(p),revision=std::move(revision)](IPublicationBatchRepository &r,const auto &auth){if(!publicationBatchAuthorized(auth,p,false))return failure<QJsonObject>("PUBLICATION_BATCH_ACCESS_DENIED",persistence::DbErrorCode::PermissionDenied);return r.sources(p,revision);});}
QFuture<PublicationBatchService::BatchResult> PublicationBatchService::create(PublicationBatchCreate request,QString token){return run<PublicationBatch>(std::move(token),[request=std::move(request)](IPublicationBatchRepository&r,const auto &auth){return r.create(request,auth);});}
QFuture<PublicationBatchService::BatchResult> PublicationBatchService::read(QString p,QString id,QString token){return run<PublicationBatch>(std::move(token),[p=std::move(p),id=std::move(id)](IPublicationBatchRepository&r,const auto &auth){if(!publicationBatchAuthorized(auth,p,false))return failure<PublicationBatch>("PUBLICATION_BATCH_ACCESS_DENIED",persistence::DbErrorCode::PermissionDenied);auto found=r.find(p,id);if(!found)return BatchResult::failure(found.error());return found.value()?BatchResult::success(*found.value()):failure<PublicationBatch>("PUBLICATION_BATCH_NOT_FOUND",persistence::DbErrorCode::NotFound);});}
QFuture<PublicationBatchService::BatchResult> PublicationBatchService::operation(QString p,QString id,QString token){return run<PublicationBatch>(std::move(token),[p=std::move(p),id=std::move(id)](IPublicationBatchRepository&r,const auto &auth){if(!publicationBatchAuthorized(auth,p,false))return failure<PublicationBatch>("PUBLICATION_BATCH_ACCESS_DENIED",persistence::DbErrorCode::PermissionDenied);auto found=r.operation(p,id);if(!found)return BatchResult::failure(found.error());return found.value()?BatchResult::success(*found.value()):failure<PublicationBatch>("PUBLICATION_BATCH_OPERATION_NOT_FOUND",persistence::DbErrorCode::NotFound);});}
QFuture<PublicationBatchService::BatchResult> PublicationBatchService::command(PublicationBatchCommand command,QString token){return run<PublicationBatch>(std::move(token),[command=std::move(command)](IPublicationBatchRepository&r,const auto &auth){return r.command(command,auth);});}
QFuture<PublicationBatchService::BatchResult> PublicationBatchService::start(PublicationBatchCommand request,QString token,bool dispatch){
    request.action="begin";request.proof={{"mode",dispatch?"dispatch":"reconcile"}};
    return command(request,token).then(this,[this,token=std::move(token),dispatch](BatchResult result)mutable{if(!result){session_http::wipe(token);return result;}const auto &b=result.value();if(m_drives.contains(b.batchId)){session_http::wipe(token);return result;}if(m_drives.size()>=16){session_http::wipe(token);return failure<PublicationBatch>("PUBLICATION_BATCH_ACTIVE_CAPACITY",persistence::DbErrorCode::CapacityExceeded);}Drive d;d.batch=b;d.token=std::move(token);d.dispatch=dispatch;m_drives.insert(b.batchId,std::move(d));if(b.status!="ready"){for(auto w=m_watched.begin();w!=m_watched.end();)if(w->projectId==b.projectId){m_unready.remove(w.key());w=m_watched.erase(w);}else ++w;if(m_scope)m_scope->closeProject(b.projectId);}QTimer::singleShot(0,this,[this,id=b.batchId]{drive(id);});return result;});
}
QFuture<PublicationBatchService::BatchResult> PublicationBatchService::retryKnownOld(PublicationBatchCommand request,QString token){
    auto promise=std::make_shared<QPromise<BatchResult>>();promise->start();auto future=promise->future();
    auto pending=read(request.projectId,request.batchId,token);
    observe(this,std::move(pending),[this,promise,request,token=std::move(token)](BatchResult result)mutable{
        if(!result){session_http::wipe(token);promise->addResult(result);promise->finish();return;}
        const auto b=result.value();const auto session=m_ingress.activeSession(request.nodeId);bool eligible=false;for(const auto &n:b.nodes)if(n.task.nodeId==request.nodeId&&n.appliedProof.isEmpty()&&(n.task.status==PublicationTaskStatus::Failed||n.task.status==PublicationTaskStatus::Rejected||n.task.status==PublicationTaskStatus::ActualUnknown))eligible=true;
        if(b.status!="blocked"||b.rowVersion!=request.expectedBatchRowVersion||!eligible||!session||!session->welcome()){session_http::wipe(token);promise->addResult(failure<PublicationBatch>("PUBLICATION_BATCH_RETRY_NOT_ELIGIBLE",persistence::DbErrorCode::Conflict));promise->finish();return;}
        const auto w=*session->welcome();integration::forward_::ConfigStateQuery query{operationId(),b.projectId,request.nodeId,w.instanceId,w.sessionEpoch};auto *context=new QObject(this);auto *timer=new QTimer(context);timer->setSingleShot(true);auto finished=std::make_shared<bool>(false);auto retained=std::make_shared<QString>(std::move(token));connect(context,&QObject::destroyed,this,[retained]{session_http::wipe(*retained);});
        connect(timer,&QTimer::timeout,context,[promise,context,finished,retained,session]{if(*finished)return;*finished=true;session_http::wipe(*retained);if(session)session->revoke();promise->addResult(failure<PublicationBatch>("PUBLICATION_BATCH_RETRY_STATE_UNKNOWN"));promise->finish();context->deleteLater();});
        connect(session,&integration::forward_::ForwardTlsSession::configStateReceived,context,[this,promise,request,query,finished,retained,context,session](const integration::forward_::ConfigState &state)mutable{
            if(*finished||!integration::forward_::ConfigStateCodec::matches(query,state.query))return;*finished=true;
            request.action="retryKnownOld";request.proof={{"kind","knownOld"},{"projectId",request.projectId},{"nodeId",request.nodeId},{"instanceId",query.instanceId},{"sessionEpoch",QString::number(query.sessionEpoch)},{"configRevision",state.actualRevision},{"publicationId",state.publicationId},{"modelSha256",QString::fromLatin1(state.modelSha256)},{"committed",state.committed},{"observedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
            if(session)session->revoke();observe(this,command(request,*retained),[promise](BatchResult saved){promise->addResult(saved);promise->finish();});session_http::wipe(*retained);context->deleteLater();
        });
        if(!session->queryConfigState(query)){*finished=true;session_http::wipe(*retained);promise->addResult(failure<PublicationBatch>("PUBLICATION_BATCH_RETRY_QUERY_REJECTED"));promise->finish();context->deleteLater();return;}timer->start(5000);
    });return future;
}
bool PublicationBatchService::currentNode(const PublicationBatch &b,const PublicationBatchNode &n,bool requireProof)const{
    const auto session=m_ingress.activeSession(n.task.nodeId);if(!session||!session->welcome()||session->reportedActualRevision()!=b.revisionId)return false;const auto &w=*session->welcome();if(w.expectedConfigRevisions.value(b.projectId)!=b.revisionId)return false;
    if(requireProof&&(n.readyProof.isEmpty()||n.readyProof["sessionEpoch"].toString()!=QString::number(w.sessionEpoch)||n.readyProof["instanceId"].toString()!=w.instanceId))return false;
    if(n.task.artifactFormat==u"bundle_v1"){
        const auto captured=liveProof(m_ingress.partitionedPointStore(n.task.nodeId,b.projectId),n,requireProof);
        return captured&&captured->projectId==b.projectId&&captured->revisionId==b.revisionId&&captured->nodeId==n.task.nodeId&&captured->sessionEpoch==w.sessionEpoch&&captured->instanceId==w.instanceId;
    }
    if(pointDependencyPublication(n))return w.negotiatedCapabilities.contains("pointDependencyIsolationV1")
        &&(!requireProof||validateConfigurationReadyProof(n.readyProof));
    if(n.inputCount){const auto snapshot=m_ingress.pointSnapshot(n.task.nodeId,b.projectId);return snapshot&&snapshot->availability==realtime::PartitionAvailability::Current&&snapshot->identity.configRevision==b.revisionId&&snapshot->identity.nodeId==n.task.nodeId&&snapshot->identity.instanceId==w.instanceId&&snapshot->sessionEpoch==w.sessionEpoch&&snapshot->points.size()==qsizetype(n.inputCount)&&!snapshot->snapshotId.isEmpty();}
    return n.derived&&w.negotiatedCapabilities.contains("derivedPointInputV1")&&(!requireProof||n.readyProof["kind"]==QJsonValue("outputState"));
}
void PublicationBatchService::verifyWatched(const PublicationBatch &b){
    if(!m_scope)return;
    if(std::all_of(b.nodes.cbegin(),b.nodes.cend(),pointDependencyPublication))return;
    bool current=true;for(const auto &n:b.nodes)current=current&&currentNode(b,n,true);
    if(!b.nodes.isEmpty()&&b.nodes.first().task.artifactFormat==u"bundle_v1"){
        // Runtime freshness gates reads dynamically. Closing the committed graph
        // here would also revoke the authority needed to finish synchronization.
        const bool wasCurrent=!m_unready.contains(b.batchId);
        if(current)m_unready.remove(b.batchId);else m_unready.insert(b.batchId);
        if(current!=wasCurrent)m_scope->notifyPartitionReadiness(b.projectId);
    }else if(!current&&m_scope->isOpen(b.projectId))m_scope->closeProject(b.projectId);
}
bool PublicationBatchService::runtimeReady(const PublicationBatch &b)const{if(b.status!="ready"||!m_scope||!m_scope->isOpen(b.projectId))return false;for(const auto &n:b.nodes)if(pointDependencyPublication(n)?!validateConfigurationReadyProof(n.readyProof):!currentNode(b,n,true))return false;return true;}
QJsonObject PublicationBatchService::dataSummary(const PublicationBatch &b)const{
    if(std::none_of(b.nodes.cbegin(),b.nodes.cend(),pointDependencyPublication))return {};
    quint64 total=0,available=0;
    for(const auto &n:b.nodes){total+=n.inputCount;const auto view=m_ingress.pointView(n.task.nodeId,b.projectId);
        if(view&&view.identity().configRevision==b.revisionId&&view.coveredPointCount()==qsizetype(n.inputCount))available+=quint64(view.usablePointCount());
    }
    return {{"schemaVersion",1},{"configurationApplied",b.status==u"ready"},{"state",available==total?"complete":available?"partial":"pending"},
        {"inputCount",QString::number(total)},{"availableCount",QString::number(available)},{"unavailableCount",QString::number(total-available)}};
}
void PublicationBatchService::persist(QString id,QString action,QString node,QJsonObject proof){auto i=m_drives.find(id);if(i==m_drives.end()||i->busy)return;i->busy=true;PublicationBatchCommand request{i->batch.projectId,id,operationId(),std::move(action),std::move(node),i->batch.rowVersion,std::move(proof)};observe(this,command(request,i->token),[this,id,action=request.action](BatchResult result){auto i=m_drives.find(id);if(i==m_drives.end())return;i->busy=false;if(!result){qWarning()<<"Publication batch transition rejected"<<action<<result.error().diagnosticCode;if(m_scope)m_scope->closeProject(i->batch.projectId);session_http::wipe(i->token);m_drives.erase(i);return;}i->batch=result.value();if(action==u"block"){session_http::wipe(i->token);m_drives.erase(i);return;}if(action==u"commit"){for(auto w=m_watched.begin();w!=m_watched.end();)if(w->projectId==i->batch.projectId){m_unready.remove(w.key());w=m_watched.erase(w);}else ++w;i->adopted=true;if(m_scope&&i->batch.nodes.first().task.artifactFormat==u"bundle_v1"){m_scope->setPartitionReadiness(i->batch.projectId,i->batch.revisionId,{});m_scope->reload(i->batch.projectId,false,i->batch.revisionId);}if(!m_ingress.adoptCommittedBatch(i->batch)){blocked(id,"PUBLICATION_BATCH_BINDINGS_FAILED");return;}}if(action==u"ready"){
            if(m_scope&&i->batch.nodes.first().task.artifactFormat==u"bundle_v1"){
                QVector<std::pair<std::shared_ptr<realtime::PartitionedPointStore>,realtime::PartitionReadinessProof>> proofs;
                bool valid=true;for(const auto &n:i->batch.nodes){auto store=m_ingress.partitionedPointStore(n.task.nodeId,i->batch.projectId);const auto p=liveProof(store,n,true);if(!p){valid=false;break;}proofs.append({store,*p});}
                m_scope->setPartitionReadiness(i->batch.projectId,i->batch.revisionId,[valid,proofs]{if(!valid||proofs.isEmpty())return false;for(const auto &p:proofs)if(!p.first->validateSessionReadiness(p.second))return false;return true;});
            }
            m_unready.remove(id);m_watched.insert(id,i->batch);if(m_scope)m_scope->reload(i->batch.projectId,true,i->batch.revisionId);session_http::wipe(i->token);m_drives.erase(i);return;}QTimer::singleShot(0,this,[this,id]{drive(id);});});}
void PublicationBatchService::blocked(QString id,QString code){qWarning()<<"Publication batch blocked"<<code;auto i=m_drives.find(id);if(i==m_drives.end())return;if(m_scope)m_scope->closeProject(i->batch.projectId);i->waitingNode.clear();i->busy=false;persist(id,"block");}
void PublicationBatchService::drive(QString id){
    auto i=m_drives.find(id);if(i==m_drives.end()||i->busy||!i->waitingNode.isEmpty()||m_stopping)return;const auto b=i->batch;
    if(b.status==u"ready"){if(runtimeReady(b)){m_watched.insert(id,b);session_http::wipe(i->token);m_drives.erase(i);return;}persist(id,"block");return;}
    if(b.status==u"committed_waiting_ready"){
        if(!i->adopted){i->adopted=true;if(m_scope&&b.nodes.first().task.artifactFormat==u"bundle_v1"){m_scope->setPartitionReadiness(b.projectId,b.revisionId,{});m_scope->reload(b.projectId,false,b.revisionId);}if(!m_ingress.adoptCommittedBatch(b)){blocked(id,"PUBLICATION_BATCH_BINDINGS_FAILED");return;}return;}
        bool all=true;for(const auto &n:b.nodes){if(!currentNode(b,n,false)){all=false;break;}}
        if(!all)return;
        for(const auto &n:b.nodes){const auto session=m_ingress.activeSession(n.task.nodeId);const auto &w=*session->welcome();const auto at=QDateTime::fromString(n.readyProof["observedAt"].toString(),Qt::ISODateWithMs);if(!n.readyProof.isEmpty()&&n.readyProof["sessionEpoch"]==QJsonValue(QString::number(w.sessionEpoch))&&at.msecsTo(QDateTime::currentDateTimeUtc())<1000)continue;
            if(n.task.artifactFormat==u"bundle_v1"){const auto captured=liveProof(m_ingress.partitionedPointStore(n.task.nodeId,b.projectId),n,false);if(!captured)return;persist(id,"readyProof",n.task.nodeId,partitionProof(b,n,w,*captured));return;}
            if(pointDependencyPublication(n)||!n.inputCount){query(id,n.task.nodeId,true);return;}auto p=proof(b,n,w,"inputSnapshot");p.insert("inputCount",QString::number(n.inputCount));p.insert("snapshotId",m_ingress.pointSnapshot(n.task.nodeId,b.projectId)->snapshotId);persist(id,"readyProof",n.task.nodeId,p);return;}
        persist(id,"ready");return;
    }
    for(const auto &n:b.nodes){if(n.task.status==PublicationTaskStatus::NodeAppliedPendingCommit&&!n.appliedProof.isEmpty())continue;
        if(n.task.status==PublicationTaskStatus::PendingAuthorization){if(!i->dispatch){blocked(id,"PUBLICATION_BATCH_PENDING_EXPLICIT_DISPATCH_REQUIRED");return;}i->busy=true;i->waitingNode=n.task.nodeId;observe(this,m_dispatch.startBatchMember(n.task,i->token),[this,id](PublicationDispatchStartResult result){auto i=m_drives.find(id);if(i==m_drives.end())return;if(result!=PublicationDispatchStartResult::Accepted)blocked(id,"PUBLICATION_BATCH_DISPATCH_BLOCKED");});return;}
        if(n.task.status==PublicationTaskStatus::ActualUnknown||n.task.status==PublicationTaskStatus::NodeAppliedPendingCommit){query(id,n.task.nodeId,false);return;}
        blocked(id,"PUBLICATION_BATCH_MEMBER_NOT_APPLIED");return;
    }
    persist(id,"commit");
}
void PublicationBatchService::query(QString id,QString node,bool ready){
    auto i=m_drives.find(id);if(i==m_drives.end())return;const auto session=m_ingress.activeSession(node);if(!session||!session->welcome()){if(!ready)blocked(id,"PUBLICATION_BATCH_NODE_OFFLINE");return;}const auto b=i->batch;PublicationBatchNode n;for(const auto &v:b.nodes)if(v.task.nodeId==node)n=v;
    const auto w=*session->welcome();if(!w.negotiatedCapabilities.contains("configStateQuery")){blocked(id,"PUBLICATION_BATCH_STATE_CAPABILITY_REQUIRED");return;}
    integration::forward_::ConfigStateQuery request{operationId(),b.projectId,node,w.instanceId,w.sessionEpoch};i->busy=true;i->waitingNode=node;const auto generation=++i->generation;auto *context=new QObject(this);auto *timeout=new QTimer(context);timeout->setSingleShot(true);
    connect(timeout,&QTimer::timeout,context,[this,id,context,generation]{auto i=m_drives.find(id);if(i!=m_drives.end()&&i->generation==generation)blocked(id,"PUBLICATION_BATCH_STATE_QUERY_TIMEOUT");context->deleteLater();});
    connect(session,&integration::forward_::ForwardTlsSession::configStateReceived,context,[this,id,node,ready,request,b,n,w,session,context,generation](const integration::forward_::ConfigState &state){if(!integration::forward_::ConfigStateCodec::matches(request,state.query))return;auto i=m_drives.find(id);if(i==m_drives.end()||i->generation!=generation){context->deleteLater();return;}i->busy=false;i->waitingNode.clear();
        if(!state.committed||state.actualRevision!=b.revisionId||state.publicationId!=n.task.publicationId||state.modelSha256!=n.task.modelSha256){session->revoke();blocked(id,"PUBLICATION_BATCH_ACTUAL_REVISION_UNKNOWN");context->deleteLater();return;}
        const bool isolated=pointDependencyPublication(n)||(!ready&&n.task.artifactFormat==u"legacy"&&w.negotiatedCapabilities.contains("pointDependencyIsolationV1"));
        if(isolated&&!w.negotiatedCapabilities.contains("pointDependencyIsolationV1")){session->revoke();blocked(id,"PUBLICATION_BATCH_DEPENDENCY_CAPABILITY_REQUIRED");context->deleteLater();return;}
        auto p=proof(b,n,w,ready?(isolated?"configurationApplied":"outputState"):"configState");
        if(isolated){p["schemaVersion"]=2;p["requiredCapability"]="pointDependencyIsolationV1";}
        if(ready){if(!isolated)p.insert("derivedCapability",w.negotiatedCapabilities.contains("derivedPointInputV1"));if(!session->releaseConfigStateRead(request)){blocked(id,"PUBLICATION_BATCH_STATE_RELEASE_FAILED");context->deleteLater();return;}}else session->revoke();persist(id,ready?"readyProof":"applied",node,p);context->deleteLater();});
    connect(session,&integration::forward_::ForwardTlsSession::closed,context,[this,id,context,generation]{auto i=m_drives.find(id);if(i!=m_drives.end()&&i->generation==generation&&i->busy)blocked(id,"PUBLICATION_BATCH_STATE_SESSION_CLOSED");context->deleteLater();});
    const bool sent=ready&&pointDependencyPublication(n)?session->queryConfigurationApplied(request):session->queryConfigState(request);
    if(!sent){i->busy=false;i->waitingNode.clear();context->deleteLater();if(!ready)blocked(id,"PUBLICATION_BATCH_STATE_QUERY_REJECTED");return;}timeout->start(5000);
}
}
