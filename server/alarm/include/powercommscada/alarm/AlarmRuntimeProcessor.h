#pragma once

#include "powercommscada/alarm/IAlarmRuntimeRepository.h"

#include <functional>
#include <map>
#include <memory>

namespace powercommscada::alarm {

// Called only on the pipeline's one bounded worker. Repository ownership is
// local to each job; State contains domain values only and survives jobs.
class AlarmRuntimeProcessor final
{
public:
    struct State {
        std::map<QString, std::unique_ptr<AlarmStateMachine>> machines;
    };
    using Authorize = std::function<bool()>;
    using LiveObserver = std::function<void(const AlarmTransition &, quint64)>;
    AlarmRuntimeProcessor(IAlarmRuntimeRepository &repository, State &state, LiveObserver observer = {})
        : m_repository(repository), m_state(state), m_observer(std::move(observer)) {}
    persistence::DbResult<qsizetype> processBoundary(
        const realtime::PointPartitionSnapshot &snapshot,
        const QVector<AlarmRule> &trustedRules);
    // Exact read-only FIFO fence. Never restores or queries latest repository
    // state to manufacture a missing machine at an earlier boundary.
    persistence::DbResult<QVector<AlarmRuntimeRecord>> captureBoundary(
        const realtime::PointPartitionSnapshot &snapshot,
        const QVector<AlarmRule> &trustedRules) const;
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
    persistence::DbResult<AlarmStateMachine *> machine(const AlarmRule &rule);
    persistence::DbResult<void> persist(AlarmStateMachine &, const PreparedAlarmChange &,
                                      const Authorize &authorize = {});
    IAlarmRuntimeRepository &m_repository;
    State &m_state;
    LiveObserver m_observer;
};

} // namespace powercommscada::alarm
