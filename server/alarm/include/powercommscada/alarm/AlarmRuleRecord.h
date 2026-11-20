#pragma once

#include "powercommscada/alarm/AlarmRule.h"

#include <QByteArrayView>

namespace powercommscada::alarm {

inline constexpr qsizetype MaximumRevisionAlarmRules = MaximumConfiguredAlarmRules;
inline constexpr qsizetype MaximumAlarmRuleBytes = 8192;

struct AlarmRuleRecord
{
    AlarmRule rule;
    bool enabled = true;
    quint64 rowVersion = 1;
};

struct AlarmRuleSaveResult
{
    AlarmRuleRecord record;
    quint64 revisionRowVersion = 0;
};

bool validateAlarmRuleRecord(const AlarmRuleRecord &record);
// Complete revision directory; rejects dangling, cross-node and chained gates.
bool validateAlarmRuleDependencies(const QList<AlarmRuleRecord> &records);
QByteArray encodeAlarmRule(const AlarmRule &rule);
bool decodeAlarmRule(QByteArrayView payload, AlarmRule *rule, QString *error = nullptr);

} // namespace powercommscada::alarm
