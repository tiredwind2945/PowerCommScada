#pragma once

#include "forwardhandshake.h"
#include "managedconfigservice.h"
#include "pointstreamjournal.h"
#include "managedeventsender.h"
#include "protocolcontrolexecutor.h"
#include "protocolauthorizationexchange.h"
#include <powercomm/controlwire/ProtocolCommand.h>

#include <QPointer>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTimer>
#include <QThreadPool>
#include <atomic>
#include <QPromise>
#include <QFuture>

#include <memory>
#include <optional>

namespace PowerCommForwarder::Scada {

// One explicitly initiated managed session. Certificate trust and the expected
// SCADA DNS name come from deployment configuration, never from ForwardWelcome.
class ManagedScadaTlsClient final : public QObject
{
    Q_OBJECT
public:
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
    bool protocolControlReady() const { return m_protocolExecutor && m_protocolExecutor->healthy(); }
    void setControlSimulationJournal(QString path) { m_controlJournal = std::move(path); }

signals:
    void admitted();
    void disconnected();
    void pointStreamFailed(const QString &code);

private:
    static constexpr qsizetype MaximumFrameBytes = 12 * 1024 * 1024;
    bool send(QByteArrayView payload);
    void readFrames();
    void parseFrames();
    void receive(const QByteArray &payload);
    void startPointStream();
    void schedulePointPump();
    void pumpPointStream();
    void failPointStream(const QString &code);
    bool acceptPointAck(const QJsonObject &object);
    bool acceptAnchorAck(const QJsonObject &object);
    bool anchorContextCurrent() const;
    void recoveryCursor(const QString &requestId, const QJsonObject &cursor);
    void close();
    bool controlAllowed(const QJsonObject &request) const;
    bool startProtocolControl();
    bool protocolRequestAllowed(const QJsonObject &request) const;
    void receiveProtocolControl(const QJsonObject &request);
    QFuture<ProtocolExecutionGrant> authorizeProtocolControl(const ProtocolExecutionRequest &,ProtocolControlExecutor::Phase,const QByteArray &);
    void receiveProtocolAuthorization(const QJsonObject &result);
    void finishProtocolAuthorization(ProtocolExecutionGrant grant={});
    void stopProtocolControl();
    quint64 protocolContextGeneration(const QJsonObject &query) const;
    void receiveControl(const QJsonObject &request);
    void checkControlAuthorization(const QJsonObject &request,
                                   std::shared_ptr<QPromise<bool>> promise);

    QPointer<ManagedEventSender> m_eventSender;
    QSslSocket m_socket;
    QTimer m_welcomeDeadline;
    QTimer m_pointPumpTimer;
    QTimer m_pointAckDeadline;
    QTimer m_anchorDeadline;
    QByteArray m_buffer;
    ForwardHello m_hello;
    std::optional<ForwardWelcome> m_welcome;
    QPointer<ManagedConfigService> m_configService;
    std::shared_ptr<PowerComm::App::EndpointFactory> m_factory;
    QMetaObject::Connection m_resultConnection;
    QMetaObject::Connection m_activationConnection;
    QMetaObject::Connection m_pointObservedConnection;
    QMetaObject::Connection m_pointInvalidatedConnection;
    QMetaObject::Connection m_recoveryCursorConnection;
    QMetaObject::Connection m_captureInvalidatedConnection;
    QPointer<ManagedPointSource> m_pointSource;
    PointStreamJournal m_pointJournal;
    PointSnapshotIdentity m_streamIdentity;
    QVector<QByteArray> m_snapshotFrames;
    int m_nextSnapshotFrame = 0;
    quint64 m_highestQueuedNextSequence = 0;
    quint64 m_receivedAckNextSequence = 0;
    QString m_anchorId;
    QString m_anchorRequestId;
    QString m_anchorCaptureId;
    quint64 m_anchorCaptureFailureGeneration = 0;
    quint64 m_anchorStoreSequence = 0;
    QHash<QString, quint64> m_anchorSourceGenerations;
    QString m_snapshotChunksSha256;
    bool m_anchorCursorPending = false;
    bool m_anchorAwaitingAck = false;
    bool m_anchorSent = false;
    int m_pointAckTimeoutMs = 10000;
    bool m_active = false;
    bool m_used = false;
    bool m_dataSuspendedByActivation = false;
    QString m_protocolJournal;
    std::unique_ptr<ProtocolControlExecutor> m_protocolExecutor;
    QJsonObject m_protocolRequest,m_protocolCheck;
    std::optional<PowerComm::ControlWire::Execution> m_protocolExecution;
    ProtocolAuthorizationExchange m_protocolExchange;
    std::shared_ptr<QPromise<ProtocolExecutionGrant>> m_protocolPromise;
    quint64 m_protocolAuthorizationSerial=0;
    int m_protocolAuthorizedPhases=0;
    QString m_controlJournal;
    QThreadPool m_controlPool;
    int m_pendingControls = 0;
    std::atomic_bool m_controlStopping{false};
    QHash<QString,std::shared_ptr<QPromise<bool>>> m_controlChecks;
    QHash<QString,QJsonObject> m_controlCheckRequests;
};

} // namespace PowerCommForwarder::Scada
