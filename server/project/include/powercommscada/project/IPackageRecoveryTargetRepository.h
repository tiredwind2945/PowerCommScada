#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/EncryptedPackageCapture.h"
#include "powercommscada/project/PackageRecoveryCatalog.h"

namespace powercommscada::project {

// Fixed by the target deployment, never read from an import or request body.
struct PackageRecoveryTargetBinding {
    QString instanceId;
    QString deploymentId;
    QString identityDomainId;
};
struct PackageRecoveryTargetSnapshot {
    PackageRecoveryTargetBinding binding;
    QDateTime capturedAtUtc;
    PackageRecoveryCatalog catalog;
    QByteArray inventorySha256;
    QByteArray configurationSha256;
    QByteArray identitySha256;
    QByteArray authzVectorSha256;
};
bool validatePackageRecoveryTargetBinding(const PackageRecoveryTargetBinding &);
bool sealPackageRecoveryTargetSnapshot(PackageRecoveryTargetSnapshot *, QString *error = nullptr);
bool validatePackageRecoveryTargetSnapshot(const PackageRecoveryTargetSnapshot &, QString *error = nullptr);

class IPackageRecoveryTargetRepository {
public:
    virtual ~IPackageRecoveryTargetRepository() = default;
    // One connection owns the complete read-only consistent transaction.
    // Permission, timeout and cancellation are checked at capture boundaries.
    virtual persistence::DbResult<PackageRecoveryTargetSnapshot> capture(
        const PackageCaptureControl &, const PackageRecoveryCatalogLimits & = {}) = 0;
};
} // namespace powercommscada::project
