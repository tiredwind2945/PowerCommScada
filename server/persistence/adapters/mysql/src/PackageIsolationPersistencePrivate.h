#pragma once
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/IPackageRecoveryIsolationRepository.h"
#include <QSqlDatabase>
#include <QSqlQuery>
namespace powercommscada::persistence::mysql::package_isolation {
QString generationColumns();
QString chunkColumns();
bool generationRow(const QSqlQuery &, project::PackageRecoveryGeneration *);
bool chunkRow(const QSqlQuery &, project::PackageRecoveryEncryptedChunk *);
// Caller owns transaction/locks and connection/thread. No transaction controls
// or lifecycle writes. All query results finish before a gate or visitor runs.
DbResult<std::optional<project::PackageRecoveryIsolationMutation>> readByJobWithinTransaction(
    QSqlDatabase &,QStringView jobId,QStringView actorId);
DbResult<quint64> visitChunksWithinTransaction(QSqlDatabase &,QStringView generationId,
    QStringView actorId,quint64 expectedRowVersion,const project::PackageRecoveryTargetBinding &,
    const project::PackageCaptureControl &,const project::PackageRecoveryChunkVisitor &);
DbResult<void> interruptForJobWithinTransaction(QSqlDatabase &, const project::PackageJob &);
}
