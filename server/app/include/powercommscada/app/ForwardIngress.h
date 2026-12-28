#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/ForwardNodeConnectionMonitor.h"
#include "powercommscada/app/ForwardChannelStateMonitor.h"
#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include "powercommscada/integration/forward/SharedPartitionFrameWorkerGroup.h"
#include "powercommscada/project/PublicationTask.h"
#include "powercommscada/project/PublicationBatch.h"
#include "powercommscada/project/IPublicationTaskRepository.h"
#include "powercommscada/identity/ForwardNodeTrust.h"
#include "powercommscada/realtime/PointCheckpoint.h"
#include "powercommscada/realtime/PartitionedPointStore.h"
#include <powercomm/forwardwire/RuntimeBundle.h>
#include "powercommscada/transport/QtTlsFrameServer.h"
#include "powercommscada/transport/HttpTypes.h"

#include "powercommscada/event/IEventInboxRepository.h"
#include "powercommscada/alarm/IRecoveryObservationRepository.h"
#include "RecoveryObservationInput.h"
#include <QHash>
#include <QPointer>
#include <QThreadPool>
#include <QDeadlineTimer>
#include <QTimer>
#include <functional>

namespace powercommscada::app {
class PointCheckpointService;

// Called only for the currently admitted TLS session. A denied handshake
// invalidates its store and never establishes a session from frame contents.
bool openAuthenticatedPartitionStore(realtime::PartitionedPointStore &,
    const integration::forward_::ForwardWelcome &, QStringView reportedRevision);

// Deployment trust bounds admission only. No publication authority or data
// revision is inferred from these records.
class ForwardIngress final : public QObject
{
    Q_OBJECT
public:
    // Aggregate trusted bindings across all projects registered to one node.
    // Keep this aligned with the snapshot and point-store admission budgets.
    static constexpr qsizetype MaximumPublishedPointsPerNode = 200000;
    static constexpr qsizetype MaximumPendingBindingLoads = 64;
    using PublishedBindingsLoader = std::function<std::optional<
        QHash<QString, integration::forward_::TrustedSnapshotBinding>>(
            QStringView projectId, QStringView nodeId,
            QStringView revisionId, QString *error)>;
    using CheckpointLoader = std::function<std::optional<realtime::PointCheckpoint>(
        QStringView projectId, QStringView nodeId, QString *error)>;
    using HistoryPoliciesLoader = std::function<std::optional<
        QHash<QString, history::HistoryRecordPolicy>>(
            QStringView projectId, QStringView nodeId,
            QStringView revisionId, QString *error)>;
    using ProtocolEventPersister=std::function<bool(const QJsonObject &)>;
    void setProtocolEventPersister(ProtocolEventPersister p){m_protocolEventPersister=std::move(p);}
    QJsonObject protocolEventStats()const{return {{"pending",m_pendingProtocolEvents},{"committed",QString::number(m_protocolCommitted)},{"failed",QString::number(m_protocolFailed)},{"capacityRejected",QString::number(m_protocolRejected)}};}
    using EventPersister = std::function<std::optional<event::EventReceipt>(const QByteArray &)>;
    void setEventPersister(EventPersister persist) { m_eventPersister = std::move(persist); }
    using RecoveryObservationPersister=std::function<RecoveryObservationInputResult(const QByteArray &)>;
    // Byte callbacks are retained for older integrations. Production passes
    // validated values through the worker boundary without encoding them again.
    bool setRecoveryObservationPersister(RecoveryObservationPersister);
    bool setValidatedRecoveryObservationPersister(ValidatedRecoveryObservationPersister);
    bool setRecoveryObservationGroupPersister(ValidatedRecoveryObservationGroupPersister);
    using ObservationBoundaryPersister=std::function<persistence::DbResult<bool>(const QJsonObject &)>;
    bool setObservationBoundaryPersister(ObservationBoundaryPersister);
    using AlarmAnchorPersister = std::function<bool(const integration::forward_::AlarmRecoveryAnchor &,
        const realtime::PointPartitionSnapshot &)>;
    bool setAlarmAnchorPersister(AlarmAnchorPersister persist);
    using PointEvidenceConsumer = integration::forward_::ForwardTlsSession::PointEvidenceConsumer;
    // The composition root must install all business FIFO/fence admission in
    // this callback. Frozen while listening; not an automatic capability grant.
    bool setPointEvidenceConsumer(PointEvidenceConsumer);
    bool setPointAckPressure(std::function<bool(bool)>);
    // Configuration is frozen while listening. Anchor support is additionally
    // derived from the actual persister, never just this advertised set.
    bool setSupportedOptionalCapabilities(QSet<QString> capabilities);
    // Explicitly isolated test composition only; never enabled by Application.
    bool enableIsolatedPartitionTransportForTests() { return enablePartitionTransport(); }
    using PartitionAuthorityGuardFactory = std::function<transport::OutboundGuard(
        QStringView projectId, QStringView nodeId, QStringView revisionId)>;
    // A fixture must explicitly inject its authorization proof. Production uses
    // configurePartitionRuntime and additionally requires dynamic node trust.
    bool setIsolatedPartitionAuthorityGuardForTests(PartitionAuthorityGuardFactory);
    using NodeTrustRepositoryFactory = std::function<std::unique_ptr<identity::IForwardNodeTrustRepository>()>;
    using NodeTrustGuardFactory = std::function<transport::OutboundGuard(QStringView nodeId)>;
    bool setNodeTrustGuardFactory(NodeTrustGuardFactory);
    // The captured guard must be acquired before this asynchronous read and
    // invalidated by every node-trust mutation. This is not a production API.
    bool loadIsolatedNodeTrustForTests(NodeTrustRepositoryFactory, QString projectId,
        QString nodeId, QString revisionId, transport::OutboundGuard);
    bool installIsolatedPartitionRouteForTests(const project::PublicationTask &,
        const PowerComm::ForwardWire::RuntimeBundleManifest &,
        PowerComm::ForwardWire::RuntimePartitionPlan,
        QHash<QString, integration::forward_::TrustedSnapshotBinding>,
        std::shared_ptr<realtime::PartitionedPointStore>, quint64 routeVersion);
    // The factory opens its repository on the assembly worker; caller-supplied
    // IDs are selectors, never authority. Production assembly is opt-in.
    using CommittedBundleRepositoryFactory = std::function<std::unique_ptr<project::IPublicationTaskRepository>()>;
    bool setPartitionStartupTasks(QVector<project::PublicationTask>);
    bool configurePartitionRuntime(CommittedBundleRepositoryFactory,
        std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget>,PartitionAuthorityGuardFactory,
        integration::forward_::SharedPartitionFrameBudget = {});
    bool setIsolatedCommittedBundleRepositoryForTests(CommittedBundleRepositoryFactory,
        std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget>);
    bool loadIsolatedCommittedPartitionRouteForTests(QString publicationId, QString projectId,
        QString nodeId, QString revisionId, quint64 routeVersion) {
        return loadCommittedPartitionRoute(std::move(publicationId),std::move(projectId),std::move(nodeId),std::move(revisionId),routeVersion);
    }
    using PartitionHistoryFactory = std::function<std::optional<integration::forward_::PartitionFrameReceiver::DeltaConsumer>(const PowerComm::ForwardWire::RuntimePartitionPlan &)>;
    bool setPartitionHistoryFactory(PartitionHistoryFactory);
    void setPartitionAlarmBoundary(integration::forward_::PartitionFrameReceiver::BoundaryConsumer consumer) {
        m_partitionAlarmBoundary=std::move(consumer);
    }
    using ConnectionObserver = std::function<void(const QString &, const QString &, const QString &, const ForwardNodeConnectionObservation &)>;
    bool setConnectionObserver(ConnectionObserver observer);
    explicit ForwardIngress(QObject *parent = nullptr);
    ~ForwardIngress() override;
    bool start(const AppConfig::ForwardIngressSettings &settings,
               const QHash<QString, QString> &activeRevisions,
               QString *error,
               PublishedBindingsLoader bindingsLoader = {},
               CheckpointLoader checkpointLoader = {},
               PointCheckpointService *checkpointService = nullptr,
               HistoryPoliciesLoader historyPoliciesLoader = {});
    void stop();
    void setChannelObserver(std::function<void(const QString &,const QString &,const QString &)> observer) { m_channelObserver=std::move(observer); }
    void setNetworkObserver(std::function<void(const QJsonObject &,quint32)> observer,
        std::function<void(const QString &,quint64)> unavailable={}){m_networkObserver=std::move(observer);m_networkUnavailable=std::move(unavailable);}
    ForwardNodeConnectionObservation nodeConnection(QStringView node) const { return m_connections.read(node); }
    QJsonObject channelState(QStringView node,QStringView project,QStringView revision,QStringView channel) const
    { return m_channelStates.read(node,project,revision,channel); }
    QJsonObject forwardingState(QStringView node,QStringView project,QStringView revision)const {return m_channelStates.runtime(node,project,revision);}
    ForwardChannelStateMonitor::Stats channelStateStats()const{return m_channelStates.stats();}
    quint16 listeningPort() const { return m_server.serverPort(); }
    QPointer<integration::forward_::ForwardTlsSession> activeSession(
        QStringView nodeId) const;
    realtime::PointPartitionView displayPointView(QStringView nodeId, QStringView projectId) const;
    realtime::PointPartitionView pointView(QStringView nodeId, QStringView projectId) const;
    // Only the committed publication owner may reserve or install a frozen
    // plan. A null store reserves a fail-closed route while loading the plan.
    // Receiving data cannot create or replace a route.
    bool installCommittedPartitionStore(const project::PublicationTask &,
        const PowerComm::ForwardWire::RuntimeBundleManifest &,
        std::shared_ptr<realtime::PartitionedPointStore>);
    std::shared_ptr<realtime::PartitionedPointStore> partitionedPointStore(
        QStringView nodeId, QStringView projectId) const;
    std::optional<std::shared_ptr<realtime::PartitionedPointStore>> partitionedPointRoute(
        QStringView nodeId, QStringView projectId) const;
    struct PartitionStats {
        qsizetype routes = 0, unloadedRoutes = 0;
        realtime::PartitionedPointStatus status;
    };
    PartitionStats partitionStats() const;
    realtime::PointPartitionMetrics pointStoreMetrics() const;
    std::shared_ptr<const realtime::PointPartitionSnapshot> pointSnapshot(
        QStringView nodeId, QStringView projectId) const;
    qsizetype pendingBindingLoads() const { return m_pendingBindingLoads; }
    qsizetype pendingAlarmAnchors() const { return m_pendingAnchors; }
    quint64 rejectedAlarmAnchors() const { return m_rejectedAnchors; }
    quint64 failedAlarmAnchors() const { return m_failedAnchors; }
    QJsonObject observationTransportStats() const;
    // Called on the ingress thread only after the single-node database commit
    // returns a durable Completed task. Existing sessions must re-handshake.
    bool adoptCommittedSingleNode(const project::PublicationTask &task);
    bool adoptCommittedBatch(const project::PublicationBatch &batch);
    std::optional<QHash<QString,history::HistoryRecordPolicy>> evidenceHistoryPolicies(
        const realtime::PointPartitionIdentity &) const;

signals:
    void isolatedCommittedPartitionRouteLoaded(const QString &publicationId, bool installed);
    // Test hook, emitted only for the explicitly enabled isolated receiver.
    void isolatedPartitionAckReadyForTests();
    void isolatedNodeTrustLoadedForTests(bool loaded);
    void committedBindingsInstalled(const QString &projectId, const QString &revisionId, bool ready);
    void alarmBoundaryAccepted(std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot);
    void alarmBatchAccepted(const realtime::PointPartitionBatch &batch);
    void pointStateChanged(const QString &nodeId, const QString &projectId);
    // Display invalidation distinguishes complete partition transitions from
    // accepted point deltas; event/alarm consumers retain their original FIFO.
    void pointPartitionChanged(const QString &nodeId, const QString &projectId);
    void pointValuesChanged(const realtime::PointPartitionBatch &batch);
    void pointDisplayValuesChanged(const realtime::PointPartitionBatch &batch);
    void pointCoverageChanged(const QString &nodeId,const QString &projectId,const QSet<QString> &pointIds);
    // 仅当前节点会话成功应用的原始增量；消费者必须自行异步持久化。
    void pointBatchAccepted(
        const realtime::PointPartitionBatch &batch,
        const QHash<QString, history::HistoryRecordPolicy> &policies);

private:
    bool queueCommittedBindingsLoad(QByteArray fingerprint, QString projectId, QString nodeId,
                                    QString revisionId, QString publicationNode,
                                    quint64 generation, quint64 ticket, int attempt);
    bool enablePartitionTransport(integration::forward_::SharedPartitionFrameBudget = {});
    bool loadCommittedPartitionRoute(QString publicationId,QString projectId,QString nodeId,QString revisionId,quint64 routeVersion);
    void enqueueObservations(QPointer<integration::forward_::ForwardTlsSession>,QString node,
        const PowerComm::ForwardWire::Recovery::ValidatedBatch &,qsizetype wireBytes);
    void dispatchObservations();
    void persistObservationBoundary(QPointer<integration::forward_::ForwardTlsSession>,QString node,QJsonObject,quint64 generation,QDeadlineTimer);
    void onPeer(transport::QtTlsFrameConnection *connection);
    std::optional<QHash<QString, integration::forward_::TrustedSnapshotBinding>>
    loadPublishedBindings(QStringView projectId, QStringView nodeId,
                          QStringView revisionId, QString *error);
    std::optional<QHash<QString, history::HistoryRecordPolicy>>
    loadPublishedHistoryPolicies(QStringView projectId, QStringView nodeId,
                                 QStringView revisionId, QString *error);
    std::optional<realtime::PointCheckpoint> loadStoredCheckpoint(
        QStringView projectId, QStringView nodeId, QString *error);

