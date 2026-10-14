#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringView>
#include "powercommscada/identity/audit/AuditContext.h"

namespace powercommscada::project {

enum class PackageJobState {
    Uploaded, Validating, Staged, Isolating, Isolated, Committing, PendingActivation,
    Rejected, Cancelled, Interrupted,
};

QString packageJobStateName(PackageJobState state);
bool parsePackageJobState(QStringView name, PackageJobState *state);
bool canTransitionPackageJob(PackageJobState from, PackageJobState to);

// Only the private artifact service can establish ownership. A caller-supplied
// path, filename or key is never a substitute for this server-owned reference.
struct OwnedPackageArtifactRef {
    QString artifactId;
    QString ownerActorId;
    QByteArray encryptedSha256; // 64 lowercase hexadecimal bytes
};

struct PackageJob {
    QString jobId;
    QString operationId;
    QString actorId;
    QString artifactId;
    QByteArray artifactSha256;
    QString sourceIdentityDomainId;
    QByteArray manifestSha256;
    QByteArray validationReportSha256;
    QByteArray stagingReportSha256;
    QString rejectionCode;
    PackageJobState state = PackageJobState::Uploaded;
    quint64 rowVersion = 0;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
};

struct PackageJobCreate {
    QString jobId;
    QString operationId;
    QString actorId;
    OwnedPackageArtifactRef artifact;
    QString sourceIdentityDomainId;
    identity::audit::AuditContext auditContext;
};

struct PackageJobTransition {
    QString jobId;
    QString actorId;
    quint64 expectedRowVersion = 0;
    PackageJobState expectedState = PackageJobState::Uploaded;
    PackageJobState nextState = PackageJobState::Validating;
    // Empty means retain. Verified values can only fill an empty field or match.
    QString sourceIdentityDomainId;
    QByteArray manifestSha256;
    QByteArray validationReportSha256;
    QByteArray stagingReportSha256;
    QString rejectionCode;
    identity::audit::AuditContext auditContext;
};

struct PackageJobArchive {
    QString jobId;
    QString operationId;
    QString actorId;
    QByteArray artifactSha256;
    QString sourceIdentityDomainId;
    QByteArray manifestSha256;
    QByteArray validationReportSha256;
    QByteArray stagingReportSha256;
    QString rejectionCode;
    PackageJobState originalState = PackageJobState::Uploaded;
    quint64 rowVersion = 0;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
};

bool validatePackageJobCreate(const PackageJobCreate &request);
bool validatePackageJob(const PackageJob &job);
bool validatePackageJobArchive(const PackageJobArchive &archive);
// Pure CAS/immutability checks. This grants no permission and commits no data.
bool applyPackageJobTransition(const PackageJob &job, const PackageJobTransition &request,
                              PackageJob *updated, QString *error = nullptr);
PackageJobArchive archivePackageJob(const PackageJob &job);

} // namespace powercommscada::project
