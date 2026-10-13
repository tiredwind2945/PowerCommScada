#pragma once

#include "powercommscada/alarm/AlarmAnchorReplay.h"
#include "powercommscada/alarm/AlarmRecoveryCheckpointRecord.h"

namespace powercommscada::alarm {
enum class AlarmCheckpointReplayOccurrenceOrigin { Checkpoint, Event };
struct AlarmCheckpointReplayRuleResult {
    AlarmRule rule;
    AlarmAnchorReplayCondition baselineCondition = AlarmAnchorReplayCondition::Indeterminate;
    AlarmAnchorReplayCondition candidateCondition = AlarmAnchorReplayCondition::Indeterminate;
    AlarmAnchorReplayCondition endCondition = AlarmAnchorReplayCondition::Indeterminate;
    AlarmAnchorReplayComparison comparison = AlarmAnchorReplayComparison::Indeterminate;
    std::optional<AlarmRecoveryCheckpointRecord> startCheckpoint, endCheckpoint;
    std::optional<AlarmState> candidateState;
};
struct AlarmCheckpointReplayTransition {
    QString recordId, occurrenceId;
    AlarmCheckpointReplayOccurrenceOrigin occurrenceOrigin = AlarmCheckpointReplayOccurrenceOrigin::Event;
    AlarmRule rule;
    AlarmTransitionKind transition = AlarmTransitionKind::Activated;
    QJsonObject event;
};
struct AlarmCheckpointReplayReport {
    AlarmRecoveryAnchorView start, end;
    QVector<AlarmCheckpointReplayRuleResult> rules;
    QVector<AlarmCheckpointReplayTransition> transitions;
    QVector<AlarmAnchorReplayGap> gaps;
    // Private deterministic evidence. Public point fields retain unchanged v1
    // serialization; neither this nor inputEvents is an execution authority.
    AlarmAnchorReplayReport pointEvidence;
    QVector<AlarmRecoveryCheckpointRecord> startCheckpoints, endCheckpoints;
    QJsonArray inputEvents;
    realtime::UtcInstant processedTime;
};
class AlarmCheckpointReplay final {
public:
    static persistence::DbResult<AlarmCheckpointReplayReport> prepare(
        const AlarmRecoveryAnchorView &start, const AlarmRecoveryAnchorView &end,
        const QVector<AlarmRecoveryCheckpointRecord> &startCheckpoints,
        const QVector<AlarmRecoveryCheckpointRecord> &endCheckpoints,
        const QJsonArray &contiguousRawEvents, realtime::UtcInstant processedTime);
};
bool validateAlarmCheckpointReplayReport(const AlarmCheckpointReplayReport &report);
QJsonObject encodeAlarmCheckpointReplayReportJson(const AlarmCheckpointReplayReport &report);
} // namespace powercommscada::alarm
