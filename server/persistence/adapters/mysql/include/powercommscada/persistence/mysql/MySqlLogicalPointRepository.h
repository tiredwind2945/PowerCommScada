#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/ILogicalPointRepository.h"

#include <memory>

namespace powercommscada::persistence::mysql {

class MySqlLogicalPointRepository final : public project::ILogicalPointRepository
{
public:
    ~MySqlLogicalPointRepository() override;
    MySqlLogicalPointRepository(const MySqlLogicalPointRepository &) = delete;
    MySqlLogicalPointRepository &operator=(const MySqlLogicalPointRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlLogicalPointRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);

    DbResult<project::LogicalPoint> createInDraft(
        const project::LogicalPoint &candidate,
        quint64 expectedRevisionRowVersion) override;
    DbResult<std::optional<project::LogicalPoint>> find(
        QStringView revisionId, QStringView pointId) override;
    DbResult<project::LogicalPoint> updateInDraft(
        const project::LogicalPoint &candidate,
        quint64 expectedRevisionRowVersion,
        quint64 expectedPointRowVersion) override;

private:
    class Impl;
    explicit MySqlLogicalPointRepository(std::unique_ptr<Impl> impl);
    DbResult<void> lockDraft(const project::LogicalPoint &point,
                             quint64 expectedRevisionRowVersion);
    DbResult<void> validateInputChannels(const project::LogicalPoint &point);
    DbResult<void> bumpRevision(QStringView revisionId,
                                quint64 expectedRevisionRowVersion);
    DbResult<project::LogicalPoint> finishWrite(QStringView revisionId,
                                                 QStringView pointId);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
