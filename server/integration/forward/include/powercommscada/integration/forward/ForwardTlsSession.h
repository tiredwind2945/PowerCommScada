#pragma once
#include <QElapsedTimer>

#include "powercommscada/integration/forward/ConfigPublication.h"
#include "powercommscada/integration/forward/ConfigState.h"
#include "powercommscada/integration/forward/DataAck.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"
#include "powercommscada/integration/forward/ForwardSessionCloseReason.h"
#include "powercommscada/integration/forward/PointStreamReceiver.h"
#include "powercommscada/integration/forward/PartitionFrameReceiver.h"
#include "powercommscada/history/HistoryRecordSelector.h"
#include "powercommscada/transport/QtTlsFrameServer.h"
#include "powercommscada/transport/HttpTypes.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <powercomm/forwardwire/RuntimeBundleTransfer.h>

#include <QDeadlineTimer>
#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>

namespace powercommscada::integration::forward_ {

struct TrustedForwardPeer
{
    // Empty only for the legacy static registration mode. Dynamic resolvers
    // must supply a rejecting guard when evidence is missing, never an empty one.
    transport::OutboundGuard nodeTrustGuard;
    RegisteredForwardNode registration;
    QSet<QString> requiredCapabilities;
    QSet<QString> requiredValueKinds;
    QSet<QString> requiredSourceProtocols;
    QSet<QString> supportedOptionalCapabilities;
    QHash<QString, QString> trustedConfigRevisions;
    QHash<QString, QHash<QString, TrustedSnapshotBinding>> publishedPointBindings;
    // Derived from the validated committed partition plan, not a node message.
    QHash<QString, QSet<QString>> publishedChannelBindings;
    QHash<QString, QHash<QString, history::HistoryRecordPolicy>> publishedHistoryPolicies;
    QHash<QString, std::shared_ptr<realtime::PointPartitionStore>> pointPartitions;
};

// Binds an encrypted certificate to a trusted node record before accepting
// ForwardHello. PeerResolver must use a bounded in-memory trust view, not run
// synchronous SQL in the socket callback. The publication caller still owns
// user authorization and jobs.
class ForwardTlsSession final : public QObject
{
    Q_OBJECT
public:
    using PeerResolver = std::function<std::optional<TrustedForwardPeer>(QByteArrayView)>;
    ForwardTlsSession(transport::QtTlsFrameConnection *connection,
                      PeerResolver resolver, quint64 sessionEpoch,
                      QObject *parent = nullptr);
    const ForwardWelcome *welcome() const { return m_guard.welcome(); }
    const QSet<QString> &capabilities() const { return m_hello.capabilities; }
    // Installed only by the explicitly enabled isolated host composition.
    using IsolatedPartitionReceiver = std::function<bool(const PartitionFrameSessionSnapshot &, QByteArray)>;
    bool setIsolatedPartitionReceiver(IsolatedPartitionReceiver);
    // Required before Hello for coverage snapshots and ordered lifecycle input.
    // True means all business consumers admitted the input to their bounded
    // queues. This is only the received ACK, never durable recovery evidence.
    // Receives a fully validated batch before its final view becomes readable.
    using PointEvidenceConsumer = realtime::PointPartitionStore::EvidenceAdmission;
    bool setPointEvidenceConsumer(PointEvidenceConsumer);
    // Owner-thread, in-memory check only. true delays the received watermark
    // for a live business batch. held selects the low-water release check.
    bool setPointAckPressure(std::function<bool(bool held)>);
    bool sendIsolatedPartitionReply(const PowerComm::ForwardWire::PartitionDataFrame &);
    QString reportedActualRevision() const
    { return m_guard.welcome() ? m_hello.appliedConfigRevision : QString{}; }
    // This is a readiness check only; sendPrepare repeats the gate on the
    // ingress thread before handing a configuration to the node.
    bool publicationRecoveryPending(QStringView projectId) const;
    bool canQuiescePublication() const;
    bool requestPublicationQuiesce(QStringView projectId, QStringView publicationId);
    bool publicationQuiescedFor(QStringView projectId, QStringView publicationId) const;
    bool sendPrepare(const PrepareForwardConfig &request);
    bool sendActivate(const ForwardConfigContext &context);
    bool sendPrepareBundle(const PrepareForwardConfig &, const PowerComm::ForwardWire::RuntimeBundle &);
    bool queryConfigState(const ConfigStateQuery &query);
    // Independent configuration proof: never waits for missing point inputs or
    // pauses their recovery stream. Requires the negotiated isolation contract.
    bool queryConfigurationApplied(const ConfigStateQuery &query);
    // Release a successful read-only query only while actual and expected revision agree.
    bool releaseConfigStateRead(const ConfigStateQuery &query);
    // The caller persists send intent and reauthorizes before invoking this.
    // Simulation is explicitly negotiated; this never uses data Publish.
    bool sendControl(const QJsonObject &request);
    bool sendDerivedPoint(const QJsonObject &request);
    // Read-only, at most one outstanding query; no command dispatch or authorization.
    bool queryProtocolControlContext(const QJsonObject &query);
    bool sendProtocolControl(const QJsonObject &request);
    bool sendProtocolControlAuthorization(const QJsonObject &result);
    bool queryProtocolControlJournal(const QJsonObject &query);
    bool sendProtocolControlRelease(const QJsonObject &request);
    bool sendProtocolControlReleaseAuthorization(const QJsonObject &result);
    bool sendControlAuthorization(const QJsonObject &result);
    realtime::PointPartitionView pointView(QStringView projectId) const;
    bool pointDisplayOnly(QStringView projectId) const;
    realtime::PointPartitionView handoffPreview(QStringView projectId) const;
    std::shared_ptr<const realtime::PointPartitionSnapshot> pointSnapshot(
        QStringView projectId) const;
    void revoke(ForwardSessionCloseReason reason = ForwardSessionCloseReason::CenterRevoked)
    { closeWithReason(reason == ForwardSessionCloseReason::None ? ForwardSessionCloseReason::CenterRevoked : reason); }
    ForwardSessionCloseReason closeReason() const { return m_closeReason; }
    bool completeEventInput(QString checkpointId, quint64 nextSequence);
    bool completeProtocolEventInput(const QJsonObject &batch,bool committed);
    bool completeRecoveryObservationInput(QString checkpointId,quint64 nextSequence);
    bool deferRecoveryObservationInput(QStringView streamId);
    qsizetype deferredObservationStreams()const{return m_observationDeferred.size();}
    bool completeRecoveryObservationBoundary(QStringView boundaryId);
    bool completeAlarmAnchor(QStringView projectId, QStringView anchorId);

signals:
    void derivedPointResultReceived(const QJsonObject &result);
    void protocolEventsReceived(const QJsonObject &batch);
    void channelStatesReceived(const QJsonObject &batch, quint32 roundTripMillis);
    void channelStateProbeExpired();
    void channelStatesUnavailable();
    void admitted();
    void eventBatchReceived(const QByteArray &payload);
    void recoveryObservationBatchReceived(
        const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch,qsizetype wireBytes);
    void recoveryObservationWindowOverflow();
    void recoveryObservationDeferredFrameReceived();
    void recoveryObservationBoundaryReceived(const QJsonObject &boundary);
    void alarmAnchorReceived(const AlarmRecoveryAnchor &anchor,
        std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot);
    void configResultReceived(const ForwardConfigResult &result);
    void publicationQuiesced(const QString &projectId, const QString &publicationId);
    void configStateReceived(const ConfigState &state);
    void protocolControlAuthorizationRequested(const QJsonObject &check);
    void protocolControlResultReceived(const QJsonObject &result);
    void protocolControlContextReceived(const QJsonObject &result);
    void protocolControlJournalReceived(const QJsonObject &result);
    void protocolControlReleaseReceived(const QJsonObject &result);
    void protocolControlReleaseAuthorizationRequested(const QJsonObject &check);
    void controlResultReceived(const QJsonObject &result);
    void controlAuthorizationRequested(const QJsonObject &request);
    void pointStateChanged(const QString &projectId);
    void pointSnapshotInstalled(const QString &projectId);
    // 仅已认证、归属和序号校验通过且已进入内存分区的原始增量；不是持久确认。
    void pointBatchApplied(const realtime::PointPartitionBatch &batch);
    void pointPreviewApplied(const realtime::PointPartitionBatch &batch);
    void pointEvidenceApplied(const realtime::PointEvidenceBatch &batch,const realtime::PointPartitionView &before);
    void closed();

private:
    void pumpBundle();
    bool receiveBundleAck(QByteArrayView);
    std::optional<PowerComm::ForwardWire::RuntimeBundle> m_sendingBundle;
    PowerComm::ForwardWire::RuntimeTransferIdentity m_bundleIdentity;
    QSet<qsizetype> m_bundleAcknowledged;
    qsizetype m_nextBundleBlock=0;
    QByteArray m_bundleBeginPayload;
    bool m_bundleBeginSent=false;
    bool m_bundleBeginAcknowledged=false;
    QTimer m_bundleDeadline;
    enum class Stage { Hello, Ready, Preparing, Prepared, Activating,
                       ActualUnknown, Closed };
    void receive(const QByteArray &payload);
    void receiveAuthorized(const QByteArray &, const std::optional<TrustedForwardPeer> &);
    bool withNodeTrust(const std::function<void()> &);
    bool sendTrusted(QByteArrayView);
    transport::QtTlsFrameConnection::SendResult trySendTrusted(QByteArrayView);
    QJsonObject m_protocolEventPending;
    void receiveProtocolEvents(const QJsonObject &);
    void receiveChannelStates(const QJsonObject &object);
    void probeChannelStates();
    void close();
    void closeWithReason(ForwardSessionCloseReason reason);
    bool protocolContextCurrent(const QJsonObject &query) const;
    bool matchingContext(const ForwardConfigContext &context) const;
    bool beginConfigStateQuery(const ConfigStateQuery &, bool configurationProof);
    QByteArray receivedPointAck(const QString &projectId) const;
    bool sendReceivedPointAck(const QString &projectId, bool mayDefer);
    void resumePointAcks();
    void releaseAlarmAnchor(QStringView projectId);
    void releaseObservationBoundary();
    void finishPublicationQuiesce();
    bool publicationQuiesceActive() const { return !m_quiesceRequest.isEmpty() || !m_quiescedProject.isEmpty(); }

