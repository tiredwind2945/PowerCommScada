#include "powercommscada/app/HistoryInputRouting.h"
#include "powercommscada/realtime/PointEvidencePlan.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/PointCheckpointService.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"

#include <QFile>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QLoggingCategory>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QThread>
#include <QSemaphore>
#include <QSet>
#include <QScopeGuard>
#include <algorithm>
#include <chrono>
#include <limits>
#include <powercomm/forwardwire/RecoveryObservation.h>

namespace powercommscada::app {
Q_LOGGING_CATEGORY(lcForwardIngress, "scada.forward.ingress")
Q_LOGGING_CATEGORY(observationDispatchTiming, "powercommscada.recovery.dispatchTiming", QtWarningMsg)
namespace {
#ifdef POWERCOMMSCADA_TEST_TWO_FRAME_DISPATCH
constexpr qsizetype DispatchFrameLimit = 2;
#else
constexpr qsizetype DispatchFrameLimit = PowerComm::ForwardWire::Recovery::MaximumGroupFrames;
#endif
static_assert(DispatchFrameLimit <= PowerComm::ForwardWire::Recovery::MaximumInFlightFrames);

qint64 observationMonotonicNanos()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
qint64 observationElapsedMicros(qint64 begin,qint64 end)
{
    return begin?((end-begin)/1000):qint64(-1);
}
void pipelineFailure(QStringView node, QStringView stage, QStringView code)
{
    qCWarning(lcForwardIngress).noquote()
        << QStringLiteral("Forward 持久交接失败：节点 %1，阶段 %2，代码 %3")
               .arg(node.toString(), stage.toString(), code.toString());
}

QByteArray credential(const QString &path)
{
    QFile file(path);
    constexpr qint64 maximum = 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() < 1
        || file.size() > maximum) return {};
    const QByteArray bytes = file.read(maximum + 1);
    return bytes.size() == file.size() ? bytes : QByteArray{};
}

bool usePartitionGuard(const transport::OutboundGuard &guard, const std::function<void()> &action)
{
    if(!guard)return false;
    try {return guard(action);} catch (...) {return false;}
}

} // namespace

ForwardIngress::ForwardIngress(QObject *parent) : QObject(parent)
{
    m_isolatedPartitionDrain.setInterval(10);
    connect(&m_isolatedPartitionDrain,&QTimer::timeout,this,[this] {
        if(!m_isolatedPartitionWorkers)return;
        // Invalidate a revoked/changed authority even if no further point
        // frames arrive. The guard reads only the captured in-memory proof.
        const auto active=m_activeNodes;
        for(auto node=active.cbegin();node!=active.cend();++node) {
            if(!node.value())continue;
            const auto guards=m_isolatedPartitionGuards.value(node.key());
            for(const auto &guard:guards)if(!usePartitionGuard(guard,[]{})) {
                pipelineFailure(node.key(),u"partition.authority",u"PARTITION_AUTHORITY_EXPIRED");
                node.value()->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                break;
            }
        }
        for(const auto &item:m_isolatedPartitionWorkers->takeResults()) {
            const auto session=m_activeNodes.value(item.nodeId);
            if(!session)continue;
            if(item.value.nodeProtocolError) {
                const auto *welcome=session->welcome();
                if (!welcome || welcome->sessionEpoch!=item.value.failureSessionEpoch
                    || welcome->instanceId!=item.value.failureInstanceId
                    || !m_isolatedPartitionWorkers->isCurrentRoute(item.nodeId,item.value.failureRouteVersion)) continue;
                pipelineFailure(item.nodeId,u"partition.consume",item.value.result.outcome == integration::forward_::PartitionFrameResult::Outcome::ConsumerFailed
                    ? u"PARTITION_CONSUMER_FAILED" : u"PARTITION_PROTOCOL_REJECTED");
                session->revoke(item.value.result.outcome == integration::forward_::PartitionFrameResult::Outcome::ConsumerFailed
                    ? integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed
                    : integration::forward_::ForwardSessionCloseReason::ProtocolRejected);continue;
            }
            if(!item.value.result.ack)continue;
            const auto &ack=*item.value.result.ack;const auto &id=ack.identity;
            const auto store=partitionedPointStore(item.nodeId,id.projectId);
            const auto cursor=store?store->cursor(id.partitionId):std::nullopt;
            const auto *welcome=session->welcome();
            if(!welcome || id.nodeId!=item.nodeId || !cursor
                || cursor->sessionEpoch!=id.sessionEpoch || cursor->incarnation!=id.incarnation
                || cursor->planSha256!=id.planSha256
                || welcome->expectedConfigRevisions.value(id.projectId)!=id.revisionId)continue;
            emit isolatedPartitionAckReadyForTests();
            const auto guard=m_isolatedPartitionGuards.value(item.nodeId).value(id.projectId);
            bool delivered=false;
            if(!usePartitionGuard(guard,[&]{delivered=session->sendIsolatedPartitionReply(ack);}) || !delivered) {
                session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);continue;
            }
            if(ack.kind==PowerComm::ForwardWire::PartitionDataKind::SnapshotAck && id.incarnation>1)
                qInfo().noquote()<<"PARTITION_RESYNC_ACK_SENT"<<id.partitionId<<"incarnation"<<id.incarnation;
            emit pointPartitionChanged(item.nodeId,id.projectId);
        }
    });
    m_observationFlush.setSingleShot(true);
    m_observationFlush.setTimerType(Qt::PreciseTimer);
    connect(&m_observationFlush,&QTimer::timeout,this,&ForwardIngress::dispatchObservations);
    m_observationPool.setMaxThreadCount(1);
    m_observationPool.setExpiryTimeout(-1);
    m_protocolEventPool.setMaxThreadCount(1);m_protocolEventPool.setExpiryTimeout(-1);
    m_bindingPool.setMaxThreadCount(1);
    m_bindingPool.setExpiryTimeout(-1);
    connect(&m_server, &transport::QtTlsFrameServer::peerConnected,
            this, &ForwardIngress::onPeer);
}

bool ForwardIngress::setPartitionHistoryFactory(PartitionHistoryFactory factory)
{
    if (QThread::currentThread()!=thread() || m_server.serverPort()!=0 || !factory) return false;
    m_partitionHistoryFactory=std::move(factory);return true;
}

bool ForwardIngress::enablePartitionTransport(integration::forward_::SharedPartitionFrameBudget budget)
{
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0||m_isolatedPartitionWorkers)return false;
    auto workers=std::make_shared<integration::forward_::SharedPartitionFrameWorkerGroup>(budget);
    if(!workers->valid())return false;m_isolatedPartitionWorkers=std::move(workers);return true;
}

bool ForwardIngress::setNodeTrustGuardFactory(NodeTrustGuardFactory factory)
{
    if (QThread::currentThread()!=thread() || m_server.serverPort()!=0 || !factory) return false;
    m_nodeTrustGuardFactory=std::move(factory); return true;
}

bool ForwardIngress::setIsolatedPartitionAuthorityGuardForTests(PartitionAuthorityGuardFactory factory)
{
    if(QThread::currentThread()!=thread() || m_server.serverPort()!=0 || !factory
        || m_isolatedNodeTrustLoading || m_isolatedNodeTrustProof)return false;
    m_isolatedPartitionAuthority=std::move(factory);return true;
}

bool ForwardIngress::loadIsolatedNodeTrustForTests(NodeTrustRepositoryFactory factory, QString project,
    QString node, QString revision, transport::OutboundGuard guard)
{
    if(QThread::currentThread()!=thread() || m_server.serverPort()!=0 || !m_isolatedPartitionWorkers
        || !factory || project.isEmpty() || node.isEmpty() || revision.isEmpty()
        || m_isolatedNodeTrustLoading || m_isolatedNodeTrustProof || m_isolatedPartitionAuthority
        || !usePartitionGuard(guard, []{}))return false;
    m_isolatedNodeTrustLoading=true;
    const auto generation=m_bindingGeneration;
    m_bindingPool.start([this,factory=std::move(factory),project=std::move(project),node=std::move(node),
                         revision=std::move(revision),guard=std::move(guard),generation] {
        std::optional<identity::ForwardNodeCredential> credential;
        try {
            auto repository=factory();
            if(repository) {
                auto loaded=repository->find(node);
                if(loaded && loaded.value())credential=*loaded.value();
            }
        } catch (...) { credential.reset(); }
        QMetaObject::invokeMethod(this,[this,project,node,revision,guard,generation,credential=std::move(credential)]() mutable {
            if(generation!=m_bindingGeneration)return;
            m_isolatedNodeTrustLoading=false;
            bool installed=false;
            usePartitionGuard(guard,[&] {
                if(m_server.serverPort()!=0 || !credential || credential->nodeId!=node
                    || !credential->enabled || !credential->managed || !credential->rowVersion
                    || !credential->authzVersion || credential->machineIdentityId.isEmpty()
                    || credential->certificateSha256.size()!=64)return;
                int grants=0;
                for(const auto &grant:credential->grants)
                    if(grant.projectId==project && grant.enabled && grant.rowVersion
                        && grant.rowVersion<=credential->rowVersion)++grants;
                if(grants!=1)return;
                m_isolatedNodeTrustProof=IsolatedNodeTrustProof{*credential,project,revision,guard};
                m_isolatedPartitionAuthority=[guard,project,node,revision](QStringView p,QStringView n,QStringView r) {
                    return p==project && n==node && r==revision ? guard : transport::OutboundGuard{};
                };
                installed=true;
            });
            emit isolatedNodeTrustLoadedForTests(installed);
        },Qt::QueuedConnection);
    });
    return true;
}

