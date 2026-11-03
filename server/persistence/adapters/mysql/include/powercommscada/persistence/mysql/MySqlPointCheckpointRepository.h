#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/realtime/IPointCheckpointRepository.h"
#include "powercommscada/realtime/PartitionCheckpointRecord.h"

#include <memory>

namespace powercommscada::persistence::mysql {

class MySqlPointCheckpointRepository final
    : public realtime::IPointCheckpointRepository, public realtime::IPartitionCheckpointRepository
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

    DbResult<std::optional<realtime::PartitionCheckpointRecord>> loadPartition(
        QStringView project, QStringView revision, QStringView node, QStringView partition) override;
    DbResult<void> replacePartition(const realtime::PartitionCheckpointRecord &, quint64 expectedRowVersion) override;

private:
    class Impl;
    explicit MySqlPointCheckpointRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
