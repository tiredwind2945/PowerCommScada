#pragma once

#include "powercommscada/project/IForwardingRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {

class MySqlForwardingRepository final : public project::IForwardingRepository
{
public:
    ~MySqlForwardingRepository() override;
    MySqlForwardingRepository(const MySqlForwardingRepository &) = delete;
    MySqlForwardingRepository &operator=(const MySqlForwardingRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlForwardingRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<project::ForwardingConfigurationRecord>> find(
        QStringView projectId, QStringView revisionId) override;
    DbResult<std::optional<project::ForwardingConfigurationRecord>> findPublished(
        QStringView projectId) override;
    DbResult<std::optional<project::ForwardingOperationRecord>> findOperation(
        QStringView projectId, QStringView operationId) override;
    DbResult<project::ForwardingSaveResult> saveDraft(
        const project::ForwardingConfigurationRecord &candidate,
        quint64 expectedConfigurationRowVersion, quint64 expectedRevisionRowVersion,
        QStringView operationId, QStringView actorUserId,
        std::function<bool()> authorize = {}) override;

private:
    class Impl;
    explicit MySqlForwardingRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::persistence::mysql
