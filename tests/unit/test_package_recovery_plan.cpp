#include "powercommscada/project/PackageRecoveryPlanningService.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using namespace powercommscada;
using namespace project;
using persistence::DbResult;
using persistence::DbErrorCode;
namespace {
const auto Now = QDateTime::fromString(QStringLiteral("2026-10-13T06:00:00.000Z"), Qt::ISODateWithMs);
const QByteArray Key(32, '\x62');
const PackageOperationActor Actor{QStringLiteral("planner-human"), QStringLiteral("0a3c3613-e76e-4d02-877c-73b5339aeb3c"), 9};
QByteArray sha(QByteArrayView bytes) { return QCryptographicHash::hash(bytes.toByteArray(), QCryptographicHash::Sha256).toHex(); }
template<class T> DbResult<T> failure(const char *code) {
    return DbResult<T>::failure({DbErrorCode::Unavailable, QStringLiteral("测试拒绝"), QString::fromLatin1(code), false});
}
PackageParticipantRegistry registry() {
    PackageParticipantRegistry r; for(const auto &d:productionPackageParticipantDescriptors())if(d.introducedSourceSchemaVersion<=32)r.add(d); return r;
}
PackageRecoveryCatalog emptyCatalog() {
    PackageRecoveryCatalog c; c.sourceSchemaVersion = 31;
    for (const auto &descriptor : productionPackageParticipantDescriptors())
        if(descriptor.introducedSourceSchemaVersion<=31)c.participants.append({descriptor.participantId, 0, 0, sha(QByteArray{})});
    sealPackageRecoveryCatalog(&c); return c;
}
PackageRecoveryTargetSnapshot target(PackageRecoveryCatalog catalog = emptyCatalog()) {
    PackageRecoveryTargetSnapshot snapshot{{"instance-1", "target-deployment", "domain-1"}, Now, std::move(catalog), {}, {}, {}, {}};
    sealPackageRecoveryTargetSnapshot(&snapshot); return snapshot;
}
PackageRecoveryCatalog catalog(const QVector<QPair<QString, QByteArray>> &records) {
    PackageRecoveryCatalogProjector projector(registry()); QString error;
    for (const auto &record : records) if (!projector.appendValidatedRecord(record.first, record.second, &error)) return {};
    PackageRecoveryCatalog c;
    if (!projector.finish(31, true, &c, &error)) return {};
    return c;
}
QByteArray projectRecord(QString id = "project-1", QString name = "Source project") {
    return ProjectPackageCodec::encode({id, name, ProjectStatus::PendingActivation, {}, 1, Now, Now});
}
QByteArray accountRecord(QString id, QString login) {
    IdentityPackageRecord account;
    account.user = {id, login, identity::normalizeUsername(login), "Private display label", true, false, 1, 1, Now, Now};
    account.password = identity::StoredPasswordHash{identity::PasswordHasher::algorithmId(), identity::PasswordHasher::formatVersion(),
        600000, QByteArray(16, 's'), QByteArray(32, 'h'), "identity.pepper.v1"};
    return IdentityPackageCodec::encode(account, IdentityPackageExportMode::EncryptedSensitive);
}
QByteArray roleRecord() {
    AuthorizationPackageRecord record;
    record.roles.append({QStringLiteral("source-role"), QStringLiteral("Source role"),
        {QStringLiteral("project.read")}, true, 1, Now, Now, {}});
    return AuthorizationPackageCodec::encodeLegacyV2(record);
}
class Jobs final : public IPackageJobRepository {
public:
    PackageJob job;
    int transitions = 0;
    DbResult<PackageJob> createUploaded(const PackageJobCreate &) override { return failure<PackageJob>("UNUSED"); }
    DbResult<std::optional<PackageJob>> find(QStringView id, QStringView actor) override {
        if (job.jobId == id && job.actorId == actor) return DbResult<std::optional<PackageJob>>::success(job);
        return DbResult<std::optional<PackageJob>>::success(std::nullopt);
    }
    DbResult<PackageJob> transition(const PackageJobTransition &) override { ++transitions; return failure<PackageJob>("UNUSED"); }
    DbResult<quint64> reconcileInterrupted() override { return failure<quint64>("UNUSED"); }
    DbResult<QVector<PackageJobArtifactReference>> retainedArtifacts(quint32) override { return failure<QVector<PackageJobArtifactReference>>("UNUSED"); }
};
class Authorization final : public IInstancePackageAuthorizationProvider {
public:
    QDateTime now = Now;
    bool allowed = true;
    QString grantId = "grant-1";
    int calls = 0;
    DbResult<CurrentInstancePackageAuthorization> readCurrent(QStringView instance, const PackageOperationActor &actor) override {
        ++calls;
        CurrentPackageSubject current{actor, PackageSubjectKind::HumanUser, true, true, false, true, now.addSecs(600)};
        InstanceGrant grant{grantId, instance.toString(), actor.subjectId,
            PackageOperationAuthorization::requiredPermissions(InstancePackageOperation::BackupRestore), actor.authzVersion,
            now.addSecs(-60), now.addSecs(600), allowed};
        return DbResult<CurrentInstancePackageAuthorization>::success({instance.toString(), current, {grant}});
    }
};
class Targets final : public IPackageRecoveryTargetRepository {
public:
    PackageRecoveryTargetSnapshot snapshot = target();
    std::function<void()> onCapture;
    DbResult<PackageRecoveryTargetSnapshot> capture(const PackageCaptureControl &control, const PackageRecoveryCatalogLimits &) override {
        if (onCapture) onCapture();
        QString error;
        if (!control.check(&error)) return failure<PackageRecoveryTargetSnapshot>("TARGET_REVOKED");
        return DbResult<PackageRecoveryTargetSnapshot>::success(snapshot);
    }
};
class Dependencies final : public IPackageRecoveryDependencyProvider {
public:
    QString revision = "dependency-v1";
    PackageRecoverySecretStatus status = PackageRecoverySecretStatus::VerifiedCompatible;
    bool trusted = true;
    bool identityReview = true;
    DbResult<PackageRecoveryDependencyEvidence> readCurrent(const PackageRecoveryDependencyRequest &request) override {
        PackageRecoveryDependencyEvidence e;
        e.providerRevision = revision; e.sourceTrusted = trusted;
        e.maintenanceWindowVerified = e.trustRebindingVerified = true;
        e.identityReviewVerified = identityReview;
        for (const auto &ref : request.secretRefs) e.secrets.append({ref, status,
            status == PackageRecoverySecretStatus::VerifiedCompatible ? QStringLiteral("opaque-pepper-version-1") : QString{}});
        if (!sealPackageRecoveryDependencyEvidence(&e, request)) return failure<PackageRecoveryDependencyEvidence>("DEPENDENCIES_INVALID");
        return DbResult<PackageRecoveryDependencyEvidence>::success(e);
    }
};
struct Fixture {
    QTemporaryDir directory;
    std::unique_ptr<PackageImportStaging> staging;
    Jobs jobs;
    Authorization provider;
    Targets targets;
    Dependencies dependencies;
    PackageOperationAuthorization authorization;
    std::unique_ptr<PackageRecoveryPlanningService> service;
    bool valid = false;
    Fixture(bool includeAccount = false, bool includeRole = false) : authorization(provider, [this] { return provider.now; }) {
        QString error;
        const auto participants = registry();
        const auto path = directory.filePath("source.capture");
        auto writer = EncryptedPackageCaptureWriter::open(path, Key, participants, {}, &error);
        if (!writer) return;
        const auto payload = projectRecord();
        if (!writer->append(u"project.metadata", payload, &error)) return;
        const auto account = includeAccount ? accountRecord("source-user", "SharedLogin") : QByteArray{};
        if (includeAccount && !writer->append(u"identity.accounts", account, &error)) return;
        const auto role = includeRole ? roleRecord() : QByteArray{};
        if (includeRole && !writer->append(u"identity.authorization", role, &error)) return;
        PackageManifest manifest;
        manifest.formatVersion = 2; manifest.scope = PackageScope::Instance; manifest.packageType = PackageCoverage::FullBackup;
        manifest.packageId = "package-1"; manifest.producerVersion = "planner-test";
        manifest.sourceDeploymentId = "source-deployment"; manifest.sourceIdentityDomainId = "domain-1";
        manifest.exportBoundaryUtc = Now; manifest.sourceSchemaVersion = 32;
        manifest.security = {true, "AES-256-GCM", "test:ephemeral-key"};
        manifest.projects = {{"project-1", {}, 1, {}, sha(payload + '\n')}};
        const auto identity = sha((includeAccount ? account + '\n' : QByteArray{})
            + (includeRole ? role + '\n' : QByteArray{}));
        manifest.identitySnapshot = {includeAccount ? quint64(1) : quint64(0),
            includeRole ? quint64(1) : quint64(0), 0, identity, identity};
        if (includeAccount) manifest.externalSecretRefs = {"identity.pepper.v1"};
        manifest.entries = writer->entries();
        for (const auto &descriptor : participants.descriptors()) manifest.modules.append({descriptor.participantId, productionPackageParticipantSchemaVersion(descriptor,manifest.sourceSchemaVersion), true});
        for (const auto &entry : manifest.entries) manifest.watermarks.append({entry.participantId, {}, {}, {}, 0, entry.recordCount, entry.sha256});
        if (!writer->finish(manifest, &error)) return; writer.reset();
        staging = PackageImportStaging::open(directory.filePath("private"), participants, {}, &error);
        if (!staging) return;
        PackageCaptureControl control; control.authorize = [](QString *) { return true; };
        QFile file(path); if (!file.open(QIODevice::ReadOnly)) return;
        OwnedPackageArtifactRef artifact;
        if (!staging->upload(Actor.subjectId, file, control, &artifact, &error)) return;
        PackageImportPreflightReport preflight;
        if (!staging->preflight(artifact, Key, control, &preflight, &error)) return;
        jobs.job = {"job-1", "operation-1", Actor.subjectId, artifact.artifactId, artifact.encryptedSha256,
            preflight.sourceIdentityDomainId, preflight.manifestSha256, preflight.validationReportSha256,
            preflight.stagingReportSha256, {}, PackageJobState::Staged, 3, Now, Now};
        if (!validatePackageJob(jobs.job)) return;
        service = std::make_unique<PackageRecoveryPlanningService>("instance-1", *staging, jobs, targets,
            dependencies, authorization, PackageRecoveryCatalogLimits{}, [this] { return provider.now; });
        valid = true;
    }
};
const PackageRecoveryDecision *find(const PackageRecoveryPlan &plan, QStringView kind, QStringView id) {
    for (const auto &d : plan.decisions) if (d.key.kind == kind && d.key.localId == id) return &d;
    return nullptr;
}
void reseal(PackageRecoveryPlan *plan) {
    plan->planSha256 = sha(encodePackageRecoveryPlan(*plan, false));
}
}
class TestPackageRecoveryPlan final : public QObject {
    Q_OBJECT
private slots:
    void newTargetPlansWithoutChangingJobOrExecuting();
    void sameIdEqualAndDifferentContentAreDistinct();
    void normalizedLoginConflictAndCrossDomainRequireReview();
    void missingSecretAndUntrustedSourceRemainBlocked();
    void configurationAndDependencyChangesInvalidateGate();
    void appendOnlyInventoryChangeIsReportedSeparately();
    void withdrawalCancellationExpiryAndInterruptionInvalidate();
    void forgedActionsAndEligibilityNeverBecomeAuthority();
    void finalGrantReplacementCannotReturnAnOldBinding();
    void pureBuilderPreservesAliasedDependenciesAndTime();
    void rolesWithoutAccountsStillRequireIdentityReview();
    void inputOutputAliasingAndOversizedIdClearOutput();
};
void TestPackageRecoveryPlan::newTargetPlansWithoutChangingJobOrExecuting() {
    Fixture fixture; QVERIFY(fixture.valid); PackageRecoveryPlan plan; QString error;
    QVERIFY2(fixture.service->createPlan(fixture.jobs.job.jobId, Actor, Key, nullptr, &plan, &error), qPrintable(error));
    QVERIFY(validatePackageRecoveryPlan(plan)); QVERIFY(!plan.executionEligible); QVERIFY(!plan.activationEligible);
    QCOMPARE(plan.actor.sessionId, Actor.sessionId); QCOMPARE(plan.jobRowVersion, quint64(3));
    const auto *project = find(plan, u"project", u"project-1"); QVERIFY(project);
    QCOMPARE(project->classification, PackageRecoveryDecisionClass::NewEntity);
    QCOMPARE(project->action, PackageRecoveryDecisionAction::StagePendingActivation);
    QVERIFY(plan.blockers.contains("RECOVERY_SQL_COMMIT_UNIMPLEMENTED"));
    PackageRecoveryCommitCheck check;
    QVERIFY2(fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error), qPrintable(error));
    QVERIFY(check.evidenceCurrent); QVERIFY(check.inventoryUnchanged); QVERIFY(!check.executionEligible);
    QCOMPARE(fixture.jobs.transitions, 0); QCOMPARE(fixture.jobs.job.state, PackageJobState::Staged);
    QCOMPARE(fixture.targets.snapshot.catalog.projects.size(), 0);
    QVERIFY(fixture.provider.calls > 10);
    const auto bytes = encodePackageRecoveryPlan(plan);
    QVERIFY(!bytes.contains("Private display label")); QVERIFY(!bytes.contains("derivedKey")); QVERIFY(!bytes.contains("source.capture"));
    const auto reportPath = qEnvironmentVariable("POWERCOMMSCADA_TEST_RECOVERY_REPORT");
    if (!reportPath.isEmpty()) { QFile file(reportPath); QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)); QCOMPARE(file.write(bytes), qint64(bytes.size())); }
}
void TestPackageRecoveryPlan::sameIdEqualAndDifferentContentAreDistinct() {
    Fixture fixture; QVERIFY(fixture.valid);
    fixture.targets.snapshot = target(catalog({{"project.metadata", projectRecord()}}));
    PackageRecoveryPlan plan; QString error;
    QVERIFY2(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error), qPrintable(error));
    const auto *equal = find(plan, u"project", u"project-1"); QVERIFY(equal);
    QCOMPARE(equal->classification, PackageRecoveryDecisionClass::IdenticalEntity); QCOMPARE(equal->action, PackageRecoveryDecisionAction::KeepExisting);
    fixture.targets.snapshot = target(catalog({{"project.metadata", projectRecord("project-1", "Changed target")}}));
    QVERIFY(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error));
    const auto *conflict = find(plan, u"project", u"project-1"); QVERIFY(conflict);
    QCOMPARE(conflict->classification, PackageRecoveryDecisionClass::ContentConflict); QCOMPARE(conflict->action, PackageRecoveryDecisionAction::Block);
    QVERIFY(plan.blockers.contains("ENTITY_CONTENT_CONFLICT"));
}
void TestPackageRecoveryPlan::normalizedLoginConflictAndCrossDomainRequireReview() {
    Fixture fixture(true); QVERIFY(fixture.valid);
    fixture.targets.snapshot = target(catalog({{"identity.accounts", accountRecord("other-user", "sharedlogin")}}));
    PackageRecoveryPlan plan; QString error;
    QVERIFY2(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error), qPrintable(error));
    const auto *user = find(plan, u"human_user", u"source-user"); QVERIFY(user);
    QCOMPARE(user->classification, PackageRecoveryDecisionClass::LoginNameConflict); QCOMPARE(user->action, PackageRecoveryDecisionAction::Block);
    QVERIFY(plan.blockers.contains("NORMALIZED_LOGIN_NAME_CONFLICT"));
    fixture.targets.snapshot.binding.identityDomainId = "other-domain"; QVERIFY(sealPackageRecoveryTargetSnapshot(&fixture.targets.snapshot));
    QVERIFY(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error));
    QVERIFY(plan.blockers.contains("IDENTITY_DOMAIN_MAPPING_REQUIRED")); QVERIFY(!plan.executionEligible);
}
void TestPackageRecoveryPlan::missingSecretAndUntrustedSourceRemainBlocked() {
    Fixture fixture(true); QVERIFY(fixture.valid);
    fixture.dependencies.status = PackageRecoverySecretStatus::Missing; fixture.dependencies.trusted = false;
    PackageRecoveryPlan plan; QString error;
    QVERIFY2(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error), qPrintable(error));
    QVERIFY(plan.blockers.contains("SECRET_DEPENDENCY_MISSING")); QVERIFY(plan.blockers.contains("SOURCE_ORIGIN_TRUST_UNVERIFIED"));
    QVERIFY(!plan.executionEligible);
    UnresolvedPackageRecoveryDependencies unresolved;
    PackageRecoveryPlanningService service("instance-1", *fixture.staging, fixture.jobs, fixture.targets,
        unresolved, fixture.authorization, {}, [&] { return fixture.provider.now; });
    QVERIFY(service.createPlan(u"job-1", Actor, Key, nullptr, &plan, &error));
    QVERIFY(plan.blockers.contains("SECRET_DEPENDENCY_UNVERIFIED")); QVERIFY(plan.blockers.contains("MAINTENANCE_WRITE_BARRIER_UNVERIFIED"));
}
void TestPackageRecoveryPlan::configurationAndDependencyChangesInvalidateGate() {
    Fixture fixture; QVERIFY(fixture.valid); PackageRecoveryPlan plan; QString error;
    QVERIFY(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error));
    fixture.targets.snapshot = target(catalog({{"project.metadata", projectRecord("target-only")}}));
    PackageRecoveryCommitCheck check; QVERIFY(!fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error));
    QCOMPARE(error, QString("RECOVERY_PLAN_TARGET_CHANGED")); QVERIFY(!check.evidenceCurrent);
    fixture.targets.snapshot = target(); fixture.dependencies.revision = "dependency-v2";
    QVERIFY(!fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error)); QCOMPARE(error, QString("RECOVERY_PLAN_DEPENDENCIES_CHANGED"));
}
void TestPackageRecoveryPlan::appendOnlyInventoryChangeIsReportedSeparately() {
    Fixture fixture; QVERIFY(fixture.valid); PackageRecoveryPlan plan; QString error;
    QVERIFY(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error));
    for (auto &p : fixture.targets.snapshot.catalog.participants) if (p.participantId == "identity.administrationAudit") {
        p.recordCount = 1; p.bytes = 100; p.contentSha256 = sha(QByteArray("new audit"));
    }
    QVERIFY(sealPackageRecoveryCatalog(&fixture.targets.snapshot.catalog)); QVERIFY(sealPackageRecoveryTargetSnapshot(&fixture.targets.snapshot));
    PackageRecoveryCommitCheck check;
    QVERIFY2(fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error), qPrintable(error));
    QVERIFY(check.evidenceCurrent); QVERIFY(!check.inventoryUnchanged); QVERIFY(!check.executionEligible);
    QCOMPARE(check.currentInventorySha256, fixture.targets.snapshot.inventorySha256);
}
void TestPackageRecoveryPlan::withdrawalCancellationExpiryAndInterruptionInvalidate() {
    Fixture fixture; QVERIFY(fixture.valid); PackageRecoveryPlan plan; QString error;
    QVERIFY(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error)); PackageRecoveryCommitCheck check;
    fixture.provider.allowed = false; QVERIFY(!fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error));
    fixture.provider.allowed = true; PackageCancellationToken cancellation; cancellation.cancel();
    QVERIFY(!fixture.service->checkBeforeCommit(plan, Actor, Key, &cancellation, &check, &error));
    fixture.provider.now = plan.expiresAtUtc;
    QVERIFY(!fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error)); QCOMPARE(error, QString("RECOVERY_PLAN_EXPIRED"));
    fixture.provider.now = Now; fixture.jobs.job.state = PackageJobState::Interrupted; ++fixture.jobs.job.rowVersion;
    QVERIFY(!fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error)); QCOMPARE(error, QString("RECOVERY_JOB_NOT_STAGED"));
    fixture.jobs.job.state = PackageJobState::Staged;
    fixture.targets.onCapture = [&] { ++fixture.jobs.job.rowVersion; };
    QVERIFY(!fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error)); QCOMPARE(error, QString("RECOVERY_JOB_CHANGED"));
}
void TestPackageRecoveryPlan::forgedActionsAndEligibilityNeverBecomeAuthority() {
    Fixture fixture; QVERIFY(fixture.valid); PackageRecoveryPlan plan; QString error;
    QVERIFY(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error));
    auto forged = plan; forged.executionEligible = true; reseal(&forged); PackageRecoveryCommitCheck check;
    QVERIFY(!fixture.service->checkBeforeCommit(forged, Actor, Key, nullptr, &check, &error));
    forged = plan; forged.decisions[0].reasonCode = "CLIENT_CONFIRMED"; reseal(&forged);
    QVERIFY(validatePackageRecoveryPlan(forged));
    QVERIFY(!fixture.service->checkBeforeCommit(forged, Actor, Key, nullptr, &check, &error)); QCOMPARE(error, QString("RECOVERY_PLAN_DECISIONS_CHANGED"));
    fixture.provider.grantId = "grant-2";
    QVERIFY(!fixture.service->checkBeforeCommit(plan, Actor, Key, nullptr, &check, &error)); QCOMPARE(error, QString("RECOVERY_PLAN_AUTHORIZATION_CHANGED"));
    QCOMPARE(fixture.jobs.transitions, 0);
}
void TestPackageRecoveryPlan::inputOutputAliasingAndOversizedIdClearOutput() {
    Fixture fixture; QVERIFY(fixture.valid); PackageRecoveryPlan plan; QString error;
    plan.jobId = "job-1"; plan.jobId.detach();
    QVERIFY2(fixture.service->createPlan(plan.jobId, Actor, Key, nullptr, &plan, &error), qPrintable(error));
    QCOMPARE(plan.jobId, QString("job-1"));
    plan.source.validationReportSha256 = Key;
    plan.source.validationReportSha256.detach();
    const QByteArrayView aliasedKey(plan.source.validationReportSha256);
    QVERIFY2(fixture.service->createPlan(u"job-1", Actor, aliasedKey, nullptr, &plan, &error), qPrintable(error));
    QVERIFY(validatePackageRecoveryPlan(plan));
    PackageRecoveryCommitCheck check; check.currentInventorySha256 = Key; check.currentInventorySha256.detach();
    const QByteArrayView checkKey(check.currentInventorySha256);
    QVERIFY2(fixture.service->checkBeforeCommit(plan, Actor, checkKey, nullptr, &check, &error), qPrintable(error));
    QVERIFY(check.evidenceCurrent);
    plan.jobId = QString(65, u'x'); plan.jobId.detach();
    QVERIFY(!fixture.service->createPlan(plan.jobId, Actor, Key, nullptr, &plan, &error));
    QVERIFY(plan.jobId.isEmpty()); QVERIFY(plan.planSha256.isEmpty());
}
void TestPackageRecoveryPlan::finalGrantReplacementCannotReturnAnOldBinding() {
    Fixture fixture; QVERIFY(fixture.valid); int calls = 0;
    PackageRecoveryPlanningService service("instance-1", *fixture.staging, fixture.jobs, fixture.targets,
        fixture.dependencies, fixture.authorization, {}, [&] {
            if (++calls == 1) fixture.provider.grantId = "replacement-grant";
            return fixture.provider.now;
        });
    PackageRecoveryPlan plan; QString error;
    QVERIFY(!service.createPlan(u"job-1", Actor, Key, nullptr, &plan, &error));
    QCOMPARE(error, QString("RECOVERY_PLANNING_AUTHORIZATION_CHANGED"));
    QVERIFY(plan.planId.isEmpty()); QCOMPARE(fixture.jobs.transitions, 0);
}
void TestPackageRecoveryPlan::pureBuilderPreservesAliasedDependenciesAndTime() {
    Fixture fixture(true); QVERIFY(fixture.valid);
    fixture.dependencies.status = PackageRecoverySecretStatus::Missing;
    PackageRecoveryPlan plan; QString error;
    QVERIFY2(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error), qPrintable(error));
    const auto detached = plan;
    PackageCaptureControl control; control.authorize = [](QString *) { return true; };
    PackageRecoverySourceAnalysis source;
    QVERIFY2(fixture.staging->analyseRecoverySource({fixture.jobs.job.artifactId, Actor.subjectId,
        fixture.jobs.job.artifactSha256}, Key, control, {}, &source, &error), qPrintable(error));
    const auto receipt = fixture.authorization.authorize({QStringLiteral("instance-1"), Actor,
        InstancePackageOperation::BackupRestore, PackageAuthorizationStage::Validate, Actor.subjectId});
    QVERIFY(receipt);
    QVERIFY2(buildPackageRecoveryPlan(fixture.jobs.job, plan.source, source.catalog,
        fixture.targets.snapshot, plan.dependencies, plan.actor, receipt.value(), plan.createdAtUtc,
        &plan, &error), qPrintable(error));
    QCOMPARE(plan.blockers, detached.blockers);
    QVERIFY(plan.blockers.contains("SECRET_DEPENDENCY_MISSING"));
    QVERIFY(!plan.blockers.contains("SOURCE_ORIGIN_TRUST_UNVERIFIED"));
    QCOMPARE(plan.createdAtUtc, detached.createdAtUtc);
    QCOMPARE(plan.dependencies.evidenceSha256, detached.dependencies.evidenceSha256);
    QVERIFY(validatePackageRecoveryPlan(plan));
}
void TestPackageRecoveryPlan::rolesWithoutAccountsStillRequireIdentityReview() {
    Fixture fixture(false, true); QVERIFY(fixture.valid);
    fixture.dependencies.identityReview = false;
    PackageRecoveryPlan plan; QString error;
    QVERIFY2(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error), qPrintable(error));
    const auto *role = find(plan, u"role", u"source-role"); QVERIFY(role);
    QCOMPARE(role->action, PackageRecoveryDecisionAction::ReviewIdentity);
    QVERIFY(plan.blockers.contains("IDENTITY_INDEPENDENT_REVIEW_REQUIRED"));
    QVERIFY(plan.dependencies.secrets.isEmpty());
    fixture.targets.snapshot.binding.identityDomainId = "other-domain";
    QVERIFY(sealPackageRecoveryTargetSnapshot(&fixture.targets.snapshot));
    QVERIFY2(fixture.service->createPlan(u"job-1", Actor, Key, nullptr, &plan, &error), qPrintable(error));
    QVERIFY(plan.blockers.contains("IDENTITY_DOMAIN_MAPPING_REQUIRED"));
    QVERIFY(!plan.executionEligible); QCOMPARE(fixture.jobs.transitions, 0);
}
QTEST_GUILESS_MAIN(TestPackageRecoveryPlan)
#include "test_package_recovery_plan.moc"
