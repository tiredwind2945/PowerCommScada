#include "powercommscada/project/PackageRecoveryIsolationService.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "../package/PackageSensitiveKeyPrivate.h"
#include <QCryptographicHash>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <openssl/crypto.h>
#include <limits>

namespace powercommscada::project {
namespace {
bool fail(QString *error, const char *code) { if (error) *error = QString::fromLatin1(code); return false; }
struct WipeBytes {
    QByteArray &bytes;
    ~WipeBytes() { if (!bytes.isEmpty()) OPENSSL_cleanse(bytes.data(), bytes.size()); }
};
template<class T> bool failure(const persistence::DbResult<T> &r, QString *error) {
    if (error) *error = r.error().diagnosticCode.isEmpty() ? QStringLiteral("RECOVERY_ISOLATION_REPOSITORY_FAILED") : r.error().diagnosticCode;
    return false;
}
QString identifier(QStringView id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return id.size() <= 64 && pattern.matchView(id).hasMatch() ? id.toString() : QString{};
}
bool sameBinding(const PackageRecoveryTargetBinding &a, const PackageRecoveryTargetBinding &b) {
    return a.instanceId == b.instanceId && a.deploymentId == b.deploymentId && a.identityDomainId == b.identityDomainId;
}
bool targetClaims(const PackageRecoveryTargetSnapshot &s, const PackageRecoveryTargetEvidence &e) {
    return validatePackageRecoveryTargetSnapshot(s) && sameBinding(s.binding, e.binding)
        && s.catalog.sourceSchemaVersion == e.schemaVersion && s.configurationSha256 == e.configurationSha256
        && s.identitySha256 == e.identitySha256 && s.authzVectorSha256 == e.authzVectorSha256;
}
bool stagedEvidence(const PackageJob &j, const PackageRecoveryPlan &p) {
    return validatePackageJob(j) && j.jobId == p.jobId && j.actorId == p.actor.subjectId
        && j.artifactId == p.source.artifactId && j.artifactSha256 == p.source.encryptedSha256
        && j.sourceIdentityDomainId == p.source.identityDomainId && j.manifestSha256 == p.source.manifestSha256
        && j.validationReportSha256 == p.source.validationReportSha256 && j.stagingReportSha256 == p.source.stagingReportSha256;
}
PackageRecoveryIsolationReceipt receipt(const PackageRecoveryIsolationMutation &m) {
    return {1, m.generation, m.job, m.generation.blockers,
        m.generation.state == PackageRecoveryGenerationState::Sealed, false, false, false};
}
bool owned(const PackageRecoveryIsolationMutation &m, QStringView jobId,
    const PackageOperationActor &actor, QStringView instanceId) {
    const bool lifecycle = (m.generation.state == PackageRecoveryGenerationState::Writing && m.job.state == PackageJobState::Isolating)
        || (m.generation.state == PackageRecoveryGenerationState::Sealed && m.job.state == PackageJobState::Isolated)
        || (m.generation.state == PackageRecoveryGenerationState::Cancelled && m.job.state == PackageJobState::Cancelled)
        || (m.generation.state == PackageRecoveryGenerationState::Interrupted && m.job.state == PackageJobState::Interrupted);
    return validatePackageRecoveryGeneration(m.generation) && validatePackageJob(m.job)
        && lifecycle
        && m.job.jobId == jobId && m.generation.jobId == jobId
        && m.job.actorId == actor.subjectId && m.generation.ownerActorId == actor.subjectId
        && m.generation.target.binding.instanceId == instanceId;
}
bool sameGenerationContext(const PackageRecoveryGeneration &a, const PackageRecoveryGeneration &b) {
    const auto &s = a.source; const auto &t = b.source;
    return a.generationId == b.generationId && a.jobId == b.jobId && a.ownerActorId == b.ownerActorId
        && s.packageId == t.packageId && s.deploymentId == t.deploymentId && s.identityDomainId == t.identityDomainId
        && s.schemaVersion == t.schemaVersion && s.encryptedSha256 == t.encryptedSha256 && s.manifestSha256 == t.manifestSha256
        && s.validationReportSha256 == t.validationReportSha256 && s.stagingReportSha256 == t.stagingReportSha256
        && s.catalogSha256 == t.catalogSha256 && sameBinding(a.target.binding, b.target.binding)
        && a.target.schemaVersion == b.target.schemaVersion && a.target.inventorySha256 == b.target.inventorySha256
        && a.target.configurationSha256 == b.target.configurationSha256 && a.target.identitySha256 == b.target.identitySha256
        && a.target.authzVectorSha256 == b.target.authzVectorSha256 && a.targetKeyReference == b.targetKeyReference
        && a.targetKeyVersion == b.targetKeyVersion && a.planSha256 == b.planSha256 && a.sourceManifest == b.sourceManifest
        && a.blockers == b.blockers && a.expectedRecords == b.expectedRecords && a.expectedPayloadBytes == b.expectedPayloadBytes;
}
}

PackageRecoveryIsolationService::PackageRecoveryIsolationService(QString instance, PackageImportStaging &staging,
    IPackageJobRepository &jobs, IPackageRecoveryIsolationRepository &repository,
    IPackageRecoveryTargetRepository &target, IPackageRecoveryDependencyProvider &dependencies,
    IPackageRecoveryIsolationKeyProvider &keys, PackageOperationAuthorization &authorization,
    PackageRecoveryCatalogLimits limits, Clock clock)
    : m_instanceId(std::move(instance)), m_staging(staging), m_jobs(jobs), m_repository(repository), m_target(target),
      m_dependencies(dependencies), m_keys(keys), m_authorization(authorization), m_limits(limits),
      m_clock(clock ? std::move(clock) : Clock([] { return QDateTime::currentDateTimeUtc(); })) {}

persistence::DbResult<quint64> PackageRecoveryIsolationService::reconcileInterrupted() {
    QMutexLocker locker(&m_execution);
    if (m_ready) return persistence::DbResult<quint64>::failure({persistence::DbErrorCode::Conflict,
        QStringLiteral("隔离恢复服务已启动"), QStringLiteral("RECOVERY_ISOLATION_ALREADY_STARTED"), false});
    const auto result = m_repository.reconcileInterrupted();
    if (result) m_ready = true;
    return result;
}

bool PackageRecoveryIsolationService::isolate(const PackageRecoveryPlan &inputPlan,
    const PackageOperationActor &inputActor, QByteArrayView sourceKey, const PackageCancellationToken *token,
    PackageRecoveryIsolationReceipt *out, QString *error) {
    const auto plan = inputPlan; const auto actor = inputActor;
    const FrozenPackageKey frozenSourceKey(sourceKey);
    if (out) *out = {};
    QMutexLocker locker(&m_execution);
    if (!out || !m_ready || !frozenSourceKey.valid() || !validatePackageRecoveryPlan(plan)
        || plan.actor.subjectId != actor.subjectId || plan.actor.sessionId != actor.sessionId
        || plan.actor.authzVersion != actor.authzVersion || plan.target.binding.instanceId != m_instanceId)
        return fail(error, "RECOVERY_ISOLATION_CONTEXT_INVALID");
    PackageRecoveryIsolationMutation current;
    bool began = false, sealed = false;
    identity::audit::AuditContext audit;
    audit.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces); audit.taskId = plan.jobId;
    const auto compensate = [&](const char *fallback) {
        if (!began || sealed) return;
        PackageRecoveryIsolationAbort abort{current.generation.generationId, actor.subjectId,
            current.generation.rowVersion, current.job.rowVersion, QString::fromLatin1(fallback),
            token && token->cancelled(), audit};
        // Retain encrypted packets on uncertain mutation. Startup reconciliation
        // resolves incomplete state; no heuristic delete or automatic retry.
        (void)m_repository.abort(abort);
    };
    try {
        PackageCaptureControl control;
        control.deadline = QDeadlineTimer(m_staging.maximumDurationMs());
        control.isCancelled = [token] { return token && token->cancelled(); };
        PackageAuthorizationStage stage = PackageAuthorizationStage::Validate;
        control.authorize = [&](QString *reason) {
            const auto granted = m_authorization.authorize({m_instanceId, actor, InstancePackageOperation::BackupRestore,
                stage, actor.subjectId}, token);
            if (!granted) return failure(granted, reason);
            if (granted.value().grantId != plan.grantId) return fail(reason, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
            audit.sessionId = actor.sessionId; audit.sourceId = granted.value().grantId; audit.authzVersion = actor.authzVersion;
            const auto now = m_clock();
            return (now.isValid() && now >= plan.createdAtUtc && now < plan.expiresAtUtc)
                || fail(reason, "RECOVERY_PLAN_EXPIRED");
        };
        if (!control.check(error)) return false;
        const auto existing = m_jobs.find(plan.jobId, actor.subjectId);
        if (!existing) return failure(existing, error);
        if (!existing.value() || !stagedEvidence(*existing.value(), plan)) return fail(error, "RECOVERY_ISOLATION_JOB_MISMATCH");
        if (existing.value()->state == PackageJobState::Isolated) {
            const auto previous = m_repository.findByJob(plan.jobId, actor.subjectId);
            if (!previous) return failure(previous, error);
            if (!previous.value() || !owned(*previous.value(), plan.jobId, actor, m_instanceId)
                || previous.value()->job.state != PackageJobState::Isolated
                || previous.value()->generation.state != PackageRecoveryGenerationState::Sealed
                || previous.value()->generation.planSha256 != plan.planSha256
                || previous.value()->generation.source.encryptedSha256 != plan.source.encryptedSha256
                || !control.check(error)) return fail(error, "RECOVERY_ISOLATION_REPLAY_CONFLICT");
            auto answer = receipt(*previous.value());
            if (encodePackageRecoveryIsolationReceipt(answer).isEmpty()) return fail(error, "RECOVERY_GENERATION_INVALID");
            *out = std::move(answer); return true;
        }
        PackageRecoveryPlanningService planning(m_instanceId, m_staging, m_jobs, m_target, m_dependencies,
            m_authorization, m_limits, m_clock);
        PackageRecoveryCommitCheck check;
        if (!planning.checkBeforeCommit(plan, actor, frozenSourceKey.view(), token, &check, error)
            || !check.evidenceCurrent || !control.check(error)) return false;
        PackageRecoverySourceAnalysis source;
        const OwnedPackageArtifactRef artifact{existing.value()->artifactId, actor.subjectId, existing.value()->artifactSha256};
        if (!m_staging.analyseRecoverySource(artifact, frozenSourceKey.view(), control, m_limits, &source, error)
            || source.catalog.catalogSha256 != plan.source.catalogSha256 || !control.check(error)) return false;
        auto keyResult = m_keys.readCurrent(plan.target.binding);
        if (!keyResult) return failure(keyResult, error);
        auto key = keyResult.takeValue();
        const FrozenPackageKey frozenTargetKey(key.key);
        key.key.fill('\0'); key.key.clear();
        if (!frozenTargetKey.valid() || !sameBinding(key.target, plan.target.binding)
            || key.reference.isEmpty() || key.versionId.isEmpty()) return fail(error, "RECOVERY_TARGET_KEY_INVALID");
        const auto readSameKey = [&] (QString *reason) {
            auto latest = m_keys.readCurrent(key.target);
            if (!latest) return failure(latest, reason);
            auto value = latest.takeValue();
            const bool matches = value.key.size() == 32 && sameBinding(value.target, key.target)
                && value.reference == key.reference && value.versionId == key.versionId
                && CRYPTO_memcmp(value.key.constData(), frozenTargetKey.view().data(), 32) == 0;
            value.key.fill('\0'); value.key.clear();
            return matches || fail(reason, "RECOVERY_TARGET_KEY_CHANGED");
        };
        const auto freshKey = [&] (QString *reason) {
            return control.check(reason) && readSameKey(reason);
        };
        PackageRecoveryGeneration generation;
        generation.generationId = QUuid::createUuid().toString(QUuid::Id128); generation.jobId = plan.jobId;
        generation.ownerActorId = actor.subjectId;
        generation.source = {plan.source.packageId, plan.source.deploymentId, plan.source.identityDomainId,
            plan.source.schemaVersion, plan.source.encryptedSha256, plan.source.manifestSha256,
            plan.source.validationReportSha256, plan.source.stagingReportSha256, plan.source.catalogSha256};
        generation.target = plan.target; generation.targetKeyReference = key.reference; generation.targetKeyVersion = key.versionId;
        generation.planSha256 = plan.planSha256; generation.sourceManifest = PackageManifestCodec::encode(source.manifest);
        generation.blockers = plan.blockers;
        generation.createdAtUtc = generation.updatedAtUtc = m_clock().toUTC();
        for (const auto &p : source.catalog.participants) {
            if (p.bytes < p.recordCount || p.recordCount > std::numeric_limits<quint64>::max() - generation.expectedRecords
                || p.bytes - p.recordCount > std::numeric_limits<quint64>::max() - generation.expectedPayloadBytes)
                return fail(error, "RECOVERY_ISOLATION_COUNT_OVERFLOW");
            generation.expectedRecords += p.recordCount; generation.expectedPayloadBytes += p.bytes - p.recordCount;
        }
        if (!freshKey(error)) return false;
        auto started = m_repository.begin({generation, *existing.value(), audit}, control);
        if (!started) return failure(started, error);
        current = started.takeValue(); began = true;
        if (!owned(current, plan.jobId, actor, m_instanceId) || !sameGenerationContext(current.generation, generation)
            || current.job.state != PackageJobState::Isolating || current.generation.state != PackageRecoveryGenerationState::Writing)
            { compensate("RECOVERY_ISOLATION_BEGIN_INVALID"); return fail(error, "RECOVERY_ISOLATION_BEGIN_INVALID"); }
        quint64 ordinal = 0;
        if (!m_staging.visitRecoveryRecords(artifact, frozenSourceKey.view(), control,
            [&](QStringView participant, QByteArrayView payload, QString *reason) {
                if (payload.isEmpty() || quint64(payload.size()) > RecoveryRecordMaximumBytes
                    || ordinal == std::numeric_limits<quint64>::max() || !freshKey(reason))
                    return fail(reason, "RECOVERY_RECORD_OR_KEY_INVALID");
                ++ordinal;
                const auto hash = QCryptographicHash::hash(payload.toByteArray(), QCryptographicHash::Sha256).toHex();
                const auto count = quint32((payload.size() + RecoveryChunkMaximumBytes - 1) / RecoveryChunkMaximumBytes);
                for (quint32 index = 1; index <= count; ++index) {
                    if (!freshKey(reason)) return false;
                    const auto offset = qsizetype(index - 1) * RecoveryChunkMaximumBytes;
                    const auto piece = payload.sliced(offset, qMin<qsizetype>(RecoveryChunkMaximumBytes, payload.size() - offset));
                    PackageRecoveryEncryptedChunk packet;
                    if (!PackageRecoveryChunkCipher::encrypt(current.generation, ordinal, participant, quint64(payload.size()),
                        hash, index, count, piece, frozenTargetKey.view(), &packet, reason)) return false;
                    auto appended = m_repository.append({current.generation.generationId, actor.subjectId,
                        current.generation.rowVersion, current.job.rowVersion, packet}, control);
                    if (!appended) return failure(appended, reason);
                    if (!validatePackageRecoveryGeneration(appended.value())
                        || !sameGenerationContext(appended.value(), current.generation)
                        || appended.value().createdAtUtc != current.generation.createdAtUtc
                        || appended.value().state != PackageRecoveryGenerationState::Writing)
                        return fail(reason, "RECOVERY_ISOLATION_APPEND_INVALID");
                    current.generation = appended.takeValue();
                }
                return true;
            }, error)) { compensate("RECOVERY_ISOLATION_WRITE_FAILED"); return false; }
        PackageParticipantRegistry registry;
        if (!registerProductionPackageParticipants(&registry, error)) { compensate("RECOVERY_ISOLATION_REGISTRY_FAILED"); return false; }
        PackageRecoveryCatalogProjector projector(registry, m_limits);
        QCryptographicHash encryptedHash(QCryptographicHash::Sha256);
        QByteArray record; WipeBytes wipeRecord{record};
        QString participant; quint64 nextOrdinal = 1, recordBytes = 0; quint32 nextIndex = 1, chunkCount = 0;
        QByteArray recordHash; quint64 observedRecords = 0, observedBytes = 0;
        const auto visited = m_repository.visitChunks(current.generation.generationId, actor.subjectId,
            current.generation.rowVersion, control, [&](const PackageRecoveryEncryptedChunk &packet, QString *reason) {
                if (!freshKey(reason) || !validatePackageRecoveryEncryptedChunk(packet, reason)
                    || packet.recordOrdinal != nextOrdinal || packet.chunkIndex != nextIndex) return fail(reason, "RECOVERY_CHUNK_ORDER_INVALID");
                if (nextIndex == 1) { participant = packet.participantId; recordBytes = packet.recordBytes;
                    recordHash = packet.recordSha256; chunkCount = packet.chunkCount; record.clear(); record.reserve(int(recordBytes)); }
                if (packet.participantId != participant || packet.recordBytes != recordBytes
                    || packet.recordSha256 != recordHash || packet.chunkCount != chunkCount) return fail(reason, "RECOVERY_RECORD_BINDING_CHANGED");
                QByteArray plaintext; WipeBytes wipePlaintext{plaintext};
                if (!PackageRecoveryChunkCipher::decrypt(current.generation, packet, frozenTargetKey.view(), &plaintext, reason)) return false;
                if (quint64(record.size()) + quint64(plaintext.size()) > recordBytes) return fail(reason, "RECOVERY_RECORD_LENGTH_INVALID");
                record.append(plaintext); plaintext.fill('\0'); plaintext.clear();
                const auto encoded = PackageRecoveryGenerationPackageCodec::encodeChunk(packet, reason);
                if (encoded.isEmpty()) return false;
                encryptedHash.addData(encoded); encryptedHash.addData(QByteArrayView("\n", 1));
                if (packet.chunkIndex == packet.chunkCount) {
                    if (quint64(record.size()) != recordBytes || QCryptographicHash::hash(record, QCryptographicHash::Sha256).toHex() != recordHash
                        || !projector.appendValidatedRecord(participant, record, reason)) return fail(reason, "RECOVERY_STORED_RECORD_INVALID");
                    ++observedRecords; observedBytes += recordBytes; ++nextOrdinal; nextIndex = 1;
                    record.fill('\0'); record.clear();
                } else ++nextIndex;
                return true;
            });
        PackageRecoveryCatalog storedCatalog;
        if (!visited || visited.value() != current.generation.writtenChunks || nextIndex != 1
            || observedRecords != generation.expectedRecords || observedBytes != generation.expectedPayloadBytes
            || !projector.finish(source.manifest.sourceSchemaVersion, true, &storedCatalog, error)) {
            compensate("RECOVERY_ISOLATION_READBACK_FAILED");
            return visited ? fail(error, "RECOVERY_ISOLATION_READBACK_FAILED") : failure(visited, error);
        }
        // Authenticated manifests can declare additional recovery dependencies.
        // Preserve that exact metadata boundary while proving every actual
        // stored reference was declared, just as the source builder does.
        const QSet<QString> declared(source.catalog.externalSecretRefs.cbegin(), source.catalog.externalSecretRefs.cend());
        for (const auto &reference : storedCatalog.externalSecretRefs) if (!declared.contains(reference)) {
            compensate("RECOVERY_ISOLATION_UNDECLARED_SECRET"); return fail(error, "RECOVERY_ISOLATION_UNDECLARED_SECRET");
        }
        storedCatalog.externalSecretRefs = source.catalog.externalSecretRefs;
        if (!sealPackageRecoveryCatalog(&storedCatalog, error) || storedCatalog.catalogSha256 != source.catalog.catalogSha256) {
            compensate("RECOVERY_ISOLATION_READBACK_FAILED"); return fail(error, "RECOVERY_ISOLATION_READBACK_FAILED");
        }
        if (!freshKey(error)) { compensate("RECOVERY_TARGET_KEY_CHANGED"); return false; }
        const auto latestTarget = m_target.capture(control, m_limits);
        if (!latestTarget || !targetClaims(latestTarget.value(), plan.target)) {
            compensate("RECOVERY_ISOLATION_TARGET_CHANGED");
            return latestTarget ? fail(error, "RECOVERY_ISOLATION_TARGET_CHANGED") : failure(latestTarget, error);
        }
        const PackageRecoveryDependencyRequest dependencyRequest{plan.target.binding, plan.source.deploymentId,
            plan.source.identityDomainId, plan.source.encryptedSha256, plan.source.catalogSha256,
            source.catalog.externalSecretRefs, source.catalog.requiredNodeIds};
        const auto dependency = m_dependencies.readCurrent(dependencyRequest);
        if (!dependency || !validatePackageRecoveryDependencyEvidence(dependency.value(), dependencyRequest, error)
            || dependency.value().evidenceSha256 != plan.dependencies.evidenceSha256) {
            compensate("RECOVERY_ISOLATION_DEPENDENCIES_CHANGED");
            return dependency ? fail(error, "RECOVERY_ISOLATION_DEPENDENCIES_CHANGED") : failure(dependency, error);
        }
        stage = PackageAuthorizationStage::Commit;
        if (!freshKey(error)) { compensate("RECOVERY_ISOLATION_AUTHORIZATION_CHANGED"); return false; }
        auto finalGate = control;
        finalGate.authorize = [&](QString *reason) {
            return control.check(reason) && readSameKey(reason);
        };
        const auto sealedHash = encryptedHash.result().toHex();
        auto result = m_repository.seal({current.generation.generationId, actor.subjectId, current.generation.rowVersion,
            current.job.rowVersion, sealedHash, audit}, finalGate);
        if (!result) {
            // A seal may have committed despite a lost response. Leave both
            // immutable data and job for an owner query; never abort or retry it.
            return failure(result, error);
        }
        sealed = true; // Any returned seal result may represent committed SQL.
        if (!owned(result.value(), plan.jobId, actor, m_instanceId)
            || !sameGenerationContext(result.value().generation, current.generation)
            || result.value().generation.createdAtUtc != current.generation.createdAtUtc
            || result.value().job.state != PackageJobState::Isolated
            || result.value().generation.state != PackageRecoveryGenerationState::Sealed
            || result.value().generation.encryptedChunksSha256 != sealedHash)
            return fail(error, "RECOVERY_ISOLATION_SEAL_INVALID");
        current = result.takeValue();
        auto answer = receipt(current);
        if (!freshKey(error) || encodePackageRecoveryIsolationReceipt(answer).isEmpty()) return false;
        *out = std::move(answer); return true;
    } catch (...) {
        compensate("RECOVERY_ISOLATION_PROVIDER_FAILED");
        return fail(error, "RECOVERY_ISOLATION_PROVIDER_FAILED");
    }
}

bool PackageRecoveryIsolationService::query(QStringView jobId, const PackageOperationActor &inputActor,
    PackageRecoveryIsolationReceipt *out, QString *error) {
    const auto id = identifier(jobId); const auto actor = inputActor;
    if (out) *out = {};
    QMutexLocker locker(&m_execution);
    if (!out || !m_ready || id.isEmpty()) return fail(error, "RECOVERY_ISOLATION_QUERY_INVALID");
    try {
        const auto authorize = [&] { return m_authorization.authorize({m_instanceId, actor,
            InstancePackageOperation::BackupRestore, PackageAuthorizationStage::Query, actor.subjectId}); };
        const auto granted = authorize(); if (!granted) return failure(granted, error);
        const auto found = m_repository.findByJob(id, actor.subjectId); if (!found) return failure(found, error);
        if (!found.value() || !owned(*found.value(), id, actor, m_instanceId))
            return fail(error, "RECOVERY_GENERATION_NOT_FOUND");
        auto answer = receipt(*found.value());
        if (encodePackageRecoveryIsolationReceipt(answer).isEmpty()) return fail(error, "RECOVERY_GENERATION_INVALID");
        const auto final = authorize(); if (!final) return failure(final, error);
        if (final.value().grantId != granted.value().grantId) return fail(error, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
        *out = std::move(answer); return true;
    } catch (...) { return fail(error, "RECOVERY_ISOLATION_PROVIDER_FAILED"); }
}

bool PackageRecoveryIsolationService::cancel(QStringView jobId, const PackageOperationActor &inputActor,
    PackageRecoveryIsolationReceipt *out, QString *error) {
    const auto id = identifier(jobId); const auto actor = inputActor;
    if (out) *out = {};
    QMutexLocker locker(&m_execution);
    if (!out || !m_ready || id.isEmpty()) return fail(error, "RECOVERY_ISOLATION_QUERY_INVALID");
    try {
        const auto granted = m_authorization.authorize({m_instanceId, actor, InstancePackageOperation::BackupRestore,
            PackageAuthorizationStage::Validate, actor.subjectId});
        if (!granted) return failure(granted, error);
        const auto found = m_repository.findByJob(id, actor.subjectId); if (!found) return failure(found, error);
        if (!found.value() || !owned(*found.value(), id, actor, m_instanceId))
            return fail(error, "RECOVERY_GENERATION_NOT_FOUND");
        const auto current = m_authorization.authorize({m_instanceId, actor, InstancePackageOperation::BackupRestore,
            PackageAuthorizationStage::Validate, actor.subjectId});
        if (!current) return failure(current, error);
        if (current.value().grantId != granted.value().grantId) return fail(error, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
        identity::audit::AuditContext audit;
        audit.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces); audit.taskId = id;
        audit.sessionId = actor.sessionId; audit.sourceId = current.value().grantId; audit.authzVersion = actor.authzVersion;
        PackageCaptureControl finalGate;
        finalGate.deadline = QDeadlineTimer(m_staging.maximumDurationMs());
        finalGate.authorize = [&](QString *reason) {
            const auto fresh = m_authorization.authorize({m_instanceId, actor, InstancePackageOperation::BackupRestore,
                PackageAuthorizationStage::Validate, actor.subjectId});
            if (!fresh) return failure(fresh, reason);
            return fresh.value().grantId == current.value().grantId
                || fail(reason, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
        };
        const auto &m = *found.value();
        auto result = m_repository.abort({m.generation.generationId, actor.subjectId, m.generation.rowVersion,
            m.job.rowVersion, QStringLiteral("RECOVERY_ISOLATION_CANCELLED"), true, audit}, &finalGate);
        if (!result) return failure(result, error);
        if (!owned(result.value(), id, actor, m_instanceId)
            || result.value().job.state != PackageJobState::Cancelled
            || result.value().generation.state != PackageRecoveryGenerationState::Cancelled)
            return fail(error, "RECOVERY_ISOLATION_CANCELLATION_INVALID");
        auto answer = receipt(result.value());
        const auto final = m_authorization.authorize({m_instanceId, actor, InstancePackageOperation::BackupRestore,
            PackageAuthorizationStage::Query, actor.subjectId});
        if (!final) return failure(final, error);
        if (final.value().grantId != current.value().grantId) return fail(error, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
        if (encodePackageRecoveryIsolationReceipt(answer).isEmpty()) return fail(error, "RECOVERY_GENERATION_INVALID");
        *out = std::move(answer); return true;
    } catch (...) { return fail(error, "RECOVERY_ISOLATION_PROVIDER_FAILED"); }
}
} // namespace powercommscada::project