    transport::QtTlsFrameConnection *m_connection = nullptr;
    PeerResolver m_resolver;
    transport::OutboundGuard m_nodeTrustGuard;
    QTimer m_nodeTrustTimer;
    quint64 m_sessionEpoch = 0;
    ForwardSessionGuard m_guard;
    IsolatedPartitionReceiver m_isolatedPartitionReceiver;
    PointEvidenceConsumer m_pointEvidenceConsumer;
    std::function<bool(bool)> m_pointAckPressure;
    struct DeferredPointAck {
        QByteArray encoded;
        quint64 nextSequence;
        QDeadlineTimer deadline;
        bool previewRequested = false;
    };
    // One bounded received watermark per registered project, no point data.
    QHash<QString, DeferredPointAck> m_deferredPointAcks;
    QTimer m_pointAckTimer;
    quint64 m_pointAckDeferrals = 0;
    ForwardHello m_hello;
    QHash<QString, std::shared_ptr<PointStreamReceiver>> m_pointReceivers;
    // Reused across consecutive, never overlapping, windows for a project.
    QTimer *displayDeadline(const QString &projectId);
    QHash<QString, QTimer *> m_displayTransfers;
    std::optional<DataAck> m_eventPending;
    struct PendingObservation { QJsonObject ack,context;qsizetype bytes=0; };
    QList<PendingObservation> m_observationPending;
    qsizetype m_observationPendingBytes=0;
    struct DeferredObservation {QJsonObject envelope,context;quint64 nextSequence=0;qsizetype remainingFrames=0,remainingBytes=0;};
    QHash<QString,DeferredObservation> m_observationDeferred;
    struct ObservationPrefix { QString streamId;QJsonObject context;quint64 nextSequence=0; };
    // One latest durable receipt per registered project, never a per-stream
    // backlog. Pending anchors stay in the existing one-per-project slot.
    QHash<QString,ObservationPrefix> m_observationCommitted;
    QJsonObject m_observationBoundaryPending;
    bool m_observationBoundaryReleased=false;
    QHash<QString,AlarmRecoveryAnchor> m_observationAnchors;
    QSet<QString> m_observationBoundaryProjects;
    QJsonObject m_quiesceRequest;
    bool m_quiesceAcknowledged = false;
    QString m_quiescedProject, m_quiescedPublication;
    QTimer m_quiesceDeadline;
    QHash<QString, QByteArray> m_snapshotHashes;
    QHash<QString, AlarmRecoveryAnchor> m_anchorPending;
    QSet<QString> m_anchorReleased;
    QSet<QString> m_anchorProjects;
    ForwardConfigContext m_pending;
    std::optional<ConfigStateQuery> m_stateQuery;
    bool m_stateReplyReceived = false;
    bool m_configurationProofQuery = false;
    QHash<QString,QHash<QString,TrustedSnapshotBinding>> m_controlBindings;
    struct ChannelProbe {QString requestId;QElapsedTimer elapsed;};
    QTimer m_channelProbeTimer;
    QHash<QString,ChannelProbe> m_channelProbes;
    QHash<QString,QSet<QString>> m_channelBindings;
    QHash<QString,quint64> m_channelSequences;
    QHash<QString,QHash<QString,quint64>> m_channelGenerations;
    QJsonObject m_contextQuery;
    QJsonObject m_protocolContext,m_protocolPending,m_protocolCheck,m_protocolQuery;
    QJsonObject m_journalQuery,m_releasePending,m_releaseCheck;
    QElapsedTimer m_recoveryElapsed,m_releaseCheckElapsed;
    QElapsedTimer m_protocolContextElapsed,m_protocolCheckElapsed;
    QString m_protocolPhase="select",m_protocolSelectNonce;
    bool m_protocolDenied=false;
    quint64 m_protocolSerial=0;
    QElapsedTimer m_contextElapsed;
    QHash<QString,QJsonObject> m_derivedPending;
    QHash<QString, QString> m_controlPending;
    QHash<QString, QString> m_controlHashes;
    Stage m_stage = Stage::Hello;
    QString m_lastMessageType;
    ForwardSessionCloseReason m_closeReason = ForwardSessionCloseReason::None;
    QTimer m_helloDeadline;
};

} // namespace powercommscada::integration::forward_
