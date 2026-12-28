#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/app/ForwardNodeConnectionMonitor.h"
#include <chrono>
#include "powercommscada/alarm/AlarmInhibition.h"
#include "powercommscada/alarm/ObservationRecovery.h"

#include <QFuture>
#include <QMutex>
#include <QObject>
#include <QThreadPool>
#include <QWaitCondition>
#include <QSet>
#include <deque>
#include <functional>

namespace powercommscada::app {

struct AlarmBoundaryCapture {
    QVector<alarm::AlarmRuntimeRecord> records;
    realtime::UtcInstant capturedTime;
};
struct AlarmObservationInstallResult {
    alarm::ObservationRecoveryInstallation receipt;
    bool targetCommitted=false;
    bool liveCurrent=false;
    std::function<void()> afterResponseEnqueued;
};

// One ordered non-coalescing worker; repositories live only on its drain thread.
class AlarmPipeline final : public QObject
{
public:
    static constexpr qsizetype MaximumPendingJobs = 128;
    static constexpr qsizetype MaximumPendingUpdates = 8192;
    static constexpr qsizetype MaximumPendingBytes = 64 * 1024 * 1024;
    static constexpr qsizetype MaximumDeferredTransitions = 1024;
    using ChannelRead = std::function<QJsonObject(const alarm::AlarmRule &)>;
    using FailureHandler = std::function<void(const QString &, const QString &)>;
    AlarmPipeline(AppConfig::IdentitySettings settings,
                  std::shared_ptr<const ISecretProvider> secrets,
                  FailureHandler failure, QObject *parent = nullptr,
                  alarm::AlarmRuntimeProcessor::LiveObserver observer = {},ChannelRead channels = {});
    ~AlarmPipeline() override;
    bool boundary(std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot);
    // FIFO fence after the exact boundary commit, before anchor ACK permits
    // live increments. Returns domain values, never a worker SQL connection.
    QFuture<persistence::DbResult<AlarmBoundaryCapture>> captureBoundary(
        std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot,std::optional<integration::forward_::AlarmRecoveryAnchor> anchor={});
    QFuture<persistence::DbResult<AlarmObservationInstallResult>> installObservationRecovery(
        QString projectId,QString nodeId,QString revisionId,QString operationId,QString installationId,
        std::function<bool()> stillAuthorized,QString actorId=QStringLiteral("system"),identity::audit::AuditContext audit={});
    bool live(realtime::PointPartitionBatch batch);
    bool pointAckPressure(bool held) const;
    bool evidence(realtime::PointEvidenceBatch batch,QSet<QString> affectedPoints,std::shared_ptr<realtime::EvidenceCommit> commit = {});
    QFuture<bool> partitionBoundary(realtime::PointPartitionSnapshot);
    QFuture<bool> partitionLive(realtime::PointPartitionBatch);
    bool observeObservationBatch(const QJsonObject &batch);
    void requestObservationSnapshot(QString installationId,QString projectId,QString nodeId);
    bool observeChannels(QString project,QString revision,QString node);
    bool observeConnection(QString project, QString revision, QString node, const ForwardNodeConnectionObservation &);
    bool stale(QString projectId, QString nodeId);
    QFuture<persistence::DbResult<alarm::AlarmRuntimeRecord>> acknowledge(
        alarm::AlarmRule rule, alarm::AlarmAcknowledgement acknowledgement,
        quint64 expectedRowVersion, std::function<bool()> authorize);
    bool current(const alarm::AlarmRule &rule) const;
    QString automationPermit(const alarm::AlarmTransition &) const;
    QString activeAutomationPermit(const alarm::AlarmTransition &) const;
    QSet<realtime::PointDependencySource> automationDependencies(const alarm::AlarmTransition &,QStringView permit) const;
    alarm::AlarmInhibitionStatus inhibitionStatus(const alarm::AlarmRule &) const;
    void stop();
    qsizetype pendingJobs() const;
    quint64 committedCount() const;
    quint64 rejectedCount() const;
    quint64 failureCount() const;
    quint64 cancelledCount() const;

private:
    QString automationPermitLocked(const alarm::AlarmTransition &) const;
    struct Work {
        QString projectId, nodeId;
        qsizetype bytes = 0, updates = 0;
        bool boundary = false, stale = false, acknowledgement = false, liveInput = false, elapsed = false, connection = false, channel = false,mono=false;
        bool partitioned = false;
        bool scopedEvidence = false;
        std::shared_ptr<realtime::EvidenceCommit> commit;
        std::function<void(bool)> completed;
        bool observationInput = false; // Raw handoff only; never capture/install work.
        QSet<QString> points;
        quint64 generation = 0;
        std::function<persistence::DbResult<void>(alarm::AlarmRuntimeProcessor &,
                                                 const QVector<alarm::AlarmRule> &)> execute;
        QString revisionId;
        std::function<void()> cancel;
        std::chrono::steady_clock::time_point queued;
    };
    Work channelWork(QString project,QString revision,QString node);
    bool submit(Work work);
    void enqueueLocked(Work work);
    bool inputPendingLocked(QStringView source,const QSet<QString> &points) const;
    struct ChannelWatch { std::chrono::steady_clock::time_point started; realtime::UtcInstant since; };
    std::map<QString,ChannelWatch> m_channelWatches;
    struct ChannelWindow { QJsonObject proof; std::chrono::steady_clock::time_point expires; };
    std::map<QString,ChannelWindow> m_channelWindows;
    ChannelRead m_channels;
    void drain();
    void invalidate(const QString &projectId, const QString &nodeId);
    void failed(const QString &projectId, const QString &nodeId);
    AppConfig::IdentitySettings m_settings;
    std::shared_ptr<const ISecretProvider> m_secrets;
    FailureHandler m_failure;
    alarm::AlarmRuntimeProcessor::LiveObserver m_observer;
    alarm::AlarmRuntimeProcessor::State m_state;
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    QWaitCondition m_workAvailable;
    std::deque<Work> m_pending;
    QHash<QString, QString> m_current;
    struct MonoSource {QString streamId,captureId;quint64 sessionEpoch=0,generation=0;};
    QHash<QString,MonoSource> m_monoSources;
    QSet<QString> m_observationResyncRequested;
    std::deque<QString> m_observationResyncOrder;
    QHash<QString,ChannelWindow> m_currentChannelProof;
    struct AutomationGate {
        QString fingerprint;
        std::optional<alarm::AlarmShelving> shelving;
        alarm::AlarmInhibitionStatus inhibition = alarm::AlarmInhibitionStatus::Unknown;
        QString conditionEvidence;
        bool configured = false;
        QSet<QString> points;
        QString activeOccurrence;
    };
    QHash<QString, AutomationGate> m_automationGates;
    QHash<QString, quint64> m_gatePending;
    QHash<QString, qsizetype> m_inputPending;
    QHash<QString,QHash<QString,qsizetype>> m_pointInputPending;
    QSet<QString> m_faulted;
    QHash<QString, quint64> m_generations;
    QHash<QString, quint64> m_connectionGenerations;
    QHash<QString, quint64> m_connectionRuleGenerations;
    const QString m_connectionRuntime;
    QSet<QString> m_availableSources;
    qsizetype m_bytes = 0, m_updates = 0, m_jobs = 0;
    qsizetype m_peakJobs = 0, m_peakUpdates = 0, m_peakBytes = 0;
    quint64 m_committed = 0, m_rejected = 0, m_failures = 0, m_cancelled = 0;
    bool m_running = false, m_stopping = false;
};

} // namespace powercommscada::app
