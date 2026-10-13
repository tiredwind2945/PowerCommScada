#pragma once

#include "powercommscada/integration/forward/ConfigPublication.h"
#include "powercommscada/integration/forward/ConfigState.h"
#include "powercommscada/integration/forward/DataAck.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"
#include "powercommscada/integration/forward/PointStreamReceiver.h"
#include "powercommscada/history/HistoryRecordSelector.h"
#include "powercommscada/transport/QtTlsFrameServer.h"

#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>

namespace powercommscada::integration::forward_ {

struct TrustedForwardPeer
{
    RegisteredForwardNode registration;
    QSet<QString> requiredCapabilities;
    QSet<QString> requiredValueKinds;
    QSet<QString> requiredSourceProtocols;
    QSet<QString> supportedOptionalCapabilities;
    QHash<QString, QString> trustedConfigRevisions;
    QHash<QString, QHash<QString, TrustedSnapshotBinding>> publishedPointBindings;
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
    QString reportedActualRevision() const
    { return m_guard.welcome() ? m_hello.appliedConfigRevision : QString{}; }
    bool sendPrepare(const PrepareForwardConfig &request);
    bool sendActivate(const ForwardConfigContext &context);
    bool queryConfigState(const ConfigStateQuery &query);
    // The caller persists send intent and reauthorizes before invoking this.
    // Simulation is explicitly negotiated; this never uses data Publish.
    bool sendControl(const QJsonObject &request);
    bool sendControlAuthorization(const QJsonObject &result);
    std::shared_ptr<const realtime::PointPartitionSnapshot> pointSnapshot(
        QStringView projectId) const;
    void revoke() { close(); }
    bool completeEventInput(QString checkpointId, quint64 nextSequence);
    bool completeAlarmAnchor(QStringView projectId, QStringView anchorId);

signals:
    void admitted();
    void eventBatchReceived(const QByteArray &payload);
    void alarmAnchorReceived(const AlarmRecoveryAnchor &anchor,
        std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot);
    void configResultReceived(const ForwardConfigResult &result);
    void configStateReceived(const ConfigState &state);
    void controlResultReceived(const QJsonObject &result);
    void controlAuthorizationRequested(const QJsonObject &request);
    void pointStateChanged(const QString &projectId);
    void pointSnapshotInstalled(const QString &projectId);
    // 仅已认证、归属和序号校验通过且已进入内存分区的原始增量；不是持久确认。
    void pointBatchApplied(const realtime::PointPartitionBatch &batch);
    void closed();

private:
    enum class Stage { Hello, Ready, Preparing, Prepared, Activating,
                       ActualUnknown, Closed };
    void receive(const QByteArray &payload);
    void close();
    bool matchingContext(const ForwardConfigContext &context) const;
    bool sendReceivedPointAck(QStringView projectId);

    transport::QtTlsFrameConnection *m_connection = nullptr;
    PeerResolver m_resolver;
    quint64 m_sessionEpoch = 0;
    ForwardSessionGuard m_guard;
    ForwardHello m_hello;
    QHash<QString, std::shared_ptr<PointStreamReceiver>> m_pointReceivers;
    std::optional<DataAck> m_eventPending;
    QHash<QString, QByteArray> m_snapshotHashes;
    QHash<QString, AlarmRecoveryAnchor> m_anchorPending;
    QSet<QString> m_anchorProjects;
    ForwardConfigContext m_pending;
    std::optional<ConfigStateQuery> m_stateQuery;
    bool m_stateReplyReceived = false;
    QHash<QString, QString> m_controlPending;
    QHash<QString, QString> m_controlHashes;
    Stage m_stage = Stage::Hello;
    QTimer m_helloDeadline;
};

} // namespace powercommscada::integration::forward_
