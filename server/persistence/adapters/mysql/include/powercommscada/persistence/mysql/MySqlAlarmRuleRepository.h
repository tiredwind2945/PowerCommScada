#pragma once

#include "powercommscada/alarm/IAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {

class MySqlAlarmRuleRepository final : public alarm::IAlarmRuleRepository
{
public:
    ~MySqlAlarmRuleRepository() override;
    MySqlAlarmRuleRepository(const MySqlAlarmRuleRepository &) = delete;
    MySqlAlarmRuleRepository &operator=(const MySqlAlarmRuleRepository &) = delete;
    static DbResult<std::unique_ptr<MySqlAlarmRuleRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<alarm::AlarmRuleRecord>> find(
        QStringView projectId, QStringView revisionId, QStringView ruleId) override;
    DbResult<QList<alarm::AlarmRuleRecord>> list(
        QStringView projectId, QStringView revisionId) override;
    DbResult<alarm::AlarmRuleSaveResult> saveDraft(
        const alarm::AlarmRuleRecord &record, quint64 expectedRuleRowVersion,
        quint64 expectedRevisionRowVersion) override;
private:
    class Impl;
    explicit MySqlAlarmRuleRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
