#pragma once

#include "powercommscada/alarm/IAlarmRecoveryRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>

namespace powercommscada::persistence::mysql {
class MySqlAlarmRecoveryRepository final : public alarm::IAlarmRecoveryRepository {
public:
    ~MySqlAlarmRecoveryRepository() override;
    static DbResult<std::unique_ptr<MySqlAlarmRecoveryRepository>> connect(
        const MySqlProbeConfig &, QStringView password);
    DbResult<event::EventConsumerCheckpoint> commit(const alarm::AlarmRecoveryCandidate &) override;
    DbResult<QVector<alarm::AlarmRecoveryStoredRecord>> query(
        QStringView projectId, QStringView pointId, qsizetype limit, quint64 afterOrdinal = 0) override;
private:
    class Impl;
    explicit MySqlAlarmRecoveryRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
