#pragma once

#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/DbContracts.h"

#include <QList>
#include <optional>

namespace powercommscada::alarm {

class IAlarmRuleRepository
{
public:
    virtual ~IAlarmRuleRepository() = default;
    virtual persistence::DbResult<std::optional<AlarmRuleRecord>> find(
        QStringView projectId, QStringView revisionId, QStringView ruleId) = 0;
    virtual persistence::DbResult<QList<AlarmRuleRecord>> list(
        QStringView projectId, QStringView revisionId) = 0;
    // expectedRuleRowVersion=0 creates; both CAS values protect edits. Saving
    // only changes a current-baseline draft and invalidates derived artifacts.
    virtual persistence::DbResult<AlarmRuleSaveResult> saveDraft(
        const AlarmRuleRecord &record, quint64 expectedRuleRowVersion,
        quint64 expectedRevisionRowVersion) = 0;
};

} // namespace powercommscada::alarm
