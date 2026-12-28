#pragma once

#include "forwardhandshake.h"
#include "managedconfigservice.h"
#include "pointstreamjournal.h"
#include "partitionedpointsender.h"
#include "managedeventsender.h"
#include "managedobservationsender.h"
#include "protocolcontrolexecutor.h"
#include "protocolauthorizationexchange.h"
#include <powercomm/controlwire/ProtocolCommand.h>

#include <QPointer>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTimer>
#include <QThreadPool>
#include <QElapsedTimer>
#include <QQueue>
#include <atomic>
#include <QPromise>
#include <QFuture>

#include <memory>
#include <powercomm/forwardwire/RuntimeBundleTransfer.h>
#include <optional>

namespace PowerCommForwarder::Scada {

// One explicitly initiated managed session. Certificate trust and the expected
// SCADA DNS name come from deployment configuration, never from ForwardWelcome.
class ManagedScadaTlsClient final : public QObject
{
    Q_OBJECT
public:
    QJsonObject observationTransportStats()const;
    QJsonObject partitionTransportStats() const;
    explicit ManagedScadaTlsClient(QObject *parent = nullptr,
                                  int pointAckTimeoutMs = 10000);
    ~ManagedScadaTlsClient() override;

    bool connectToScada(const QString &host, quint16 port,
                        const QString &expectedPeerName,
                        const QSslConfiguration &tls,
                        const ForwardHello &hello,
                        ManagedConfigService *configService,
                        std::shared_ptr<PowerComm::App::EndpointFactory> factory = {});
    void disconnectFromScada();
    const ForwardWelcome *welcome() const;
    bool isReady() const { return m_welcome.has_value(); }
    bool setProtocolControlJournal(QString path);
    bool setProtocolControlOptions(bool automaticProtocolEnabled,bool releaseEnabled,bool typedProtocolEnabled=false,bool managedDirectEnabled=false);
    bool protocolControlReady() const { return m_protocolExecutor && m_protocolExecutor->healthy(); }
    void setControlSimulationJournal(QString path) { m_controlJournal = std::move(path); }

signals:
    void admitted();
    void disconnected();
    void pointStreamFailed(const QString &code);

private:
    void startProtocolEvents();
    void pumpProtocolEvents();
    bool acceptProtocolEventAck(const QJsonObject &);
    QTimer m_protocolTimer;
    QElapsedTimer m_protocolDeadline;
    QJsonObject m_protocolBatch;
    QString m_protocolTransportReason="none";
    QString m_protocolPageId,m_protocolAckId;
    bool m_protocolPagePending=false,m_protocolAckPending=false;
    struct BundleWorkState;
    struct BundleWorkItem { qsizetype index = -1; QByteArray bytes; };
    struct BundleBudget {
        qsizetype maximumPendingBlocks = 4;
        qsizetype maximumPendingBytes = 4 * 1024 * 1024;
        qsizetype maximumArtifactBytes = PowerComm::ForwardWire::RuntimeBundleLimits::TotalBytes;
        bool valid() const { return maximumPendingBlocks > 0 && maximumPendingBlocks <= 4
            && maximumPendingBytes >= PowerComm::ForwardWire::RuntimeBundleLimits::BlockBytes
            && maximumPendingBytes <= 4 * 1024 * 1024
            && maximumArtifactBytes > 0 && maximumArtifactBytes <= PowerComm::ForwardWire::RuntimeBundleLimits::TotalBytes; }
    };
    bool receiveBundle(QByteArrayView);
    void pumpBundleWork();
    void resetBundleWork();
    std::optional<PowerComm::ForwardWire::RuntimeBundleMessage> m_bundleMetadata;
    BundleBudget m_bundleBudget;
    QThreadPool m_bundlePool;
    std::shared_ptr<BundleWorkState> m_bundleWork;
    QQueue<BundleWorkItem> m_bundleQueue;
    qsizetype m_bundlePendingBlocks = 0, m_bundlePendingBytes = 0;
    quint64 m_bundleWorkGeneration = 0;
    bool m_bundleBusy = false, m_bundleFinalizeRequested = false, m_bundleFinalizing = false;
    QByteArray m_bundleResult;
    QTimer m_bundleDeadline;
    enum class DataPhase { Inactive, Streaming, SuspendedByActivation };
    struct RecoveryBoundary {
        enum class Phase { Disabled, AwaitingCursor, Frozen, Queued, AwaitingAck, Persisted };
        Phase phase = Phase::Disabled;
        QString requestId;
        QJsonObject cursor;