bool ForwardIngress::setPartitionStartupTasks(QVector<project::PublicationTask> tasks){
    if(!m_partitionRuntime||m_server.serverPort()!=0||tasks.size()>16)return false;
    QSet<QString> nodes;for(const auto &task:tasks){if(!project::validatePublicationTask(task)||task.status!=project::PublicationTaskStatus::Completed||task.artifactFormat!=u"bundle_v1"||nodes.contains(task.nodeId))return false;nodes.insert(task.nodeId);}
    m_partitionStartup=std::move(tasks);return true;
}
bool ForwardIngress::configurePartitionRuntime(CommittedBundleRepositoryFactory factory,
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget,PartitionAuthorityGuardFactory authority,
    integration::forward_::SharedPartitionFrameBudget frameBudget)
{
    if(!m_nodeTrustGuardFactory||!authority||!factory||!budget||!budget->valid()
        ||QThread::currentThread()!=thread()||m_server.serverPort()!=0||m_partitionRuntime)return false;
    if(!enablePartitionTransport(frameBudget))return false;
    m_isolatedPartitionAuthority=std::move(authority);m_isolatedCommittedBundleFactory=std::move(factory);
    m_isolatedCommittedBundleBudget=std::move(budget);m_partitionRuntime=true;
    m_partitionAssemblyTimer.setInterval(250);
    disconnect(&m_partitionAssemblyTimer,nullptr,this,nullptr);
    disconnect(this,&ForwardIngress::isolatedCommittedPartitionRouteLoaded,this,nullptr);
    connect(&m_partitionAssemblyTimer,&QTimer::timeout,this,[this]{
        if(!m_partitionRuntime||m_isolatedCommittedBundleLoading||m_server.serverPort()==0)return;
        for(const auto &task:m_partitionPending){
            if(m_activeNodes.contains(task.nodeId))continue;
            if(loadCommittedPartitionRoute(task.publicationId,task.projectId,task.nodeId,task.revisionId,m_partitionRouteVersion)){
                ++m_partitionRouteVersion;break;
            }
        }
    });
    connect(this,&ForwardIngress::isolatedCommittedPartitionRouteLoaded,this,[this](const QString &id,bool installed){
        if(!m_partitionRuntime||!installed)return;
        for(auto it=m_partitionPending.begin();it!=m_partitionPending.end();++it)if(it->publicationId==id){m_partitionPending.erase(it);break;}
    });
    m_partitionAssemblyTimer.start();return true;
}
bool ForwardIngress::adoptCommittedPartition(const project::PublicationTask &task)
{
    if(!m_partitionRuntime||!project::validatePublicationTask(task)||task.status!=project::PublicationTaskStatus::Completed||task.artifactFormat!=u"bundle_v1")return false;
    for(auto peer=m_trustedPeers.begin();peer!=m_trustedPeers.end();++peer)if(peer->registration.nodeId==task.nodeId
        &&peer->registration.projectIds.size()==1&&peer->registration.projectIds.contains(task.projectId)){
        m_bindingLoadTickets.remove(peer.key()+'/'+task.projectId.toUtf8());
        auto &store=m_partitionedStores[task.nodeId][task.projectId];if(store)store->closeSession();store.reset();
        m_isolatedPartitionGuards[task.nodeId].remove(task.projectId);
        m_isolatedPartitionWorkers->fenceNode(task.nodeId);
        peer->trustedConfigRevisions.insert(task.projectId,task.revisionId);
        peer->publishedPointBindings.remove(task.projectId);peer->publishedHistoryPolicies.remove(task.projectId);
        peer->pointPartitions.remove(task.projectId);
        m_partitionPending.insert(task.nodeId,task);
        if(auto session=activeSession(task.nodeId))session->revoke(integration::forward_::ForwardSessionCloseReason::ConfigurationChanged);
        emit pointPartitionChanged(task.nodeId,task.projectId);return true;
    }
    return false;
}
bool ForwardIngress::setIsolatedCommittedBundleRepositoryForTests(CommittedBundleRepositoryFactory factory,
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget)
{
    if(QThread::currentThread()!=thread() || m_server.serverPort()!=0 || !factory || !budget || !budget->valid())return false;
    m_isolatedCommittedBundleFactory=std::move(factory);
    m_isolatedCommittedBundleBudget=std::move(budget);
    return true;
}

bool ForwardIngress::loadCommittedPartitionRoute(QString publicationId,QString projectId,
    QString nodeId,QString revisionId,quint64 version)
{
    if(QThread::currentThread()==thread() && m_server.serverPort()==0)
        m_isolatedCommittedStartupRequired=true;
    if(QThread::currentThread()!=thread()||!m_isolatedPartitionWorkers
        ||!m_isolatedCommittedBundleFactory||!m_isolatedCommittedBundleBudget||!m_isolatedPartitionAuthority
        ||m_isolatedCommittedBundleLoading||publicationId.isEmpty()||!version
        ||m_activeNodes.contains(nodeId)||m_isolatedPartitionWorkers->isCurrentRoute(nodeId,version))return false;
    transport::OutboundGuard authority;
    try {authority=m_isolatedPartitionAuthority(projectId,nodeId,revisionId);} catch (...) {return false;}
    if(!usePartitionGuard(authority,[]{}))return false;
    const bool startup=m_server.serverPort()==0;
    if(startup) {
        m_isolatedCommittedStartupRequired=true;
        m_isolatedStartupRoute.reset();
    } else {
        auto peer=m_trustedPeers.end();
        for(auto it=m_trustedPeers.begin();it!=m_trustedPeers.end();++it)
            if(it->registration.nodeId==nodeId){peer=it;break;}
        if(peer==m_trustedPeers.end()||peer->registration.projectIds.size()!=1
            ||!peer->registration.projectIds.contains(projectId)
            ||peer->trustedConfigRevisions.value(projectId)!=revisionId)return false;
    }
    m_isolatedCommittedBundleLoading=true;
    const auto generation=m_bindingGeneration;
    const auto factory=m_isolatedCommittedBundleFactory;
    const auto budget=m_isolatedCommittedBundleBudget;
    const auto workers=m_isolatedPartitionWorkers;
    const auto historyFactory=m_partitionHistoryFactory;
    const auto alarmBoundary=m_partitionAlarmBoundary;
    m_bindingPool.start([this,historyFactory,alarmBoundary,publicationId,projectId,nodeId,revisionId,version,generation,factory,budget,workers,startup,authority] {
        struct Prepared {
            project::PublicationTask task;
            PowerComm::ForwardWire::RuntimeBundleManifest manifest;
            std::shared_ptr<realtime::PartitionedPointStore> store;
        };
        std::optional<Prepared> prepared;
        bool registeredNew=false;
        try {
        auto repo=factory();
        if(repo) {
            auto loaded=repo->loadCommittedBundleBounded(publicationId,*budget);
            if(loaded && loaded.value().runtimeBundle) {
                auto source=loaded.takeValue();
                const auto &artifact=*source.runtimeBundle;
                const auto &task=source.task;
                const auto &manifest=artifact.bundle.manifest;
                const auto digest=QCryptographicHash::hash(
                    PowerComm::ForwardWire::encodeRuntimeBundleManifest(manifest),QCryptographicHash::Sha256).toHex();
                if(project::validatePublicationTask(task) && task.status==project::PublicationTaskStatus::Completed
                    && task.artifactFormat==QStringLiteral("bundle_v1") && task.publicationId==publicationId
                    && task.projectId==projectId && task.nodeId==nodeId && task.revisionId==revisionId
                    && task.sourceRowVersion==manifest.sourceRowVersion && task.artifactRowVersion==artifact.rowVersion
                    && manifest.projectId==projectId && manifest.nodeId==nodeId && manifest.revisionId==revisionId
                    && task.modelSha256==digest && budget->owns(artifact.publicationLease)
                    && PowerComm::ForwardWire::runtimePartitionPlanDigest(artifact.plan)==manifest.planSha256) {
                    QString error;
                    auto inputs=integration::forward_::FrameworkAppRuntimeModelBuilder{}.validatedBundleInputs(artifact.bundle,&error);
                    const project::PublicationCommittedBundleStamp stamp{publicationId,task.rowVersion,
                        source.projectRowVersion,source.revisionRowVersion,task.sourceRowVersion,
                        task.artifactRowVersion,digest,manifest.planSha256};
                    auto historyConsumer=inputs && historyFactory ? historyFactory(inputs->plan)
                        : std::optional<integration::forward_::PartitionFrameReceiver::DeltaConsumer>{integration::forward_::PartitionFrameReceiver::DeltaConsumer{}};
                    if(inputs && historyConsumer && PowerComm::ForwardWire::runtimePartitionPlanDigest(inputs->plan)==manifest.planSha256
                        && repo->verifyCommittedBundleStamp(stamp)) {
                        auto store=std::make_shared<realtime::PartitionedPointStore>(inputs->plan);
                        const realtime::PartitionWriterRoute route{projectId,revisionId,nodeId,version};
                        bool installed=workers->registerRoute(inputs->plan,inputs->bindings,route,store,*historyConsumer,alarmBoundary);
                        if(!installed && workers->retireFencedRoute(nodeId))
                            installed=workers->registerRoute(std::move(inputs->plan),std::move(inputs->bindings),route,store,*historyConsumer,alarmBoundary);
                        if(installed) {registeredNew=true;prepared=Prepared{task,manifest,std::move(store)};}
                    }
                }
            }
        }
        } catch (...) {
            // Repository/decoder failures cannot escape a QThreadPool task.
            // The route remains unavailable and the caller can retry.
            if(registeredNew)workers->fenceNode(nodeId);
            prepared.reset();
        }
        QMetaObject::invokeMethod(this,[this,publicationId,projectId,nodeId,revisionId,version,generation,workers,startup,authority,prepared=std::move(prepared)]() mutable {
            const bool current=generation==m_bindingGeneration && m_isolatedPartitionWorkers==workers;
            if(current)m_isolatedCommittedBundleLoading=false;
            bool installed=false;
            if(current && prepared)usePartitionGuard(authority,[&] {
            if(startup && m_server.serverPort()==0
                && workers->isCurrentRoute(nodeId,version)) {
                m_isolatedStartupRoute=IsolatedStartupRoute{prepared->task,prepared->manifest,prepared->store,version,authority};
                installed=true;
            } else if(!startup && !m_activeNodes.contains(nodeId)) {
                auto peer=m_trustedPeers.end();
                for(auto it=m_trustedPeers.begin();it!=m_trustedPeers.end();++it)
                    if(it->registration.nodeId==nodeId){peer=it;break;}
                if(peer!=m_trustedPeers.end() && peer->registration.projectIds.size()==1
                    && peer->registration.projectIds.contains(projectId)
                    && peer->trustedConfigRevisions.value(projectId)==revisionId
                    && workers->isCurrentRoute(nodeId,version)
                    && installCommittedPartitionStore(prepared->task,prepared->manifest,prepared->store)) {
                    m_isolatedPartitionGuards[nodeId].insert(projectId,authority);
                    peer->supportedOptionalCapabilities.insert(QStringLiteral("partitionedPointStreamV1"));
                    m_isolatedPartitionDrain.start();installed=true;
                }
            }
            });
            if(prepared&&!installed && workers->isCurrentRoute(nodeId,version))workers->fenceNode(nodeId);
            if(current)emit isolatedCommittedPartitionRouteLoaded(publicationId,installed);
        },Qt::QueuedConnection);
    });
    return true;
}