    ForwardNodeConnectionMonitor m_connections;
    ForwardChannelStateMonitor m_channelStates;
    std::function<void(const QString &,const QString &,const QString &)> m_channelObserver;
    std::function<void(const QJsonObject &,quint32)> m_networkObserver;
    std::function<void(const QString &,quint64)> m_networkUnavailable;
    ConnectionObserver m_connectionObserver;
    ProtocolEventPersister m_protocolEventPersister;
    QThreadPool m_protocolEventPool;
    int m_pendingProtocolEvents=0;
    quint64 m_protocolCommitted=0,m_protocolFailed=0,m_protocolRejected=0;
    EventPersister m_eventPersister;
    ValidatedRecoveryObservationGroupPersister m_observationPersister;
    bool m_groupedObservationPersistence=false;
    qsizetype m_pendingObservations=0;
    struct PendingObservation {
        QPointer<integration::forward_::ForwardTlsSession> session;
        QString node;PowerComm::ForwardWire::Recovery::ValidatedBatch batch;
        qsizetype bytes=0;QDeadlineTimer readyAfter;
        qint64 enqueuedMonotonicNanos=0;
    };
    QList<PendingObservation> m_observationQueue;
    // Stream prefixes and their boundaries share a serial, thread-affine writer.
    QThreadPool m_observationPool;
    QTimer m_observationFlush;
    bool m_observationGroupInFlight=false;
    qsizetype m_pendingObservationBytes=0,m_peakObservationFrames=0,m_peakObservationBytes=0;
    quint64 m_observationGroups=0,m_observationFrames=0,m_observationFailures=0,m_observationOverflows=0,m_observationDeferredGroups=0,m_observationDeferredFrames=0;
    ObservationBoundaryPersister m_observationBoundaryPersister;
    qsizetype m_pendingObservationBoundaries=0;
    AlarmAnchorPersister m_alarmAnchorPersister;
    PointEvidenceConsumer m_pointEvidenceConsumer;
    std::function<bool(bool)> m_pointAckPressure;
    QSet<QString> m_supportedOptionalCapabilities;
    std::shared_ptr<integration::forward_::SharedPartitionFrameWorkerGroup> m_isolatedPartitionWorkers;
    PartitionAuthorityGuardFactory m_isolatedPartitionAuthority;
    struct IsolatedNodeTrustProof {
        identity::ForwardNodeCredential credential;
        QString projectId, revisionId;
        transport::OutboundGuard guard;
    };
    std::optional<IsolatedNodeTrustProof> m_isolatedNodeTrustProof;
    bool m_isolatedNodeTrustLoading = false;
    NodeTrustGuardFactory m_nodeTrustGuardFactory;
    QHash<QString,QHash<QString,transport::OutboundGuard>> m_isolatedPartitionGuards;
    PartitionHistoryFactory m_partitionHistoryFactory;
    integration::forward_::PartitionFrameReceiver::BoundaryConsumer m_partitionAlarmBoundary;
    CommittedBundleRepositoryFactory m_isolatedCommittedBundleFactory;
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> m_isolatedCommittedBundleBudget;
    bool m_isolatedCommittedBundleLoading = false;
    bool m_partitionRuntime = false;
    QTimer m_partitionAssemblyTimer;
    quint64 m_partitionRouteVersion = 1;
    QHash<QString,project::PublicationTask> m_partitionPending;
    QVector<project::PublicationTask> m_partitionStartup;
    bool adoptCommittedPartition(const project::PublicationTask &);
    struct IsolatedStartupRoute {
        project::PublicationTask task;
        PowerComm::ForwardWire::RuntimeBundleManifest manifest;
        std::shared_ptr<realtime::PartitionedPointStore> store;
        quint64 version = 0;
        transport::OutboundGuard authorityGuard;
    };
    bool m_isolatedCommittedStartupRequired = false;
    std::optional<IsolatedStartupRoute> m_isolatedStartupRoute;
    QTimer m_isolatedPartitionDrain;
    qsizetype m_pendingEvents = 0;
    qsizetype m_pendingAnchors = 0;
    quint64 m_rejectedAnchors = 0, m_failedAnchors = 0;
    transport::QtTlsFrameServer m_server;
    QHash<QByteArray, integration::forward_::TrustedForwardPeer> m_trustedPeers;
    QHash<QString, QPointer<integration::forward_::ForwardTlsSession>> m_activeNodes;
    QHash<QString, QHash<QString, std::shared_ptr<realtime::PartitionedPointStore>>> m_partitionedStores;
    PublishedBindingsLoader m_bindingsLoader;
    CheckpointLoader m_checkpointLoader;
    HistoryPoliciesLoader m_historyPoliciesLoader;
    PointCheckpointService *m_checkpointService = nullptr;
    QThreadPool m_bindingPool;
    quint64 m_bindingGeneration = 1;
    qsizetype m_pendingBindingLoads = 0;
    quint64 m_nextBindingLoadTicket = 0;
    QHash<QByteArray, quint64> m_bindingLoadTickets;
    quint64 m_nextEpoch = 1;
};

} // namespace powercommscada::app
