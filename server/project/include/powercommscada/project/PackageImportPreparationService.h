#pragma once

#include "powercommscada/project/IPackageJobRepository.h"
#include "powercommscada/project/PackageImportStaging.h"
#include "powercommscada/project/PackageOperationAuthorization.h"
#include <QMutex>

namespace powercommscada::project {

/// Bridges private artifacts to durable jobs. This service deliberately has
/// no commit/restore/apply/publish API; Staged is authenticated preflight only.
class PackageImportPreparationService final {
public:
    PackageImportPreparationService(QString serverInstanceId, PackageImportStaging &,
        IPackageJobRepository &, PackageOperationAuthorization &);
    bool upload(const PackageOperationActor &, QIODevice &encryptedUpload,
        const PackageCancellationToken *, OwnedPackageArtifactRef *, QString *error = nullptr);
    bool createUploaded(QStringView operationId, const PackageOperationActor &,
        const OwnedPackageArtifactRef &, const PackageCancellationToken *, PackageJob *,
        QString *error = nullptr);
    bool prepare(QStringView jobId, const PackageOperationActor &, QByteArrayView key,
        const PackageCancellationToken *, PackageJob *, PackageImportPreflightReport *,
        QString *error = nullptr);
    bool query(QStringView jobId, const PackageOperationActor &, PackageJob *,
        QString *error = nullptr);
    bool cancel(QStringView jobId, const PackageOperationActor &, PackageCancellationToken *,
        PackageJob *, QString *error = nullptr);
    /// Before accepting requests, on the exclusive single-instance worker:
    /// interrupts old jobs, reads/validates retained refs, then prunes orphans.
    persistence::DbResult<quint64> reconcileInterrupted();
private:
    PackageCaptureControl control(const PackageOperationActor &, PackageAuthorizationStage,
        const PackageCancellationToken *, QStringView owner,
        identity::audit::AuditContext *auditContext = nullptr) const;
    bool abortPreparation(const PackageJob &, QString reason, bool cancelled,
        const identity::audit::AuditContext &, QString *error);
    QString m_instanceId;
    PackageImportStaging &m_staging;
    IPackageJobRepository &m_jobs;
    PackageOperationAuthorization &m_authorization;
    QMutex m_execution;
    bool m_ready = false;
};
} // namespace powercommscada::project
