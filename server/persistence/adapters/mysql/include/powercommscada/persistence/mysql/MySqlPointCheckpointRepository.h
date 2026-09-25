#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/realtime/IPointCheckpointRepository.h"

#include <memory>

namespace powercommscada::persistence::mysql {

class MySqlPointCheckpointRepository final
    : public realtime::IPointCheckpointRepository
{
public:
    ~MySqlPointCheckpointRepository() override;
    MySqlPointCheckpointRepository(const MySqlPointCheckpointRepository &) = delete;
    MySqlPointCheckpointRepository &operator=(const MySqlPointCheckpointRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlPointCheckpointRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<realtime::PointCheckpoint>> load(
        QStringView projectId, QStringView nodeId) override;
    DbResult<void> replace(
        const realtime::PointCheckpoint &checkpoint,
        const std::optional<QString> &expectedCheckpointId) override;

private:
    class Impl;
    explicit MySqlPointCheckpointRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
