#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"

#include <QByteArray>

namespace powercommscada::alarm {

enum class AlarmConditionKind {
    BooleanEquals, DoublePointEquals, AnalogHigh, AnalogLow, QualityAbnormal, IntegerHigh, IntegerLow,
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
};

enum class AlarmCondition { Normal, Abnormal, Indeterminate, Invalid };

bool validateAlarmRule(const AlarmRule &rule);
// Analog rules accept float64 only; source integer/counter/decimal semantics
// are never silently rounded. Explicit integer rules accept int64 only.
// Invalid quality makes value rules indeterminate.
AlarmCondition evaluateAlarmCondition(const AlarmRule &rule,
                                      const realtime::PointState &point,
                                      bool currentlyActive);
QByteArray alarmRuleFingerprint(const AlarmRule &rule);

} // namespace powercommscada::alarm
