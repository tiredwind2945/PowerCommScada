#include "powercommscada/project/PackageRecoveryPlanningService.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace powercommscada::project {
namespace {
bool fail(QString *error, QString code) { if (error) *error = std::move(code); return false; }
template<class T> bool failed(const persistence::DbResult<T> &result, QString *error) {
    return fail(error, result.error().diagnosticCode.isEmpty() ? QStringLiteral("RECOVERY_REPOSITORY_UNAVAILABLE") : result.error().diagnosticCode);
}
QString frozenId(QStringView id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return !id.isEmpty() && id.size() <= 64 && pattern.matchView(id).hasMatch() ? id.toString() : QString{};
}
bool sameActor(const PackageOperationActor &a, const PackageOperationActor &b) {
    return a.subjectId == b.subjectId && a.sessionId == b.sessionId && a.authzVersion == b.authzVersion;
}
bool sameSource(const PackageRecoverySourceEvidence &a, const PackageRecoverySourceEvidence &b) {
    return a.artifactId == b.artifactId && a.packageId == b.packageId && a.deploymentId == b.deploymentId
        && a.identityDomainId == b.identityDomainId && a.schemaVersion == b.schemaVersion
        && a.encryptedSha256 == b.encryptedSha256 && a.manifestSha256 == b.manifestSha256
        && a.validationReportSha256 == b.validationReportSha256 && a.stagingReportSha256 == b.stagingReportSha256
        && a.catalogSha256 == b.catalogSha256;
}
bool sameTargetClaims(const PackageRecoveryTargetEvidence &a, const PackageRecoveryTargetEvidence &b) {
    // Inventory includes append-only datasets; they remain independently
    // reported, while configuration and IAM claims must match exactly. Actual
    // runtime installation still requires the unimplemented barrier/isolation.
    return a.binding.instanceId == b.binding.instanceId && a.binding.deploymentId == b.binding.deploymentId
        && a.binding.identityDomainId == b.binding.identityDomainId && a.schemaVersion == b.schemaVersion
        && a.configurationSha256 == b.configurationSha256 && a.identitySha256 == b.identitySha256
        && a.authzVectorSha256 == b.authzVectorSha256;
}
QByteArray decisions(const PackageRecoveryPlan &p) {
    const auto document = QJsonDocument::fromJson(encodePackageRecoveryPlan(p));
    return QJsonDocument(document.object().value(QStringLiteral("decisions")).toArray()).toJson(QJsonDocument::Compact);
}
}
PackageRecoveryPlanningService::PackageRecoveryPlanningService(QString instanceId, PackageImportStaging &staging,
    IPackageJobRepository &jobs, IPackageRecoveryTargetRepository &target,
    IPackageRecoveryDependencyProvider &dependencies, PackageOperationAuthorization &authorization,
    PackageRecoveryCatalogLimits limits, Clock clock)
    : m_instanceId(std::move(instanceId)), m_staging(staging), m_jobs(jobs), m_target(target), m_dependencies(dependencies),
      m_authorization(authorization), m_limits(limits),
      m_clock(clock ? std::move(clock) : Clock([] { return QDateTime::currentDateTimeUtc(); })) {}

