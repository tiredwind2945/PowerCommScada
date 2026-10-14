#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IPackageRecoveryIsolationRepository.h"
namespace powercommscada::persistence::mysql {
class MySqlPackageRecoveryIsolationRepository final : public project::IPackageRecoveryIsolationRepository {
public:
    static DbResult<std::unique_ptr<MySqlPackageRecoveryIsolationRepository>> connect(
        const MySqlProbeConfig &, QStringView password,
        const project::PackageRecoveryTargetBinding &,
        const project::PackageRecoveryIsolationLimits & = {});
    ~MySqlPackageRecoveryIsolationRepository();
    DbResult<project::PackageRecoveryIsolationMutation> begin(const project::PackageRecoveryIsolationBegin &, const project::PackageCaptureControl &) override;
    DbResult<project::PackageRecoveryGeneration> append(const project::PackageRecoveryIsolationAppend &, const project::PackageCaptureControl &) override;
    DbResult<project::PackageRecoveryIsolationMutation> seal(const project::PackageRecoveryIsolationSeal &, const project::PackageCaptureControl &) override;
    DbResult<project::PackageRecoveryIsolationMutation> abort(const project::PackageRecoveryIsolationAbort &, const project::PackageCaptureControl * = nullptr) override;
    DbResult<std::optional<project::PackageRecoveryIsolationMutation>> findByJob(QStringView, QStringView) override;
    DbResult<quint64> visitChunks(QStringView, QStringView, quint64, const project::PackageCaptureControl &, const project::PackageRecoveryChunkVisitor &) override;
    DbResult<quint64> reconcileInterrupted() override;
private:
    class Impl;
    explicit MySqlPackageRecoveryIsolationRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
