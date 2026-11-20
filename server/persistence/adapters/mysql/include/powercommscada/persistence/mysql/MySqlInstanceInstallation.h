#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {
struct IndependentInstanceInstallation {
    QString databaseName;
    quint64 schemaVersion = 0;
    quint64 recordCount = 0;
    QString reviewUsername;
};
// Only creates a fresh, random candidate database. Never changes deployment
// configuration, existing databases, runtime state or activation eligibility.
// Requires trusted deployment provisioner credentials with CREATE DATABASE.
class MySqlInstanceInstallation final {
public:
    static DbResult<IndependentInstanceInstallation> install(
        const MySqlProbeConfig &, QStringView password,
        const QString &recordsDirectory, const QString &storageDirectory,
        const QString &receiptPath, QStringView reviewPassword = {});
};
}