bool ForwardIngress::installIsolatedPartitionRouteForTests(const project::PublicationTask &task,
    const PowerComm::ForwardWire::RuntimeBundleManifest &manifest,
    PowerComm::ForwardWire::RuntimePartitionPlan plan,
    QHash<QString,integration::forward_::TrustedSnapshotBinding> bindings,
    std::shared_ptr<realtime::PartitionedPointStore> store,quint64 version)
{
    if(QThread::currentThread()!=thread()||!m_isolatedPartitionWorkers||!m_isolatedPartitionAuthority||!store||!version
        ||m_activeNodes.contains(task.nodeId))return false;
    auto peer=m_trustedPeers.end();
    for(auto it=m_trustedPeers.begin();it!=m_trustedPeers.end();++it)
        if(it->registration.nodeId==task.nodeId) {peer=it;break;}
    if(peer==m_trustedPeers.end()||peer->registration.projectIds.size()!=1
        ||!peer->registration.projectIds.contains(task.projectId))return false;
    const auto trusted=peer->publishedPointBindings.constFind(task.projectId);
    if(trusted==peer->publishedPointBindings.cend()||trusted->size()!=bindings.size())return false;
    for(auto it=bindings.cbegin();it!=bindings.cend();++it) {
        const auto expected=trusted->constFind(it.key());
        if(expected==trusted->cend()||expected->bindingId!=it->bindingId
            ||expected->channelId!=it->channelId||expected->sourceProtocol!=it->sourceProtocol
            ||expected->valueKind!=it->valueKind||expected->typeId!=it->typeId)return false;
    }
    transport::OutboundGuard authority;
    try {authority=m_isolatedPartitionAuthority(task.projectId,task.nodeId,task.revisionId);} catch (...) {return false;}
    bool installed=false;
    if(!usePartitionGuard(authority,[&]{
        if(!installCommittedPartitionStore(task,manifest,store))return;
        const realtime::PartitionWriterRoute route{task.projectId,task.revisionId,task.nodeId,version};
        bool registered=m_isolatedPartitionWorkers->registerRoute(plan,bindings,route,store);
        if(!registered && m_isolatedPartitionWorkers->retireFencedRoute(task.nodeId))
            registered=m_isolatedPartitionWorkers->registerRoute(std::move(plan),std::move(bindings),route,store);
        if(!registered){m_partitionedStores[task.nodeId][task.projectId].reset();return;}
        m_isolatedPartitionGuards[task.nodeId].insert(task.projectId,authority);
        peer->supportedOptionalCapabilities.insert("partitionedPointStreamV1");
        m_isolatedPartitionDrain.start();installed=true;
    }))return false;
    return installed;
}

bool openAuthenticatedPartitionStore(realtime::PartitionedPointStore &store,
    const integration::forward_::ForwardWelcome &welcome, QStringView reportedRevision)
{
    if (welcome.nodeId != store.nodeId()
        || welcome.expectedConfigRevisions.value(store.projectId()) != store.revisionId()
        || reportedRevision != store.revisionId()
        || !welcome.negotiatedCapabilities.contains(QStringLiteral("partitionedPointStreamV1"))
        || !store.openSession(welcome.instanceId, welcome.sessionEpoch)) {
        store.closeSession();
        return false;
    }
    return true;
}

bool ForwardIngress::setAlarmAnchorPersister(AlarmAnchorPersister persist)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() != 0) return false;
    m_alarmAnchorPersister = std::move(persist);
    return true;
}
std::optional<QHash<QString,history::HistoryRecordPolicy>> ForwardIngress::evidenceHistoryPolicies(const realtime::PointPartitionIdentity &identity)const{
    if(QThread::currentThread()!=thread())return {};
    for(const auto &peer:m_trustedPeers)if(peer.registration.nodeId==identity.nodeId){
        if(peer.trustedConfigRevisions.value(identity.projectId)!=identity.configRevision||!peer.publishedHistoryPolicies.contains(identity.projectId))return {};
        return peer.publishedHistoryPolicies.value(identity.projectId);
    }
    return {};
}
bool ForwardIngress::setPointEvidenceConsumer(PointEvidenceConsumer consumer)
{
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0)return false;
    m_pointEvidenceConsumer=std::move(consumer);
    return true;
}
bool ForwardIngress::setPointAckPressure(std::function<bool(bool)> pressure)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() != 0) return false;
    m_pointAckPressure = std::move(pressure);
    return true;
}
bool ForwardIngress::setRecoveryObservationPersister(RecoveryObservationPersister persist){
    if(!persist)return setValidatedRecoveryObservationPersister({});
    return setValidatedRecoveryObservationPersister([persist=std::move(persist)](const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch){
        return persist(PowerComm::ForwardWire::Recovery::encode(batch.object()));
    });
}
bool ForwardIngress::setValidatedRecoveryObservationPersister(ValidatedRecoveryObservationPersister persist){
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0)return false;
    m_groupedObservationPersistence=false;
    if(!persist){m_observationPersister={};return true;}
    m_observationPersister=[persist=std::move(persist)](const PowerComm::ForwardWire::Recovery::ValidatedGroup &group)->RecoveryObservationInputResult{
        auto batch=group.frames().first();
        for(qsizetype index=1;index<group.frameCount();++index)if(!batch.append(group.frames()[index]))return std::nullopt;
        return persist(batch);
    };return true;
}
bool ForwardIngress::setRecoveryObservationGroupPersister(ValidatedRecoveryObservationGroupPersister persist){
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0)return false;
    m_observationPersister=std::move(persist);m_groupedObservationPersistence=true;return true;
}
QJsonObject ForwardIngress::observationTransportStats()const{
    qsizetype deferredStreams=0;for(const auto &session:m_activeNodes)if(session)deferredStreams+=session->deferredObservationStreams();
    return {{"deferredStreams",qint64(deferredStreams)},{"pendingFrames",qint64(m_pendingObservations)},{"pendingBytes",qint64(m_pendingObservationBytes)},
        {"peakFrames",qint64(m_peakObservationFrames)},{"peakBytes",qint64(m_peakObservationBytes)},
        {"committedGroups",QString::number(m_observationGroups)},{"committedFrames",QString::number(m_observationFrames)},
        {"deferredGroups",QString::number(m_observationDeferredGroups)},{"deferredFrames",QString::number(m_observationDeferredFrames)},{"failures",QString::number(m_observationFailures)},{"overflows",QString::number(m_observationOverflows)}};
}
void ForwardIngress::enqueueObservations(QPointer<integration::forward_::ForwardTlsSession> session,QString node,
    const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch,qsizetype wireBytes){
    namespace R=PowerComm::ForwardWire::Recovery;
    if(!session||m_activeNodes.value(node)!=session||!m_observationPersister)return;
    if(m_pendingObservations>=R::MaximumPendingFrames||m_pendingObservationBytes+wireBytes>R::MaximumPendingBytes){
        ++m_observationOverflows;pipelineFailure(node,u"observation.enqueue",u"OBSERVATION_PENDING_BUDGET");
        session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);return;
    }
    ++m_pendingObservations;m_pendingObservationBytes+=wireBytes;
    m_peakObservationFrames=qMax(m_peakObservationFrames,m_pendingObservations);
    m_peakObservationBytes=qMax(m_peakObservationBytes,m_pendingObservationBytes);
    const bool timed=observationDispatchTiming().isDebugEnabled();
    const auto enqueuedNanos=timed?observationMonotonicNanos():0;
    m_observationQueue.append({session,std::move(node),batch,wireBytes,QDeadlineTimer(R::GroupWaitMilliseconds,Qt::PreciseTimer),enqueuedNanos});
    if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_ENQUEUE"<<"mono_ns"<<enqueuedNanos
        <<"records"<<batch.object()["records"].toArray().size()<<"bytes"<<wireBytes
        <<"queue_frames"<<m_observationQueue.size()<<"pending_frames"<<m_pendingObservations
        <<"group_in_flight"<<m_observationGroupInFlight;
    if (!m_observationGroupInFlight &&
        (!m_observationFlush.isActive() || m_observationQueue.size() >= DispatchFrameLimit))
        dispatchObservations();
}
void ForwardIngress::dispatchObservations(){
    namespace R=PowerComm::ForwardWire::Recovery;
    if(m_observationGroupInFlight)return;
    while(!m_observationQueue.isEmpty()){
        const auto &front=m_observationQueue.first();
        if(front.session&&m_activeNodes.value(front.node)==front.session)break;
        m_pendingObservationBytes-=front.bytes;--m_pendingObservations;m_observationQueue.removeFirst();
    }
    if(m_observationQueue.isEmpty())return;
    const bool timed=observationDispatchTiming().isDebugEnabled();
    // Start as soon as a full group is available for the first sender.
    // Selection still checks every contiguous frame, including legacy budgets.
    const auto &head = m_observationQueue.constFirst();
    const bool fullWindow = m_observationQueue.size() >= DispatchFrameLimit &&
        std::count_if(m_observationQueue.cbegin(), m_observationQueue.cend(),
            [&head](const auto &item) { return item.session == head.session && item.node == head.node; })
        >= DispatchFrameLimit;
    if(!fullWindow && !head.readyAfter.hasExpired()){
        if (m_observationFlush.isActive()) return;
        const auto remaining=int(qMax(qint64(1),m_observationQueue.first().readyAfter.remainingTime()));
        if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_WAIT"<<"mono_ns"<<observationMonotonicNanos()
            <<"remaining_ms"<<remaining<<"queue_frames"<<m_observationQueue.size();
        m_observationFlush.start(remaining);return;
    }
    m_observationFlush.stop();
    const auto dispatchNanos=timed?observationMonotonicNanos():0;
    const auto queueBefore=m_observationQueue.size();
    auto first=m_observationQueue.takeFirst();R::ValidatedGroup combined(first.batch);auto legacyCombined=first.batch;
    qsizetype frames=1,chargedBytes=first.bytes;
    auto newestEnqueuedNanos=first.enqueuedMonotonicNanos;
    qsizetype sameSessionBefore=1,otherSessionSkipped=0;
    if(timed)for(const auto &queued:m_observationQueue)if(queued.session==first.session&&queued.node==first.node)++sameSessionBefore;
    const char *selectionStop="queue_exhausted";
    // Select only a continuous prefix of this session's FIFO. Other sessions
    // retain their relative position and get the next turn after this group.
    for(qsizetype i=0;i<m_observationQueue.size();){
        if(frames>=DispatchFrameLimit){selectionStop="frame_budget";break;}
        const auto &next=m_observationQueue[i];
        if(next.session!=first.session||next.node!=first.node){++otherSessionSkipped;++i;continue;}
        if(!m_groupedObservationPersistence&&!legacyCombined.append(next.batch)){selectionStop="legacy_batch_budget_or_context";break;}
        if(chargedBytes+next.bytes>R::MaximumGroupBytes){selectionStop="wire_byte_budget";break;}
        if(!combined.append(next.batch)){
            selectionStop=combined.recordCount()+next.batch.object()["records"].toArray().size()>R::MaximumGroupRecords?"record_budget":
                combined.encodedSize()+next.batch.encodedSize()>R::MaximumGroupBytes?"canonical_byte_budget":"context_or_sequence";
            break;
        }
        newestEnqueuedNanos=next.enqueuedMonotonicNanos;
        chargedBytes+=next.bytes;++frames;m_observationQueue.removeAt(i);
    }
    const auto records=combined.recordCount();
    const auto enqueuedNanos=first.enqueuedMonotonicNanos;
    if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_SELECTED"<<"mono_ns"<<observationMonotonicNanos()
        <<"dispatch_ns"<<dispatchNanos<<"first_enqueue_ns"<<enqueuedNanos<<"last_enqueue_ns"<<newestEnqueuedNanos
        <<"enqueue_to_dispatch_us"<<observationElapsedMicros(enqueuedNanos,dispatchNanos)
        <<"newest_to_dispatch_us"<<observationElapsedMicros(newestEnqueuedNanos,dispatchNanos)
        <<"frames"<<frames<<"records"<<records<<"wire_bytes"<<chargedBytes
        <<"queue_before"<<queueBefore<<"queue_after"<<m_observationQueue.size()<<"same_session_before"<<sameSessionBefore
        <<"other_session_skipped"<<otherSessionSkipped<<"pending_frames"<<m_pendingObservations<<"stop"<<selectionStop;
    const auto persist=m_observationPersister;const auto generation=m_bindingGeneration;
    const auto target=first.session;const auto node=first.node;const auto stream=combined.streamId();
    m_observationGroupInFlight=true;
    m_observationPool.start([this,persist,combined=std::move(combined),generation,target,node,stream,frames,chargedBytes,records,timed,enqueuedNanos,dispatchNanos]{
        const auto workerNanos=timed?observationMonotonicNanos():0;
        if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_WORKER"<<"mono_ns"<<workerNanos<<"dispatch_ns"<<dispatchNanos
            <<"enqueue_to_worker_us"<<observationElapsedMicros(enqueuedNanos,workerNanos)
            <<"dispatch_to_worker_us"<<observationElapsedMicros(dispatchNanos,workerNanos)<<"frames"<<frames<<"records"<<records;
        RecoveryObservationInputResult receipt;
        const auto persistStartNanos=timed?observationMonotonicNanos():0;
        try{receipt=persist(combined);}catch(...){}
        const auto persistEndNanos=timed?observationMonotonicNanos():0;
        if(timed)qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_PERSISTED"<<"mono_ns"<<persistEndNanos<<"dispatch_ns"<<dispatchNanos
            <<"persist_us"<<observationElapsedMicros(persistStartNanos,persistEndNanos)
            <<"frames"<<frames<<"records"<<records<<"receipt"<<bool(receipt)<<"deferred"<<receipt.publishedSourceUnavailable;
        QMetaObject::invokeMethod(this,[this,receipt,generation,target,node,stream,frames,chargedBytes,records,timed,enqueuedNanos,dispatchNanos,persistEndNanos]{
            const auto callbackNanos=timed?observationMonotonicNanos():0;
            const char *outcome="obsolete_generation";
            const auto timingScope=qScopeGuard([&]{if(!timed)return;const auto completedNanos=observationMonotonicNanos();
                qCDebug(observationDispatchTiming)<<"RECOVERY_DISPATCH_COMPLETED"<<"mono_ns"<<completedNanos<<"dispatch_ns"<<dispatchNanos
                    <<"persist_to_callback_us"<<observationElapsedMicros(persistEndNanos,callbackNanos)
                    <<"callback_us"<<observationElapsedMicros(callbackNanos,completedNanos)
                    <<"enqueue_to_complete_us"<<observationElapsedMicros(enqueuedNanos,completedNanos)
                    <<"dispatch_to_complete_us"<<observationElapsedMicros(dispatchNanos,completedNanos)
                    <<"frames"<<frames<<"records"<<records<<"queue_after"<<m_observationQueue.size()
                    <<"pending_frames"<<m_pendingObservations<<"outcome"<<outcome;});
            if(generation!=m_bindingGeneration)return;
            m_pendingObservations-=frames;m_pendingObservationBytes-=chargedBytes;m_observationGroupInFlight=false;
            if(receipt.publishedSourceUnavailable){
                outcome="deferred";
                ++m_observationDeferredGroups;m_observationDeferredFrames+=frames;
                for(qsizetype i=0;i<m_observationQueue.size();){
                    const auto &queued=m_observationQueue[i];
                    if(queued.session!=target||queued.batch.object()["streamId"]!=QJsonValue(stream)){++i;continue;}
                    --m_pendingObservations;m_pendingObservationBytes-=queued.bytes;++m_observationDeferredFrames;m_observationQueue.removeAt(i);
                }
                if(target&&m_activeNodes.value(node)==target&&!target->deferRecoveryObservationInput(stream)){
                    outcome="defer_rejected";
                    ++m_observationFailures;pipelineFailure(node,u"observation.defer",u"OBSERVATION_DEFERRAL_REJECTED");target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                }
                dispatchObservations();return;
            }
            if(receipt){++m_observationGroups;m_observationFrames+=frames;}else ++m_observationFailures;
            outcome=receipt?"persisted_old_session":"failed_old_session";
            if(target&&m_activeNodes.value(node)==target){
                outcome="ack_accepted";
                if(!receipt||!target->completeRecoveryObservationInput(receipt->checkpointId,receipt->nextSequence)){
                    outcome=receipt?"ack_rejected":"persist_failed";
                    pipelineFailure(node,receipt?u"observation.input.ack":u"observation.input.persist",receipt?u"OBSERVATION_ACK_REJECTED":u"OBSERVATION_INPUT_REJECTED");
                    target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                }
            }
            dispatchObservations();
        },Qt::QueuedConnection);
    });
}
bool ForwardIngress::setObservationBoundaryPersister(ObservationBoundaryPersister persist){
    if(QThread::currentThread()!=thread()||m_server.serverPort()!=0)return false;m_observationBoundaryPersister=std::move(persist);return true;
}
void ForwardIngress::persistObservationBoundary(QPointer<integration::forward_::ForwardTlsSession> target,QString node,QJsonObject boundary,quint64 generation,QDeadlineTimer deadline){
    if(generation!=m_bindingGeneration)return;
    if(!target||m_activeNodes.value(node)!=target||deadline.hasExpired()){--m_pendingObservationBoundaries;if(target){pipelineFailure(node,u"observation.boundary",deadline.hasExpired()?u"RAW_PREFIX_DEADLINE":u"SESSION_CHANGED");target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);}return;}
    const auto persist=m_observationBoundaryPersister;
    m_observationPool.start([this,target,node,boundary,generation,deadline,persist]{
        auto result=persistence::DbResult<bool>::failure({persistence::DbErrorCode::Unavailable,{},QStringLiteral("OBSERVATION_BOUNDARY_FAILED"),true});
        try{result=persist(boundary);}catch(...){}
        QMetaObject::invokeMethod(this,[this,target,node,boundary,generation,deadline,result]{
            if(generation!=m_bindingGeneration)return;
            if(result&&!result.value()&&!deadline.hasExpired()&&target&&m_activeNodes.value(node)==target){QTimer::singleShot(25,this,[this,target,node,boundary,generation,deadline]{persistObservationBoundary(target,node,boundary,generation,deadline);});return;}
            --m_pendingObservationBoundaries;
            if(!target||m_activeNodes.value(node)!=target)return;
            if(!result||!result.value()){pipelineFailure(node,u"observation.boundary.persist",result?QStringView(u"RAW_PREFIX_DEADLINE"):QStringView(result.error().diagnosticCode));target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);}
            else if(!target->completeRecoveryObservationBoundary(boundary["boundaryId"].toString())){pipelineFailure(node,u"observation.boundary.ack",u"BOUNDARY_ACK_REJECTED");target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);}
        },Qt::QueuedConnection);
    });
}

