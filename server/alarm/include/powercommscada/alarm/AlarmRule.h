#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"

#include <QByteArray>

namespace powercommscada::alarm {

enum class AlarmConditionKind {
    BooleanEquals, DoublePointEquals, AnalogHigh, AnalogLow, QualityAbnormal, IntegerHigh, IntegerLow, HeartbeatTimeout, Compound,
};

enum class AlarmCombination { All, Any };
struct AlarmNumericCondition
{
    AlarmConditionKind kind = AlarmConditionKind::AnalogHigh;
    double threshold = 0.0, hysteresis = 0.0;
};

// An immutable rule from a trusted, published SCADA revision. This value is
// internal; accepting an HTTP payload does not authorize or publish a rule.
struct AlarmRule
{
    QString projectId, nodeId, ruleId, ruleVersion, configRevision;
    QString pointId, bindingId, channelId;
    AlarmConditionKind kind = AlarmConditionKind::BooleanEquals;
    bool booleanValue = true;
    realtime::DoublePointState doublePointValue = realtime::DoublePointState::On;
    double threshold = 0.0;
    double hysteresis = 0.0;
    quint64 activationDelayMillis = 0;
    quint64 recoveryDelayMillis = 0;
    QString severity, guidance; // Empty severity preserves legacy v1/v2 encoding.
    AlarmCombination combination = AlarmCombination::All;
    QVector<AlarmNumericCondition> conditions; // Compound only, same source type.
};

enum class AlarmCondition { Normal, Abnormal, Indeterminate, Invalid };

AlarmConditionKind alarmRuleSourceKind(const AlarmRule &rule);
bool validateAlarmRule(const AlarmRule &rule);
// Analog rules accept float64 only; source integer/counter/decimal semantics
// are never silently rounded. Explicit integer rules accept int64 only.
// Invalid quality makes value rules indeterminate. HeartbeatTimeout returns
// Normal for a healthy sample only; temporal liveness belongs to the state
// machine and must never be inferred from this stateless result alone.
AlarmCondition evaluateAlarmCondition(const AlarmRule &rule,
                                      const realtime::PointState &point,
                                      bool currentlyActive);
QByteArray alarmRuleFingerprint(const AlarmRule &rule);

} // namespace powercommscada::alarm
