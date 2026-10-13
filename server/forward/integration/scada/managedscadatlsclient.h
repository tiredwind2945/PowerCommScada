#pragma once

#include "forwardhandshake.h"
#include "managedconfigservice.h"
#include "pointstreamjournal.h"
#include "managedeventsender.h"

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
    void setControlSimulationJournal(QString path) { m_controlJournal = std::move(path); }
    void disconnectFromScada();
    const ForwardWelcome *welcome() const;
    bool isReady() const { return m_welcome.has_value(); }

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
    bool controlAllowed(const QJsonObject &request) const;
    void receiveControl(const QJsonObject &request);
    void checkControlAuthorization(const QJsonObject &request,
                                   std::shared_ptr<QPromise<bool>> promise);
    void startPointStream();
    void schedulePointPump();
    void pumpPointStream();
    void failPointStream(const QString &code);
    bool acceptPointAck(const QJsonObject &object);
    void close();

    QPointer<ManagedEventSender> m_eventSender;
    QSslSocket m_socket;
    QTimer m_welcomeDeadline;
    QTimer m_pointPumpTimer;
    QTimer m_pointAckDeadline;
    QByteArray m_buffer;
    ForwardHello m_hello;
    std::optional<ForwardWelcome> m_welcome;
    QPointer<ManagedConfigService> m_configService;
    std::shared_ptr<PowerComm::App::EndpointFactory> m_factory;
    QMetaObject::Connection m_resultConnection;
    QMetaObject::Connection m_activationConnection;
    QMetaObject::Connection m_pointObservedConnection;
    QMetaObject::Connection m_pointInvalidatedConnection;
    QPointer<ManagedPointSource> m_pointSource;
    PointStreamJournal m_pointJournal;
    PointSnapshotIdentity m_streamIdentity;
    QVector<QByteArray> m_snapshotFrames;
    int m_nextSnapshotFrame = 0;
    quint64 m_highestQueuedNextSequence = 0;
    quint64 m_receivedAckNextSequence = 0;
    int m_pointAckTimeoutMs = 10000;
    bool m_active = false;
    bool m_used = false;
    bool m_dataSuspendedByActivation = false;
    QString m_controlJournal;
    QThreadPool m_controlPool;
    int m_pendingControls = 0;
    std::atomic_bool m_controlStopping{false};
    QHash<QString,std::shared_ptr<QPromise<bool>>> m_controlChecks;
    QHash<QString,QJsonObject> m_controlCheckRequests;
};

} // namespace PowerCommForwarder::Scada
