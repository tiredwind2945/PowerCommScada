#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IPackageRecoveryTargetRepository.h"

namespace powercommscada::persistence::mysql {

// The connection configuration and fixed deployment identity are trusted
// composition-root inputs. Each capture uses one fresh native RR snapshot on
// the owning thread; no credential or original record is returned to callers.
class MySqlPackageRecoveryTargetRepository final : public project::IPackageRecoveryTargetRepository {
public:
    static DbResult<std::unique_ptr<MySqlPackageRecoveryTargetRepository>> connect(
        const MySqlProbeConfig &, QStringView password,
        const project::PackageRecoveryTargetBinding &fixedBinding);
    ~MySqlPackageRecoveryTargetRepository();
    DbResult<project::PackageRecoveryTargetSnapshot> capture(
        const project::PackageCaptureControl &,
        const project::PackageRecoveryCatalogLimits & = {}) override;
private:
    class Impl;
    explicit MySqlPackageRecoveryTargetRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
