#include "powercommscada/persistence/mysql/MySqlPackageJobRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/PackageJobPackageCodec.h"
#include "powercommscada/project/EncryptedPackageCapture.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageImportPreparationService.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTest>
#include <limits>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
using namespace project;
namespace {
const auto Hash = QCryptographicHash::hash(QByteArray("encrypted-job-artifact"), QCryptographicHash::Sha256).toHex();
PackageJobCreate creation(QString id, QString operation = {}, QString actor = "Actor-1") {
    if (operation.isEmpty()) operation = id;
    return {id, operation, actor, {QStringLiteral("artifact-") + id, actor, Hash}, {}};
}
PackageJobTransition request(const PackageJob &job, PackageJobState next) {
    PackageJobTransition r;
    r.jobId = job.jobId; r.actorId = job.actorId; r.expectedRowVersion = job.rowVersion;
    r.expectedState = job.state; r.nextState = next; return r;
}
void evidence(PackageJobTransition *r) {
    r->sourceIdentityDomainId = "source-domain";
    r->manifestSha256 = r->validationReportSha256 = r->stagingReportSha256 = Hash;
}
}
class MySqlPackageJobTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void idempotencyAndOwnershipAreCaseSensitive();
    void casEvidenceAndTerminalMarkersPersist();
    void restartInterruptsEveryRunningPhaseAndNeverResumes();
    void overflowingRecoveryRollsBackAllChanges();
    void auditFailureRollsBackCreationTransitionsAndRecovery();
    void productionPreparationUsesRealSessionsAuditsAndRestartCleanup();
    void cleanupTestCase();
