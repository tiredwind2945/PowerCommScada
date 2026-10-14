#pragma once

#include "configpublication.h"
#include "managedconfigsnapshot.h"
#include "managedpointsource.h"
#include "soeeventcollector.h"
#include "../../runtime/forwardruntimehost.h"

#include <QObject>
#include <QTimer>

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

    bool prepare(QByteArrayView payload, const ForwardWelcome &trustedWelcome,
                 QByteArray *resultPayload,
                 std::shared_ptr<PowerComm::App::EndpointFactory> factory = {},
                 const QSet<QString> &trustedCapabilities = {},
                 QString *error = nullptr);
    bool activate(QByteArrayView payload, const ForwardWelcome &trustedWelcome,
                  QString *error = nullptr);
    // Called only in an explicitly configured managed deployment at startup.
    // Success means startup began; restored is emitted only after Running.
    bool restore(QStringView expectedNodeId,
                 std::shared_ptr<PowerComm::App::EndpointFactory> factory = {},
                 QString *error = nullptr);
    void revokeSession();
    bool isApplying() const { return m_activating || m_restoring; }
    DurableEventQueue *eventQueue() const { return m_eventQueue; }
    void setEventQueue(DurableEventQueue *queue);
    QString captureId() const { return m_captureId; }
    quint64 captureFailureGeneration() const { return m_captureFailureGeneration; }
    bool canRecoveryAnchor() const;
    void setForwardQueue(std::shared_ptr<DurableForwardQueue> queue) { m_forwardQueue=std::move(queue);m_host.setForwardQueue(m_forwardQueue); }
    QJsonObject eventCaptureStatus() const { return m_eventCollector.status(); }
    QString actualRevision() const { return m_actualRevision; }
    bool configStateResponse(QByteArrayView query, const ForwardWelcome &welcome, QByteArray *response) const;
    QString activeProjectId() const { return m_activeProjectId; }
    ManagedPointSource *pointSource() noexcept { return &m_pointSource; }
    PowerComm::App::ProjectRuntime &runtime() noexcept { return m_host.runtime(); }

signals:
    void recoveryCaptureInvalidated();
    void activationStarting();
    void resultReady(const QByteArray &payload);
    void restored(bool running);

private:
    void finish(ConfigPhase phase, QString errorCode = {});
    void advanceActivation();
    void activationFailed();
    bool attachCapture(const QString &projectId, const QString &nodeId,
                       const QString &revision);
    void invalidateCapture();
    bool isPendingOutputSnapshot(const PowerComm::App::AppError &error);
    enum class Transition { None, StopCandidate, StartCandidate, StopRollback, StartRollback };
    Transition m_transition = Transition::None;
    std::optional<PrepareConfig> m_committed;
    std::shared_ptr<PowerComm::App::EndpointFactory> m_preparedFactory;
    std::shared_ptr<PowerComm::App::EndpointFactory> m_committedFactory;
    bool writeResult(const ConfigContext &context, ConfigPhase phase,
                     QString errorCode, QByteArray *payload,
                     QString *error = nullptr) const;

    ForwardRuntimeHost m_host;
    std::shared_ptr<DurableForwardQueue> m_forwardQueue;
    std::optional<PrepareConfig> m_prepared;
    QString m_actualRevision;
    bool m_activating = false;
    bool m_restoring = false;
    bool m_actualUnknown = false;
    QTimer m_activationDeadline;
    ManagedConfigSnapshotStore m_snapshotStore;
    QString m_restoreRevision;
    QString m_restoreProjectId;
    QString m_activeProjectId;
    ManagedPointSource m_pointSource;
    QPointer<DurableEventQueue> m_eventQueue;
    SoeEventCollector m_eventCollector;
    QString m_captureId;
    quint64 m_captureFailureGeneration = 0;
    qint64 m_captureQueueFailureGeneration = 0;
    bool m_captureValid = false;
    QMetaObject::Connection m_queueFailureConnection;
};

} // namespace PowerCommForwarder::Scada
