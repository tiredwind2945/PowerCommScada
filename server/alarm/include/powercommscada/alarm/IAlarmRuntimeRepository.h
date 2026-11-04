#pragma once

#include "powercommscada/alarm/AlarmRuntimeRecord.h"
#include "powercommscada/alarm/AlarmTransitionQuery.h"
#include "powercommscada/persistence/DbContracts.h"

#include <QVector>
#include <functional>

namespace powercommscada::alarm {

struct AlarmRuntimeWrite {
    AlarmRuntimeRecord candidate;
    quint64 expectedRowVersion = 0;
    std::optional<AlarmTransition> transition;
};
inline constexpr qsizetype MaximumAlarmAtomicWrites = 32;

class IAlarmRuntimeRepository
{
public:
    virtual ~IAlarmRuntimeRepository() = default;
    virtual persistence::DbResult<std::optional<AlarmRuntimeRecord>> findState(
        const AlarmRule &rule) = 0;
    virtual persistence::DbResult<QVector<AlarmRuntimeRecord>> listStates(
        QStringView projectId, QStringView configRevision, qsizetype limit,
        QStringView afterRuleId = {}) = 0;
    virtual persistence::DbResult<QVector<AlarmTransitionRecord>> listTransitions(
        QStringView projectId, QStringView configRevision, QStringView ruleId,
        qsizetype limit, quint64 afterOrdinal = 0) = 0;
    // Retained transitions of one stable point. Older repository adapters may
    // decline this read capability without changing runtime persistence.
    virtual persistence::DbResult<AlarmTransitionPage> queryTransitions(const AlarmTransitionQuery &)
    {
        return persistence::DbResult<AlarmTransitionPage>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("告警历史查询仓储未装配"),
            QStringLiteral("ALARM_HISTORY_REPOSITORY_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<AlarmTransitionSnapshot> exportTransitions(
        const AlarmTransitionQuery &, const std::function<bool()> &)
    {
        return persistence::DbResult<AlarmTransitionSnapshot>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("告警快照导出仓储未装配"),
            QStringLiteral("ALARM_EXPORT_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<void> replaceStateGuarded(const AlarmRuntimeRecord &candidate,quint64 expected,
        const std::optional<AlarmTransition> &transition,const std::function<bool()> &current)
    {
        if(current && !current())return persistence::DbResult<void>::failure({
            persistence::DbErrorCode::Conflict,QStringLiteral("告警输入证据已失效"),QStringLiteral("ALARM_EVIDENCE_EXPIRED"),false});
        return replaceState(candidate,expected,transition);
    }
    // Compare-and-swap state and append optional immutable transition in one
    // transaction. Identical retries are idempotent; altered retries conflict.
    virtual persistence::DbResult<void> replaceState(
        const AlarmRuntimeRecord &candidate, quint64 expectedRowVersion,
        const std::optional<AlarmTransition> &transition) = 0;
    // An adapter must explicitly opt in to atomic groups. The compatibility
    // path accepts one write only; sequential writes are not an atomic group.
    // Groups use one project/revision/node and at most one write per rule, so
    // each persisted head/digest proves the complete candidate and transition.
    // Repeated samples must be split unless the separate ordered-chain
    // capability below is used; values/transitions must never be merged away.
    virtual qsizetype maximumAtomicWrites() const { return 1; }
    // Optional ordered chain for one rule. Every intermediate transition is
    // retained; the final receipt must bind the complete chain for exact retry.
    virtual qsizetype maximumSequentialWrites() const { return 1; }
    virtual persistence::DbResult<void> replaceSequenceGuarded(
        const QVector<AlarmRuntimeWrite> &writes, const std::function<bool()> &current = {})
    { return replaceStatesGuarded(writes, current); }
    virtual persistence::DbResult<void> replaceStatesGuarded(
        const QVector<AlarmRuntimeWrite> &writes, const std::function<bool()> &current = {})
    {
        if (writes.size() != 1) return persistence::DbResult<void>::failure({
            persistence::DbErrorCode::CapacityExceeded, QStringLiteral("告警原子组容量无效"),
            QStringLiteral("ALARM_ATOMIC_GROUP_LIMIT"), false});
        const auto &write = writes.first();
        return replaceStateGuarded(write.candidate, write.expectedRowVersion, write.transition, current);
    }
};

} // namespace powercommscada::alarm