private:
    MySqlProbeConfig m_config;
    std::unique_ptr<MySqlPackageJobRepository> m_repository;
    QSqlDatabase m_writer;
    bool m_available = false;
};
void MySqlPackageJobTest::initTestCase() {
    m_config.databaseName = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!m_config.databaseName.startsWith("powercommscada_package_snapshot_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A new disposable package real MySQL database is required");
    m_config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT")); m_config.username = "root";
    const auto catalog = loadMySqlMigrations(); QVERIFY(catalog); QCOMPARE(catalog.value().last().logicalVersion, quint64(37));
    MySqlMigrationOptions options; options.connection = m_config; options.actor = "package-job-test"; options.backupConfirmed = true;
    auto migration = MySqlMigrationRunner::apply(options, {}, catalog.value());
    QVERIFY2(migration, migration ? "" : qPrintable(migration.error().diagnosticCode));
    QVERIFY(MySqlMigrationRunner::apply(options, {}, catalog.value()));
    auto repository = MySqlPackageJobRepository::connect(m_config, {}); QVERIFY(repository); m_repository = repository.takeValue();
    m_writer = QSqlDatabase::addDatabase("QMYSQL", "package-job-independent-writer");
    m_writer.setHostName(m_config.host); m_writer.setPort(m_config.port); m_writer.setDatabaseName(m_config.databaseName);
    QVERIFY(m_writer.open("root", {})); m_available = true;
}
void MySqlPackageJobTest::idempotencyAndOwnershipAreCaseSensitive() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto input = creation("job-idempotent", "Case-Operation");
    auto saved = m_repository->createUploaded(input); QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
    QCOMPARE(saved.value().rowVersion, quint64(1));
    auto replay = input; replay.jobId = "unused-new-job-id";
    auto repeated = m_repository->createUploaded(replay); QVERIFY(repeated); QCOMPARE(repeated.value().jobId, saved.value().jobId);
    replay.artifact.encryptedSha256 = QByteArray(64, 'a');
    auto conflict = m_repository->createUploaded(replay); QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    replay = input; replay.actorId = replay.artifact.ownerActorId = "actor-1";
    conflict = m_repository->createUploaded(replay); QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    auto distinct = creation("job-case-distinct", "case-operation", "actor-1");
    QVERIFY(m_repository->createUploaded(distinct));
    auto reused = creation("job-artifact-reused", "other-operation"); reused.artifact = input.artifact;
    conflict = m_repository->createUploaded(reused); QVERIFY(!conflict);
    QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    QCOMPARE(conflict.error().diagnosticCode, QString("PACKAGE_ARTIFACT_ALREADY_ASSOCIATED"));
    const auto denied = m_repository->find(input.jobId, u"actor-1"); QVERIFY(denied); QVERIFY(!denied.value());
    QVERIFY(m_repository->find(input.jobId, u"Actor-1").value());
    input.jobId = "job-invalid-artifact"; input.operationId = input.jobId; input.artifact.artifactId = "/tmp/client-path";
    conflict = m_repository->createUploaded(input); QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::InvalidData);
    auto lowerArtifact = creation("job-lower-artifact", "artifact-operation"); lowerArtifact.artifact.artifactId = "Artifact-Case";
    QVERIFY(m_repository->createUploaded(lowerArtifact)); lowerArtifact.artifact.artifactId = "artifact-case";
    QVERIFY(!m_repository->createUploaded(lowerArtifact));
}
void MySqlPackageJobTest::casEvidenceAndTerminalMarkersPersist() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto saved = m_repository->createUploaded(creation("job-cas")); QVERIFY(saved); auto job = saved.value();
    auto r = request(job, PackageJobState::Validating); r.actorId = "actor-1";
    auto denied = m_repository->transition(r); QVERIFY(!denied); QCOMPARE(denied.error().code, DbErrorCode::NotFound);
    r = request(job, PackageJobState::Validating); r.expectedRowVersion = 2;
    QVERIFY(!m_repository->transition(r));
    r = request(job, PackageJobState::Validating); saved = m_repository->transition(r); QVERIFY(saved); job = saved.value();
    r = request(job, PackageJobState::Staged); QVERIFY(!m_repository->transition(r));
    evidence(&r); saved = m_repository->transition(r); QVERIFY(saved); job = saved.value();
    QCOMPARE(job.rowVersion, quint64(3)); QCOMPARE(job.state, PackageJobState::Staged);
    auto replay = creation("job-cas"); saved = m_repository->createUploaded(replay);
    QVERIFY(saved); QCOMPARE(saved.value().rowVersion, job.rowVersion); QCOMPARE(saved.value().state, PackageJobState::Staged);
    r = request(job, PackageJobState::Committing); r.sourceIdentityDomainId = "other-domain";
    QVERIFY(!m_repository->transition(r));
    r = request(job, PackageJobState::Committing); r.manifestSha256 = QByteArray(64, 'a'); QVERIFY(!m_repository->transition(r));
    r = request(job, PackageJobState::Committing); saved = m_repository->transition(r); QVERIFY(saved); job = saved.value();
    r = request(job, PackageJobState::PendingActivation); saved = m_repository->transition(r); QVERIFY(saved);
    // This is a metadata state-machine test; no domain import was attempted.
    const auto archive = PackageJobPackageCodec::encode(saved.value()); QVERIFY(!archive.isEmpty());
    QVERIFY(!archive.contains("artifactId")); QVERIFY(!archive.contains("executionAuthorized"));
    std::optional<PackageJobArchive> historical;
    QVERIFY(PackageJobPackageCodec::decode(archive, ProjectPackageImportMode::BackupRestore, &historical));
    QVERIFY(historical); QCOMPARE(historical->originalState, PackageJobState::PendingActivation);
    r = request(saved.value(), PackageJobState::Validating); QVERIFY(!m_repository->transition(r));
}
void MySqlPackageJobTest::restartInterruptsEveryRunningPhaseAndNeverResumes() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    for (const auto &pair : {std::pair{"job-recover-validating", PackageJobState::Validating},
            std::pair{"job-recover-staged", PackageJobState::Staged}, std::pair{"job-recover-committing", PackageJobState::Committing}}) {
        auto saved = m_repository->createUploaded(creation(pair.first)); QVERIFY(saved); auto job = saved.value();
        saved = m_repository->transition(request(job, PackageJobState::Validating)); QVERIFY(saved); job = saved.value();
        if (pair.second != PackageJobState::Validating) {
            auto r = request(job, PackageJobState::Staged); evidence(&r); saved = m_repository->transition(r); QVERIFY(saved); job = saved.value();
        }
        if (pair.second == PackageJobState::Committing) QVERIFY(m_repository->transition(request(job, PackageJobState::Committing)));
    }
    m_repository.reset(); auto reconnect = MySqlPackageJobRepository::connect(m_config, {}); QVERIFY(reconnect); m_repository = reconnect.takeValue();
    auto count = m_repository->reconcileInterrupted(); QVERIFY(count); QCOMPARE(count.value(), quint64(3));
    count = m_repository->reconcileInterrupted(); QVERIFY(count); QCOMPARE(count.value(), quint64(0));
    for (const auto &id : {"job-recover-validating", "job-recover-staged", "job-recover-committing"}) {
        const auto found = m_repository->find(QString::fromLatin1(id), u"Actor-1"); QVERIFY(found && found.value());
        QCOMPARE(found.value()->state, PackageJobState::Interrupted); QCOMPARE(found.value()->rejectionCode, QString("WORKER_RESTARTED"));
        QVERIFY(!m_repository->transition(request(*found.value(), PackageJobState::Validating)));
    }
    const auto uploaded = m_repository->find(u"job-idempotent", u"Actor-1"); QVERIFY(uploaded && uploaded.value()); QCOMPARE(uploaded.value()->state, PackageJobState::Uploaded);
    const auto pending = m_repository->find(u"job-cas", u"Actor-1"); QVERIFY(pending && pending.value()); QCOMPARE(pending.value()->state, PackageJobState::PendingActivation);
    const auto tooMany = m_repository->retainedArtifacts(1); QVERIFY(!tooMany);
    QCOMPARE(tooMany.error().code, DbErrorCode::CapacityExceeded);
    const auto retained = m_repository->retainedArtifacts(64); QVERIFY(retained);
    for (const auto &reference : retained.value())
        QVERIFY(reference.state == PackageJobState::Uploaded || reference.state == PackageJobState::PendingActivation);
}
void MySqlPackageJobTest::overflowingRecoveryRollsBackAllChanges() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    for (const auto &id : {"job-overflow-a", "job-overflow-z"}) {
        auto job = m_repository->createUploaded(creation(id)); QVERIFY(job);
        QVERIFY(m_repository->transition(request(job.value(), PackageJobState::Validating)));
    }
    QSqlQuery q(m_writer);
    QVERIFY(q.exec("UPDATE package_jobs SET row_version=18446744073709551615 WHERE job_id='job-overflow-z'"));
    const auto failed = m_repository->reconcileInterrupted(); QVERIFY(!failed);
    const auto untouched = m_repository->find(u"job-overflow-a", u"Actor-1"); QVERIFY(untouched && untouched.value());
    QCOMPARE(untouched.value()->state, PackageJobState::Validating); QCOMPARE(untouched.value()->rowVersion, quint64(2));
    QVERIFY(q.exec("UPDATE package_jobs SET row_version=2 WHERE job_id='job-overflow-z'"));
    const auto recovered = m_repository->reconcileInterrupted(); QVERIFY(recovered); QCOMPARE(recovered.value(), quint64(2));
}
void MySqlPackageJobTest::auditFailureRollsBackCreationTransitionsAndRecovery() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto cas = m_repository->createUploaded(creation("job-audit-cas")); QVERIFY(cas);
    auto recovery = m_repository->createUploaded(creation("job-audit-recovery")); QVERIFY(recovery);
    recovery = m_repository->transition(request(recovery.value(), PackageJobState::Validating)); QVERIFY(recovery);
    QSqlQuery q(m_writer);
    QVERIFY(q.exec("CREATE TRIGGER package_job_reject_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated audit failure'"));
    const auto created = m_repository->createUploaded(creation("job-audit-rejected"));
    const auto changed = m_repository->transition(request(cas.value(), PackageJobState::Validating));
    const auto interrupted = m_repository->reconcileInterrupted();
    const bool triggerDropped = q.exec("DROP TRIGGER package_job_reject_audit");
    QVERIFY(triggerDropped); QVERIFY(!created); QVERIFY(!changed); QVERIFY(!interrupted);
    const auto absent = m_repository->find(u"job-audit-rejected", u"Actor-1"); QVERIFY(absent); QVERIFY(!absent.value());
    const auto unchanged = m_repository->find(cas.value().jobId, u"Actor-1"); QVERIFY(unchanged && unchanged.value());
    QCOMPARE(unchanged.value()->state, PackageJobState::Uploaded); QCOMPARE(unchanged.value()->rowVersion, quint64(1));
    const auto stillRunning = m_repository->find(recovery.value().jobId, u"Actor-1"); QVERIFY(stillRunning && stillRunning.value());
    QCOMPARE(stillRunning.value()->state, PackageJobState::Validating); QCOMPARE(stillRunning.value()->rowVersion, recovery.value().rowVersion);
    QVERIFY(m_repository->reconcileInterrupted());
    QVERIFY(q.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE subject_type='package_job' AND module_id='project' AND task_id<>'' AND payload_sha256<>''"));
    QVERIFY(q.next()); QVERIFY(q.value(0).toULongLong() > 0);
    QVERIFY(q.exec("SELECT detail_json FROM iam_administration_audit WHERE subject_type='package_job'"));
    while (q.next()) { const auto bytes = q.value(0).toByteArray(); QVERIFY(!bytes.contains("artifactId")); QVERIFY(!bytes.contains("key")); QVERIFY(!bytes.contains("/tmp")); }
}
void MySqlPackageJobTest::productionPreparationUsesRealSessionsAuditsAndRestartCleanup() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
#ifndef Q_OS_UNIX
    QSKIP("Private staging currently requires the verified POSIX file adapter");
