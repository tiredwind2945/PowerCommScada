#pragma once

#include "powercommscada/project/IPackageRecoveryIsolationRepository.h"
#include "powercommscada/project/PackageRecoveryPlanningService.h"
#include <QMutex>

namespace powercommscada::project {

class PackageRecoveryIsolationService final {
public:
    using Clock = std::function<QDateTime()>;
    PackageRecoveryIsolationService(QString instanceId, PackageImportStaging &,
        IPackageJobRepository &, IPackageRecoveryIsolationRepository &,
        IPackageRecoveryTargetRepository &, IPackageRecoveryDependencyProvider &,
        IPackageRecoveryIsolationKeyProvider &, PackageOperationAuthorization &,
        PackageRecoveryCatalogLimits = {}, Clock = {});
    persistence::DbResult<quint64> reconcileInterrupted();
    bool isolate(const PackageRecoveryPlan &, const PackageOperationActor &, QByteArrayView sourceKey,
        const PackageCancellationToken *, PackageRecoveryIsolationReceipt *, QString *error = nullptr);
    bool query(QStringView jobId, const PackageOperationActor &,
        PackageRecoveryIsolationReceipt *, QString *error = nullptr);
    bool cancel(QStringView jobId, const PackageOperationActor &,
        PackageRecoveryIsolationReceipt *, QString *error = nullptr);
private:
    QString m_instanceId;
    PackageImportStaging &m_staging;
    IPackageJobRepository &m_jobs;
    IPackageRecoveryIsolationRepository &m_repository;
    IPackageRecoveryTargetRepository &m_target;
    IPackageRecoveryDependencyProvider &m_dependencies;
    IPackageRecoveryIsolationKeyProvider &m_keys;
    PackageOperationAuthorization &m_authorization;
    PackageRecoveryCatalogLimits m_limits;
    Clock m_clock;
    QMutex m_execution;
    bool m_ready = false;
};
} // namespace powercommscada::project
