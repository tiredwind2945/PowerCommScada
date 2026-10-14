#include "powercommscada/project/PackageImportPreparationService.h"
#include "PackageSensitiveKeyPrivate.h"
#include <QUuid>
#include <QMutexLocker>
#include <QRegularExpression>

namespace powercommscada::project {
namespace {
bool fail(QString *error, QString code) { if (error) *error = std::move(code); return false; }
template<class T> bool dbFailure(const persistence::DbResult<T> &result, QString *error) {
    return fail(error, result.error().diagnosticCode.isEmpty()
        ? QStringLiteral("PACKAGE_JOB_REPOSITORY_FAILED") : result.error().diagnosticCode);
}
OwnedPackageArtifactRef artifact(const PackageJob &job) {
    return {job.artifactId, job.actorId, job.artifactSha256};
}
PackageJobTransition transition(const PackageJob &job, PackageJobState next) {
    PackageJobTransition request;
    request.jobId = job.jobId; request.actorId = job.actorId;
    request.expectedRowVersion = job.rowVersion; request.expectedState = job.state; request.nextState = next;
    return request;
}
bool ownedJob(const PackageJob &job, const PackageOperationActor &actor) {
    return validatePackageJob(job) && job.actorId == actor.subjectId;
}
QString freezeIdentifier(QStringView id) {
    if (id.isEmpty() || id.size() > 64) return {};
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(id).hasMatch() ? id.toString() : QString{};
}
}
PackageImportPreparationService::PackageImportPreparationService(QString instance,
    PackageImportStaging &staging, IPackageJobRepository &jobs, PackageOperationAuthorization &authorization)
    : m_instanceId(std::move(instance)), m_staging(staging), m_jobs(jobs), m_authorization(authorization) {}

PackageCaptureControl PackageImportPreparationService::control(const PackageOperationActor &actor,
    PackageAuthorizationStage stage, const PackageCancellationToken *token, QStringView owner,
    identity::audit::AuditContext *audit) const {
    PackageCaptureControl gate;
    gate.deadline = QDeadlineTimer(m_staging.maximumDurationMs());
    gate.isCancelled = [token] { return token && token->cancelled(); };
    const PackageOperationAuthorizationRequest request{m_instanceId, actor,
        InstancePackageOperation::BackupRestore, stage, owner.toString()};
    gate.authorize = [this, request, token, audit](QString *error) {
        const auto authorized = m_authorization.authorize(request, token);
        if (!authorized) return dbFailure(authorized, error);
        if (audit) {
            audit->sessionId = request.actor.sessionId;
            audit->sourceId = authorized.value().grantId;
            audit->authzVersion = authorized.value().authzVersion;
        }
        return true;
    };
    return gate;
}

bool PackageImportPreparationService::abortPreparation(const PackageJob &job, QString reason,
    bool cancelled, const identity::audit::AuditContext &audit, QString *error) {
    auto stop = transition(job, cancelled || job.state != PackageJobState::Validating
        ? PackageJobState::Cancelled : PackageJobState::Rejected);
    stop.rejectionCode = reason.isEmpty() ? QStringLiteral("PACKAGE_PREFLIGHT_FAILED") : reason;
    static const QRegularExpression code(QStringLiteral("\\A[A-Z][A-Z0-9_]{0,63}\\z"));
    if (!code.match(stop.rejectionCode).hasMatch()) stop.rejectionCode = QStringLiteral("PACKAGE_PREFLIGHT_FAILED");
    stop.auditContext = audit; stop.auditContext.taskId = job.jobId;
    stop.auditContext.reasonCode = QStringLiteral("PACKAGE_PREPARATION_STOPPED");
    auto stopped = m_jobs.transition(stop);
    // An uncertain/failed CAS cannot authorize deletion of a possibly-live
    // artifact. Startup reconciliation must settle the durable job first.
    if (!stopped) return fail(error, QStringLiteral("PACKAGE_JOB_RECONCILIATION_REQUIRED"));
    QString cleanup;
    if (!m_staging.remove(artifact(job), &cleanup)) return fail(error, QStringLiteral("STAGING_CLEANUP_FAILED"));
    return fail(error, stop.rejectionCode);
}

bool PackageImportPreparationService::upload(const PackageOperationActor &actor, QIODevice &source,
    const PackageCancellationToken *token, OwnedPackageArtifactRef *out, QString *error) {
    QMutexLocker locker(&m_execution);
    if (out) *out = {};
    if (!m_ready) return fail(error, QStringLiteral("PACKAGE_PREPARATION_NOT_READY"));
    return m_staging.upload(actor.subjectId, source,
        control(actor, PackageAuthorizationStage::Create, token, actor.subjectId), out, error);
}

bool PackageImportPreparationService::createUploaded(QStringView operationId,
    const PackageOperationActor &actor, const OwnedPackageArtifactRef &ref,
    const PackageCancellationToken *token, PackageJob *out, QString *error) {
    const auto frozenOperationId = freezeIdentifier(operationId);
    if (out) *out = {};
    if (frozenOperationId.isEmpty()) return fail(error, QStringLiteral("PACKAGE_OPERATION_ID_INVALID"));
    QMutexLocker locker(&m_execution);
    if (!m_ready) return fail(error, QStringLiteral("PACKAGE_PREPARATION_NOT_READY"));
    identity::audit::AuditContext audit;
    audit.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto gate = control(actor, PackageAuthorizationStage::Create, token, actor.subjectId, &audit);
    if (!out || ref.ownerActorId != actor.subjectId) return fail(error, QStringLiteral("PACKAGE_ARTIFACT_OWNER_MISMATCH"));
    if (!gate.check(error) || !m_staging.verifyOwnership(ref, gate, error) || !gate.check(error)) return false;
    PackageJobCreate create{QUuid::createUuid().toString(QUuid::Id128), frozenOperationId,
        actor.subjectId, ref, {}};
    create.auditContext = audit; create.auditContext.taskId = create.jobId;
    auto result = m_jobs.createUploaded(create);
    if (!result) return dbFailure(result, error);
    auto job = result.takeValue();
    if (!ownedJob(job, actor) || job.operationId != frozenOperationId
        || job.artifactId != ref.artifactId || job.artifactSha256 != ref.encryptedSha256)
        return fail(error, QStringLiteral("PACKAGE_JOB_OWNER_OR_ARTIFACT_MISMATCH"));
    if (!gate.check(error)) {
        return abortPreparation(job, QStringLiteral("AUTHORIZATION_OR_EXECUTION_STOPPED"), true, audit, error);
    }
    *out = std::move(job);
    return true;
}

bool PackageImportPreparationService::prepare(QStringView id, const PackageOperationActor &actor,
    QByteArrayView key, const PackageCancellationToken *token, PackageJob *out,
    PackageImportPreflightReport *report, QString *error) {
    const FrozenPackageKey frozenKey(key);
    const auto frozenId = freezeIdentifier(id);
    if (out) *out = {}; if (report) *report = {};
    if (frozenId.isEmpty()) return fail(error, QStringLiteral("PACKAGE_JOB_ID_INVALID"));
    QMutexLocker locker(&m_execution);
    if (!m_ready) return fail(error, QStringLiteral("PACKAGE_PREPARATION_NOT_READY"));
    if (!out || !report) return fail(error, QStringLiteral("PACKAGE_PREPARATION_OUTPUT_REQUIRED"));
    if (!frozenKey.valid()) return fail(error, QStringLiteral("CAPTURE_KEY_OR_LIMITS_INVALID"));
    identity::audit::AuditContext audit;
    audit.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    audit.taskId = frozenId;
    auto gate = control(actor, PackageAuthorizationStage::Validate, token, actor.subjectId, &audit);
    if (!gate.check(error)) return false;
    auto found = m_jobs.find(frozenId, actor.subjectId);
    if (!found) return dbFailure(found, error);
    if (!found.value()) return fail(error, QStringLiteral("PACKAGE_JOB_NOT_FOUND"));
    auto job = *found.value();
    if (!ownedJob(job, actor) || job.jobId != frozenId) return fail(error, QStringLiteral("PACKAGE_JOB_OWNER_MISMATCH"));
    if (job.state != PackageJobState::Uploaded) return fail(error, QStringLiteral("PACKAGE_JOB_NOT_UPLOADED"));
    if (!gate.check(error) || !m_staging.verifyOwnership(artifact(job), gate, error))
        return abortPreparation(job, error ? *error : QStringLiteral("PACKAGE_ARTIFACT_INVALID"), true, audit, error);
    auto validationRequest = transition(job, PackageJobState::Validating);
    validationRequest.auditContext = audit;
    auto validating = m_jobs.transition(validationRequest);
    if (!validating) return dbFailure(validating, error);
    job = validating.takeValue();
    if (!ownedJob(job, actor) || job.state != PackageJobState::Validating)
        return fail(error, QStringLiteral("PACKAGE_JOB_OWNER_MISMATCH"));
    PackageImportPreflightReport staged;
    QString reason;
    if (!gate.check(&reason) || !m_staging.preflight(artifact(job), frozenKey.view(), gate, &staged, &reason)
        || !gate.check(&reason)) {
        return abortPreparation(job, reason, token && token->cancelled(), audit, error);
    }
    auto request = transition(job, PackageJobState::Staged);
    request.sourceIdentityDomainId = staged.sourceIdentityDomainId;
    request.manifestSha256 = staged.manifestSha256;
    request.validationReportSha256 = staged.validationReportSha256;
    request.stagingReportSha256 = staged.stagingReportSha256;
    if (!gate.check(&reason)) return abortPreparation(job, reason, token && token->cancelled(), audit, error);
    request.auditContext = audit;
    auto result = m_jobs.transition(request);
    if (!result) return abortPreparation(job, QStringLiteral("PACKAGE_STAGING_CAS_FAILED"), false, audit, error);
    job = result.takeValue();
    if (!ownedJob(job, actor) || job.state != PackageJobState::Staged
        || job.manifestSha256 != staged.manifestSha256 || job.artifactSha256 != staged.artifact.encryptedSha256
        || job.validationReportSha256 != staged.validationReportSha256 || job.stagingReportSha256 != staged.stagingReportSha256)
        return fail(error, QStringLiteral("PACKAGE_JOB_EVIDENCE_MISMATCH"));
    if (!gate.check(&reason)) {
        return abortPreparation(job, reason, true, audit, error);
    }
    *out = std::move(job); *report = std::move(staged);
    return true;
}

bool PackageImportPreparationService::query(QStringView id, const PackageOperationActor &actor,
    PackageJob *out, QString *error) {
    const auto frozenId = freezeIdentifier(id);
    if (out) *out = {};
    if (frozenId.isEmpty()) return fail(error, QStringLiteral("PACKAGE_JOB_ID_INVALID"));
    QMutexLocker locker(&m_execution);
    if (!m_ready) return fail(error, QStringLiteral("PACKAGE_PREPARATION_NOT_READY"));
    if (!out) return fail(error, QStringLiteral("PACKAGE_JOB_OUTPUT_REQUIRED"));
    auto gate = control(actor, PackageAuthorizationStage::Query, nullptr, actor.subjectId);
    if (!gate.check(error)) return false;
    auto result = m_jobs.find(frozenId, actor.subjectId);
    if (!result) return dbFailure(result, error);
    if (!result.value()) return fail(error, QStringLiteral("PACKAGE_JOB_NOT_FOUND"));
    if (!ownedJob(*result.value(), actor) || result.value()->jobId != frozenId)
        return fail(error, QStringLiteral("PACKAGE_JOB_OWNER_MISMATCH"));
    if (!gate.check(error)) return false;
    *out = *result.value(); return true;
}

bool PackageImportPreparationService::cancel(QStringView id, const PackageOperationActor &actor,
    PackageCancellationToken *token, PackageJob *out, QString *error) {
    const auto frozenId = freezeIdentifier(id);
    if (out) *out = {};
    if (frozenId.isEmpty()) return fail(error, QStringLiteral("PACKAGE_JOB_ID_INVALID"));
    QMutexLocker locker(&m_execution);
    if (!m_ready) return fail(error, QStringLiteral("PACKAGE_PREPARATION_NOT_READY"));
    if (!out) return fail(error, QStringLiteral("PACKAGE_JOB_OUTPUT_REQUIRED"));
    identity::audit::AuditContext audit;
    audit.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    audit.taskId = frozenId;
    auto gate = control(actor, PackageAuthorizationStage::Validate, nullptr, actor.subjectId, &audit);
    if (!gate.check(error)) return false;
    auto found = m_jobs.find(frozenId, actor.subjectId);
    if (!found) return dbFailure(found, error);
    if (!found.value()) return fail(error, QStringLiteral("PACKAGE_JOB_NOT_FOUND"));
    if (!ownedJob(*found.value(), actor) || found.value()->jobId != frozenId)
        return fail(error, QStringLiteral("PACKAGE_JOB_OWNER_MISMATCH"));
    if (!gate.check(error)) return false;
    if (found.value()->state == PackageJobState::Isolating || found.value()->state == PackageJobState::Isolated)
        return fail(error, QStringLiteral("PACKAGE_JOB_ISOLATION_SERVICE_REQUIRED"));
    if (token) token->cancel();
    auto cancellationRequest = transition(*found.value(), PackageJobState::Cancelled);
    cancellationRequest.auditContext = audit;
    auto result = m_jobs.transition(cancellationRequest);
    if (!result) return dbFailure(result, error);
    if (!ownedJob(result.value(), actor) || result.value().state != PackageJobState::Cancelled)
        return fail(error, QStringLiteral("PACKAGE_JOB_OWNER_MISMATCH"));
    // Owning-thread cancellation is serial: the durable cancelled state
    // prevents any later prepare. An authorized external controller signals
    // the server-owned atomic token to interrupt an executing reader.
    if (!m_staging.remove(artifact(result.value()), error)) return false;
    if (!gate.check(error)) return false;
    *out = result.takeValue(); return true;
}
persistence::DbResult<quint64> PackageImportPreparationService::reconcileInterrupted() {
    QMutexLocker locker(&m_execution);
    using persistence::DbErrorCode;
    using Result = persistence::DbResult<quint64>;
    const auto failed = [](DbErrorCode code, QString diagnostic) {
        return Result::failure({code, QStringLiteral("导入预检启动核对未完成"), std::move(diagnostic), false});
    };
    if (m_ready) return failed(DbErrorCode::Conflict, QStringLiteral("PACKAGE_PREPARATION_ALREADY_STARTED"));
    const auto interrupted = m_jobs.reconcileInterrupted();
    if (!interrupted) return Result::failure(interrupted.error());
    const auto references = m_jobs.retainedArtifacts(m_staging.maximumArtifacts());
    if (!references) return Result::failure(references.error());
    if (references.value().size() > m_staging.maximumArtifacts())
        return failed(DbErrorCode::CapacityExceeded, QStringLiteral("PACKAGE_LIVE_ARTIFACT_LIMIT"));
    QSet<QString> keep;
    PackageCaptureControl startup;
    startup.deadline = QDeadlineTimer(m_staging.maximumDurationMs());
    // Internal startup reconciliation reads trusted repository refs and bytes;
    // it grants no user action and never authenticates/installs package data.
    startup.authorize = [](QString *) { return true; };
    for (const auto &reference : references.value()) {
        if ((reference.state != PackageJobState::Uploaded && reference.state != PackageJobState::PendingActivation)
            || keep.contains(reference.artifact.artifactId))
            return failed(DbErrorCode::InvalidData, QStringLiteral("PACKAGE_LIVE_ARTIFACT_REFERENCE_INVALID"));
        QString error;
        if (!m_staging.verifyOwnership(reference.artifact, startup, &error))
            return failed(DbErrorCode::InvalidData, error);
        keep.insert(reference.artifact.artifactId);
    }
    if (!startup.check()) return failed(DbErrorCode::Timeout, QStringLiteral("CAPTURE_TIMEOUT"));
    QString error;
    if (!m_staging.pruneExcept(keep, &error)) return failed(DbErrorCode::Unavailable, error);
    m_ready = true;
    return interrupted;
}
} // namespace powercommscada::project