        void begin(QString id) { requestId = std::move(id); phase = Phase::AwaitingCursor; }
        bool matches(const QString &id) const {
            return phase == Phase::AwaitingCursor && requestId == id;
        }
        void freeze(QJsonObject value) {
            requestId.clear(); cursor = std::move(value); phase = Phase::Frozen;
        }
        bool pending() const { return phase != Phase::Disabled && phase != Phase::Persisted; }
        bool awaitingCursor() const { return phase == Phase::AwaitingCursor; }
        bool awaitingAck() const { return phase == Phase::AwaitingAck; }
        void sent() { if (phase == Phase::Queued) phase = Phase::AwaitingAck; }
    };
    struct RecoveryFence {
        RecoveryBoundary anchor, observation;
        QString anchorId, observationBoundaryId, captureId, snapshotChunksSha256;
        quint64 captureFailureGeneration = 0;
        quint64 storeSequence = 0;
        QHash<QString, quint64> sourceGenerations;
    };
    static constexpr qsizetype MaximumFrameBytes = 384 * 1024 * 1024;
    bool send(QByteArrayView payload, quint64 partitionTicket = 0);
    void readFrames();
    void parseFrames();
    void receive(const QByteArray &payload);
    void startPointStream();
    bool beginPointJournal(ManagedPointSource *source);
    void stopDataSession(DataPhase phase);
    bool dataSuspendedByActivation() const { return m_dataPhase == DataPhase::SuspendedByActivation; }
    bool pointContextCurrent(quint64 generation) const;
    void queueRecoveryFrames();
    void pumpChannelStates(const QJsonObject &request);
    void schedulePointPump();
    void pumpPointStream();
    void watchPreviewChannels();
    bool acceptPointDeferral(const QJsonObject &notice);
    void pumpHandoffPreview();
    void finishHandoff();
    void pumpPartitionStream();
    void partitionBytesWritten(qint64 bytes);
    void failPointStream(const QString &code);
    bool acceptPointAck(const QJsonObject &object);
    bool acceptAnchorAck(const QJsonObject &object);
    bool anchorContextCurrent() const;
    void recoveryCursor(const QString &requestId, const QJsonObject &cursor);
    void observationCursor(const QString &,const QJsonObject &);
    void close();
    void closeWithReason(const char *reason);
    bool controlAllowed(const QJsonObject &request) const;
    bool startProtocolControl();
    bool protocolRequestAllowed(const QJsonObject &request) const;
    void receiveProtocolControl(const QJsonObject &request);
    QFuture<ProtocolExecutionGrant> authorizeProtocolControl(const ProtocolExecutionRequest &,ProtocolControlExecutor::Phase,const QByteArray &);
    void receiveProtocolAuthorization(const QJsonObject &result);
    void finishProtocolAuthorization(ProtocolExecutionGrant grant={});
    void stopProtocolControl();
    bool protocolRecoveryContext(const QJsonObject &request) const;
    void receiveProtocolJournalQuery(const QJsonObject &query);
    void receiveProtocolRelease(const QJsonObject &request);
    void receiveProtocolReleaseAuthorization(const QJsonObject &result);
    void finishProtocolRelease(QString reason = {});
    quint64 protocolContextGeneration(const QJsonObject &query) const;
    void receiveControl(const QJsonObject &request);
    void checkControlAuthorization(const QJsonObject &request,
                                   std::shared_ptr<QPromise<bool>> promise);

