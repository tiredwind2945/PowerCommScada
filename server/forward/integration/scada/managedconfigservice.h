#pragma once

#include "configpublication.h"
#include "managedconfigsnapshot.h"
#include "runtimebundlestore.h"
#include "managedpointsource.h"
#include "protocoleventcollector.h"
#include "soeeventcollector.h"
#include "../../infrastructure/durableobservationqueue.h"
#include <QElapsedTimer>
#include "../../runtime/forwardruntimehost.h"

#include <QObject>
#include <QTimer>
#include <QThreadPool>

#include <optional>

namespace PowerCommForwarder::Scada {

// One SCADA-owned project. Replacement stops the old runtime only after activation;
// its committed snapshot remains authoritative until the candidate is running.
class ManagedConfigService final : public QObject
{
    Q_OBJECT
public:
    explicit ManagedConfigService(int activationTimeoutMs = 10000,
                                  QString snapshotPath = {},
                                  QObject *parent = nullptr);
    ~ManagedConfigService() override;

    bool prepare(QByteArrayView payload, const ForwardWelcome &trustedWelcome,
                 QByteArray *resultPayload,
                 std::shared_ptr<PowerComm::App::EndpointFactory> factory = {},
                 const QSet<QString> &trustedCapabilities = {},
                 QString *error = nullptr);
    bool activate(QByteArrayView payload, const ForwardWelcome &trustedWelcome,
                  QString *error = nullptr);
    bool prepareBundle(PrepareConfig metadata, PowerComm::ForwardWire::RuntimeBundle bundle,
        const ForwardWelcome &, QByteArray *result,
        std::shared_ptr<PowerComm::App::EndpointFactory> factory = {},
        const QSet<QString> &trustedCapabilities = {}, QString *error = nullptr);
    const PowerComm::ForwardWire::RuntimePartitionPlan *partitionPlan() const {
        return m_activePlan ? &*m_activePlan : nullptr;
    }
    bool realtimeOnly() const { return m_activePlan.has_value(); }
    bool stageBundleBlock(const ConfigContext &, const PowerComm::ForwardWire::RuntimeBundleManifest &,
        qsizetype index, QByteArrayView, const ForwardWelcome &, QString *error = nullptr);
    // Called only in an explicitly configured managed deployment at startup.
    // Success means startup began; restored is emitted after the runtime is ready
    // or its IEC 104 inputs are disconnected while all other channels run.
    bool restore(QStringView expectedNodeId,
                 std::shared_ptr<PowerComm::App::EndpointFactory> factory = {},
                 QString *error = nullptr);
    void revokeSession();
    bool derivedInputsAvailable()const{return ForwardRuntimeHost::externalInputsAvailable();}
    QJsonArray runtimeStatistics(bool networkDiagnostics=false){return m_host.runtimeStatistics(networkDiagnostics);}
    QJsonObject acceptDerivedInput(const QJsonObject &input){return m_host.acceptDerivedInput(input);}
    void invalidateDerivedInputs(){m_host.invalidateDerivedInputs();}
    bool isApplying() const { return m_activating || m_restoring; }
    DurableEventQueue *eventQueue() const { return m_eventQueue; }
    void setEventQueue(DurableEventQueue *queue);
    void setProtocolQueue(DurableProtocolQueue *queue){m_protocolQueue=queue;m_protocolEvents.setQueue(queue);}
    DurableProtocolQueue *protocolQueue()const{return m_protocolQueue;}
    ProtocolEventCollector &protocolEvents(){return m_protocolEvents;}
    void setObservationQueue(DurableObservationQueue *queue);
    DurableObservationQueue *observationQueue()const{return m_observationQueue;}
    // Set only from the authenticated center's frozen capability negotiation.
    // Disabling this optional producer leaves SOE capture and old rows intact.
    bool setObservationCaptureEnabled(bool enabled);
    bool observationCaptureEnabled() const { return m_observationCaptureEnabled; }
    bool flushObservations();
    QJsonObject observationBufferStatus() const {
        return {{"pending",m_pendingObservations.size()},{"chargedBytes",m_pendingObservationBytes},
            {"maximumRows",DurableObservationQueue::MaximumBatchObservations},
            {"maximumBytes",DurableObservationQueue::MaximumBatchBytes},
            {"storeDelivery",m_pointSource.deliveryStatus()},
            {"flushes",QString::number(m_observationFlushes)},{"rejections",QString::number(m_observationFlushRejections)}};
    }
    QJsonObject observationFence();
    bool enableObservationMono();
    bool observationMonoSupported()const{return m_observationQueue&&!m_pointSource.bindings().isEmpty()&&m_pointSource.bindings().size()<=128;}
    bool observationMonoAvailable()const{return m_observationQueue&&m_observationQueue->status()["recordSchemaVersion"]==QJsonValue(2)&&m_observationQueue->status()["captureActive"].toBool();}
    bool recoveryCaptureValid()const noexcept{return m_captureValid;}
    quint64 observationMonotonicNanos()const{return m_observationClock.isValid()?quint64(m_observationClock.nsecsElapsed()):0;}
    QString captureId() const { return m_captureId; }
    // Raw inputs accepted in this capture, including the bounded pre-SQL
    // batch. The shared Store sequence also contains unrelated derived output.
    quint64 lastObservedInputStoreSequence() const { return m_lastObservedInputStoreSequence; }
    quint64 captureFailureGeneration() const { return m_captureFailureGeneration; }
    bool canRecoveryAnchor(bool completeCoverage = false) const;
    void setForwardQueue(std::shared_ptr<DurableForwardQueue> queue) { m_forwardQueue=std::move(queue);m_host.setForwardQueue(m_forwardQueue); }
    QJsonObject eventCaptureStatus() const { return m_eventCollector.status(); }
    QString actualRevision() const { return m_actualRevision; }
    // Diagnostic readback only; never grants or dispatches a command.
    QJsonObject activeIec104ControlInventory() const;
    QJsonObject activeIec104ControlInventoryStatus() const;
    bool configStateResponse(QByteArrayView query, const ForwardWelcome &welcome, QByteArray *response);
    QString activeProjectId() const { return m_activeProjectId; }
    ManagedPointSource *pointSource() noexcept { return &m_pointSource; }
    PowerComm::App::ProjectRuntime &runtime() noexcept { return m_host.runtime(); }

signals:
    void recoveryCaptureInvalidated();
    void activationStarting();
    void resultReady(const QByteArray &payload);
    void restored(bool running);

private:
    friend class ManagedScadaTlsClient;
    DurableProtocolQueue *m_protocolQueue=nullptr;
    std::optional<QString> bundleStagingPath(const ConfigContext &,
        const PowerComm::ForwardWire::RuntimeBundleManifest &, const ForwardWelcome &) const;
    bool prepareStagedBundle(PrepareConfig, PowerComm::ForwardWire::RuntimeBundle,
        PowerComm::ForwardModel::DecodedRuntimeBundle,
        const ForwardWelcome &, QByteArray *, std::shared_ptr<PowerComm::App::EndpointFactory>,
        const QSet<QString> &, QString * = nullptr);
    bool prepareBundleChecked(PrepareConfig, PowerComm::ForwardWire::RuntimeBundle,
        const ForwardWelcome &, QByteArray *, std::shared_ptr<PowerComm::App::EndpointFactory>,
        const QSet<QString> &, QString *, bool alreadyValidatedAndStaged,
        std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> decoded = std::nullopt);
    bool prepareRequest(PrepareConfig, std::optional<PowerComm::ForwardWire::RuntimeBundle>,
        const ForwardWelcome &, QByteArray *, std::shared_ptr<PowerComm::App::EndpointFactory>,
        const QSet<QString> &, QString *, bool alreadyValidatedAndStaged = false,
        std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> decoded = std::nullopt);
    // Only the manifest is needed after validation. Payload blocks remain in
    // the bounded durable store, rather than retaining a second full artifact
    // alongside the Framework model throughout the lifetime of the runtime.
    std::optional<PowerComm::ForwardWire::RuntimeBundleManifest> m_preparedBundle, m_committedBundle;
    std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> m_preparedModel, m_committedModel;
    std::optional<PowerComm::ForwardWire::RuntimePartitionPlan> m_activePlan;
    quint64 m_bundleGeneration = 0;
    void finish(ConfigPhase phase, QString errorCode = {});
    bool runtimeReadyForActivation();
    void advanceActivation();
    void finishActivation();
    void logActiveIec104ControlInventory() const;
    void activationFailed();
    bool attachCapture(const QString &projectId, const QString &nodeId,
                       const QString &revision);
    void invalidateCapture(const char *reason="CAPTURE_REPLACED_OR_REVOKED");
    bool isPendingOutputSnapshot(const PowerComm::App::AppError &error);
    void indexPendingOutputs();
    QHash<QString, QPair<QString, QString>> m_pendingOutputBindings;
    enum class Transition { None, StopCandidate, StartCandidate, StopRollback, StartRollback };
    Transition m_transition = Transition::None;
    std::optional<PrepareConfig> m_committed;
    std::shared_ptr<PowerComm::App::EndpointFactory> m_preparedFactory;
    std::shared_ptr<PowerComm::App::EndpointFactory> m_committedFactory;
    bool writeResult(const ConfigContext &context, ConfigPhase phase,
                     QString errorCode, QByteArray *payload,
                     QString *error = nullptr) const;

