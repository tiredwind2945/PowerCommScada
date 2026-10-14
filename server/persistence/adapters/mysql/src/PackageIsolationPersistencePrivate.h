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
DbResult<void> interruptForJobWithinTransaction(QSqlDatabase &, const project::PackageJob &);
}
