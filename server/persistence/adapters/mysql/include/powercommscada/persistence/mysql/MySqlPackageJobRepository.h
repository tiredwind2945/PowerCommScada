#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IPackageJobRepository.h"

namespace powercommscada::persistence::mysql {
class MySqlPackageJobRepository final : public project::IPackageJobRepository {
public:
    static DbResult<std::unique_ptr<MySqlPackageJobRepository>> connect(
        const MySqlProbeConfig &, QStringView password);
    ~MySqlPackageJobRepository() override;
    DbResult<project::PackageJob> createUploaded(const project::PackageJobCreate &) override;
    DbResult<std::optional<project::PackageJob>> find(QStringView jobId, QStringView actorId) override;
    DbResult<project::PackageJob> transition(const project::PackageJobTransition &) override;
    DbResult<quint64> reconcileInterrupted() override;
    DbResult<QVector<project::PackageJobArtifactReference>> retainedArtifacts(quint32 maximum) override;
private:
    class Impl;
    explicit MySqlPackageJobRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