    ForwardRuntimeHost m_host;
    ProtocolEventCollector m_protocolEvents{&m_host.runtime()};
    bool m_restoreAttempted=false;
    std::shared_ptr<DurableForwardQueue> m_forwardQueue;
    std::optional<PrepareConfig> m_prepared;
    QString m_actualRevision;
    bool m_activating = false;
    bool m_restoring = false;
    bool m_actualUnknown = false;
    bool m_inputOverflowReported = false;
    QTimer m_activationDeadline;
    int m_legacyActivationTimeoutMs = 10000;
    QThreadPool m_bundleIo;
    bool m_bundleCommitPending = false;
    ManagedConfigSnapshotStore m_snapshotStore;
    QString m_restoreRevision;
    QString m_restoreProjectId;
    QString m_activeProjectId;
    ManagedPointSource m_pointSource;
    QPointer<DurableEventQueue> m_eventQueue;
    QPointer<DurableObservationQueue> m_observationQueue;
    QElapsedTimer m_observationClock;
    QTimer m_observationTimer;
    QTimer m_observationFlushTimer;
    QVector<DurableObservationQueue::Observation> m_pendingObservations;
    qint64 m_pendingObservationBytes=0;
    quint64 m_observationFlushes=0,m_observationFlushRejections=0;
    quint64 m_lastObservedInputStoreSequence=0;
    bool m_observationMonoEnabled=false;
    bool m_observationCaptureEnabled=true;
    QHash<QString,QJsonObject> m_observationSourceTimes;
    QString m_monotonicEpoch;
    SoeEventCollector m_eventCollector;
    QString m_captureId;
    quint64 m_captureFailureGeneration = 0;
    qint64 m_captureQueueFailureGeneration = 0;
    bool m_captureValid = false;
    QMetaObject::Connection m_observationFailureConnection;
    QMetaObject::Connection m_queueFailureConnection;
};

} // namespace PowerCommForwarder::Scada