    QPointer<ManagedEventSender> m_eventSender;
    QPointer<ManagedObservationSender> m_observationSender;
    QSslSocket m_socket;
    QTimer m_welcomeDeadline;
    QTimer m_pointPumpTimer;
    QElapsedTimer m_firstValuesClock;
    QTimer m_partitionDeadlineTimer;
    QElapsedTimer m_partitionClock;
    qint64 m_lastPartitionDiagnosticMs = 0;
    bool m_partitionFirstValuesComplete = false;
    struct PartitionWrite { quint64 ticket = 0, generation = 0, through = 0; };
    QQueue<PartitionWrite> m_partitionWrites;
    std::unique_ptr<PartitionedPointSender> m_partitionSender;
    quint64 m_socketQueuedBytes = 0, m_socketWrittenBytes = 0;
    quint64 m_channelStateSequence = 0;
    QTimer m_pointAckDeadline;
    QTimer m_anchorDeadline;
    QTimer m_observationBoundaryDeadline;
    QByteArray m_buffer;
    ForwardHello m_hello;
    std::optional<ForwardWelcome> m_welcome;
    QPointer<ManagedConfigService> m_configService;
    std::shared_ptr<PowerComm::App::EndpointFactory> m_factory;
    QMetaObject::Connection m_resultConnection;
    QMetaObject::Connection m_activationConnection;
    QMetaObject::Connection m_pointObservedConnection;
    QMetaObject::Connection m_pointInvalidatedConnection;
    QMetaObject::Connection m_channelUnavailableConnection, m_localInvalidationConnection;
    QVector<PowerComm::ForwardWire::PointCoverageBinding> m_coverageCatalog;
    QByteArray m_coverageDigest;
    QMetaObject::Connection m_recoveryCursorConnection;
    QMetaObject::Connection m_observationCursorConnection;
    QMetaObject::Connection m_captureInvalidatedConnection;
    QPointer<ManagedPointSource> m_pointSource;
    PointStreamJournal m_pointJournal{PointStreamJournal::MaximumPendingUpdates, 64 * 1024 * 1024};
    PointSnapshotIdentity m_streamIdentity;
    QVector<QByteArray> m_snapshotFrames;
    int m_nextSnapshotFrame = 0;
    quint64 m_highestQueuedNextSequence = 0;
    quint64 m_receivedAckNextSequence = 0;
    RecoveryFence m_recoveryFence;
    bool m_recoveryDisplay = false;
    struct Handoff {
        QElapsedTimer elapsed;
        qint64 sentMs = -1, anchorMs = -1, boundaryMs = -1;
        int batches = 0, updates = 0;
        bool preview = false;
        quint64 deferredNext = 0;
    } m_handoff;
    QTimer m_previewTimer;
    QMetaObject::Connection m_recoveryChannelConnection;
    DataPhase m_dataPhase = DataPhase::Inactive;
    QJsonObject m_publicationQuiesce;
    quint64 m_dataGeneration = 0;
    int m_pointAckTimeoutMs = 10000;
    bool m_active = false;
    bool m_used = false;
    QString m_protocolJournal;
    std::unique_ptr<ProtocolControlExecutor> m_protocolExecutor;
    QJsonObject m_protocolRequest,m_protocolCheck;
    std::optional<PowerComm::ControlWire::Execution> m_protocolExecution;
    ProtocolAuthorizationExchange m_protocolExchange;
    std::shared_ptr<QPromise<ProtocolExecutionGrant>> m_protocolPromise;
    quint64 m_protocolAuthorizationSerial=0;
    int m_protocolAuthorizedPhases=0;
    bool m_automaticProtocolEnabled=false,m_protocolReleaseEnabled=false,m_typedProtocolEnabled=false,m_managedDirectEnabled=false;
    std::shared_ptr<std::atomic_bool> m_typedProtocolCurrent;
    QJsonObject m_protocolReleaseRequest,m_protocolReleaseCheck;
    std::shared_ptr<std::atomic_bool> m_protocolReleaseCurrent;
    quint64 m_protocolRecoverySerial=0;
    int m_protocolJournalQueries=0;
    QString m_controlJournal;
    QThreadPool m_controlPool;
    int m_pendingControls = 0;
    std::atomic_bool m_controlStopping{false};
    QHash<QString,std::shared_ptr<QPromise<bool>>> m_controlChecks;
    QHash<QString,QJsonObject> m_controlCheckRequests;
};

} // namespace PowerCommForwarder::Scada
