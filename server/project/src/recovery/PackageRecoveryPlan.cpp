#include "powercommscada/project/PackageRecoveryPlan.h"
#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <algorithm>

namespace powercommscada::project {
namespace {
constexpr qsizetype MaximumDecisions = 100000;
constexpr qsizetype MaximumReportBytes = 64 * 1024 * 1024;
bool fail(QString *error, const char *code) { if (error) *error = QString::fromLatin1(code); return false; }
bool id(QStringView value, qsizetype maximum = 64, bool empty = false) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]*\\z"));
    return (empty && value.isEmpty()) || (!value.isEmpty() && value.size() <= maximum && pattern.matchView(value).hasMatch());
}
bool hash(QByteArrayView value, bool empty = false) {
    if (empty && value.isEmpty()) return true;
    if (value.size() != 64) return false;
    for (char c : value) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
bool code(QStringView value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Z][A-Z0-9_]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
QByteArray digest(const QJsonObject &value) {
    return QCryptographicHash::hash(QJsonDocument(value).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
}
QJsonObject bindingJson(const PackageRecoveryTargetBinding &b) {
    return {{"instanceId", b.instanceId}, {"deploymentId", b.deploymentId}, {"identityDomainId", b.identityDomainId}};
}
QJsonObject keyJson(const PackageRecoveryEntityKey &k) {
    return {{"kind", k.kind}, {"projectId", k.projectId}, {"revisionId", k.revisionId},
        {"localId", k.localId}, {"containerId", k.containerId}};
}
QJsonObject dependencyJson(const PackageRecoveryDependencyEvidence &e, bool includeDigest) {
    QJsonArray secrets;
    for (const auto &s : e.secrets) secrets.append(QJsonObject{{"reference", s.reference},
        {"status", packageRecoverySecretStatusName(s.status)}, {"versionId", s.versionId}});
    QJsonObject object{{"providerRevision", e.providerRevision}, {"sourceTrusted", e.sourceTrusted},
        {"maintenanceWindowVerified", e.maintenanceWindowVerified}, {"identityReviewVerified", e.identityReviewVerified},
        {"trustRebindingVerified", e.trustRebindingVerified}, {"secrets", secrets}};
    if (includeDigest) object.insert("evidenceSha256", QString::fromLatin1(e.evidenceSha256));
    return object;
}
QJsonObject dependencyBinding(const PackageRecoveryDependencyRequest &r, const PackageRecoveryDependencyEvidence &e) {
    return {{"target", bindingJson(r.target)}, {"sourceDeploymentId", r.sourceDeploymentId},
        {"sourceIdentityDomainId", r.sourceIdentityDomainId}, {"encryptedSha256", QString::fromLatin1(r.encryptedSha256)},
        {"sourceCatalogSha256", QString::fromLatin1(r.sourceCatalogSha256)},
        {"secretRefs", QJsonArray::fromStringList(r.secretRefs)}, {"requiredNodeIds", QJsonArray::fromStringList(r.requiredNodeIds)},
        {"evidence", dependencyJson(e, false)}};
}
bool dependencyShape(const PackageRecoveryDependencyEvidence &e, const PackageRecoveryDependencyRequest &r) {
    if (!validatePackageRecoveryTargetBinding(r.target) || !id(r.sourceDeploymentId, 128)
        || !id(r.sourceIdentityDomainId, 128) || !hash(r.encryptedSha256) || !hash(r.sourceCatalogSha256)
        || !id(e.providerRevision, 128) || r.secretRefs.size() > 10000 || r.requiredNodeIds.size() > 10000
        || e.secrets.size() != r.secretRefs.size()) return false;
    QSet<QString> required, supplied, nodes;
    for (const auto &ref : r.secretRefs) {
        if (!id(ref, 256) || required.contains(ref)) return false;
        required.insert(ref);
    }
    for (const auto &node : r.requiredNodeIds) {
        if (!id(node) || nodes.contains(node)) return false;
        nodes.insert(node);
    }
    for (const auto &secret : e.secrets) {
        if (!required.contains(secret.reference) || supplied.contains(secret.reference)
            || packageRecoverySecretStatusName(secret.status).isEmpty()
            || !id(secret.versionId, 128, secret.status != PackageRecoverySecretStatus::VerifiedCompatible)) return false;
        supplied.insert(secret.reference);
    }
    return supplied == required;
}
bool planKey(const PackageRecoveryEntityKey &k) {
    return validatePackageRecoveryEntityKey(k) && id(k.kind, 48) && id(k.projectId, 64, true)
        && id(k.revisionId, 64, true) && id(k.localId) && id(k.containerId, 64, true);
}
bool sourceShape(const PackageRecoverySourceEvidence &e) {
    return id(e.artifactId) && id(e.packageId, 128) && id(e.deploymentId, 128) && id(e.identityDomainId, 128)
        && (e.schemaVersion >= 30 && e.schemaVersion <= 46) && hash(e.encryptedSha256) && hash(e.manifestSha256)
        && hash(e.validationReportSha256) && hash(e.stagingReportSha256) && hash(e.catalogSha256);
}
bool targetShape(const PackageRecoveryTargetEvidence &e) {
    return validatePackageRecoveryTargetBinding(e.binding) && (e.schemaVersion >= 31 && e.schemaVersion <= 46) && hash(e.inventorySha256)
        && hash(e.configurationSha256) && hash(e.identitySha256) && hash(e.authzVectorSha256);
}
bool decisionShape(const PackageRecoveryDecision &d) {
    if (!planKey(d.key) || !id(d.participantId, 128) || !hash(d.sourceSha256) || !hash(d.targetSha256, true)
        || packageRecoveryDecisionClassName(d.classification).isEmpty() || packageRecoveryDecisionActionName(d.action).isEmpty()
        || !code(d.reasonCode) || (d.hasTargetRowVersion ? (!d.targetRowVersion || d.targetSha256.isEmpty()) : d.targetRowVersion != 0)) return false;
    switch (d.classification) {
    case PackageRecoveryDecisionClass::ContentConflict:
    case PackageRecoveryDecisionClass::IdentityKindConflict:
    case PackageRecoveryDecisionClass::LoginNameConflict: return d.action == PackageRecoveryDecisionAction::Block;
    case PackageRecoveryDecisionClass::ArchiveOnly: return d.action == PackageRecoveryDecisionAction::ArchiveInSourceNamespace;
    case PackageRecoveryDecisionClass::RuntimeQuarantine: return d.action == PackageRecoveryDecisionAction::QuarantineRuntime;
    case PackageRecoveryDecisionClass::DerivedRebuild: return d.action == PackageRecoveryDecisionAction::RebuildArtifact;
    case PackageRecoveryDecisionClass::IdenticalEntity: return d.action == PackageRecoveryDecisionAction::KeepExisting;
    case PackageRecoveryDecisionClass::NewEntity: return d.action == PackageRecoveryDecisionAction::StagePendingActivation
        || d.action == PackageRecoveryDecisionAction::ReviewIdentity || d.action == PackageRecoveryDecisionAction::DisableAndReviewTrust;
    }
    return false;
}
bool runtimeParticipant(QStringView id) {
    return id.startsWith(u"statistics.") || id.startsWith(u"history.") || id.startsWith(u"event.") || id.startsWith(u"realtime.")
        || (id.startsWith(u"alarm.") && id != u"alarm.rules");
}
bool archiveParticipant(QStringView id) {
    return id.startsWith(u"report.") || id == u"identity.administrationAudit" || id == u"project.publicationTasks" || id == u"project.packageJobs"
        || id == u"project.recoveryGenerations"
        || id == u"control.commands" || id == u"control.recovery" || id == u"control.targetOperations" || id == u"screens.operations" || id == u"project.engineeringStagingTasks" || id == u"project.engineeringStagedRows" || id == u"project.engineeringInspections" || id == u"project.engineeringOperations" || id == u"equipment.operations"
        || id == u"project.forwardingOperations";
}
}

QString packageRecoverySecretStatusName(PackageRecoverySecretStatus value) {
    switch (value) {
    case PackageRecoverySecretStatus::Unknown: return QStringLiteral("unknown");
    case PackageRecoverySecretStatus::Missing: return QStringLiteral("missing");
    case PackageRecoverySecretStatus::VerifiedCompatible: return QStringLiteral("verified_compatible");
    case PackageRecoverySecretStatus::ResetRequired: return QStringLiteral("reset_required");
    case PackageRecoverySecretStatus::RewrapRequired: return QStringLiteral("rewrap_required");
    case PackageRecoverySecretStatus::Unsupported: return QStringLiteral("unsupported");
    }
    return {};
}
QString packageRecoveryDecisionClassName(PackageRecoveryDecisionClass value) {
    switch (value) {
    case PackageRecoveryDecisionClass::NewEntity: return QStringLiteral("new_entity");
    case PackageRecoveryDecisionClass::IdenticalEntity: return QStringLiteral("identical_entity");
    case PackageRecoveryDecisionClass::ContentConflict: return QStringLiteral("content_conflict");
    case PackageRecoveryDecisionClass::IdentityKindConflict: return QStringLiteral("identity_kind_conflict");
    case PackageRecoveryDecisionClass::LoginNameConflict: return QStringLiteral("login_name_conflict");
    case PackageRecoveryDecisionClass::ArchiveOnly: return QStringLiteral("archive_only");
    case PackageRecoveryDecisionClass::RuntimeQuarantine: return QStringLiteral("runtime_quarantine");
    case PackageRecoveryDecisionClass::DerivedRebuild: return QStringLiteral("derived_rebuild");
    }
    return {};
}
QString packageRecoveryDecisionActionName(PackageRecoveryDecisionAction value) {
    switch (value) {
    case PackageRecoveryDecisionAction::StagePendingActivation: return QStringLiteral("stage_pending_activation");
    case PackageRecoveryDecisionAction::KeepExisting: return QStringLiteral("keep_existing");
    case PackageRecoveryDecisionAction::ReviewIdentity: return QStringLiteral("review_identity");
    case PackageRecoveryDecisionAction::DisableAndReviewTrust: return QStringLiteral("disable_and_review_trust");
    case PackageRecoveryDecisionAction::Block: return QStringLiteral("block");
    case PackageRecoveryDecisionAction::ArchiveInSourceNamespace: return QStringLiteral("archive_in_source_namespace");
    case PackageRecoveryDecisionAction::QuarantineRuntime: return QStringLiteral("quarantine_runtime");
    case PackageRecoveryDecisionAction::RebuildArtifact: return QStringLiteral("rebuild_artifact");
    }
    return {};
}
bool sealPackageRecoveryDependencyEvidence(PackageRecoveryDependencyEvidence *e,
    const PackageRecoveryDependencyRequest &r, QString *error) {
    if (!e) return fail(error, "RECOVERY_DEPENDENCY_EVIDENCE_INVALID");
    auto sorted = *e;
    std::sort(sorted.secrets.begin(), sorted.secrets.end(), [](const auto &a, const auto &b) { return a.reference < b.reference; });
    auto request = r;
    request.secretRefs.sort(); request.requiredNodeIds.sort();
    if (!dependencyShape(sorted, request)) return fail(error, "RECOVERY_DEPENDENCY_EVIDENCE_INVALID");
    sorted.evidenceSha256 = digest(dependencyBinding(request, sorted));
    *e = std::move(sorted); return true;
}
bool validatePackageRecoveryDependencyEvidence(const PackageRecoveryDependencyEvidence &e,
    const PackageRecoveryDependencyRequest &r, QString *error) {
    auto copy = e;
    if (!hash(e.evidenceSha256) || !sealPackageRecoveryDependencyEvidence(&copy, r, error)
        || copy.evidenceSha256 != e.evidenceSha256) return fail(error, "RECOVERY_DEPENDENCY_EVIDENCE_MISMATCH");
    return true;
}
persistence::DbResult<PackageRecoveryDependencyEvidence> UnresolvedPackageRecoveryDependencies::readCurrent(
    const PackageRecoveryDependencyRequest &r) {
    PackageRecoveryDependencyEvidence e; e.providerRevision = QStringLiteral("unresolved.v1");
    for (const auto &reference : r.secretRefs) e.secrets.append({reference, PackageRecoverySecretStatus::Unknown, {}});
    if (!sealPackageRecoveryDependencyEvidence(&e, r)) return persistence::DbResult<PackageRecoveryDependencyEvidence>::failure(
        {persistence::DbErrorCode::InvalidData, QStringLiteral("恢复依赖未完成核验"), QStringLiteral("RECOVERY_DEPENDENCY_EVIDENCE_INVALID"), false});
    return persistence::DbResult<PackageRecoveryDependencyEvidence>::success(std::move(e));
}

QByteArray encodePackageRecoveryPlan(const PackageRecoveryPlan &p, bool includeDigest) {
    if (p.decisions.size() > MaximumDecisions || p.blockers.size() > 128 || p.dependencies.secrets.size() > 10000) return {};
    QJsonArray decisions;
    for (const auto &d : p.decisions) decisions.append(QJsonObject{{"key", keyJson(d.key)}, {"participantId", d.participantId},
        {"classification", packageRecoveryDecisionClassName(d.classification)}, {"action", packageRecoveryDecisionActionName(d.action)},
        {"sourceSha256", QString::fromLatin1(d.sourceSha256)}, {"targetSha256", QString::fromLatin1(d.targetSha256)},
        {"hasTargetRowVersion", d.hasTargetRowVersion}, {"targetRowVersion", QString::number(d.targetRowVersion)}, {"reasonCode", d.reasonCode}});
    QJsonObject source{{"artifactId", p.source.artifactId}, {"packageId", p.source.packageId}, {"deploymentId", p.source.deploymentId},
        {"identityDomainId", p.source.identityDomainId}, {"schemaVersion", int(p.source.schemaVersion)},
        {"encryptedSha256", QString::fromLatin1(p.source.encryptedSha256)}, {"manifestSha256", QString::fromLatin1(p.source.manifestSha256)},
        {"validationReportSha256", QString::fromLatin1(p.source.validationReportSha256)}, {"stagingReportSha256", QString::fromLatin1(p.source.stagingReportSha256)},
        {"catalogSha256", QString::fromLatin1(p.source.catalogSha256)}};
    auto target = bindingJson(p.target.binding);
    target.insert("schemaVersion", int(p.target.schemaVersion)); target.insert("inventorySha256", QString::fromLatin1(p.target.inventorySha256));
    target.insert("configurationSha256", QString::fromLatin1(p.target.configurationSha256)); target.insert("identitySha256", QString::fromLatin1(p.target.identitySha256));
    target.insert("authzVectorSha256", QString::fromLatin1(p.target.authzVectorSha256));
    QJsonObject root{{"schemaVersion", int(p.schemaVersion)}, {"policyVersion", int(p.policyVersion)}, {"planId", p.planId},
        {"jobId", p.jobId}, {"jobRowVersion", QString::number(p.jobRowVersion)},
        {"actor", QJsonObject{{"subjectId", p.actor.subjectId}, {"sessionId", p.actor.sessionId}, {"authzVersion", QString::number(p.actor.authzVersion)}}},
        {"grantId", p.grantId}, {"source", source}, {"target", target}, {"dependencies", dependencyJson(p.dependencies, true)},
        {"decisions", decisions}, {"blockers", QJsonArray::fromStringList(p.blockers)},
        {"createdAt", p.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)}, {"expiresAt", p.expiresAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {"executionEligible", p.executionEligible}, {"activationEligible", p.activationEligible}};
    if (includeDigest) root.insert("planSha256", QString::fromLatin1(p.planSha256));
    const auto bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return bytes.size() <= MaximumReportBytes ? bytes : QByteArray{};
}

bool validatePackageRecoveryPlan(const PackageRecoveryPlan &p, QString *error) {
    if (p.schemaVersion != 1 || p.policyVersion != 1 || !id(p.planId) || !id(p.jobId) || !p.jobRowVersion
        || !id(p.actor.subjectId) || !id(p.actor.sessionId) || !p.actor.authzVersion || !id(p.grantId)
        || !sourceShape(p.source) || !targetShape(p.target) || p.executionEligible || p.activationEligible
        || p.decisions.size() > MaximumDecisions || p.blockers.isEmpty() || p.blockers.size() > 128
        || !p.blockers.contains(QStringLiteral("RECOVERY_SQL_COMMIT_UNIMPLEMENTED"))
        || !p.createdAtUtc.isValid() || !p.expiresAtUtc.isValid() || p.expiresAtUtc <= p.createdAtUtc
        || p.createdAtUtc.msecsTo(p.expiresAtUtc) > 120000 || !hash(p.planSha256)
        || !id(p.dependencies.providerRevision, 128) || !hash(p.dependencies.evidenceSha256)
        || p.dependencies.secrets.size() > 10000) return fail(error, "RECOVERY_PLAN_INVALID");
    QSet<QString> reasons, cells, refs;
    for (const auto &reason : p.blockers) {
        if (!code(reason) || reasons.contains(reason)) return fail(error, "RECOVERY_PLAN_INVALID");
        reasons.insert(reason);
    }
    for (const auto &d : p.decisions) {
        const auto cell = d.participantId + u'/' + packageRecoveryEntityKeyString(d.key);
        if (!decisionShape(d) || cells.contains(cell)) return fail(error, "RECOVERY_PLAN_DECISION_INVALID");
        cells.insert(cell);
    }
    for (const auto &s : p.dependencies.secrets) {
        if (!id(s.reference, 256) || refs.contains(s.reference) || packageRecoverySecretStatusName(s.status).isEmpty()
            || !id(s.versionId, 128, s.status != PackageRecoverySecretStatus::VerifiedCompatible)) return fail(error, "RECOVERY_PLAN_DEPENDENCY_INVALID");
        refs.insert(s.reference);
    }
    const auto bytes = encodePackageRecoveryPlan(p, false);
    if (bytes.isEmpty() || encodePackageRecoveryPlan(p).isEmpty()
        || QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != p.planSha256)
        return fail(error, "RECOVERY_PLAN_DIGEST_MISMATCH");
    return true;
}

static bool buildRecoveryPlan(PackageJobState expectedState, const PackageJob &job, const PackageRecoverySourceEvidence &sourceEvidence,
    const PackageRecoveryCatalog &source, const PackageRecoveryTargetSnapshot &target,
    const PackageRecoveryDependencyEvidence &dependencies, const PackageOperationActor &actor,
    const PackageOperationAuthorizationReceipt &receipt,
    const QDateTime &now, PackageRecoveryPlan *out, QString *error) {
    const auto evidence = sourceEvidence; // May refer to the output plan.
    const auto dependencyCopy = dependencies;
    const auto authenticatedActor = actor;
    const auto planningTime = now;
    if (out) *out = {};
    if (!out || !validatePackageJob(job) || job.state != expectedState || !sourceShape(evidence)
        || job.artifactId != evidence.artifactId || job.artifactSha256 != evidence.encryptedSha256
        || job.sourceIdentityDomainId != evidence.identityDomainId || job.manifestSha256 != evidence.manifestSha256
        || job.validationReportSha256 != evidence.validationReportSha256 || job.stagingReportSha256 != evidence.stagingReportSha256
        || evidence.catalogSha256 != source.catalogSha256 || evidence.schemaVersion != source.sourceSchemaVersion
        || !validatePackageRecoveryCatalog(source) || !validatePackageRecoveryTargetSnapshot(target)
        || !planningTime.isValid() || !id(authenticatedActor.subjectId) || !id(authenticatedActor.sessionId)
        || authenticatedActor.subjectId != job.actorId || authenticatedActor.authzVersion != receipt.authzVersion
        || receipt.instanceId != target.binding.instanceId || receipt.subjectId != job.actorId
        || !receipt.authzVersion || receipt.operation != InstancePackageOperation::BackupRestore
        || receipt.stage != PackageAuthorizationStage::Validate || !id(receipt.grantId)
        || !receipt.authorizedAtUtc.isValid() || receipt.authorizedAtUtc > planningTime
        || receipt.authorizedAtUtc.msecsTo(planningTime) > 2000)
        return fail(error, "RECOVERY_PLAN_INPUT_INVALID");
    const PackageRecoveryDependencyRequest dependencyRequest{target.binding, evidence.deploymentId, evidence.identityDomainId,
        evidence.encryptedSha256, evidence.catalogSha256, source.externalSecretRefs, source.requiredNodeIds};
    if (!validatePackageRecoveryDependencyEvidence(dependencyCopy, dependencyRequest, error)) return false;
    PackageRecoveryPlan p;
    p.planId = QUuid::createUuid().toString(QUuid::Id128); p.jobId = job.jobId; p.jobRowVersion = job.rowVersion;
    p.actor = authenticatedActor;
    p.grantId = receipt.grantId; p.source = evidence;
    p.target = {target.binding, target.catalog.sourceSchemaVersion, target.inventorySha256,
        target.configurationSha256, target.identitySha256, target.authzVectorSha256};
    p.dependencies = dependencyCopy; p.createdAtUtc = planningTime.toUTC(); p.expiresAtUtc = planningTime.addSecs(120).toUTC();
    QSet<QString> blockers{QStringLiteral("RECOVERY_SQL_COMMIT_UNIMPLEMENTED"), QStringLiteral("TARGET_STORAGE_ISOLATION_REQUIRED"),
        QStringLiteral("TARGET_SQL_UNIQUE_CONSTRAINT_CHECK_REQUIRED")};
    for (const auto &unresolved : source.unresolvedChecks) {
        if (!code(unresolved)) return fail(error, "RECOVERY_CATALOG_CHECK_INVALID");
        blockers.insert(unresolved);
    }
    if (!source.configurationReferencesVerified) blockers.insert(QStringLiteral("SOURCE_CONFIGURATION_REFERENCE_REVIEW_REQUIRED"));
    if (!dependencyCopy.sourceTrusted) blockers.insert(QStringLiteral("SOURCE_ORIGIN_TRUST_UNVERIFIED"));
    if (!dependencyCopy.maintenanceWindowVerified) blockers.insert(QStringLiteral("MAINTENANCE_WRITE_BARRIER_UNVERIFIED"));
    const bool hasIdentityEntities = std::any_of(source.entities.cbegin(), source.entities.cend(), [](const auto &entity) {
        return entity.entityClass == PackageRecoveryEntityClass::Identity;
    });
    if (hasIdentityEntities && !dependencyCopy.identityReviewVerified) blockers.insert(QStringLiteral("IDENTITY_INDEPENDENT_REVIEW_REQUIRED"));
    if (hasIdentityEntities && evidence.identityDomainId != target.binding.identityDomainId)
        blockers.insert(QStringLiteral("IDENTITY_DOMAIN_MAPPING_REQUIRED"));
    if (!source.requiredNodeIds.isEmpty() && !dependencyCopy.trustRebindingVerified)
        blockers.insert(QStringLiteral("NODE_AND_SYSTEM_TRUST_REVIEW_REQUIRED"));
    for (const auto &identity : source.identities)
        if (identity.subjectKind == QStringLiteral("human_user") && !identity.hasPasswordHash)
            blockers.insert(QStringLiteral("ACCOUNT_PASSWORD_RESET_PLAN_REQUIRED"));
    for (const auto &s : dependencyCopy.secrets) {
        switch (s.status) {
        case PackageRecoverySecretStatus::Unknown: blockers.insert(QStringLiteral("SECRET_DEPENDENCY_UNVERIFIED")); break;
        case PackageRecoverySecretStatus::Missing: blockers.insert(QStringLiteral("SECRET_DEPENDENCY_MISSING")); break;
        case PackageRecoverySecretStatus::ResetRequired: blockers.insert(QStringLiteral("ACCOUNT_PASSWORD_RESET_PLAN_REQUIRED")); break;
        case PackageRecoverySecretStatus::RewrapRequired: blockers.insert(QStringLiteral("SECRET_REWRAP_PLAN_REQUIRED")); break;
        case PackageRecoverySecretStatus::Unsupported: blockers.insert(QStringLiteral("SECRET_DEPENDENCY_UNSUPPORTED")); break;
        case PackageRecoverySecretStatus::VerifiedCompatible: break;
        }
    }
    QHash<QString, const PackageRecoveryEntity *> targets, globalRevisions;
    QHash<QString, QString> targetLoginOwners, targetSubjectKinds;
    QHash<QString, QString> sourceLoginHashes;
    QHash<QString, PackageRecoveryProject> targetProjects;
    for (const auto &e : target.catalog.entities) {
        targets.insert(packageRecoveryEntityKeyString(e.key), &e);
        if (e.key.kind == QStringLiteral("revision")) globalRevisions.insert(e.key.localId, &e);
    }
    for (const auto &identity : target.catalog.identities) {
        targetSubjectKinds.insert(identity.subjectId + u'/' + identity.subjectKind, identity.subjectKind);
        if (identity.subjectKind == QStringLiteral("human_user"))
            targetLoginOwners.insert(QString::fromLatin1(identity.normalizedUsernameSha256), identity.subjectId);
    }
    for (const auto &identity : source.identities)
        if (identity.subjectKind == QStringLiteral("human_user")) sourceLoginHashes.insert(identity.subjectId, QString::fromLatin1(identity.normalizedUsernameSha256));
    for (const auto &project : target.catalog.projects) targetProjects.insert(project.projectId, project);
    for (const auto &e : source.entities) {
        if (p.decisions.size() >= MaximumDecisions) return fail(error, "RECOVERY_PLAN_CAPACITY_EXCEEDED");
        PackageRecoveryDecision d; d.key = e.key; d.participantId = e.participantId; d.sourceSha256 = e.contentSha256;
        d.classification = PackageRecoveryDecisionClass::NewEntity; d.action = PackageRecoveryDecisionAction::StagePendingActivation;
        d.reasonCode = QStringLiteral("NEW_ENTITY_PENDING_ACTIVATION");
        if (e.entityClass == PackageRecoveryEntityClass::RuntimeBoundary) {
            d.classification = PackageRecoveryDecisionClass::RuntimeQuarantine; d.action = PackageRecoveryDecisionAction::QuarantineRuntime;
            d.reasonCode = QStringLiteral("RUNTIME_RESTORES_STALE_OR_ISOLATED");
        } else if (e.entityClass == PackageRecoveryEntityClass::DerivedArtifact) {
            d.classification = PackageRecoveryDecisionClass::DerivedRebuild; d.action = PackageRecoveryDecisionAction::RebuildArtifact;
            d.reasonCode = QStringLiteral("DERIVED_ARTIFACT_REQUIRES_REBUILD");
        } else {
            const auto existing = targets.value(packageRecoveryEntityKeyString(e.key), nullptr);
            const auto revisionAlias = e.key.kind == QStringLiteral("revision") ? globalRevisions.value(e.key.localId, nullptr) : nullptr;
            if (existing || revisionAlias) {
                const auto *current = existing ? existing : revisionAlias;
                d.targetSha256 = current->contentSha256; d.hasTargetRowVersion = current->hasRowVersion; d.targetRowVersion = current->rowVersion;
                const bool same = existing && e.contentSha256 == current->contentSha256
                    && e.hasRowVersion == current->hasRowVersion && (!e.hasRowVersion || e.rowVersion == current->rowVersion);
                d.classification = same ? PackageRecoveryDecisionClass::IdenticalEntity : PackageRecoveryDecisionClass::ContentConflict;
                d.action = same ? PackageRecoveryDecisionAction::KeepExisting : PackageRecoveryDecisionAction::Block;
                d.reasonCode = same ? QStringLiteral("IDENTICAL_ENTITY_KEPT") : QStringLiteral("ENTITY_CONTENT_CONFLICT");
                if (!same) {
                    const auto projectId = e.key.kind == QStringLiteral("project") ? e.key.localId : e.key.projectId;
                    if (!targetProjects.value(projectId).activeRevisionId.isEmpty()) d.reasonCode = QStringLiteral("ACTIVE_PROJECT_REPLACEMENT_FORBIDDEN");
                    if (revisionAlias && !existing) d.reasonCode = QStringLiteral("REVISION_GLOBAL_ID_OWNERSHIP_CONFLICT");
                    blockers.insert(d.reasonCode);
                }
            } else if (e.entityClass == PackageRecoveryEntityClass::Identity) {
                d.action = e.key.kind == QStringLiteral("system_subject")
                    ? PackageRecoveryDecisionAction::DisableAndReviewTrust : PackageRecoveryDecisionAction::ReviewIdentity;
                d.reasonCode = QStringLiteral("NEW_IDENTITY_REQUIRES_INDEPENDENT_REVIEW");
                if (e.key.kind == QStringLiteral("human_user") || e.key.kind == QStringLiteral("system_subject")) {
                    const auto opposite = e.key.kind == QStringLiteral("human_user") ? QStringLiteral("system_subject") : QStringLiteral("human_user");
                    if (targetSubjectKinds.contains(e.key.localId + u'/' + opposite)) {
                        d.classification = PackageRecoveryDecisionClass::IdentityKindConflict; d.action = PackageRecoveryDecisionAction::Block;
                        d.reasonCode = QStringLiteral("IDENTITY_KIND_CONFLICT"); blockers.insert(d.reasonCode);
                    }
                    if (e.key.kind == QStringLiteral("human_user")) {
                        const auto owner = targetLoginOwners.value(sourceLoginHashes.value(e.key.localId));
                        if (!owner.isEmpty() && owner != e.key.localId) {
                            d.classification = PackageRecoveryDecisionClass::LoginNameConflict; d.action = PackageRecoveryDecisionAction::Block;
                            d.reasonCode = QStringLiteral("NORMALIZED_LOGIN_NAME_CONFLICT"); blockers.insert(d.reasonCode);
                        }
                    }
                }
            }
        }
        if (!decisionShape(d)) return fail(error, "RECOVERY_PLAN_DECISION_INVALID");
        p.decisions.append(std::move(d));
    }
    for (const auto &summary : source.participants) {
        if (!summary.recordCount || (!archiveParticipant(summary.participantId) && !runtimeParticipant(summary.participantId))) continue;
        if (p.decisions.size() >= MaximumDecisions) return fail(error, "RECOVERY_PLAN_CAPACITY_EXCEEDED");
        const bool archive = archiveParticipant(summary.participantId);
        PackageRecoveryDecision d; d.key = {archive ? QStringLiteral("archive_dataset") : QStringLiteral("runtime_dataset"), {}, {},
            archive ? QStringLiteral("archive") : QStringLiteral("data"), summary.participantId};
        d.participantId = summary.participantId; d.sourceSha256 = summary.contentSha256;
        d.classification = archive ? PackageRecoveryDecisionClass::ArchiveOnly : PackageRecoveryDecisionClass::RuntimeQuarantine;
        d.action = archive ? PackageRecoveryDecisionAction::ArchiveInSourceNamespace : PackageRecoveryDecisionAction::QuarantineRuntime;
        d.reasonCode = archive ? QStringLiteral("SOURCE_ARCHIVE_NAMESPACE_REQUIRED") : QStringLiteral("RUNTIME_RESTORES_STALE_OR_ISOLATED");
        if (archive) blockers.insert(QStringLiteral("SOURCE_ARCHIVE_NAMESPACE_REQUIRED"));
        p.decisions.append(std::move(d));
    }
    std::sort(p.decisions.begin(), p.decisions.end(), [](const auto &a, const auto &b) {
        const auto ka = a.participantId + packageRecoveryEntityKeyString(a.key), kb = b.participantId + packageRecoveryEntityKeyString(b.key);
        return ka < kb;
    });
    p.blockers = QStringList(blockers.begin(), blockers.end()); p.blockers.sort();
    const auto bytes = encodePackageRecoveryPlan(p, false);
    if (bytes.isEmpty()) return fail(error, "RECOVERY_PLAN_CAPACITY_EXCEEDED");
    p.planSha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    if (!validatePackageRecoveryPlan(p, error)) return false;
    *out = std::move(p); return true;
}
bool buildPackageRecoveryPlan(const PackageJob &job, const PackageRecoverySourceEvidence &source,
    const PackageRecoveryCatalog &catalog, const PackageRecoveryTargetSnapshot &target,
    const PackageRecoveryDependencyEvidence &dependencies, const PackageOperationActor &actor,
    const PackageOperationAuthorizationReceipt &receipt, const QDateTime &now,
    PackageRecoveryPlan *out, QString *error) {
    return buildRecoveryPlan(PackageJobState::Staged, job, source, catalog, target, dependencies, actor, receipt, now, out, error);
}
bool buildIsolatedPackageRecoveryPlan(const PackageJob &job, const PackageRecoverySourceEvidence &source,
    const PackageRecoveryCatalog &catalog, const PackageRecoveryTargetSnapshot &target,
    const PackageRecoveryDependencyEvidence &dependencies, const PackageOperationActor &actor,
    const PackageOperationAuthorizationReceipt &receipt, const QDateTime &now,
    PackageRecoveryPlan *out, QString *error) {
    return buildRecoveryPlan(PackageJobState::Isolated, job, source, catalog, target, dependencies, actor, receipt, now, out, error);
}
} // namespace powercommscada::project