bool PackageRecoveryPlanningService::derive(QStringView jobId, const PackageOperationActor &actor,
    QByteArrayView key, const PackageCancellationToken *token, PackageRecoveryPlan *out, QString *error) {
    const auto id = frozenId(jobId);
    const auto authenticatedActor = actor;
    auto ownedKey = key.size() == 32 ? key.toByteArray() : QByteArray{};
    struct WipeKey { QByteArray &bytes; ~WipeKey() { bytes.fill('\0'); } } wipe{ownedKey};
    if (out) *out = {};
    if (!out || id.isEmpty() || ownedKey.size() != 32 || !validatePackageRecoveryCatalogLimits(m_limits))
        return fail(error, QStringLiteral("RECOVERY_PLANNING_CONTEXT_INVALID"));
    try {
        PackageOperationAuthorizationReceipt receipt;
        PackageCaptureControl control;
        control.deadline = QDeadlineTimer(m_staging.maximumDurationMs());
        control.isCancelled = [token] { return token && token->cancelled(); };
        const PackageOperationAuthorizationRequest request{m_instanceId, authenticatedActor,
            InstancePackageOperation::BackupRestore, PackageAuthorizationStage::Validate, authenticatedActor.subjectId};
        control.authorize = [&](QString *reason) {
            const auto current = m_authorization.authorize(request, token);
            if (!current) return failed(current, reason);
            receipt = current.value(); return true;
        };
        if (!control.check(error)) return false;
        const auto existing = m_jobs.find(id, authenticatedActor.subjectId);
        if (!existing) return failed(existing, error);
        if (!existing.value() || !validatePackageJob(*existing.value()) || existing.value()->jobId != id
            || existing.value()->actorId != authenticatedActor.subjectId || existing.value()->state != PackageJobState::Staged)
            return fail(error, QStringLiteral("RECOVERY_JOB_NOT_STAGED"));
        const auto job = *existing.value();
        PackageRecoverySourceAnalysis source;
        const OwnedPackageArtifactRef artifact{job.artifactId, job.actorId, job.artifactSha256};
        if (!control.check(error) || !m_staging.analyseRecoverySource(artifact, ownedKey, control, m_limits, &source, error)
            || !control.check(error)) return false;
        if (source.preflight.artifact.artifactId != artifact.artifactId
            || source.preflight.artifact.ownerActorId != artifact.ownerActorId
            || source.preflight.artifact.encryptedSha256 != artifact.encryptedSha256
            || source.preflight.sourceIdentityDomainId != job.sourceIdentityDomainId
            || source.preflight.manifestSha256 != job.manifestSha256
            || source.preflight.validationReportSha256 != job.validationReportSha256
            || source.preflight.stagingReportSha256 != job.stagingReportSha256
            || source.preflight.commitEligible)
            return fail(error, QStringLiteral("RECOVERY_STAGED_EVIDENCE_MISMATCH"));
        const auto target = m_target.capture(control, m_limits);
        if (!target) return failed(target, error);
        if (!validatePackageRecoveryTargetSnapshot(target.value()) || target.value().binding.instanceId != m_instanceId)
            return fail(error, QStringLiteral("RECOVERY_TARGET_INSTANCE_MISMATCH"));
        const PackageRecoveryDependencyRequest dependencyRequest{target.value().binding,
            source.manifest.sourceDeploymentId, source.manifest.sourceIdentityDomainId, artifact.encryptedSha256,
            source.catalog.catalogSha256, source.catalog.externalSecretRefs, source.catalog.requiredNodeIds};
        if (!control.check(error)) return false;
        const auto dependencies = m_dependencies.readCurrent(dependencyRequest);
        if (!dependencies) return failed(dependencies, error);
        if (!validatePackageRecoveryDependencyEvidence(dependencies.value(), dependencyRequest, error) || !control.check(error)) return false;
        // Query after all long work. A cancellation/interruption/CAS change
        // revokes the plan even when the ciphertext itself is unchanged.
        const auto latest = m_jobs.find(id, authenticatedActor.subjectId);
        if (!latest) return failed(latest, error);
        if (!latest.value() || latest.value()->state != PackageJobState::Staged
            || latest.value()->rowVersion != job.rowVersion || latest.value()->actorId != job.actorId
            || latest.value()->artifactId != job.artifactId || latest.value()->artifactSha256 != job.artifactSha256
            || latest.value()->manifestSha256 != job.manifestSha256
            || latest.value()->validationReportSha256 != job.validationReportSha256
            || latest.value()->stagingReportSha256 != job.stagingReportSha256)
            return fail(error, QStringLiteral("RECOVERY_JOB_CHANGED"));
        if (!control.check(error)) return false;
        const PackageRecoverySourceEvidence evidence{artifact.artifactId, source.manifest.packageId,
            source.manifest.sourceDeploymentId, source.manifest.sourceIdentityDomainId, source.manifest.sourceSchemaVersion,
            artifact.encryptedSha256, source.preflight.manifestSha256, source.preflight.validationReportSha256,
            source.preflight.stagingReportSha256, source.catalog.catalogSha256};
        PackageRecoveryPlan plan;
        const auto now = m_clock();
        if (!buildPackageRecoveryPlan(job, evidence, source.catalog, target.value(), dependencies.value(),
            authenticatedActor, receipt, now, &plan, error) || !control.check(error)) return false;
        if (receipt.instanceId != plan.target.binding.instanceId || receipt.subjectId != plan.actor.subjectId
            || receipt.authzVersion != plan.actor.authzVersion || receipt.grantId != plan.grantId)
            return fail(error, QStringLiteral("RECOVERY_PLANNING_AUTHORIZATION_CHANGED"));
        if (m_clock() >= plan.expiresAtUtc) return fail(error, QStringLiteral("RECOVERY_PLAN_EXPIRED"));
        *out = std::move(plan); return true;
    } catch (...) { return fail(error, QStringLiteral("RECOVERY_PLANNING_PROVIDER_FAILED")); }
}

