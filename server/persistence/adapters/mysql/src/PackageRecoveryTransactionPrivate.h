#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/EncryptedPackageCapture.h"
#include "powercommscada/project/IPackageRecoveryTargetRepository.h"
#include <QSqlDatabase>

namespace powercommscada::persistence::mysql::package_recovery {
struct StorageTransactionOptions {
    int lockWaitSeconds=2;
    int timeoutMilliseconds=30000;
    bool requireIdentityExclusion=false;
};
// SQL-adapter PRIVATE implementation primitive. Not a business repository or
// an authorization receipt. The future typed installer owns its only handle.
class ExclusiveTransaction final {
public:
    using SqlAuthorization=std::function<bool(QSqlDatabase &,QString *)>;
    static DbResult<std::unique_ptr<ExclusiveTransaction>> acquire(
        const MySqlProbeConfig &,QStringView password,const project::PackageCaptureControl &,
        const StorageTransactionOptions & = {},SqlAuthorization = {});
    ~ExclusiveTransaction();
    DbResult<void> check(const project::PackageCaptureControl &);
    DbResult<void> checkBoundAuthorization(const project::PackageCaptureControl &);
    DbResult<void> rollback();
    DbResult<project::PackageRecoveryTargetSnapshot> captureTarget(
        const project::PackageRecoveryTargetBinding &,const project::PackageCaptureControl &,
        const project::PackageRecoveryCatalogLimits & = {});
    using FinalGate=std::function<bool(QSqlDatabase &,QString *)>;
    DbResult<CommitState> commit(const project::PackageCaptureControl &,const FinalGate &);
    // Only SQL adapter code/tests may use this connection. No transaction,
    // DDL, autocommit or lock commands may be issued through the handle.
    QSqlDatabase &database();
private:
    class Impl;
    explicit ExclusiveTransaction(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
