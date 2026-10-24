#pragma once
#include "PackageRecoveryAuthorizationPrivate.h"
#include "powercommscada/project/PackageRecoveryStoredSourceService.h"

namespace powercommscada::persistence::mysql::package_recovery {
// All deployment inputs are fixed by trusted composition, never package data.
// Success retains the exclusive boundary and reports evidence only; failure
// rolls back/closes it. No installation or transaction commit is performed.
DbResult<project::PackageRecoveryCommitCheck> checkLockedStoredPlan(
    ExclusiveTransaction &,const project::PackageRecoveryTargetBinding &,
    const project::PackageOperationAuthorizationRequest &,
    project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader,
    QString expectedGrantId,const project::PackageRecoveryStoredPlan &,
    project::IPackageRecoveryDependencyProvider &,project::IPackageRecoveryIsolationKeyProvider &,
    const project::PackageCaptureControl &,const project::PackageCancellationToken * = nullptr,
    const project::PackageRecoveryCatalogLimits & = {},std::function<QDateTime()> clock = {},
    project::PackageRecoveryProjectRecords * = nullptr);
}