bool PackageRecoveryPlanningService::createPlan(QStringView jobId, const PackageOperationActor &actor,
    QByteArrayView key, const PackageCancellationToken *token, PackageRecoveryPlan *out, QString *error) {
    return derive(jobId, actor, key, token, out, error);
}
bool PackageRecoveryPlanningService::checkBeforeCommit(const PackageRecoveryPlan &plan,
    const PackageOperationActor &actor, QByteArrayView key, const PackageCancellationToken *token,
    PackageRecoveryCommitCheck *out, QString *error) {
    auto ownedKey = key.size() == 32 ? key.toByteArray() : QByteArray{};
    struct WipeKey { QByteArray &bytes; ~WipeKey() { bytes.fill('\0'); } } wipe{ownedKey};
    if (out) *out = {};
    if (!out || ownedKey.size() != 32 || !validatePackageRecoveryPlan(plan, error) || !sameActor(plan.actor, actor))
        return fail(error, QStringLiteral("RECOVERY_PLAN_CONTEXT_INVALID"));
    try {
        const auto now = m_clock();
        if (!now.isValid() || now < plan.createdAtUtc || now >= plan.expiresAtUtc)
            return fail(error, QStringLiteral("RECOVERY_PLAN_EXPIRED"));
        PackageRecoveryPlan fresh;
        if (!derive(plan.jobId, actor, ownedKey, token, &fresh, error)) return false;
        if (fresh.jobRowVersion != plan.jobRowVersion || fresh.jobId != plan.jobId || !sameSource(fresh.source, plan.source))
            return fail(error, QStringLiteral("RECOVERY_PLAN_SOURCE_CHANGED"));
        if (!sameTargetClaims(fresh.target, plan.target)) return fail(error, QStringLiteral("RECOVERY_PLAN_TARGET_CHANGED"));
        if (fresh.dependencies.evidenceSha256 != plan.dependencies.evidenceSha256)
            return fail(error, QStringLiteral("RECOVERY_PLAN_DEPENDENCIES_CHANGED"));
        if (fresh.grantId != plan.grantId || !sameActor(fresh.actor, plan.actor))
            return fail(error, QStringLiteral("RECOVERY_PLAN_AUTHORIZATION_CHANGED"));
        if (decisions(fresh) != decisions(plan) || fresh.blockers != plan.blockers)
            return fail(error, QStringLiteral("RECOVERY_PLAN_DECISIONS_CHANGED"));
        const PackageOperationAuthorizationRequest commitRequest{m_instanceId, actor,
            InstancePackageOperation::BackupRestore, PackageAuthorizationStage::Commit, actor.subjectId};
        const auto current = m_authorization.authorize(commitRequest, token);
        if (!current) return failed(current, error);
        if (current.value().grantId != plan.grantId || current.value().authzVersion != plan.actor.authzVersion)
            return fail(error, QStringLiteral("RECOVERY_PLAN_AUTHORIZATION_CHANGED"));
        const auto checkedAt = m_clock();
        if (!checkedAt.isValid() || checkedAt >= plan.expiresAtUtc || (token && token->cancelled()))
            return fail(error, QStringLiteral("RECOVERY_PLAN_EXPIRED_OR_CANCELLED"));
        *out = {plan.planId, true, false, false, fresh.blockers, checkedAt.toUTC(),
            fresh.target.inventorySha256 == plan.target.inventorySha256, fresh.target.inventorySha256};
        return true;
    } catch (...) { return fail(error, QStringLiteral("RECOVERY_PLANNING_PROVIDER_FAILED")); }
}
} // namespace powercommscada::project
