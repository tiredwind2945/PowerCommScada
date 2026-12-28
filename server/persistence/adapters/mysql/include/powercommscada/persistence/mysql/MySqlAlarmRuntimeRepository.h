#pragma once

#include "powercommscada/alarm/IAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {

class MySqlAlarmRuntimeRepository final : public alarm::IAlarmRuntimeRepository
{
public:
    ~MySqlAlarmRuntimeRepository() override;
    MySqlAlarmRuntimeRepository(const MySqlAlarmRuntimeRepository &) = delete;
    MySqlAlarmRuntimeRepository &operator=(const MySqlAlarmRuntimeRepository &) = delete;
    static DbResult<std::unique_ptr<MySqlAlarmRuntimeRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<alarm::AlarmRuntimeRecord>> findState(const alarm::AlarmRule &) override;
    DbResult<QVector<alarm::AlarmRuntimeRecord>> listStates(QStringView projectId, QStringView configRevision,
        qsizetype limit, QStringView afterRuleId = {}) override;
    DbResult<QVector<alarm::AlarmTransitionRecord>> listTransitions(QStringView projectId,
        QStringView configRevision, QStringView ruleId, qsizetype limit, quint64 afterOrdinal = 0) override;
    DbResult<alarm::AlarmTransitionPage> queryTransitions(const alarm::AlarmTransitionQuery &) override;
    DbResult<alarm::AlarmTransitionSnapshot> exportTransitions(const alarm::AlarmTransitionQuery &,
        const std::function<bool()> &) override;
    DbResult<void> replaceStateGuarded(const alarm::AlarmRuntimeRecord &,quint64,
        const std::optional<alarm::AlarmTransition> &,const std::function<bool()> &) override;
    DbResult<void> replaceState(const alarm::AlarmRuntimeRecord &, quint64 expectedRowVersion,
        const std::optional<alarm::AlarmTransition> &) override;
    qsizetype maximumAtomicWrites() const override { return alarm::MaximumAlarmAtomicWrites; }
    qsizetype maximumSequentialWrites() const override { return alarm::MaximumAlarmAtomicWrites; }
    DbResult<void> replaceSequenceGuarded(const QVector<alarm::AlarmRuntimeWrite> &,
        const std::function<bool()> & = {}) override;
    DbResult<void> replaceStatesGuarded(const QVector<alarm::AlarmRuntimeWrite> &,
        const std::function<bool()> & = {}) override;
private:
    DbResult<void> replaceStatesOnce(const QVector<alarm::AlarmRuntimeWrite> &, const std::function<bool()> &);
    DbResult<void> replaceSequenceOnce(const QVector<alarm::AlarmRuntimeWrite> &, const std::function<bool()> &);
    struct RevisionLock {
        QString projectId;
        QString revisionId;
    };
    DbResult<void> lockPublishedRevision(const alarm::AlarmRule &, RevisionLock &);
    DbResult<void> lockPublishedRule(const alarm::AlarmRule &, RevisionLock &);
    DbResult<void> writeState(const alarm::AlarmRuntimeRecord &,quint64,
        const std::optional<alarm::AlarmTransition> &,const std::function<bool()> &,RevisionLock &,bool *replayed);
    class Impl;
    explicit MySqlAlarmRuntimeRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
