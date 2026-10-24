#pragma once

#include "powercommscada/project/ICalculationRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {

class MySqlCalculationRepository final : public project::ICalculationRepository
{
public:
    ~MySqlCalculationRepository() override;
    MySqlCalculationRepository(const MySqlCalculationRepository &) = delete;
    MySqlCalculationRepository &operator=(const MySqlCalculationRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlCalculationRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<project::CalculationConfigurationRecord>> find(
        QStringView projectId, QStringView revisionId) override;
    DbResult<std::optional<project::CalculationConfigurationRecord>> findPublished(
        QStringView projectId) override;
    DbResult<QVector<project::CalculationConfiguration>> publishedConfigurations();
    DbResult<QVector<project::PublishedDerivedArtifact>> publishedDerivedArtifacts();
    DbResult<std::optional<project::CalculationOperationRecord>> findOperation(
        QStringView projectId, QStringView operationId) override;
    DbResult<project::CalculationSaveResult> saveDraft(
        const project::CalculationConfigurationRecord &candidate,
        quint64 expectedConfigurationRowVersion, quint64 expectedRevisionRowVersion,
        QStringView operationId, QStringView actorUserId,
        std::function<bool()> authorize = {}) override;

private:
    class Impl;
    explicit MySqlCalculationRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::persistence::mysql
