#pragma once

#include "powercommscada/project/IPackageJobRepository.h"
#include "powercommscada/project/PackageImportStaging.h"
#include "powercommscada/project/PackageRecoveryPlan.h"
#include <functional>

namespace powercommscada::project {
struct PackageRecoveryCommitCheck {
    QString planId;
    bool evidenceCurrent = false;
    bool executionEligible = false;
    bool activationEligible = false;
    QStringList blockers;
    QDateTime revalidatedAtUtc;
    bool inventoryUnchanged = false;
    QByteArray currentInventorySha256;
};
// Owned by the same bounded worker as the repositories. This service has no
// commit/apply/activation method and never changes a PackageJob lifecycle.
class PackageRecoveryPlanningService final {
public:
    using Clock = std::function<QDateTime()>;
    PackageRecoveryPlanningService(QString serverInstanceId, PackageImportStaging &,
        IPackageJobRepository &, IPackageRecoveryTargetRepository &,
        IPackageRecoveryDependencyProvider &, PackageOperationAuthorization &,
        PackageRecoveryCatalogLimits = {}, Clock = {});
    bool createPlan(QStringView jobId, const PackageOperationActor &, QByteArrayView key,
        const PackageCancellationToken *, PackageRecoveryPlan *, QString *error = nullptr);
    // Rebuilds every decision from authenticated source/current target/current
    // dependencies and authorizes again. The result is an audit/report value,
    // never a reusable permit: executionEligible remains false.
    bool checkBeforeCommit(const PackageRecoveryPlan &, const PackageOperationActor &,
        QByteArrayView key, const PackageCancellationToken *, PackageRecoveryCommitCheck *,
        QString *error = nullptr);
private:
    bool derive(QStringView jobId, const PackageOperationActor &, QByteArrayView key,
        const PackageCancellationToken *, PackageRecoveryPlan *, QString *error);
    QString m_instanceId;
    PackageImportStaging &m_staging;
    IPackageJobRepository &m_jobs;
    IPackageRecoveryTargetRepository &m_target;
    IPackageRecoveryDependencyProvider &m_dependencies;
    PackageOperationAuthorization &m_authorization;
    PackageRecoveryCatalogLimits m_limits;
    Clock m_clock;
};
} // namespace powercommscada::project
