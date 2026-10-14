#pragma once

#include "powercommscada/project/PackageRecoveryIsolation.h"
#include "powercommscada/project/EncryptedPackageCapture.h"
#include <optional>

namespace powercommscada::project {

struct PackageRecoveryIsolationMutation {
    PackageRecoveryGeneration generation;
    PackageJob job;
};
struct PackageRecoveryIsolationBegin {
    PackageRecoveryGeneration generation; // initial Writing, rowVersion 0
    PackageJob expectedJob; // immutable original Staged evidence
    identity::audit::AuditContext auditContext;
};
struct PackageRecoveryIsolationAppend {
    QString generationId;
    QString actorId;
    quint64 expectedGenerationRowVersion = 0;
    quint64 expectedJobRowVersion = 0;
    PackageRecoveryEncryptedChunk chunk;
};
struct PackageRecoveryIsolationSeal {
    QString generationId;
    QString actorId;
    quint64 expectedGenerationRowVersion = 0;
    quint64 expectedJobRowVersion = 0;
    QByteArray encryptedChunksSha256;
    identity::audit::AuditContext auditContext;
};
struct PackageRecoveryIsolationAbort {
    QString generationId;
    QString actorId;
    quint64 expectedGenerationRowVersion = 0;
    quint64 expectedJobRowVersion = 0;
    QString reasonCode;
    bool cancelled = false;
    identity::audit::AuditContext auditContext;
};
using PackageRecoveryChunkVisitor = std::function<bool(
    const PackageRecoveryEncryptedChunk &, QString *)>;

class IPackageRecoveryIsolationRepository {
public:
    virtual ~IPackageRecoveryIsolationRepository() = default;
    // Every mutation owns its SQL transaction; lifecycle + job + audit commit
    // together. The controlled service supplies fresh server-owned gates.
    virtual persistence::DbResult<PackageRecoveryIsolationMutation> begin(
        const PackageRecoveryIsolationBegin &, const PackageCaptureControl &) = 0;
    virtual persistence::DbResult<PackageRecoveryGeneration> append(
        const PackageRecoveryIsolationAppend &, const PackageCaptureControl &) = 0;
    virtual persistence::DbResult<PackageRecoveryIsolationMutation> seal(
        const PackageRecoveryIsolationSeal &, const PackageCaptureControl &) = 0;
    // Internal compensation after a failed/revoked read; never returns payload.
    virtual persistence::DbResult<PackageRecoveryIsolationMutation> abort(
        const PackageRecoveryIsolationAbort &, const PackageCaptureControl *finalGate = nullptr) = 0;
    virtual persistence::DbResult<std::optional<PackageRecoveryIsolationMutation>> findByJob(
        QStringView jobId, QStringView actorId) = 0;
    // Own read-only consistent transaction, bounded encrypted packets only.
    virtual persistence::DbResult<quint64> visitChunks(QStringView generationId,
        QStringView actorId, quint64 expectedRowVersion, const PackageCaptureControl &,
        const PackageRecoveryChunkVisitor &) = 0;
    // Exclusive single-worker startup. Never resumes writes or activates data.
    virtual persistence::DbResult<quint64> reconcileInterrupted() = 0;
};
} // namespace powercommscada::project
