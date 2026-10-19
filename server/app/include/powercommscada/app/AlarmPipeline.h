#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/alarm/AlarmRuntimeProcessor.h"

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

// One ordered non-coalescing worker; repositories live only on its drain thread.
class AlarmPipeline final : public QObject
{
public:
    static constexpr qsizetype MaximumPendingJobs = 128;
    static constexpr qsizetype MaximumPendingUpdates = 8192;
    static constexpr qsizetype MaximumPendingBytes = 64 * 1024 * 1024;
    using FailureHandler = std::function<void(const QString &, const QString &)>;
    AlarmPipeline(AppConfig::IdentitySettings settings,
                  std::shared_ptr<const ISecretProvider> secrets,
                  FailureHandler failure, QObject *parent = nullptr,
                  alarm::AlarmRuntimeProcessor::LiveObserver observer = {});
    ~AlarmPipeline() override;
    bool boundary(std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot);
    // FIFO fence after the exact boundary commit, before anchor ACK permits
    // live increments. Returns domain values, never a worker SQL connection.
    QFuture<persistence::DbResult<AlarmBoundaryCapture>> captureBoundary(
        std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot);
    bool live(realtime::PointPartitionBatch batch);
    bool stale(QString projectId, QString nodeId);
    QFuture<persistence::DbResult<alarm::AlarmRuntimeRecord>> acknowledge(
        alarm::AlarmRule rule, alarm::AlarmAcknowledgement acknowledgement,
        quint64 expectedRowVersion, std::function<bool()> authorize);
    bool current(const alarm::AlarmRule &rule) const;
    QString automationPermit(const alarm::AlarmTransition &) const;
    void stop();
    qsizetype pendingJobs() const;
    quint64 committedCount() const;
    quint64 rejectedCount() const;
    quint64 failureCount() const;

private:
    struct Work {
        QString projectId, nodeId;
        qsizetype bytes = 0, updates = 0;
        bool boundary = false, stale = false, acknowledgement = false, liveInput = false, elapsed = false;
        QSet<QString> points;
        quint64 generation = 0;
        std::function<persistence::DbResult<void>(alarm::AlarmRuntimeProcessor &,
                                                 const QVector<alarm::AlarmRule> &)> execute;
        QString revisionId;
        std::function<void()> cancel;
    };
    bool submit(Work work);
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
    struct AutomationGate { QString fingerprint; std::optional<alarm::AlarmShelving> shelving; };
    QHash<QString, AutomationGate> m_automationGates;
    QHash<QString, quint64> m_gatePending;
    QSet<QString> m_faulted;
    QHash<QString, quint64> m_generations;
    QSet<QString> m_availableSources;
    qsizetype m_bytes = 0, m_updates = 0, m_jobs = 0;
    quint64 m_committed = 0, m_rejected = 0, m_failures = 0;
    bool m_running = false, m_stopping = false;
};

} // namespace powercommscada::app
