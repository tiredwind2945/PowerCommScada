#pragma once

#include "powercommscada/project/PackageImportStaging.h"
#include "powercommscada/project/PackageRecoveryCatalog.h"

namespace powercommscada::project {

// This is the independently implemented source-catalog/replay boundary, not
// an allowlist supplied by deployment configuration. Widen only with the
// corresponding source projection, recovery and compatibility verification.
inline constexpr bool supportsPackageRecoverySourceSchema(quint32 version) {
    return version >= 30 && version <= 46;
}

struct PackageRecoverySourceAnalysis {
    PackageManifest manifest;
    PackageRecoveryCatalog catalog;
    PackageImportPreflightReport preflight;
};

// Reconciles a fully validated record projection against its authenticated
// manifest, including empty participants, IAM counts and stream boundaries.
// This does not authenticate ciphertext or authorize access by itself.
bool finalizePackageRecoverySourceCatalog(const PackageManifest &,
    const PackageParticipantRegistry &, const PackageRecoveryCatalogLimits &,
    PackageRecoveryCatalog *, QString *error = nullptr);

/// Pure metadata projection shared with a trusted SQL snapshot reader. Calling
/// this projector is never evidence of package authentication or ownership.
/// Every append strictly validates the original typed payload before deriving
/// keys/hashes; no decoded restore state or payload survives the call.
/// Source finish (verifyRequiredRefs=true) additionally joins full raw event
/// evidence and checkpoint/anchor evidence through a bounded transient index.
/// A target inventory with false never certifies those cross-record relations.
class PackageRecoveryCatalogProjector final {
public:
    explicit PackageRecoveryCatalogProjector(const PackageParticipantRegistry &,
        const PackageRecoveryCatalogLimits & = {});
    ~PackageRecoveryCatalogProjector();
    bool appendValidatedRecord(QStringView participantId, QByteArrayView originalPayload,
        QString *error = nullptr);
    bool finish(quint32 sourceSchemaVersion, bool verifyRequiredRefs,
        PackageRecoveryCatalog *, QString *error = nullptr);
    quint64 metadataBytesUsed() const;
private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

/// The only source build entry authenticates complete ciphertext first. The
/// caller must bind control.expectedEncryptedSha256 to an owned artifact.
class PackageRecoverySourceCatalogBuilder final {
public:
    static bool build(QIODevice &encryptedSource, QByteArrayView key,
        const PackageParticipantRegistry &, const PackageCaptureControl &,
        const PackageCaptureLimits &, const PackageRecoveryCatalogLimits &,
        PackageManifest *, PackageRecoveryCatalog *, QString *error = nullptr);
};
} // namespace powercommscada::project
