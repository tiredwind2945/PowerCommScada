#pragma once
#include "PackageRecoveryTransactionPrivate.h"
#include "powercommscada/project/PackageOperationAuthorization.h"

namespace powercommscada::persistence::mysql::package_recovery {
// Borrowed connection; the owner must outlive this provider. Every read uses
// the same current-subject policy and validates the complete grant file.
std::unique_ptr<project::IInstancePackageAuthorizationProvider> pinnedRecoveryAuthorizationProvider(
    QSqlDatabase &,QString instanceId,
    project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader,
    QString expectedGrantId,std::function<QDateTime()> clock = {});
// Fixed deployment inputs; grant reader is chosen by composition, never a
// source package or request path. Re-evaluates the exact grant each time.
ExclusiveTransaction::SqlAuthorization recoverySqlAuthorization(
    project::PackageOperationAuthorizationRequest,
    project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader,
    QString expectedGrantId,std::function<QDateTime()> clock = {});
}
