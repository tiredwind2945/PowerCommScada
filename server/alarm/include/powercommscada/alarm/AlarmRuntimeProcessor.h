#pragma once

#include "powercommscada/alarm/IAlarmRuntimeRepository.h"
#include "powercommscada/realtime/PointDependencyIndex.h"

#include <functional>
#include <map>
#include <memory>

namespace powercommscada::alarm {
struct ObservationRecoveryInstallation;
struct ObservationMonoCheckpoint;
struct ObservationMonoCommit;

// Called only on the pipeline's one bounded worker. Repository ownership is
// local to each job; State contains domain values only and survives jobs.
class AlarmRuntimeProcessor final
{
public:
    struct CoveragePlan {
        realtime::PointDependencyIndex index;
        QHash<QString, AlarmRule> rules;
        // All direct and transitive sources of this immutable dependency plan.
        QSet<QString> observedPoints;
        QByteArray catalogDigest;
        QString instanceId, streamId;
        quint64 sessionEpoch = 0;
        QHash<QString,QSet<QString>> channelPoints,bindingPoints;
    };
    struct State {
        std::map<QString, std::unique_ptr<AlarmStateMachine>> machines;
        QHash<QString, std::shared_ptr<const CoveragePlan>> coveragePlans;
        QHash<QString, std::shared_ptr<realtime::PointPartitionStore>> coverageInputs;
    };
    using Authorize = std::function<bool()>;
    using LiveObserver = std::function<void(const AlarmTransition &, quint64)>;
    AlarmRuntimeProcessor(IAlarmRuntimeRepository &repository, State &state, LiveObserver observer = {},
                          qint64 *repositoryNanos = nullptr)
        : m_repository(repository), m_state(state), m_observer(std::move(observer)), m_repositoryNanos(repositoryNanos) {}
    persistence::DbResult<void> staleConnection(const AlarmRule &);
    persistence::DbResult<qsizetype> processConnection(const QVector<AlarmRule> &, const AlarmConnectionEvidence &, realtime::UtcInstant,const Authorize & = {});
    persistence::DbResult<qsizetype> processBoundary(
        const realtime::PointPartitionSnapshot &snapshot,
        const QVector<AlarmRule> &trustedRules);
    // One verified lifecycle boundary in FIFO order. Changed sources are
    // determined by the evidence consumer, never by an HTTP caller. No sample
    // transitions are emitted; unaffected machines/timers are untouched.
    persistence::DbResult<qsizetype> processCoverageBoundary(
        const realtime::PointPartitionView &, const QSet<QString> &changedPointIds);
    persistence::DbResult<qsizetype> processEvidence(
        const realtime::PointEvidenceBatch &,const QVector<AlarmRule> &,realtime::UtcInstant);
    // Only pure observations outside the complete dependency graph may
    // retain existing gates after advancing the evidence cursor.
    bool advancedUnrelatedEvidence() const { return m_advancedUnrelatedEvidence; }
    // Exact read-only FIFO fence. Never restores or queries latest repository
    // state to manufacture a missing machine at an earlier boundary.
    persistence::DbResult<QVector<AlarmRuntimeRecord>> captureBoundary(
        const realtime::PointPartitionSnapshot &snapshot,
        const QVector<AlarmRule> &trustedRules) const;
    // Called only by the FIFO recovery job after a known SQL COMMIT or a fresh
    // receipt lookup. Exact SQL readback is mandatory and no observer is called.
    persistence::DbResult<void> adoptObservationMono(const ObservationMonoCheckpoint &,const Authorize &,const QVector<AlarmTransitionRecord> &events={},quint64 sessionEpoch=0);
    persistence::DbResult<void> adoptCommittedInstallationCurrent(const ObservationRecoveryInstallation &,const Authorize &);
    persistence::DbResult<void> adoptRecoveryInstallation(const ObservationRecoveryInstallation &,
        const Authorize &stillAuthorized);
    persistence::DbResult<qsizetype> processBatch(
        const realtime::PointPartitionBatch &batch,
        const QVector<AlarmRule> &trustedRules,
        realtime::UtcInstant processedTime);
    // Requires an existing live machine and a fresh validity fence; never
    // restores a timer from SQL. The caller owns monotonic timing/session proof.
    persistence::DbResult<bool> processElapsed(const AlarmRule &rule,
        quint64 expectedRowVersion, quint64 elapsedMillis,
        realtime::UtcInstant processedTime, const Authorize &stillCurrent);
    persistence::DbResult<void> markStale(QStringView projectId, QStringView nodeId);
    persistence::DbResult<AlarmRuntimeRecord> acknowledge(
        const AlarmRule &rule, const AlarmAcknowledgement &ack,
        quint64 expectedRowVersion, const Authorize &authorize);

private:
    persistence::DbResult<qsizetype> processValidatedBatch(const realtime::PointPartitionBatch &,
        const QVector<AlarmRule> &, realtime::UtcInstant);
    persistence::DbResult<qsizetype> processBatchDirect(const realtime::PointPartitionBatch &,
        const QVector<AlarmRule> &, realtime::UtcInstant);
    persistence::DbResult<qsizetype> processComposites(const QVector<AlarmRule> &,QStringView point,
        realtime::UtcInstant,bool boundary=false,bool elapsed=false,QStringView triggerRule={});
    persistence::DbResult<AlarmStateMachine *> machine(const AlarmRule &rule);
    persistence::DbResult<void> persist(AlarmStateMachine &, const PreparedAlarmChange &,
                                      const Authorize &authorize = {},bool evidenceGuard = false);
    IAlarmRuntimeRepository &m_repository;
    State &m_state;
    LiveObserver m_observer;
    qint64 *m_repositoryNanos;
    bool m_advancedUnrelatedEvidence = false;
};

} // namespace powercommscada::alarm
