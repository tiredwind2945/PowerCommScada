#pragma once

#include "powercommscada/project/IPackageRecoveryTargetRepository.h"
#include "powercommscada/project/PackageJob.h"
#include "powercommscada/project/PackageOperationAuthorization.h"

namespace powercommscada::project {

enum class PackageRecoverySecretStatus { Unknown, Missing, VerifiedCompatible, ResetRequired, RewrapRequired, Unsupported };
struct PackageRecoverySecretEvidence {
    QString reference;
    PackageRecoverySecretStatus status = PackageRecoverySecretStatus::Unknown;
    QString versionId; // opaque trusted-provider version, never a hash of secret bytes
};
struct PackageRecoveryDependencyRequest {
    PackageRecoveryTargetBinding target;
    QString sourceDeploymentId;
    QString sourceIdentityDomainId;
    QByteArray encryptedSha256;
    QByteArray sourceCatalogSha256;
    QStringList secretRefs;
    QStringList requiredNodeIds;
};
struct PackageRecoveryDependencyEvidence {
    QString providerRevision;
    bool sourceTrusted = false;
    bool maintenanceWindowVerified = false;
    bool identityReviewVerified = false;
    bool trustRebindingVerified = false;
    QVector<PackageRecoverySecretEvidence> secrets;
    QByteArray evidenceSha256;
};
// A trusted deployment adapter must read current source-trust, identity review,
// secret-version and node admission evidence. This has no client JSON decoder.
class IPackageRecoveryDependencyProvider {
public:
    virtual ~IPackageRecoveryDependencyProvider() = default;
    virtual persistence::DbResult<PackageRecoveryDependencyEvidence> readCurrent(
        const PackageRecoveryDependencyRequest &) = 0;
};
class UnresolvedPackageRecoveryDependencies final : public IPackageRecoveryDependencyProvider {
public:
    persistence::DbResult<PackageRecoveryDependencyEvidence> readCurrent(
        const PackageRecoveryDependencyRequest &) override;
};

struct PackageRecoverySourceEvidence {
    QString artifactId;
    QString packageId;
    QString deploymentId;
    QString identityDomainId;
    quint32 schemaVersion = 0;
    QByteArray encryptedSha256;
    QByteArray manifestSha256;
    QByteArray validationReportSha256;
    QByteArray stagingReportSha256;
    QByteArray catalogSha256;
};
struct PackageRecoveryTargetEvidence {
    PackageRecoveryTargetBinding binding;
    quint32 schemaVersion = 0;
    QByteArray inventorySha256;
    QByteArray configurationSha256;
    QByteArray identitySha256;
    QByteArray authzVectorSha256;
};
enum class PackageRecoveryDecisionClass { NewEntity, IdenticalEntity, ContentConflict, IdentityKindConflict, LoginNameConflict, ArchiveOnly, RuntimeQuarantine, DerivedRebuild };
enum class PackageRecoveryDecisionAction { StagePendingActivation, KeepExisting, ReviewIdentity, DisableAndReviewTrust, Block, ArchiveInSourceNamespace, QuarantineRuntime, RebuildArtifact };
struct PackageRecoveryDecision {
    PackageRecoveryEntityKey key;
    QString participantId;
    PackageRecoveryDecisionClass classification = PackageRecoveryDecisionClass::NewEntity;
    PackageRecoveryDecisionAction action = PackageRecoveryDecisionAction::Block;
    QByteArray sourceSha256;
    QByteArray targetSha256;
    bool hasTargetRowVersion = false;
    quint64 targetRowVersion = 0;
    QString reasonCode;
};
struct PackageRecoveryPlan {
    quint32 schemaVersion = 1;
    quint32 policyVersion = 1;
    QString planId;
    QString jobId;
    quint64 jobRowVersion = 0;
    PackageOperationActor actor;
    QString grantId;
    PackageRecoverySourceEvidence source;
    PackageRecoveryTargetEvidence target;
    PackageRecoveryDependencyEvidence dependencies;
    QVector<PackageRecoveryDecision> decisions;
    QStringList blockers;
    QDateTime createdAtUtc;
    QDateTime expiresAtUtc;
    QByteArray planSha256;
    bool executionEligible = false;
    bool activationEligible = false;
};

QString packageRecoverySecretStatusName(PackageRecoverySecretStatus);
QString packageRecoveryDecisionClassName(PackageRecoveryDecisionClass);
QString packageRecoveryDecisionActionName(PackageRecoveryDecisionAction);
bool sealPackageRecoveryDependencyEvidence(PackageRecoveryDependencyEvidence *,
    const PackageRecoveryDependencyRequest &, QString *error = nullptr);
bool validatePackageRecoveryDependencyEvidence(const PackageRecoveryDependencyEvidence &,
    const PackageRecoveryDependencyRequest &, QString *error = nullptr);
QByteArray encodePackageRecoveryPlan(const PackageRecoveryPlan &, bool includeDigest = true);
bool validatePackageRecoveryPlan(const PackageRecoveryPlan &, QString *error = nullptr);
// Pure planning. A matching digest or a completed report never creates a permit.
bool buildPackageRecoveryPlan(const PackageJob &, const PackageRecoverySourceEvidence &,
    const PackageRecoveryCatalog &, const PackageRecoveryTargetSnapshot &,
    const PackageRecoveryDependencyEvidence &, const PackageOperationActor &, const PackageOperationAuthorizationReceipt &,
    const QDateTime &now, PackageRecoveryPlan *, QString *error = nullptr);

// Same non-executable decisions, but only for a current Isolated job. The
// controlled caller must authenticate and bind its Sealed SQL generation.
bool buildIsolatedPackageRecoveryPlan(const PackageJob &, const PackageRecoverySourceEvidence &,
    const PackageRecoveryCatalog &, const PackageRecoveryTargetSnapshot &,
    const PackageRecoveryDependencyEvidence &, const PackageOperationActor &, const PackageOperationAuthorizationReceipt &,
    const QDateTime &now, PackageRecoveryPlan *, QString *error = nullptr);

} // namespace powercommscada::project
