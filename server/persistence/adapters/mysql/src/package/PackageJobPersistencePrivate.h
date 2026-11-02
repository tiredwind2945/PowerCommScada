#pragma once
#include "powercommscada/project/PackageJob.h"
#include <QSqlQuery>
#include <QTimeZone>

namespace powercommscada::persistence::mysql::package_job {
inline QString columns() {
    return QStringLiteral("job_id,operation_id,actor_id,artifact_id,artifact_sha256,source_identity_domain_id,manifest_sha256,validation_report_sha256,staging_report_sha256,rejection_code,job_state,row_version,created_at_utc,updated_at_utc");
}
inline bool row(const QSqlQuery &q, project::PackageJob *job) {
    project::PackageJob r;
    r.jobId = q.value(0).toString(); r.operationId = q.value(1).toString(); r.actorId = q.value(2).toString();
    r.artifactId = q.value(3).toString(); r.artifactSha256 = q.value(4).toByteArray();
    r.sourceIdentityDomainId = q.value(5).toString(); r.manifestSha256 = q.value(6).toByteArray();
    r.validationReportSha256 = q.value(7).toByteArray(); r.stagingReportSha256 = q.value(8).toByteArray();
    r.rejectionCode = q.value(9).toString();
    bool ok = false; r.rowVersion = q.value(11).toString().toULongLong(&ok);
    r.createdAtUtc = q.value(12).toDateTime(); r.createdAtUtc.setTimeZone(QTimeZone::UTC);
    r.updatedAtUtc = q.value(13).toDateTime(); r.updatedAtUtc.setTimeZone(QTimeZone::UTC);
    if (!ok || !project::parsePackageJobState(q.value(10).toString(), &r.state) || !project::validatePackageJob(r)) return false;
    *job = std::move(r); return true;
}
}
