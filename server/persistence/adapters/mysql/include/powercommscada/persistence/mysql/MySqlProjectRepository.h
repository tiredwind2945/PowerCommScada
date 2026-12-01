#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IProjectRepository.h"
#include "powercommscada/project/ProjectRebuild.h"

#include <memory>
#include <functional>

namespace powercommscada::persistence::mysql {

class MySqlProjectRepository final : public project::IProjectRepository
{
public:
    ~MySqlProjectRepository() override;

    MySqlProjectRepository(const MySqlProjectRepository &) = delete;
    MySqlProjectRepository &operator=(const MySqlProjectRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlProjectRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);

    DbResult<project::Project> create(const project::Project &project) override;
    DbResult<std::optional<project::Project>> findById(
        QStringView projectId) override;
    DbResult<project::Project> rename(QStringView projectId,
                                      quint64 expectedRowVersion,
                                      QStringView newName) override;

    // Run only while the instance has no engineering revisions. The callback
    // runs synchronously under project/revision locks on this owning thread.
    // false means already configured; failure means the state is unverifiable.
    DbResult<bool> withUnconfiguredInstance(const std::function<void()> &action);

    // The instance supervisor must hold the runtime fence and have stopped the
    // platform and its only managed node before invoking this operation.
    DbResult<void> rebuild(const project::ProjectRebuildRequest &request,
                           const project::ProjectRebuildActor &actor,
                           const QString &localNodeId);

private:
    class Impl;
    explicit MySqlProjectRepository(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
