#pragma once

#include "powercommscada/project/EncryptedPackageCapture.h"
#include "powercommscada/project/PackageJob.h"
#include <QSet>

namespace powercommscada::project {

struct PackageRecoverySourceAnalysis;
struct PackageRecoveryCatalogLimits;

struct PackageImportStagingLimits {
    PackageCaptureLimits capture;
    quint64 maximumArtifactBytes = 10ULL * 1024 * 1024 * 1024;
    quint64 maximumStoredBytes = 20ULL * 1024 * 1024 * 1024;
    quint32 maximumArtifacts = 64;
    int maximumDurationMs = 30000;
    // A deployment-controlled compatibility table, never upload input.
    QSet<quint32> acceptedSourceSchemaVersions{30, 31, 32, 33, 34, 35, 36};
};

struct PackageImportPreflightReport {
    OwnedPackageArtifactRef artifact;
    QString sourceIdentityDomainId;
    QByteArray manifestSha256;
    QByteArray validationReportSha256;
    QByteArray stagingReportSha256;
    quint64 validatedRecords = 0;
    QStringList externalSecretRefs;
    QStringList unresolvedPrerequisites;
    bool commitEligible = false;
};

/// Persistent private ciphertext storage. The root is server configuration;
/// none of the public artifact APIs accepts a client filesystem path.
class PackageImportStaging final {
public:
    static std::unique_ptr<PackageImportStaging> open(QStringView serverOwnedDirectory,
        const PackageParticipantRegistry &, const PackageImportStagingLimits & = {},
        QString *error = nullptr);
    ~PackageImportStaging();
    bool upload(QStringView ownerActorId, QIODevice &encryptedUpload,
        const PackageCaptureControl &, OwnedPackageArtifactRef *artifact,
        QString *error = nullptr);
    bool verifyOwnership(const OwnedPackageArtifactRef &, const PackageCaptureControl &,
        QString *error = nullptr) const;
    bool preflight(const OwnedPackageArtifactRef &, QByteArrayView key,
        const PackageCaptureControl &, PackageImportPreflightReport *,
        QString *error = nullptr) const;
    bool analyseRecoverySource(const OwnedPackageArtifactRef &, QByteArrayView key,
        const PackageCaptureControl &, const PackageRecoveryCatalogLimits &, PackageRecoverySourceAnalysis *,
        QString *error = nullptr) const;
    /// Internal synchronous record replay: complete authenticated immutable
    /// ciphertext first, then original strictly typed bytes. No DB/runtime
    /// effects are installed here; callback and cancellation are bounded.
    bool visitRecoveryRecords(const OwnedPackageArtifactRef &, QByteArrayView key,
        const PackageCaptureControl &, const AuthenticatedPackageRecordVisitor &,
        QString *error = nullptr) const;
    /// Internal cleanup after cancellation/rejection. Does not confer access.
    bool remove(const OwnedPackageArtifactRef &, QString *error = nullptr);
    /// Startup only: caller supplies durable live IDs after reconciliation.
    /// Deletes orphaned ciphertext/metadata, never follows links.
    bool pruneExcept(const QSet<QString> &liveArtifactIds, QString *error = nullptr);
    int maximumDurationMs() const;
    quint32 maximumArtifacts() const;
private:
    class Impl;
    explicit PackageImportStaging(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::project
