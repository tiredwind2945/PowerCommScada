#pragma once
#include "PackageRecoveryTransactionPrivate.h"
#include "powercommscada/project/IPackageRecoveryRuntimeGuard.h"

namespace powercommscada::persistence::mysql::package_recovery {
// Same storage boundary, plus a live stopped-runtime guard and the existing
// IAM service lease. Does not turn local quiescence into deployment-wide proof.
DbResult<std::unique_ptr<ExclusiveTransaction>> acquireMaintenanceTransaction(
    const MySqlProbeConfig &,QStringView password,
    std::shared_ptr<const project::IPackageRecoveryRuntimeGuard>,
    const project::PackageCaptureControl &,ExclusiveTransaction::SqlAuthorization,
    StorageTransactionOptions = {});
}
