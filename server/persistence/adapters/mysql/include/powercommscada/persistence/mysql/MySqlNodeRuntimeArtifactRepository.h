#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/INodeRuntimeArtifactRepository.h"

#include <memory>

namespace powercommscada::persistence::mysql {

class MySqlNodeRuntimeArtifactRepository final
    : public project::INodeRuntimeArtifactRepository
{
public:
    ~MySqlNodeRuntimeArtifactRepository() override;
    MySqlNodeRuntimeArtifactRepository(
        const MySqlNodeRuntimeArtifactRepository &) = delete;
    MySqlNodeRuntimeArtifactRepository &operator=(
        const MySqlNodeRuntimeArtifactRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlNodeRuntimeArtifactRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<project::NodeRuntimeArtifact> saveFromDraft(
        const project::NodeDraftRuntimeModel &model,
        quint64 expectedArtifactRowVersion) override;
    DbResult<std::optional<project::NodeRuntimeArtifact>> find(
        QStringView revisionId, QStringView nodeId) override;

private:
    class Impl;
    explicit MySqlNodeRuntimeArtifactRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::persistence::mysql
