#include "PackageSnapshotPrivate.h"
#include "PackageJobPersistencePrivate.h"
#include "powercommscada/project/PackageJobPackageCodec.h"

namespace powercommscada::persistence::mysql::package_snapshot {
void capturePackageJobs(Context &c) {
    c.scan(QStringLiteral("SELECT ") + package_job::columns() + QStringLiteral(" FROM package_jobs ORDER BY job_id"),
        [&](QSqlQuery &q) {
            project::PackageJob job;
            require(package_job::row(q, &job), QStringLiteral("PACKAGE_SNAPSHOT_JOB_INVALID"));
            c.write(project::PackageJobPackageCodec::descriptor().participantId, project::PackageJobPackageCodec::encode(job));
        });
}
}
