#pragma once

#include "powercommscada/project/PackageImportStaging.h"
#include "powercommscada/project/PackageRecoveryCatalog.h"

namespace powercommscada::project {

struct PackageRecoverySourceAnalysis {
    PackageManifest manifest;
    PackageRecoveryCatalog catalog;
    PackageImportPreflightReport preflight;
};

/// Pure metadata projection shared with a trusted SQL snapshot reader. Calling
/// this projector is never evidence of package authentication or ownership.
/// Every append strictly validates the original typed payload before deriving
/// keys/hashes; no decoded restore state or payload survives the call.
class PackageRecoveryCatalogProjector final {
public:
    explicit PackageRecoveryCatalogProjector(const PackageParticipantRegistry &,
        const PackageRecoveryCatalogLimits & = {});
    ~PackageRecoveryCatalogProjector();
    bool appendValidatedRecord(QStringView participantId, QByteArrayView originalPayload,
        QString *error = nullptr);
    bool finish(quint32 sourceSchemaVersion, bool verifyRequiredRefs,
        PackageRecoveryCatalog *, QString *error = nullptr);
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
