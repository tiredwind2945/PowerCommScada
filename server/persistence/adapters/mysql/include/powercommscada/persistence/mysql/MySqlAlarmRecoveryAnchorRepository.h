#pragma once
#include "powercommscada/alarm/IAlarmRecoveryAnchorRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlAlarmRecoveryAnchorRepository final : public alarm::IAlarmRecoveryAnchorRepository {
public:
    ~MySqlAlarmRecoveryAnchorRepository() override;
    static DbResult<std::unique_ptr<MySqlAlarmRecoveryAnchorRepository>> connect(const MySqlProbeConfig &,QStringView password);
    DbResult<alarm::AlarmRecoveryAnchorRecord> append(const alarm::AlarmRecoveryAnchorRecord &) override;
    DbResult<alarm::AlarmRecoveryAnchorRecord> appendWithCheckpoints(const alarm::AlarmRecoveryAnchorRecord &,
        const QVector<alarm::AlarmRuntimeRecord> &,realtime::UtcInstant capturedTime) override;
    DbResult<QVector<alarm::AlarmRecoveryCheckpointRecord>> checkpoints(
        QStringView projectId,QStringView pointId,quint64 ordinal) override;
    DbResult<QVector<alarm::AlarmRecoveryAnchorView>> query(QStringView projectId,QStringView pointId,
        qsizetype limit,quint64 afterOrdinal=0) override;
    DbResult<std::optional<alarm::AlarmRecoveryAnchorView>> find(
        QStringView projectId,QStringView pointId,quint64 ordinal) override;
    DbResult<QJsonArray> replayInputs(const alarm::AlarmRecoveryAnchorView &start,
        const alarm::AlarmRecoveryAnchorView &end) override;
private:
    DbResult<alarm::AlarmRecoveryAnchorRecord> appendInternal(const alarm::AlarmRecoveryAnchorRecord &,
        const QVector<alarm::AlarmRuntimeRecord> *,realtime::UtcInstant capturedTime);
    class Impl;
    explicit MySqlAlarmRecoveryAnchorRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