bool ForwardIngress::setSupportedOptionalCapabilities(QSet<QString> capabilities)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() != 0
        || !(capabilities - integration::forward_::knownOptionalForwardCapabilities()).isEmpty()
        // The bundle protocol is not ready for production negotiation until
        // publication, partition routing and recovery are assembled together.
        || (!m_partitionRuntime && (capabilities.contains(QStringLiteral("runtimeBundleV1"))
        || capabilities.contains(QStringLiteral("partitionedPointStreamV1")))))
        return false;
    m_supportedOptionalCapabilities = std::move(capabilities);
    return true;
}

std::optional<QHash<QString, integration::forward_::TrustedSnapshotBinding>>
ForwardIngress::loadPublishedBindings(QStringView projectId, QStringView nodeId,
                                      QStringView revisionId, QString *error)
{
    struct Result {
        QSemaphore done;
        std::optional<QHash<QString,
            integration::forward_::TrustedSnapshotBinding>> bindings;
        QString error;
    };
    if (!m_bindingsLoader) {
        if (error) *error = QStringLiteral("已生效工程缺少可信点位加载器");
        return std::nullopt;
    }
    auto result = std::make_shared<Result>();
    const auto loader = m_bindingsLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    const QString revision = revisionId.toString();
    m_bindingPool.start([result, loader, project, node, revision] {
        result->bindings = loader(project, node, revision, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("已发布点位读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->bindings);
}

std::optional<QHash<QString, history::HistoryRecordPolicy>>
ForwardIngress::loadPublishedHistoryPolicies(
    QStringView projectId, QStringView nodeId, QStringView revisionId,
    QString *error)
{
    if (!m_historyPoliciesLoader) return QHash<QString, history::HistoryRecordPolicy>{};
    struct Result {
        QSemaphore done;
        std::optional<QHash<QString, history::HistoryRecordPolicy>> policies;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const auto loader = m_historyPoliciesLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    const QString revision = revisionId.toString();
    m_bindingPool.start([result, loader, project, node, revision] {
        result->policies = loader(project, node, revision, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("已发布历史策略读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->policies);
}

std::optional<realtime::PointCheckpoint> ForwardIngress::loadStoredCheckpoint(
    QStringView projectId, QStringView nodeId, QString *error)
{
    if (!m_checkpointLoader) return std::nullopt;
    struct Result {
        QSemaphore done;
        std::optional<realtime::PointCheckpoint> checkpoint;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const auto loader = m_checkpointLoader;
    const QString project = projectId.toString();
    const QString node = nodeId.toString();
    m_bindingPool.start([result, loader, project, node] {
        result->checkpoint = loader(project, node, &result->error);
        result->done.release();
    });
    if (!result->done.tryAcquire(1, 10000)) {
        if (error) *error = QStringLiteral("实时检查点读取超时");
        return std::nullopt;
    }
    if (error) *error = result->error;
    return std::move(result->checkpoint);
}

bool ForwardIngress::start(const AppConfig::ForwardIngressSettings &settings,
                           const QHash<QString, QString> &activeRevisions,
                           QString *error, PublishedBindingsLoader bindingsLoader,
                           CheckpointLoader checkpointLoader,
                           PointCheckpointService *checkpointService,
                           HistoryPoliciesLoader historyPoliciesLoader)
{
    if (m_server.serverPort() != 0 || !settings.enabled
        || settings.registrations.isEmpty()) {
        if (error) *error = QStringLiteral("Forward 监听配置或生命周期无效");
        return false;
    }
    if(m_isolatedCommittedStartupRequired
        && (!m_isolatedStartupRoute || m_isolatedCommittedBundleLoading || !m_isolatedPartitionWorkers
            || !m_isolatedPartitionWorkers->isCurrentRoute(m_isolatedStartupRoute->task.nodeId,
                                                             m_isolatedStartupRoute->version))) {
        if(error)*error=QStringLiteral("已提交分区启动证明不可用");
        return false;
    }
    if (!QStringList{"static_v1","database_v1"}.contains(settings.nodeTrustMode)
        || (settings.nodeTrustMode=="database_v1" && !m_nodeTrustGuardFactory)) {
        if(error)*error=QStringLiteral("节点数据库信任证明未装配"); return false;
    }
    const QByteArray certificate = credential(settings.serverCertificatePath);
    const QByteArray keyBytes = credential(settings.serverPrivateKeyPath);
    const QByteArray ca = credential(settings.caCertificatePath);
    QSslKey key(keyBytes, QSsl::Rsa, QSsl::Pem);
    if (key.isNull()) key = QSslKey(keyBytes, QSsl::Ec, QSsl::Pem);
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setProtocol(QSsl::TlsV1_3OrLater);
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls.setLocalCertificate(QSslCertificate(certificate, QSsl::Pem));
    tls.setPrivateKey(key);
    tls.setCaCertificates(QSslCertificate::fromData(ca, QSsl::Pem));
    QHostAddress address;
    if (!QSslSocket::supportsSsl() || !address.setAddress(settings.listenAddress)
        || tls.localCertificate().isNull() || key.isNull()
        || tls.caCertificates().isEmpty()) {
        if (error) *error = QStringLiteral("Forward TLS 凭据或监听地址无效");
        return false;
    }
    QHash<QByteArray, integration::forward_::TrustedForwardPeer> peers;
    QSet<QString> nodes;
    bool startupRouteMatched=false;
    m_bindingsLoader = std::move(bindingsLoader);
    m_checkpointLoader = std::move(checkpointLoader);
    m_historyPoliciesLoader = std::move(historyPoliciesLoader);
    m_checkpointService = checkpointService;
    for (const auto &registration : settings.registrations) {
        if(m_isolatedNodeTrustProof && registration.nodeId==m_isolatedNodeTrustProof->credential.nodeId) {
            const auto &proof=*m_isolatedNodeTrustProof;
            if(registration.machineIdentityId!=proof.credential.machineIdentityId
                || registration.certificateSha256!=proof.credential.certificateSha256.toLatin1()
                || registration.projectIds.size()!=1 || !registration.projectIds.contains(proof.projectId)
                || activeRevisions.value(proof.projectId)!=proof.revisionId
                || !usePartitionGuard(proof.guard,[]{})) {
                if(error)*error=QStringLiteral("节点机器身份、授权或修订不匹配");return false;
            }
        }
        if (registration.certificateSha256.size() != 64
            || registration.nodeId.isEmpty()
            || registration.machineIdentityId.isEmpty()
            || registration.projectIds.isEmpty()
            || peers.contains(registration.certificateSha256)
            || nodes.contains(registration.nodeId)) {
            if (error) *error = QStringLiteral("Forward 节点登记无效或重复");
            return false;
        }
        integration::forward_::TrustedForwardPeer peer;
        peer.supportedOptionalCapabilities = m_supportedOptionalCapabilities;
        if(!m_pointEvidenceConsumer)peer.supportedOptionalCapabilities.remove(QStringLiteral("pointDependencyIsolationV1"));
        if(m_protocolEventPersister)peer.supportedOptionalCapabilities.insert("protocolEventsV1");else peer.supportedOptionalCapabilities.remove("protocolEventsV1");
        peer.supportedOptionalCapabilities.insert(QStringLiteral("publicationQuiesceV1"));
        peer.supportedOptionalCapabilities.insert(QStringLiteral("largeSingleModelV1"));
        // Transport support belongs to this binary even without a raw writer.
        // The durable-input capabilities still require their actual persisters.
        peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationTransportV2"));
        if(m_observationPersister){peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationsV1"));peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationTransportV2"));peer.requiredCapabilities.insert(QStringLiteral("recoveryObservationTransportV2"));}
        else peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryObservationsV1"));
        if(m_observationPersister&&m_observationBoundaryPersister&&m_alarmAnchorPersister){peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationBoundariesV1"));peer.supportedOptionalCapabilities.insert(QStringLiteral("recoveryObservationsV2"));}
        else {
            peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryObservationBoundariesV1"));
            peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryObservationsV2"));
            peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryPointDisplayV1"));
            peer.supportedOptionalCapabilities.remove(QStringLiteral("recoveryPointPreviewV1"));
            peer.supportedOptionalCapabilities.remove(QStringLiteral("pointAckPreviewV1"));
        }
        if (m_alarmAnchorPersister)
            peer.supportedOptionalCapabilities.insert(QStringLiteral("alarmRecoveryAnchorV1"));
        else peer.supportedOptionalCapabilities.remove(QStringLiteral("alarmRecoveryAnchorV1"));
        peer.registration = {registration.nodeId, registration.machineIdentityId,
                             true, true,
                             QSet<QString>(registration.projectIds.begin(),
                                           registration.projectIds.end())};
        qsizetype publishedPoints = 0;
        for (const QString &projectId : peer.registration.projectIds) {
            const auto revision = activeRevisions.constFind(projectId);
            if (revision != activeRevisions.cend()) {
                peer.trustedConfigRevisions.insert(projectId, revision.value());
                if(m_isolatedCommittedStartupRequired && m_isolatedStartupRoute
                    && m_isolatedStartupRoute->task.nodeId==registration.nodeId
                    && m_isolatedStartupRoute->task.projectId==projectId) {
                    const auto &task=m_isolatedStartupRoute->task;
                    if(peer.registration.projectIds.size()!=1 || task.revisionId!=revision.value()
                        || task.status!=project::PublicationTaskStatus::Completed
                        || task.artifactFormat!=QStringLiteral("bundle_v1")) {
                        if(error)*error=QStringLiteral("已提交分区启动修订或节点登记不匹配");
                        return false;
                    }
                    startupRouteMatched=true;
                    peer.supportedOptionalCapabilities.insert(QStringLiteral("partitionedPointStreamV1"));
                    continue;
                }
                bool partitionStartup=false;
                for(const auto &task:m_partitionStartup)if(task.projectId==projectId&&task.nodeId==registration.nodeId){
                    if(task.revisionId!=revision.value()||peer.registration.projectIds.size()!=1){if(error)*error=QStringLiteral("分区启动节点修订不匹配");return false;}
                    m_partitionPending.insert(task.nodeId,task);m_partitionedStores[task.nodeId][task.projectId].reset();partitionStartup=true;break;
                }
                if(partitionStartup)continue;
                const auto bindings = loadPublishedBindings(
                    projectId, registration.nodeId, revision.value(), error);
                if (!bindings) return false;
                const auto policies = loadPublishedHistoryPolicies(
                    projectId, registration.nodeId, revision.value(), error);
                if (!policies) return false;
                for (auto policy = policies->cbegin(); policy != policies->cend(); ++policy)
                    if (!bindings->contains(policy.key())
                        || !history::validateHistoryRecordPolicy(policy.value())) {
                        if (error) *error = QStringLiteral("历史策略引用了非可信节点点位");
                        return false;
                    }
                publishedPoints += bindings->size();
                if (publishedPoints > MaximumPublishedPointsPerNode) {
                    if (error) *error = QStringLiteral("节点已发布点位超过接收容量");
                    return false;
                }
                peer.publishedPointBindings.insert(projectId, *bindings);
                peer.publishedHistoryPolicies.insert(projectId, *policies);
                auto partition = std::make_shared<realtime::PointPartitionStore>();
                QString checkpointError;
                const auto checkpoint = loadStoredCheckpoint(
                    projectId, registration.nodeId, &checkpointError);
                if (!checkpointError.isEmpty()) {
                    if (error) *error = checkpointError;
                    return false;
                }
                if (checkpoint && checkpoint->configRevision == revision.value()) {
                    realtime::PointPartitionSnapshot restored;
                    if (!realtime::validatePointCheckpoint(*checkpoint, &restored,
                                                           &checkpointError)) {
                        if (error) *error = checkpointError;
                        return false;
                    }
                    QSet<QString> trustedBindingIds;
                    for (auto it = bindings->cbegin(); it != bindings->cend(); ++it)
                        trustedBindingIds.insert(it->bindingId);
                    bool trusted = restored.identity.projectId == projectId
                        && restored.identity.nodeId == registration.nodeId
                        && restored.identity.configRevision == revision.value();
                    if (restored.coverage) {
                        QVector<PowerComm::ForwardWire::PointCoverageBinding> catalog;
                        catalog.reserve(bindings->size());
                        for (auto it = bindings->cbegin(); it != bindings->cend(); ++it)
                            catalog.append({it.key(), it->bindingId, it->channelId, it->sourceProtocol, it->valueKind, it->typeId});
                        trusted = trusted && restored.coverage->entries.size() == bindings->size()
                            && restored.coverage->catalogDigest == PowerComm::ForwardWire::pointCoverageCatalogDigest(
                                projectId, revision.value(), registration.nodeId, std::move(catalog));
                    }
                    for (auto it = restored.points.cbegin();
                         trusted && it != restored.points.cend(); ++it) {
                        const auto binding = bindings->constFind(it.key());
                        trusted = binding != bindings->cend()
                            && binding->bindingId == it->bindingId
                            && binding->channelId == it->channelId;
                    }
                    for (auto it = restored.sourceGenerations.cbegin();
                         trusted && it != restored.sourceGenerations.cend(); ++it)
                        trusted = trustedBindingIds.contains(it.key());
                    if (!trusted || !partition->restoreStale(std::move(restored),
                                                              &checkpointError)) {
                        if (error) *error = checkpointError.isEmpty()
                            ? QStringLiteral("实时检查点与当前已发布点位绑定不一致")
                            : checkpointError;
                        return false;
                    }
                }
                peer.pointPartitions.insert(projectId, std::move(partition));
            }
        }
        peers.insert(registration.certificateSha256, peer);
        nodes.insert(registration.nodeId);
    }
    if(m_isolatedCommittedStartupRequired && !startupRouteMatched) {
        if(error)*error=QStringLiteral("已提交分区启动证明不属于当前活动工程和节点");
        return false;
    }
    if (!m_connections.reset(nodes) || !m_channelStates.reset(nodes)) {
        if (error) *error = QStringLiteral("Forward节点连接观测容量无效");
        return false;
    }
    if (!m_server.listen(address, settings.port, tls)) {
        m_connections.reset();
        m_channelStates.reset();
        if (error) *error = QStringLiteral("Forward TLS 监听失败");
        return false;
    }
    m_trustedPeers = std::move(peers);
    if(m_isolatedCommittedStartupRequired) {
        const auto route=*m_isolatedStartupRoute;
        bool installed=false;
        const bool authorized=usePartitionGuard(route.authorityGuard,[&]{
            installed=installCommittedPartitionStore(route.task,route.manifest,route.store);
            if(installed)m_isolatedPartitionGuards[route.task.nodeId].insert(route.task.projectId,route.authorityGuard);
        });
        if(!authorized || !installed) {
            m_server.close();m_trustedPeers.clear();m_connections.reset();m_channelStates.reset();
            if(error)*error=QStringLiteral("已提交分区启动装配失败");
            return false;
        }
        m_isolatedStartupRoute.reset();
        m_isolatedPartitionDrain.start();
    }
    return true;
}

ForwardIngress::~ForwardIngress(){stop();}
void ForwardIngress::stop()
{
    m_partitionAssemblyTimer.stop();m_partitionPending.clear();m_partitionStartup.clear();m_partitionRuntime=false;
    m_isolatedPartitionDrain.stop();
    ++m_bindingGeneration;
    m_protocolEventPool.clear();
    m_isolatedNodeTrustLoading=false;
    if(m_isolatedNodeTrustProof) {
        m_isolatedNodeTrustProof.reset();
        m_isolatedPartitionAuthority={};
    }
    m_observationFlush.stop();m_observationQueue.clear();
    const auto sessions = m_activeNodes.values();
    for (const auto &session : sessions)
        if (session) session->revoke(integration::forward_::ForwardSessionCloseReason::ServiceStopped);
    if(m_isolatedPartitionWorkers){m_isolatedPartitionWorkers->stop();m_isolatedPartitionWorkers.reset();}
    m_isolatedPartitionGuards.clear();
    m_server.close();
    m_activeNodes.clear();
    for (const auto &projects : m_partitionedStores)
        for (const auto &store : projects) if (store) store->closeSession();
    m_partitionedStores.clear();
    m_trustedPeers.clear();
    m_connections.reset();
    m_channelStates.reset();
    m_bindingsLoader = {};
    m_checkpointLoader = {};
    m_historyPoliciesLoader = {};
    m_checkpointService = nullptr;
    m_protocolEventPool.waitForDone();m_pendingProtocolEvents=0;
    m_observationPool.waitForDone();
    m_bindingPool.waitForDone();
    m_isolatedCommittedBundleLoading = false;
    m_isolatedStartupRoute.reset();
    m_pendingBindingLoads = 0;
    m_bindingLoadTickets.clear();
    m_pendingEvents = 0;
    m_pendingObservations=0;m_pendingObservationBytes=0;m_observationGroupInFlight=false;
    m_pendingObservationBoundaries=0;
    m_pendingAnchors = 0;
}

QPointer<integration::forward_::ForwardTlsSession>
ForwardIngress::activeSession(QStringView nodeId) const
{
    if (QThread::currentThread() != thread()) return {};
    const auto session = m_activeNodes.value(nodeId.toString());
    return session && session->welcome() ? session
                                         : QPointer<integration::forward_::ForwardTlsSession>{};
}

realtime::PointPartitionMetrics ForwardIngress::pointStoreMetrics() const
{
    realtime::PointPartitionMetrics total;
    if (QThread::currentThread() != thread()) return total;
    for (const auto &peer : m_trustedPeers) for (const auto &partition : peer.pointPartitions) {
        if (!partition) continue;
        const auto metrics = partition->metrics();
        total.residentRoots += metrics.residentRoots; total.residentPages += metrics.residentPages;
        total.copiedPages += metrics.copiedPages; total.capacityRejections += metrics.capacityRejections;
        total.materializations += metrics.materializations;
    }
    return total;
}

ForwardIngress::PartitionStats ForwardIngress::partitionStats() const
{
    PartitionStats total;
    if (QThread::currentThread() != thread()) return total;
    for (const auto &projects : m_partitionedStores) {
        for (const auto &store : projects) {
            ++total.routes;
            if (!store) { ++total.unloadedRoutes; continue; }
            const auto s = store->status();
            total.status.partitions += s.partitions;
            total.status.current += s.current;
            total.status.stale += s.stale;
            total.status.missing += s.missing;
            total.status.points += s.points;
            total.status.applied += s.applied;
            total.status.rejected += s.rejected;
            total.status.resynchronizations += s.resynchronizations;
        }
    }
    return total;
}

realtime::PointPartitionView ForwardIngress::displayPointView(QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return {};
    const auto session = m_activeNodes.value(nodeId.toString());
    if (session && session->pointDisplayOnly(projectId)) return session->pointView(projectId);
    if (session) {
        const auto preview = session->handoffPreview(projectId);
        if (preview) return preview;
    }
    return pointView(nodeId, projectId);
}

realtime::PointPartitionView ForwardIngress::pointView(QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return {};
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId != nodeId) continue;
        const auto partition = it->pointPartitions.value(projectId.toString());
        return partition ? partition->readView() : realtime::PointPartitionView{};
    }
    return {};
}

bool ForwardIngress::installCommittedPartitionStore(const project::PublicationTask &task,
    const PowerComm::ForwardWire::RuntimeBundleManifest &manifest,
    std::shared_ptr<realtime::PartitionedPointStore> store)
{
    const auto manifestBytes = PowerComm::ForwardWire::encodeRuntimeBundleManifest(manifest);
    if (QThread::currentThread() != thread() || (store && !store->valid())
        || task.status != project::PublicationTaskStatus::Completed
        || task.artifactFormat != QStringLiteral("bundle_v1")
        || !project::validatePublicationTask(task)
        || manifestBytes.isEmpty() || manifest.projectId != task.projectId
        || manifest.nodeId != task.nodeId || manifest.revisionId != task.revisionId
        || manifest.sourceRowVersion != task.sourceRowVersion
        || QCryptographicHash::hash(manifestBytes, QCryptographicHash::Sha256).toHex() != task.modelSha256
        || (store && (manifest.planSha256 != store->planDigest()
            || store->projectId() != task.projectId || store->nodeId() != task.nodeId
            || store->revisionId() != task.revisionId))) return false;
    for (const auto &peer : m_trustedPeers) {
        if (peer.registration.nodeId != task.nodeId
            || !peer.registration.projectIds.contains(task.projectId)
            || peer.trustedConfigRevisions.value(task.projectId) != task.revisionId) continue;
        auto &existing = m_partitionedStores[task.nodeId][task.projectId];
        if (existing == store) return true;
        if (existing && existing != store) existing->closeSession();
        // A restored or prebuilt store cannot carry a current session across
        // publication. The authenticated session owner opens a fresh epoch.
        if (store) store->closeSession();
        existing = std::move(store);
        return true;
    }
    return false;
}

std::shared_ptr<realtime::PartitionedPointStore> ForwardIngress::partitionedPointStore(
    QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return {};
    return m_partitionedStores.value(nodeId.toString()).value(projectId.toString());
}

std::optional<std::shared_ptr<realtime::PartitionedPointStore>> ForwardIngress::partitionedPointRoute(
    QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return std::nullopt;
    const auto node = m_partitionedStores.constFind(nodeId.toString());
    if (node == m_partitionedStores.cend()) return std::nullopt;
    const auto project = node->constFind(projectId.toString());
    if (project == node->cend()) return std::nullopt;
    return project.value();
}

std::shared_ptr<const realtime::PointPartitionSnapshot>
ForwardIngress::pointSnapshot(QStringView nodeId, QStringView projectId) const
{
    if (QThread::currentThread() != thread()) return nullptr;
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId != nodeId) continue;
        const auto partition = it->pointPartitions.value(projectId.toString());
        return partition ? partition->readSnapshot() : nullptr;
    }
    return nullptr;
}

bool ForwardIngress::adoptCommittedBatch(const project::PublicationBatch &batch)
{
    if(!project::validatePublicationBatch(batch)||batch.status!=u"committed_waiting_ready")return false;
    QSet<QString> registered;
    for(const auto &peer:m_trustedPeers)if(peer.registration.projectIds.contains(batch.projectId))registered.insert(peer.registration.nodeId);
    for(const auto &n:batch.nodes)if(n.task.status!=project::PublicationTaskStatus::Completed||!registered.contains(n.task.nodeId)||n.appliedProof.isEmpty())return false;
    const bool partitioned=std::any_of(batch.nodes.cbegin(),batch.nodes.cend(),[](const auto &n){return n.task.artifactFormat==u"bundle_v1";});
    if(partitioned){
        // A mixed legacy/partition installation needs a separately validated
        // assembly; never let the legacy loader reopen its scope implicitly.
        for(const auto &n:batch.nodes)if(n.task.artifactFormat!=u"bundle_v1")return false;
        for(const auto &n:batch.nodes)if(!adoptCommittedPartition(n.task))return false;
        return true;
    }
    // The existing installation operation reloads every registered peer in the
    // project, each with that peer's own authoritative bindings and policies.
    return adoptCommittedSingleNode(batch.nodes.first().task);
}

bool ForwardIngress::queueCommittedBindingsLoad(QByteArray fingerprint, QString projectId,
    QString nodeId, QString revisionId, QString publicationNode,
    quint64 generation, quint64 ticket, int attempt)
{
    const QByteArray key=fingerprint+'/'+projectId.toUtf8();
    if(generation!=m_bindingGeneration || m_bindingLoadTickets.value(key)!=ticket || !m_bindingsLoader)
        return false;
    if(m_pendingBindingLoads>=MaximumPendingBindingLoads) {
        if(attempt>=5){
            qCWarning(lcForwardIngress).noquote()<<QStringLiteral("已发布点位归属刷新队列持续繁忙：工程 %1，节点 %2").arg(projectId,nodeId);
            if(nodeId==publicationNode)emit committedBindingsInstalled(projectId,revisionId,false);
            return false;
        }
        QTimer::singleShot(1000,this,[this,fingerprint,projectId,nodeId,revisionId,publicationNode,generation,ticket,attempt]{
            queueCommittedBindingsLoad(fingerprint,projectId,nodeId,revisionId,publicationNode,generation,ticket,attempt+1);
        });
        return true;
    }
    ++m_pendingBindingLoads;
    const auto loader=m_bindingsLoader;
    const auto policiesLoader=m_historyPoliciesLoader;
    m_bindingPool.start([this,generation,ticket,attempt,key,fingerprint,projectId,nodeId,revisionId,publicationNode,loader,policiesLoader]{
        QString error;
        const auto bindings=loader(projectId,nodeId,revisionId,&error);
        const auto policies=bindings && policiesLoader
            ? policiesLoader(projectId,nodeId,revisionId,&error)
            : std::optional<QHash<QString,history::HistoryRecordPolicy>>{QHash<QString,history::HistoryRecordPolicy>{}};
        QMetaObject::invokeMethod(this,[this,generation,ticket,attempt,key,fingerprint,projectId,nodeId,revisionId,publicationNode,bindings,policies,error]{
            if(generation!=m_bindingGeneration)return;
            --m_pendingBindingLoads;
            auto peer=m_trustedPeers.find(fingerprint);
            if(m_bindingLoadTickets.value(key)!=ticket || peer==m_trustedPeers.end()
                || peer->trustedConfigRevisions.value(projectId)!=revisionId)return;
            qsizetype total=bindings?bindings->size():MaximumPublishedPointsPerNode+1;
            for(auto current=peer->publishedPointBindings.cbegin();current!=peer->publishedPointBindings.cend();++current)
                if(current.key()!=projectId)total+=current.value().size();
            bool trustedPolicies=bindings && policies;
            if(trustedPolicies)for(auto it=policies->cbegin();it!=policies->cend();++it)
                if(!bindings->contains(it.key())||!history::validateHistoryRecordPolicy(it.value())){trustedPolicies=false;break;}
            const bool ready=trustedPolicies && total<=MaximumPublishedPointsPerNode;
            if(ready){
                peer->publishedPointBindings.insert(projectId,*bindings);
                peer->publishedHistoryPolicies.insert(projectId,*policies);
                m_bindingLoadTickets.remove(key);
            }else{
                qCWarning(lcForwardIngress).noquote()<<QStringLiteral("已发布点位归属刷新失败或容量超限：工程 %1，节点 %2，原因 %3")
                    .arg(projectId,nodeId,error.left(160));
            }
            if(nodeId==publicationNode)emit committedBindingsInstalled(projectId,revisionId,ready);
            if(auto session=m_activeNodes.value(nodeId))session->revoke(ready
                ? integration::forward_::ForwardSessionCloseReason::ConfigurationChanged
                : integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
            // Retry temporary source reads, while preserving the same committed
            // revision and preventing admission with missing trusted bindings.
            if(!ready && (!bindings || !policies) && attempt<5){
                static constexpr int delays[]{1000,2000,5000,10000,30000};
                QTimer::singleShot(delays[attempt],this,[this,fingerprint,projectId,nodeId,revisionId,publicationNode,generation,ticket,attempt]{
                    queueCommittedBindingsLoad(fingerprint,projectId,nodeId,revisionId,publicationNode,generation,ticket,attempt+1);
                });
            }
        },Qt::QueuedConnection);
    });
    return true;
}

bool ForwardIngress::adoptCommittedSingleNode(
    const project::PublicationTask &task)
{
    if (QThread::currentThread() != thread() || m_server.serverPort() == 0
        || task.status != project::PublicationTaskStatus::Completed
        // This path loads a legacy single-node binding snapshot and may open
        // the user scope on its completion. A partitioned artifact must not
        // take it until its own readiness and authority fences are wired.
        || task.artifactFormat != QStringLiteral("legacy")
        || !project::validatePublicationTask(task)) return false;
    bool registeredNode = false;
    for (auto it = m_trustedPeers.cbegin(); it != m_trustedPeers.cend(); ++it) {
        if (it->registration.nodeId == task.nodeId
            && it->registration.projectIds.contains(task.projectId)) {
            registeredNode = true;
            break;
        }
    }
    if (!registeredNode) return false;
    for (auto projects = m_partitionedStores.begin(); projects != m_partitionedStores.end(); ++projects) {
        auto old = projects->find(task.projectId);
        if (old == projects->end()) continue;
        auto guards=m_isolatedPartitionGuards.find(projects.key());
        if(guards!=m_isolatedPartitionGuards.end())guards->remove(task.projectId);
        if (old.value()) old.value()->closeSession();
        old.value().reset(); // Preserve the new-mode tombstone until a validated plan is installed.
    }
    bool queued = true;
    for (auto it = m_trustedPeers.begin(); it != m_trustedPeers.end(); ++it)
        if (it->registration.projectIds.contains(task.projectId)) {
            it->trustedConfigRevisions.insert(task.projectId, task.revisionId);
            it->publishedPointBindings.remove(task.projectId);
            it->publishedHistoryPolicies.remove(task.projectId);
            if (const auto partition = it->pointPartitions.value(task.projectId))
                partition->markStale();
            else
                it->pointPartitions.insert(task.projectId,
                    std::make_shared<realtime::PointPartitionStore>());
            emit pointStateChanged(it->registration.nodeId, task.projectId);
            emit pointPartitionChanged(it->registration.nodeId, task.projectId);
            const QByteArray fingerprint = it.key();
            const QByteArray key = fingerprint + '/' + task.projectId.toUtf8();
            if (m_nextBindingLoadTicket == std::numeric_limits<quint64>::max()) {
                queued = false;
                continue;
            }
            const quint64 ticket = ++m_nextBindingLoadTicket;
            m_bindingLoadTickets.insert(key, ticket);
            if (!queueCommittedBindingsLoad(fingerprint, task.projectId,
                    it->registration.nodeId, task.revisionId, task.nodeId,
                    m_bindingGeneration, ticket, 0))
                queued = false;
        }
    const auto sessions = m_activeNodes.values();
    for (const auto &session : sessions)
        if (session && session->welcome()
            && session->welcome()->expectedConfigRevisions.contains(task.projectId))
            session->revoke(integration::forward_::ForwardSessionCloseReason::ConfigurationChanged);
    return queued;
}

bool ForwardIngress::setConnectionObserver(ConnectionObserver observer)
{
    if (QThread::currentThread()!=thread() || m_server.serverPort()!=0) return false;
    m_connectionObserver=std::move(observer); return true;
}

void ForwardIngress::onPeer(transport::QtTlsFrameConnection *connection)
{
    if (m_nextEpoch == 0) {
        connection->close();
        return;
    }
    const auto epoch = m_nextEpoch++;
    auto *session = new integration::forward_::ForwardTlsSession(
        connection,
        [this](QByteArrayView fingerprint)
            -> std::optional<integration::forward_::TrustedForwardPeer> {
            const auto it = m_trustedPeers.constFind(fingerprint.toByteArray());
            if (it == m_trustedPeers.cend()) return std::nullopt;
            auto peer=it.value();
            for (const auto &projectId : peer.registration.projectIds) {
                const QByteArray key=it.key()+'/'+projectId.toUtf8();
                if (m_bindingLoadTickets.contains(key)
                    && !peer.publishedPointBindings.contains(projectId))
                    return std::nullopt;
            }
            if(m_partitionRuntime&&m_partitionPending.contains(peer.registration.nodeId))return std::nullopt;
            const auto partitionStores=m_partitionedStores.value(peer.registration.nodeId);
            for(auto store=partitionStores.cbegin();store!=partitionStores.cend();++store)
                if(store.value()&&store.value()->valid()&&peer.registration.projectIds.contains(store.key())
                    &&store.value()->projectId()==store.key()&&store.value()->nodeId()==peer.registration.nodeId
                    &&store.value()->revisionId()==peer.trustedConfigRevisions.value(store.key()))
                    peer.publishedChannelBindings.insert(store.key(),store.value()->inputChannelIds());
            if (m_nodeTrustGuardFactory) {
                peer.nodeTrustGuard=m_nodeTrustGuardFactory(peer.registration.nodeId);
                if (!peer.nodeTrustGuard) return std::nullopt;
            }
            return peer;
        }, epoch, this);
    if (m_pointAckPressure) session->setPointAckPressure(m_pointAckPressure);
    if(m_pointEvidenceConsumer)
        session->setPointEvidenceConsumer([this,session](const auto &batch,const auto &before)->realtime::EvidenceAdmissionResult{
            const auto *welcome=session->welcome();
            if(!welcome||welcome->nodeId!=batch.identity.nodeId
                ||activeSession(batch.identity.nodeId)!=session||!m_pointEvidenceConsumer)return false;
            return m_pointEvidenceConsumer(batch,before);
        });
    if(m_isolatedPartitionWorkers)
        session->setIsolatedPartitionReceiver([this](const integration::forward_::PartitionFrameSessionSnapshot &guard,QByteArray frame) {
            if(!m_isolatedPartitionWorkers)return false;
            const auto result=m_isolatedPartitionWorkers->submit(guard,std::move(frame));
            return result.status==integration::forward_::PartitionFrameSubmitStatus::Accepted
                ||result.status==integration::forward_::PartitionFrameSubmitStatus::PartitionResyncScheduled;
        });
    connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationWindowOverflow,this,[this]{++m_observationOverflows;});
    connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationDeferredFrameReceived,this,[this]{++m_observationDeferredFrames;});
    auto observedRevisions=std::make_shared<QHash<QString,QString>>();
    connect(session, &integration::forward_::ForwardTlsSession::admitted,
            this, [this, session, epoch, observedRevisions] {
        const auto *welcome = session->welcome();
        if (!welcome) return;
        const QString nodeId = welcome->nodeId;
        *observedRevisions=welcome->expectedConfigRevisions;
        if (auto previous = m_activeNodes.value(nodeId))
            previous->revoke(integration::forward_::ForwardSessionCloseReason::SessionReplaced);
        m_activeNodes.insert(nodeId, session);
        if (m_isolatedPartitionWorkers && m_partitionedStores.contains(nodeId)
            && !m_isolatedPartitionWorkers->prepareRouteForSession(nodeId)) {
            pipelineFailure(nodeId,u"partition.reconnect",u"PARTITION_ROUTE_NOT_DRAINED");
            // No event-loop wait: the peer retries after the bounded old work
            // has drained, preserving the prior Store as stale in the interim.
            session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
            return;
        }
        for (const auto &store : m_partitionedStores.value(nodeId)) {
            if (!store) continue; // A reserved route remains unavailable.
            const auto authority=m_isolatedPartitionGuards.value(nodeId).value(store->projectId());
            if (!usePartitionGuard(authority,[]{}) || welcome->sessionEpoch != epoch
                || !openAuthenticatedPartitionStore(*store, *welcome, session->reportedActualRevision())) {
                pipelineFailure(nodeId,u"partition.reconnect",u"PARTITION_STORE_OPEN_REJECTED");
                store->closeSession();
                session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                return;
            }
        }
        connect(session,&integration::forward_::ForwardTlsSession::protocolEventsReceived,this,[this,session,nodeId](const QJsonObject &batch){
            if(m_activeNodes.value(nodeId)!=session)return;
            if(!m_protocolEventPersister||m_pendingProtocolEvents>=16){++m_protocolRejected;session->completeProtocolEventInput(batch,false);return;}
            ++m_pendingProtocolEvents;const auto generation=m_bindingGeneration;const auto persist=m_protocolEventPersister;
            const QPointer<integration::forward_::ForwardTlsSession> target(session);
            m_protocolEventPool.start([this,persist,batch,generation,target,nodeId]{
                bool committed=false;try{committed=persist(batch);}catch(...){committed=false;}
                QMetaObject::invokeMethod(this,[this,batch,generation,target,nodeId,committed]{
                    if(generation!=m_bindingGeneration)return;--m_pendingProtocolEvents;
                    if(committed)m_protocolCommitted+=quint64(batch["events"].toArray().size());else ++m_protocolFailed;
                    if(!target||m_activeNodes.value(nodeId)!=target)return;
                    target->completeProtocolEventInput(batch,committed);
                },Qt::QueuedConnection);
            });
        });
        m_channelStates.begin(nodeId,epoch);
        connect(session,&integration::forward_::ForwardTlsSession::channelStatesReceived,this,[this,session,nodeId](const QJsonObject &batch,quint32 roundTrip){
            if(m_activeNodes.value(nodeId)!=session||!m_channelStates.accept(batch,roundTrip))return;
            if(m_channelObserver)m_channelObserver(batch["projectId"].toString(),batch["configRevision"].toString(),nodeId);
            if(m_networkObserver)m_networkObserver(batch,roundTrip);
        });
        connect(session,&integration::forward_::ForwardTlsSession::channelStateProbeExpired,this,[this,session,nodeId]{if(m_activeNodes.value(nodeId)==session)m_channelStates.probeExpired();});
        connect(session,&integration::forward_::ForwardTlsSession::channelStatesUnavailable,this,[this,session,nodeId,epoch]{
            if(m_activeNodes.value(nodeId)==session){m_channelStates.invalidate(nodeId,epoch,true);if(m_networkUnavailable)m_networkUnavailable(nodeId,epoch);}
        });
        m_connections.observe(nodeId, epoch, true, QDateTime::currentDateTimeUtc());
        if (m_connectionObserver)
            for (auto it=observedRevisions->cbegin();it!=observedRevisions->cend();++it)
                m_connectionObserver(it.key(),it.value(),nodeId,m_connections.read(nodeId));
        connect(session, &integration::forward_::ForwardTlsSession::pointSnapshotInstalled,
            this, [this, session, nodeId](const QString &projectId) {
                if (m_activeNodes.value(nodeId) == session) {
                    // Invalidate business readiness once at the display boundary.
                    // A long replay can carry thousands of subsequent display
                    // batches, none of which is a new business state transition.
                    if (session->pointDisplayOnly(projectId)) emit pointStateChanged(nodeId, projectId);
                    else emit alarmBoundaryAccepted(session->pointSnapshot(projectId));
                    emit pointPartitionChanged(nodeId, projectId);
                }
            });
        connect(session, &integration::forward_::ForwardTlsSession::eventBatchReceived,
            this, [this, session, nodeId](const QByteArray &payload) {
                if (m_activeNodes.value(nodeId) != session || !m_eventPersister
                    || m_pendingEvents >= 16) { session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed); return; }
                ++m_pendingEvents;
                const auto persist = m_eventPersister;
                const auto generation = m_bindingGeneration;
                const QPointer<integration::forward_::ForwardTlsSession> target(session);
                m_bindingPool.start([this, persist, payload, generation, target, nodeId] {
                    const auto receipt = persist(payload);
                    QMetaObject::invokeMethod(this, [this, receipt, generation, target, nodeId] {
                        if (generation != m_bindingGeneration) return;
                        --m_pendingEvents;
                        if (!target || m_activeNodes.value(nodeId) != target) return;
                        if (!receipt || !target->completeEventInput(receipt->checkpointId, receipt->nextSequence)) {
                            pipelineFailure(nodeId, receipt ? u"event.input.ack" : u"event.input.persist",
                                            receipt ? u"EVENT_ACK_REJECTED" : u"EVENT_INPUT_REJECTED");
                            target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                        }
                    }, Qt::QueuedConnection);
                });
            });
        connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationBatchReceived,this,
            [this,session,nodeId](const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch,qsizetype wireBytes){enqueueObservations(session,nodeId,batch,wireBytes);});
        connect(session,&integration::forward_::ForwardTlsSession::recoveryObservationBoundaryReceived,this,[this,session,nodeId](const QJsonObject &boundary){
            if(m_activeNodes.value(nodeId)!=session||!m_observationBoundaryPersister||m_pendingObservationBoundaries>=16){session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);return;}
            ++m_pendingObservationBoundaries;persistObservationBoundary(session,nodeId,boundary,m_bindingGeneration,QDeadlineTimer(8000));
        });
        connect(session, &integration::forward_::ForwardTlsSession::alarmAnchorReceived,
            this, [this, session, nodeId](const integration::forward_::AlarmRecoveryAnchor &anchor,
                std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot) {
                if (m_activeNodes.value(nodeId) != session || !m_alarmAnchorPersister || !snapshot
                    || m_pendingAnchors >= 16) { ++m_rejectedAnchors; pipelineFailure(nodeId,u"alarm.anchor.queue",m_pendingAnchors>=16?u"ANCHOR_QUEUE_FULL":!snapshot?u"ANCHOR_SNAPSHOT_MISSING":!m_alarmAnchorPersister?u"ANCHOR_PORT_UNAVAILABLE":u"SESSION_CHANGED");session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed); return; }
                ++m_pendingAnchors;
                const auto persist = m_alarmAnchorPersister;
                const auto generation = m_bindingGeneration;
                const QPointer<integration::forward_::ForwardTlsSession> target(session);
                m_bindingPool.start([this,persist,anchor,snapshot,generation,target,nodeId] {
                    bool committed = false;
                    try { committed = persist(anchor,*snapshot); } catch (...) { committed = false; }
                    QMetaObject::invokeMethod(this,[this,committed,anchor,generation,target,nodeId] {
                        if (generation != m_bindingGeneration) return;
                        --m_pendingAnchors;
                        if (!target || m_activeNodes.value(nodeId) != target) return;
                        if (!committed || !target->completeAlarmAnchor(anchor.identity.projectId,anchor.anchorId)) {
                            pipelineFailure(nodeId,committed?u"alarm.anchor.ack":u"alarm.anchor.persist",committed?u"ANCHOR_ACK_REJECTED":u"ANCHOR_CAPTURE_REJECTED");
                            ++m_failedAnchors; target->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                        }
                    },Qt::QueuedConnection);
                });
            });
        connect(session,
                &integration::forward_::ForwardTlsSession::pointStateChanged,
                this, [this, session, nodeId](const QString &projectId) {
            if (m_activeNodes.value(nodeId) == session) {
                const auto snapshot = session->pointView(projectId);
                if (session->pointDisplayOnly(projectId)) {
                    if (!snapshot || snapshot.availability() != realtime::PartitionAvailability::Current)
                        emit pointPartitionChanged(nodeId, projectId);
                    return;
                }
                if (snapshot && snapshot.availability()
                        == realtime::PartitionAvailability::Current
                    && m_checkpointService
                    && !m_checkpointService->submit(snapshot)) {
                    qCWarning(lcForwardIngress).noquote()
                        << QStringLiteral("实时检查点待写队列已满：节点 %1，工程 %2")
                               .arg(nodeId, projectId);
                    session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                    return;
                }
                emit pointStateChanged(nodeId, projectId);
            }
        });
        connect(session,&integration::forward_::ForwardTlsSession::pointEvidenceApplied,this,
            [this,session,nodeId](const realtime::PointEvidenceBatch &batch,const realtime::PointPartitionView &before){
                if(m_activeNodes.value(nodeId)!=session)return;
                const auto plan=realtime::planPointEvidence(batch,before);
                if(!plan){session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);return;}
                emit pointCoverageChanged(nodeId,batch.identity.projectId,plan->affected);
            });
        connect(session, &integration::forward_::ForwardTlsSession::pointPreviewApplied,
                this, [this, session, nodeId](const realtime::PointPartitionBatch &batch) {
            if (m_activeNodes.value(nodeId) == session) emit pointDisplayValuesChanged(batch);
        });
        connect(session,
                &integration::forward_::ForwardTlsSession::pointBatchApplied,
                this, [this, session, nodeId](
                    const realtime::PointPartitionBatch &batch) {
            if (m_activeNodes.value(nodeId) != session) return;
            if (session->pointDisplayOnly(batch.identity.projectId)) {
                emit pointDisplayValuesChanged(batch);
                return;
            }
            emit pointValuesChanged(batch);
            emit alarmBatchAccepted(batch);
            for (auto peer = m_trustedPeers.cbegin(); peer != m_trustedPeers.cend(); ++peer) {
                if (peer->registration.nodeId != nodeId) continue;
                const auto policies = peer->publishedHistoryPolicies.value(
                    batch.identity.projectId);
                if (hasRealtimeHistoryInput(batch, policies)) emit pointBatchAccepted(batch, policies);
                return;
            }
        });
    });
    connect(session, &integration::forward_::ForwardTlsSession::closed,
            this, [this, session, epoch, observedRevisions] {
        for (auto it = m_activeNodes.begin(); it != m_activeNodes.end();) {
            if (it.value() != session) { ++it; continue; }
            const QString nodeId = it.key();
            it = m_activeNodes.erase(it);
            if(m_isolatedPartitionWorkers)m_isolatedPartitionWorkers->fenceNode(nodeId);
            qCInfo(lcForwardIngress).noquote()
                << QStringLiteral("Forward 会话结束：节点 %1，代次 %2，原因 %3")
                       .arg(nodeId, QString::number(epoch),
                            integration::forward_::forwardSessionCloseReasonName(session->closeReason()));
            m_connections.observe(nodeId, epoch, false, QDateTime::currentDateTimeUtc(), session->closeReason());
            m_channelStates.invalidate(nodeId,epoch);
            const auto routes = m_partitionedStores.value(nodeId);
            for (auto it = routes.cbegin(); it != routes.cend(); ++it) {
                if (!it.value()) continue;
                it.value()->closeSession();
                emit pointStateChanged(nodeId, it.key());
                emit pointPartitionChanged(nodeId, it.key());
            }
            if (m_connectionObserver)
                for (auto scope=observedRevisions->cbegin();scope!=observedRevisions->cend();++scope)
                    m_connectionObserver(scope.key(),scope.value(),nodeId,m_connections.read(nodeId));
            for (auto peer = m_trustedPeers.cbegin();
                 peer != m_trustedPeers.cend(); ++peer) {
                if (peer->registration.nodeId != nodeId) continue;
                for (auto partition = peer->pointPartitions.cbegin();
                     partition != peer->pointPartitions.cend(); ++partition)
                    // Without a restored checkpoint the business partition
                    // may still be empty when an early display disconnects.
                    if (session->pointDisplayOnly(partition.key())
                        || (partition.value() && partition.value()->readView())) {
                        emit pointStateChanged(nodeId, partition.key());
                        emit pointPartitionChanged(nodeId, partition.key());
                    }
            }
        }
    });
}

} // namespace powercommscada::app
