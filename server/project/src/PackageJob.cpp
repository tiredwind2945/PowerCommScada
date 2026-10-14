#include "powercommscada/project/PackageJob.h"
#include <QRegularExpression>
#include <limits>

namespace powercommscada::project {
namespace {
bool id(QStringView value, int maximum = 64) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]*\\z"));
    return !value.isEmpty() && value.size() <= maximum && pattern.matchView(value).hasMatch();
}
bool hash(QByteArrayView value, bool optional = false) {
    if (optional && value.isEmpty()) return true;
    if (value.size() != 64) return false;
    for (char byte : value) if (!((byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f'))) return false;
    return true;
}
bool code(QStringView value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Z][A-Z0-9_]{0,63}\\z"));
    return value.isEmpty() || pattern.matchView(value).hasMatch();
}
bool complete(PackageJobState state) {
    return state == PackageJobState::Staged || state == PackageJobState::Isolating
        || state == PackageJobState::Isolated || state == PackageJobState::Committing
        || state == PackageJobState::PendingActivation;
}
bool fail(QString *error, const char *message) {
    if (error) *error = QString::fromLatin1(message);
    return false;
}
}

QString packageJobStateName(PackageJobState state) {
    switch (state) {
    case PackageJobState::Uploaded: return QStringLiteral("uploaded");
    case PackageJobState::Validating: return QStringLiteral("validating");
    case PackageJobState::Staged: return QStringLiteral("staged");
    case PackageJobState::Isolating: return QStringLiteral("isolating");
    case PackageJobState::Isolated: return QStringLiteral("isolated");
    case PackageJobState::Committing: return QStringLiteral("committing");
    case PackageJobState::PendingActivation: return QStringLiteral("pending_activation");
    case PackageJobState::Rejected: return QStringLiteral("rejected");
    case PackageJobState::Cancelled: return QStringLiteral("cancelled");
    case PackageJobState::Interrupted: return QStringLiteral("interrupted");
    }
    return {};
}
bool parsePackageJobState(QStringView name, PackageJobState *state) {
    if (!state) return false;
    for (auto candidate : {PackageJobState::Uploaded, PackageJobState::Validating, PackageJobState::Staged,
            PackageJobState::Isolating, PackageJobState::Isolated, PackageJobState::Committing, PackageJobState::PendingActivation, PackageJobState::Rejected,
            PackageJobState::Cancelled, PackageJobState::Interrupted})
        if (name == packageJobStateName(candidate)) { *state = candidate; return true; }
    return false;
}
bool canTransitionPackageJob(PackageJobState from, PackageJobState to) {
    switch (from) {
    case PackageJobState::Uploaded:
        return to == PackageJobState::Validating || to == PackageJobState::Cancelled;
    case PackageJobState::Validating:
        return to == PackageJobState::Staged || to == PackageJobState::Rejected
            || to == PackageJobState::Cancelled || to == PackageJobState::Interrupted;
    case PackageJobState::Staged:
        return to == PackageJobState::Isolating || to == PackageJobState::Committing
            || to == PackageJobState::Cancelled || to == PackageJobState::Interrupted;
    case PackageJobState::Isolating:
        return to == PackageJobState::Isolated || to == PackageJobState::Rejected
            || to == PackageJobState::Cancelled || to == PackageJobState::Interrupted;
    case PackageJobState::Isolated:
        return to == PackageJobState::Cancelled;
    case PackageJobState::Committing:
        return to == PackageJobState::PendingActivation || to == PackageJobState::Rejected || to == PackageJobState::Interrupted;
    default: return false;
    }
}
bool validatePackageJobCreate(const PackageJobCreate &r) {
    return id(r.jobId) && id(r.operationId) && id(r.actorId) && id(r.artifact.artifactId)
        && r.artifact.ownerActorId == r.actorId && hash(r.artifact.encryptedSha256)
        && (r.sourceIdentityDomainId.isEmpty() || id(r.sourceIdentityDomainId, 128));
}
bool validatePackageJob(const PackageJob &r) {
    return id(r.jobId) && id(r.operationId) && id(r.actorId) && id(r.artifactId)
        && hash(r.artifactSha256) && !packageJobStateName(r.state).isEmpty() && r.rowVersion
        && (r.sourceIdentityDomainId.isEmpty() || id(r.sourceIdentityDomainId, 128))
        && hash(r.manifestSha256, true) && hash(r.validationReportSha256, true) && hash(r.stagingReportSha256, true)
        && code(r.rejectionCode) && (r.state != PackageJobState::Rejected || !r.rejectionCode.isEmpty())
        && (!complete(r.state) || (!r.sourceIdentityDomainId.isEmpty() && !r.manifestSha256.isEmpty()
            && !r.validationReportSha256.isEmpty() && !r.stagingReportSha256.isEmpty()))
        && r.createdAtUtc.isValid() && r.updatedAtUtc.isValid() && r.createdAtUtc <= r.updatedAtUtc;
}
bool applyPackageJobTransition(const PackageJob &job, const PackageJobTransition &r,
                              PackageJob *updated, QString *error) {
    if (!updated || !validatePackageJob(job)) return fail(error, "PACKAGE_JOB_INVALID");
    if (r.jobId != job.jobId || r.actorId != job.actorId || r.expectedRowVersion != job.rowVersion
        || r.expectedState != job.state) return fail(error, "PACKAGE_JOB_CAS_CONFLICT");
    if (!canTransitionPackageJob(job.state, r.nextState) || job.rowVersion == std::numeric_limits<quint64>::max())
        return fail(error, "PACKAGE_JOB_TRANSITION_INVALID");
    auto result = job;
    const auto set = [&](auto &value, const auto &candidate) {
        if (candidate.isEmpty()) return true;
        if (!value.isEmpty() && value != candidate) return false;
        value = candidate; return true;
    };
    if (!set(result.sourceIdentityDomainId, r.sourceIdentityDomainId) || !set(result.manifestSha256, r.manifestSha256)
        || !set(result.validationReportSha256, r.validationReportSha256) || !set(result.stagingReportSha256, r.stagingReportSha256))
        return fail(error, "PACKAGE_JOB_EVIDENCE_IMMUTABLE");
    result.rejectionCode = r.rejectionCode;
    result.state = r.nextState;
    ++result.rowVersion;
    result.updatedAtUtc = qMax(job.updatedAtUtc, QDateTime::currentDateTimeUtc());
    if (!validatePackageJob(result)) return fail(error, "PACKAGE_JOB_TRANSITION_EVIDENCE_INVALID");
    *updated = std::move(result); return true;
}
PackageJobArchive archivePackageJob(const PackageJob &job) {
    return {job.jobId, job.operationId, job.actorId, job.artifactSha256, job.sourceIdentityDomainId,
        job.manifestSha256, job.validationReportSha256, job.stagingReportSha256, job.rejectionCode,
        job.state, job.rowVersion, job.createdAtUtc, job.updatedAtUtc};
}
bool validatePackageJobArchive(const PackageJobArchive &a) {
    PackageJob job;
    job.jobId = a.jobId; job.operationId = a.operationId; job.actorId = a.actorId; job.artifactId = QStringLiteral("archive");
    job.artifactSha256 = a.artifactSha256; job.sourceIdentityDomainId = a.sourceIdentityDomainId;
    job.manifestSha256 = a.manifestSha256; job.validationReportSha256 = a.validationReportSha256;
    job.stagingReportSha256 = a.stagingReportSha256; job.rejectionCode = a.rejectionCode;
    job.state = a.originalState; job.rowVersion = a.rowVersion; job.createdAtUtc = a.createdAtUtc; job.updatedAtUtc = a.updatedAtUtc;
    return validatePackageJob(job);
}
} // namespace powercommscada::project