#else
    QTemporaryDir privateRoot; QVERIFY(privateRoot.isValid());
    const auto sourcePath = privateRoot.filePath("source.pcspkg");
    PackageParticipantRegistry registry; QVERIFY(registerProductionPackageParticipants(&registry));
    const QByteArray key(32, '\x41'); QString error;
    auto writer = EncryptedPackageCaptureWriter::open(sourcePath, key, registry, {}, &error); QVERIFY2(writer, qPrintable(error));
    auto snapshot = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(snapshot);
    const auto captured = snapshot.value()->captureInstance([&](QStringView id, QByteArrayView payload, QString *why) {
        return writer->append(id, payload, why);
    });
    QVERIFY2(captured, captured ? "" : qPrintable(captured.error().diagnosticCode));
    PackageManifest manifest;
    manifest.formatVersion = 2; manifest.scope = PackageScope::Instance; manifest.packageType = PackageCoverage::FullBackup;
    manifest.packageId = captured.value().captureId; manifest.producerVersion = "mysql-preparation-test";
    manifest.sourceDeploymentId = "source-deployment"; manifest.sourceIdentityDomainId = "source-domain";
    manifest.exportBoundaryUtc = captured.value().boundaryUtc; manifest.security = {true, "AES-256-GCM", "test:ephemeral-key"};
    manifest.sourceSchemaVersion = quint32(captured.value().sourceSchemaVersion);
    manifest.projects = captured.value().projects; manifest.identitySnapshot = captured.value().identitySnapshot;
    manifest.watermarks = captured.value().watermarks; manifest.externalSecretRefs = captured.value().externalSecretRefs;
    for (const auto &descriptor : productionPackageParticipantDescriptors())
        manifest.modules.append({descriptor.participantId, productionPackageParticipantSchemaVersion(descriptor,manifest.sourceSchemaVersion), true});
    manifest.entries = writer->entries(); QVERIFY2(writer->finish(manifest, &error), qPrintable(error)); writer.reset();
    // A separate newly migrated target database demonstrates that Staged
    // writes job/audit metadata only, even when the source has active projects.
    QSqlQuery createDatabase(m_writer);
    QVERIFY(createDatabase.exec("CREATE DATABASE powercommscada_package_snapshot_bridge CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"));
    auto target = m_config; target.databaseName = "powercommscada_package_snapshot_bridge";
    const auto catalog = loadMySqlMigrations(); QVERIFY(catalog);
    MySqlMigrationOptions options; options.connection = target; options.actor = "preparation-test"; options.backupConfirmed = true;
    QVERIFY(MySqlMigrationRunner::apply(options, {}, catalog.value()));
    auto identities = MySqlIdentityRepository::connect(target, {}); QVERIFY(identities);
    identity::LoginIdentityRecord account;
    account.user.userId = account.user.username = account.user.normalizedUsername = "bridge-human";
    account.user.displayName = "Bridge test human";
    account.password.algorithm = identity::PasswordHasher::algorithmId(); account.password.formatVersion = identity::PasswordHasher::formatVersion();
    account.password.iterations = 600000; account.password.salt = QByteArray(16, 's'); account.password.derivedKey = QByteArray(32, 'h');
    account.password.pepperRef = "target.fixture.pepper";
    const auto createdAccount = identities.value()->create(account); QVERIFY(createdAccount);
    const auto issued = identity::SessionTokenService{}.issue(createdAccount.value().user, QDateTime::currentDateTimeUtc()); QVERIFY(issued);
    auto sessions = MySqlSessionRepository::connect(target, {}); QVERIFY(sessions); QVERIFY(sessions.value()->create(issued->record));
    PackageOperationActor actor{createdAccount.value().user.userId, issued->record.sessionId, createdAccount.value().user.authzVersion};
    const auto now = QDateTime::currentDateTimeUtc();
    InstanceGrantConfiguration config{1, "bridge-instance", {{"bridge-grant", "bridge-instance", actor.subjectId,
        PackageOperationAuthorization::requiredPermissions(InstancePackageOperation::BackupRestore), actor.authzVersion,
        now.addSecs(-60), now.addSecs(900), true}}};
    const auto grantPath = privateRoot.filePath("instance-grants.json");
    const auto saveGrant = [&] {
        QSaveFile file(grantPath);
        const auto bytes = InstanceGrantConfigurationCodec::encode(config);
        return !bytes.isEmpty() && file.open(QIODevice::WriteOnly)
            && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
            && file.write(bytes) == bytes.size() && file.commit();
    };
    QVERIFY(saveGrant());
    DeploymentInstanceGrantProvider provider(config.instanceId,
        DeploymentInstanceGrantProvider::humanSessionReader(*identities.value(), *sessions.value()),
        DeploymentInstanceGrantProvider::protectedFileReader(grantPath));
    PackageOperationAuthorization authorization(provider);
    const auto cipherRoot = privateRoot.filePath("ciphertext"); QVERIFY(QDir().mkdir(cipherRoot));
    QVERIFY(QFile::setPermissions(cipherRoot, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    auto staging = PackageImportStaging::open(cipherRoot, registry, {}, &error); QVERIFY2(staging, qPrintable(error));
    auto connectedJobs = MySqlPackageJobRepository::connect(target, {}); QVERIFY(connectedJobs);
    auto jobs = connectedJobs.takeValue();
    auto service = std::make_unique<PackageImportPreparationService>(config.instanceId, *staging, *jobs, authorization);
    const auto startup = service->reconcileInterrupted(); QVERIFY(startup); QCOMPARE(startup.value(), quint64(0));
    const auto upload = [&](OwnedPackageArtifactRef *ref) {
        QFile input(sourcePath); return input.open(QIODevice::ReadOnly) && service->upload(actor, input, nullptr, ref, &error);
    };
    OwnedPackageArtifactRef ref; QVERIFY2(upload(&ref), qPrintable(error));
    PackageJob job; QVERIFY2(service->createUploaded(u"bridge-operation", actor, ref, nullptr, &job, &error), qPrintable(error));
    const auto jobId = job.jobId; PackageJob replay;
    QVERIFY(service->createUploaded(u"bridge-operation", actor, ref, nullptr, &replay, &error)); QCOMPARE(replay.jobId, jobId);
    PackageImportPreflightReport report;
    QVERIFY2(service->prepare(jobId, actor, key, nullptr, &job, &report, &error), qPrintable(error));
    QCOMPARE(job.state, PackageJobState::Staged); QCOMPARE(job.rowVersion, quint64(3)); QVERIFY(!report.commitEligible);
    QVERIFY(report.validatedRecords > 0); QCOMPARE(job.manifestSha256, report.manifestSha256);
    QSqlDatabase targetWriter = QSqlDatabase::addDatabase("QMYSQL", "package-preparation-target-writer");
    targetWriter.setHostName(target.host); targetWriter.setPort(target.port); targetWriter.setDatabaseName(target.databaseName);
    QVERIFY(targetWriter.open("root", {}));
    {
        QSqlQuery q(targetWriter); QVERIFY(q.exec("SELECT COUNT(*) FROM projects")); QVERIFY(q.next()); QCOMPARE(q.value(0).toULongLong(), quint64(0));
        q.prepare("SELECT action,request_id,session_id,source_id,authz_version,detail_json FROM iam_administration_audit WHERE task_id=? ORDER BY audit_sequence");
        q.addBindValue(jobId); QVERIFY(q.exec()); int events = 0;
        const QStringList expectedStates{"uploaded", "validating", "staged"};
        while (q.next()) {
            QVERIFY(events < 3);
            QVERIFY(!q.value(1).toString().isEmpty()); QCOMPARE(q.value(2).toString(), actor.sessionId);
            QCOMPARE(q.value(3).toString(), QString("bridge-grant")); QCOMPARE(q.value(4).toULongLong(), actor.authzVersion);
            const auto details = QJsonDocument::fromJson(q.value(5).toByteArray()).object();
            QCOMPARE(q.value(0).toString(), events == 0 ? QString("package.job.created") : QString("package.job.transition"));
            QCOMPARE(details.value("taskState").toString(), expectedStates.at(events));
            if (events == 2) { QCOMPARE(details.value("afterDigest").toString().toLatin1(), report.stagingReportSha256);
                QCOMPARE(details.value("beforeDigest").toString().toLatin1(), report.validationReportSha256);
                QCOMPARE(details.value("changesDigest").toString().toLatin1(), report.manifestSha256); }
            ++events;
        }
        QCOMPARE(events, 3);
    }
    service.reset(); jobs.reset(); staging.reset();
    staging = PackageImportStaging::open(cipherRoot, registry, {}, &error); QVERIFY(staging);
    connectedJobs = MySqlPackageJobRepository::connect(target, {}); QVERIFY(connectedJobs); jobs = connectedJobs.takeValue();
    service = std::make_unique<PackageImportPreparationService>(config.instanceId, *staging, *jobs, authorization);
    const auto recovered = service->reconcileInterrupted(); QVERIFY2(recovered, recovered ? "" : qPrintable(recovered.error().diagnosticCode));
    QCOMPARE(recovered.value(), quint64(1)); QVERIFY(service->query(jobId, actor, &job, &error)); QCOMPARE(job.state, PackageJobState::Interrupted);
    PackageCaptureControl trusted; trusted.authorize = [](QString *) { return true; };
    QVERIFY(!staging->verifyOwnership(ref, trusted, &error));
    config.grants[0].enabled = false; QVERIFY(saveGrant()); QVERIFY(!service->query(jobId, actor, &job, &error));
    config.grants[0].enabled = true; QVERIFY(saveGrant());
    OwnedPackageArtifactRef cancelledRef; QVERIFY(upload(&cancelledRef));
    QVERIFY(service->createUploaded(u"bridge-cancel", actor, cancelledRef, nullptr, &job, &error));
    PackageCancellationToken cancellation; QVERIFY(service->cancel(job.jobId, actor, &cancellation, &job, &error));
    QCOMPARE(job.state, PackageJobState::Cancelled); QVERIFY(cancellation.cancelled()); QVERIFY(!staging->verifyOwnership(cancelledRef, trusted, &error));
    OwnedPackageArtifactRef rejectedRef; QVERIFY(upload(&rejectedRef));
    QVERIFY(service->createUploaded(u"bridge-wrong-key", actor, rejectedRef, nullptr, &job, &error));
    const auto rejectedId = job.jobId; const QByteArray wrongKey(32, '\x42');
    QVERIFY(!service->prepare(rejectedId, actor, wrongKey, nullptr, &job, &report, &error));
    const auto rejected = jobs->find(rejectedId, actor.subjectId); QVERIFY(rejected && rejected.value());
    QCOMPARE(rejected.value()->state, PackageJobState::Rejected); QVERIFY(!staging->verifyOwnership(rejectedRef, trusted, &error));
    QVERIFY(sessions.value()->revokeAllForUser(actor.subjectId, QDateTime::currentDateTimeUtc(), u"test-revocation"));
    QVERIFY(!service->query(jobId, actor, &job, &error));
    { QSqlQuery q(targetWriter); QVERIFY(q.exec("SELECT COUNT(*) FROM projects")); QVERIFY(q.next()); QCOMPARE(q.value(0).toULongLong(), quint64(0)); }
    service.reset(); jobs.reset(); staging.reset(); targetWriter.close(); targetWriter = {};
    QSqlDatabase::removeDatabase("package-preparation-target-writer");
#endif
}
void MySqlPackageJobTest::cleanupTestCase() {
    m_repository.reset(); if (m_writer.isValid()) { m_writer.close(); m_writer = {}; QSqlDatabase::removeDatabase("package-job-independent-writer"); }
}
QTEST_GUILESS_MAIN(MySqlPackageJobTest)
#include "test_mysql_package_job.moc"
