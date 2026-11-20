#pragma once

#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/alarm/AlarmStateMachine.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonArray>

namespace powercommscada::alarm {

enum class AlarmAnchorReplayCondition { Normal, Abnormal, Indeterminate, Unsupported };
enum class AlarmAnchorReplayComparison { Match, Mismatch, Indeterminate, Unsupported };
enum class AlarmAnchorReplayOccurrenceOrigin { Snapshot, Event };

struct AlarmAnchorReplayRuleResult {
    AlarmRule rule;
    AlarmAnchorReplayCondition baselineCondition = AlarmAnchorReplayCondition::Indeterminate;
    AlarmAnchorReplayCondition candidateCondition = AlarmAnchorReplayCondition::Indeterminate;
    AlarmAnchorReplayCondition endCondition = AlarmAnchorReplayCondition::Indeterminate;
    AlarmAnchorReplayComparison comparison = AlarmAnchorReplayComparison::Indeterminate;
};
struct AlarmAnchorReplayTransition {
    QString recordId, occurrenceId;
    AlarmAnchorReplayOccurrenceOrigin occurrenceOrigin = AlarmAnchorReplayOccurrenceOrigin::Event;
    AlarmRule rule;
    AlarmTransitionKind transition = AlarmTransitionKind::Activated;
    QJsonObject event;
};
struct AlarmAnchorReplayGap {
    QString code, ruleId;
    quint64 fromSequence = 0, toSequence = 0;
};
struct AlarmAnchorReplayReport {
    AlarmRecoveryAnchorView start, end;
    quint64 checkedNextSequence = 0;
    qsizetype pointInputCount = 0;
    AlarmAnchorReplayComparison pointComparison = AlarmAnchorReplayComparison::Indeterminate;
    std::optional<realtime::PointState> candidatePoint;
    QVector<AlarmAnchorReplayRuleResult> rules;
    QVector<AlarmAnchorReplayTransition> transitions;
    QVector<AlarmAnchorReplayGap> gaps;
    realtime::UtcInstant processedTime;
    // Kept for deterministic validation, never serialized into the HTTP report.
    QJsonArray inputEvents;
};

class AlarmAnchorReplay final {
public:
    static constexpr qsizetype MaximumInputs = 1000;
    static constexpr qsizetype MaximumInputBytes = 8 * 1024 * 1024;
    static constexpr qsizetype MaximumRules = MaximumConfiguredAlarmRules;
    static constexpr qsizetype MaximumTransitions = 4096;
    static constexpr qsizetype MaximumGaps = 4096;
    static constexpr qsizetype MaximumReportBytes = 4 * 1024 * 1024;
    static persistence::DbResult<AlarmAnchorReplayReport> prepare(
        const AlarmRecoveryAnchorView &start, const AlarmRecoveryAnchorView &end,
        const QJsonArray &contiguousRawEvents, realtime::UtcInstant processedTime);
};

bool validateAlarmAnchorReplayReport(const AlarmAnchorReplayReport &report);
QJsonObject encodeAlarmAnchorReplayReportJson(const AlarmAnchorReplayReport &report);

} // namespace powercommscada::alarm
