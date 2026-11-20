#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/PackageManifest.h"
#include <QDateTime>
#include <QByteArrayView>
#include <functional>

namespace powercommscada::persistence::mysql {
struct PackageSnapshotOptions {
    quint64 maximumRecordBytes = 384 * 1024 * 1024;
    quint64 maximumRecords = 100000000;
    quint64 maximumTotalBytes = 10ULL * 1024 * 1024 * 1024;
    int timeoutMilliseconds = 300000;
    // Optional independent relational image captured within the SAME snapshot.
    // Trusted local destination only; must be a new private directory.
    QString storageDirectory;
    // Deployment-only: called while every registered table is read-locked.
    // The caller fixes stopped host files before returning true. Never from HTTP.
    std::function<bool()> fixStoppedHostFiles;
};
using PackageSnapshotSink = std::function<bool(QStringView, QByteArrayView, QString *)>;
struct PackageTableCount {
    QString tableName;
    quint64 recordCount = 0;
    bool payloadIncluded = true;
};
struct PackageSnapshotResult {
    quint32 schemaVersion = 1;
    quint64 sourceSchemaVersion = 0;
    QString captureId;
    QDateTime boundaryUtc;
    QVector<PackageTableCount> tableCounts;
    QVector<project::PackageProjectSnapshot> projects;
    project::PackageIdentitySnapshot identitySnapshot;
    QVector<project::PackageWatermarkSummary> watermarks;
    quint64 recordCount = 0;
    quint64 totalBytes = 0;
    QStringList externalSecretRefs;
};
// A single thread owns the only connection and the entire read-only InnoDB
// consistent snapshot. The sink must consume each borrowed payload immediately.
// Success or failure closes the connection; live sessions are never exported.
class MySqlPackageSnapshotRepository final {
public:
    static DbResult<std::unique_ptr<MySqlPackageSnapshotRepository>> connect(
        const MySqlProbeConfig &, QStringView password);
    ~MySqlPackageSnapshotRepository();
    DbResult<PackageSnapshotResult> captureInstance(const PackageSnapshotSink &,
        const PackageSnapshotOptions & = {});
private:
    class Impl;
    explicit MySqlPackageSnapshotRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
