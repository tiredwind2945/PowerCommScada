#include "powercommscada/identity/audit/AuditEvent.h"
#include "powercommscada/identity/Session.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageJobRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageRecoveryTargetRepository.h"
#include "powercommscada/project/PackageImportPreparationService.h"
#include "powercommscada/project/PackageRecoveryPlanningService.h"
#include "powercommscada/project/ProductionPackageParticipants.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTest>
#include <QThread>

#include <algorithm>

using namespace powercommscada;
using namespace persistence::mysql;
namespace {
project::PackageCaptureControl allowedControl() {
    project::PackageCaptureControl control;
    control.authorize = [](QString *) { return true; };
    return control;
}
}

class MySqlPackageRecoveryTargetTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void trustedBindingAndNativeMetadataRoundTrip();
    void configurationAndIdentityChangesInvalidateOnlyTheirVectors();
    void auditAppendDoesNotInvalidateConfigurationOrIdentity();
    void runtimeAppendDoesNotInvalidateConfigurationOrIdentity();
    void revokedCancelledExpiredAndBoundedReadsFailClosed();
    void authenticatedSourcePlansAgainstRealTargetAndRechecksCurrentEvidence();
    void cleanupTestCase();
private:
    MySqlProbeConfig m_config;
    QSqlDatabase m_writer;
    bool m_available = false;
    const project::PackageRecoveryTargetBinding m_binding{"target-instance", "target-deployment", "target-identity-domain"};
    bool execute(const QString &sql) { QSqlQuery query(m_writer); return query.exec(sql); }
    auto connectTarget() { return MySqlPackageRecoveryTargetRepository::connect(m_config, {}, m_binding); }
};

void MySqlPackageRecoveryTargetTest::initTestCase() {
    m_config.databaseName = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!m_config.databaseName.startsWith("powercommscada_package_snapshot_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable package-snapshot real MySQL fixture is required");
    m_config.username = "root";
    m_config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    m_config.connectOptions = "MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5";
    m_writer = QSqlDatabase::addDatabase("QMYSQL", "package-recovery-target-writer");
    m_writer.setHostName(m_config.host); m_writer.setPort(m_config.port);
    m_writer.setDatabaseName(m_config.databaseName); m_writer.setConnectOptions(m_config.connectOptions);
    QVERIFY(m_writer.open("root", {})); QVERIFY(execute("SET time_zone='+00:00'"));
    QSqlQuery query(m_writer);
    QVERIFY(query.exec("SELECT COUNT(*) FROM projects WHERE project_id='snapshot-a' AND active_revision_id='revision-a'"));
    QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 1);
    m_available = true;
}

void MySqlPackageRecoveryTargetTest::trustedBindingAndNativeMetadataRoundTrip() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto invalid = m_binding; invalid.identityDomainId += '\n';
    const auto refused = MySqlPackageRecoveryTargetRepository::connect(m_config, {}, invalid);
    QVERIFY(!refused); QCOMPARE(refused.error().diagnosticCode, QStringLiteral("RECOVERY_TARGET_BINDING_INVALID"));
    invalid = m_binding; invalid.instanceId = QString(65, 'a');
    QVERIFY(!MySqlPackageRecoveryTargetRepository::connect(m_config, {}, invalid));
    auto repository = connectTarget(); QVERIFY(repository);
    const auto first = repository.value()->capture(allowedControl());
    QVERIFY2(first, first ? "" : qPrintable(first.error().diagnosticCode));
    const auto &snapshot = first.value();
    QString error;
    QVERIFY2(project::validatePackageRecoveryTargetSnapshot(snapshot, &error), qPrintable(error));
    QCOMPARE(snapshot.binding.instanceId, m_binding.instanceId);
    QCOMPARE(snapshot.binding.deploymentId, m_binding.deploymentId);
    QCOMPARE(snapshot.binding.identityDomainId, m_binding.identityDomainId);
    QCOMPARE(snapshot.catalog.sourceSchemaVersion, quint32(45));
    QCOMPARE(snapshot.catalog.participants.size(), project::productionPackageParticipantDescriptors().size());
    QCOMPARE(snapshot.catalog.identities.size(), 5); // four humans and one system
    const auto human = std::find_if(snapshot.catalog.identities.cbegin(), snapshot.catalog.identities.cend(),
        [](const auto &identity) { return identity.subjectId == "global-user"; });
    QVERIFY(human != snapshot.catalog.identities.cend());
    QCOMPARE(human->subjectKind, QStringLiteral("human_user")); QCOMPARE(human->authzVersion, quint64(2));
    QCOMPARE(human->normalizedUsernameSha256, QCryptographicHash::hash("global-user", QCryptographicHash::Sha256).toHex());
    QVERIFY(human->hasPasswordHash); QCOMPARE(human->pepperRef, QStringLiteral("fixture.pepper.v1"));
    const auto system = std::find_if(snapshot.catalog.identities.cbegin(), snapshot.catalog.identities.cend(),
        [](const auto &identity) { return identity.subjectId == "system-a"; });
    QVERIFY(system != snapshot.catalog.identities.cend());
    QCOMPARE(system->subjectKind, QStringLiteral("system_subject")); QVERIFY(!system->hasPasswordHash);
    QVERIFY(system->normalizedUsernameSha256.isEmpty()); QVERIFY(system->pepperRef.isEmpty());
    const auto active = std::find_if(snapshot.catalog.projects.cbegin(), snapshot.catalog.projects.cend(),
        [](const auto &value) { return value.projectId == "snapshot-a"; });
    QVERIFY(active != snapshot.catalog.projects.cend());
    QCOMPARE(active->status, QStringLiteral("active")); QCOMPARE(active->activeRevisionId, QStringLiteral("revision-a"));
    QCOMPARE(active->rowVersion, quint64(2));
    const auto checkpoint = std::find_if(snapshot.catalog.streams.cbegin(), snapshot.catalog.streams.cend(),
        [](const auto &value) { return value.participantId == "event.consumerCheckpoints"; });
    QVERIFY(checkpoint != snapshot.catalog.streams.cend()); QCOMPARE(checkpoint->nextSequence, quint64(3));
    QVERIFY(snapshot.catalog.externalSecretRefs.contains(QStringLiteral("fixture.pepper.v1")));
    auto tampered = snapshot; tampered.configurationSha256[0] = tampered.configurationSha256[0] == '0' ? '1' : '0';
    QVERIFY(!project::validatePackageRecoveryTargetSnapshot(tampered, &error));
    QCOMPARE(error, QStringLiteral("RECOVERY_TARGET_DIGEST_MISMATCH"));
    auto otherRealm = snapshot; otherRealm.binding.identityDomainId = "other-target-domain";
    QVERIFY(!project::validatePackageRecoveryTargetSnapshot(otherRealm, &error));
    QVERIFY(project::sealPackageRecoveryTargetSnapshot(&otherRealm, &error));
    QVERIFY(otherRealm.inventorySha256 != snapshot.inventorySha256);
    QCOMPARE(otherRealm.configurationSha256, snapshot.configurationSha256);
    auto otherTime = snapshot; otherTime.capturedAtUtc = snapshot.capturedAtUtc.addSecs(1);
    QVERIFY(project::sealPackageRecoveryTargetSnapshot(&otherTime, &error));
    QCOMPARE(otherTime.inventorySha256, snapshot.inventorySha256);
    auto unsupported = snapshot; unsupported.catalog.sourceSchemaVersion = 30;
    QVERIFY(project::sealPackageRecoveryCatalog(&unsupported.catalog, &error));
    QVERIFY(!project::sealPackageRecoveryTargetSnapshot(&unsupported, &error));
    QCOMPARE(error, QStringLiteral("RECOVERY_TARGET_SCHEMA_UNSUPPORTED"));
    const auto repeated = repository.value()->capture(allowedControl());
    QVERIFY2(repeated, repeated ? "" : qPrintable(repeated.error().diagnosticCode));
    QCOMPARE(repeated.value().inventorySha256, snapshot.inventorySha256);
    int gates = 0; bool changed = false; auto concurrent = allowedControl();
    concurrent.authorize = [&](QString *) {
        if (++gates != 4) return true;
        // The first typed record has already crossed the sink boundary. Both
        // later IAM reads and the project baseline must still use the old RR
        // view despite this independently committed write.
        changed = execute("UPDATE iam_users SET display_name='Concurrent target change',authz_version=3,row_version=3 WHERE user_id='global-user'");
        return changed;
    };
    const auto sameView = repository.value()->capture(concurrent);
    QVERIFY(execute("UPDATE iam_users SET display_name='New display',authz_version=2,row_version=2 WHERE user_id='global-user'"));
    QVERIFY(changed);
    QVERIFY2(sameView, sameView ? "" : qPrintable(sameView.error().diagnosticCode));
    QCOMPARE(sameView.value().inventorySha256, snapshot.inventorySha256);
}

void MySqlPackageRecoveryTargetTest::configurationAndIdentityChangesInvalidateOnlyTheirVectors() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto repository = connectTarget(); QVERIFY(repository);
    const auto before = repository.value()->capture(allowedControl()); QVERIFY(before);
    QVERIFY(execute("UPDATE projects SET name='Target changed',row_version=3 WHERE project_id='snapshot-a'"));
    const auto changedProject = repository.value()->capture(allowedControl());
    QVERIFY(execute("UPDATE projects SET name='Project a new',row_version=2 WHERE project_id='snapshot-a'"));
    QVERIFY2(changedProject, changedProject ? "" : qPrintable(changedProject.error().diagnosticCode));
    QVERIFY(changedProject.value().configurationSha256 != before.value().configurationSha256);
    QCOMPARE(changedProject.value().identitySha256, before.value().identitySha256);
    QCOMPARE(changedProject.value().authzVectorSha256, before.value().authzVectorSha256);
    QVERIFY(execute("UPDATE iam_users SET display_name='Target identity changed',authz_version=3,row_version=3 WHERE user_id='global-user'"));
    const auto changedIdentity = repository.value()->capture(allowedControl());
    QVERIFY(execute("UPDATE iam_users SET display_name='New display',authz_version=2,row_version=2 WHERE user_id='global-user'"));
    QVERIFY2(changedIdentity, changedIdentity ? "" : qPrintable(changedIdentity.error().diagnosticCode));
    QCOMPARE(changedIdentity.value().configurationSha256, before.value().configurationSha256);
    QVERIFY(changedIdentity.value().identitySha256 != before.value().identitySha256);
    QVERIFY(changedIdentity.value().authzVectorSha256 != before.value().authzVectorSha256);
    const auto restored = repository.value()->capture(allowedControl()); QVERIFY(restored);
    QCOMPARE(restored.value().inventorySha256, before.value().inventorySha256);
}

void MySqlPackageRecoveryTargetTest::auditAppendDoesNotInvalidateConfigurationOrIdentity() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto repository = connectTarget(); QVERIFY(repository);
    const auto before = repository.value()->capture(allowedControl()); QVERIFY(before);
    identity::audit::AuditEvent event;
    event.actorId = "global-user"; event.moduleId = "identity"; event.action = "identity.target_inventory_fixture";
    event.subjectType = "human_user"; event.subjectId = "global-user"; event.outcome = "success";
    event.occurredAtUtc = QDateTime::currentDateTimeUtc(); event.context.sourceId = "recovery.fixture";
    QVERIFY(m_writer.transaction());
    QVERIFY(appendAuditWithinTransaction(m_writer, event)); QVERIFY(m_writer.commit());
    const auto after = repository.value()->capture(allowedControl());
    QVERIFY2(after, after ? "" : qPrintable(after.error().diagnosticCode));
    QVERIFY(after.value().inventorySha256 != before.value().inventorySha256);
    QCOMPARE(after.value().configurationSha256, before.value().configurationSha256);
    QCOMPARE(after.value().identitySha256, before.value().identitySha256);
    QCOMPARE(after.value().authzVectorSha256, before.value().authzVectorSha256);
}

void MySqlPackageRecoveryTargetTest::runtimeAppendDoesNotInvalidateConfigurationOrIdentity() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto repository = connectTarget(); QVERIFY(repository);
    const auto before = repository.value()->capture(allowedControl()); QVERIFY(before);
    QJsonObject record;
    {
        QSqlQuery query(m_writer);
        QVERIFY(query.exec("SELECT event_bytes FROM event_inputs WHERE project_id='snapshot-a' AND node_id='node-a' AND stream_id='event-stream-a' AND sequence=2"));
        QVERIFY(query.next()); record = QJsonDocument::fromJson(query.value(0).toByteArray()).object();
    }
    record["eventId"] = "source-event-3"; record["sequence"] = "3";
    auto inbox = MySqlEventInboxRepository::connect(m_config, {}); QVERIFY(inbox);
    const auto appended = inbox.value()->persist({"snapshot-a", "node-a", "event-stream-a", {record}});
    QVERIFY2(appended, appended ? "" : qPrintable(appended.error().diagnosticCode));
    const auto after = repository.value()->capture(allowedControl());
    QVERIFY2(after, after ? "" : qPrintable(after.error().diagnosticCode));
    QVERIFY(after.value().inventorySha256 != before.value().inventorySha256);
    QCOMPARE(after.value().configurationSha256, before.value().configurationSha256);
    QCOMPARE(after.value().identitySha256, before.value().identitySha256);
    QCOMPARE(after.value().authzVectorSha256, before.value().authzVectorSha256);
    const auto watermark = std::find_if(after.value().catalog.streams.cbegin(), after.value().catalog.streams.cend(),
        [](const auto &value) { return value.participantId == "event.inputStreamCheckpoints"; });
    QVERIFY(watermark != after.value().catalog.streams.cend()); QCOMPARE(watermark->nextSequence, quint64(4));
}

void MySqlPackageRecoveryTargetTest::revokedCancelledExpiredAndBoundedReadsFailClosed() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
    auto repository = connectTarget(); QVERIFY(repository);
    bool wrongThreadRejected = false;
    auto thread = std::unique_ptr<QThread>(QThread::create([&] {
        const auto wrongThread = repository.value()->capture(allowedControl());
        wrongThreadRejected = !wrongThread && wrongThread.error().code == persistence::DbErrorCode::ThreadViolation;
    }));
    thread->start(); QVERIFY(thread->wait(5000)); QVERIFY(wrongThreadRejected);
    project::PackageCaptureControl absent;
    const auto unauthorized = repository.value()->capture(absent); QVERIFY(!unauthorized);
    QCOMPARE(unauthorized.error().code, persistence::DbErrorCode::PermissionDenied);
    int gates = 0; auto revoked = allowedControl();
    revoked.authorize = [&](QString *) { return ++gates < 4; };
    const auto denied = repository.value()->capture(revoked); QVERIFY(!denied); QVERIFY(gates >= 4);
    QCOMPARE(denied.error().code, persistence::DbErrorCode::PermissionDenied);
    auto cancelled = allowedControl(); cancelled.isCancelled = [] { return true; };
    const auto interrupted = repository.value()->capture(cancelled); QVERIFY(!interrupted);
    QCOMPARE(interrupted.error().diagnosticCode, QStringLiteral("CAPTURE_CANCELLED"));
    auto expired = allowedControl(); expired.deadline = QDeadlineTimer(0);
    const auto timeout = repository.value()->capture(expired); QVERIFY(!timeout);
    QCOMPARE(timeout.error().code, persistence::DbErrorCode::Timeout);
    project::PackageRecoveryCatalogLimits limits; limits.maximumEntities = 1;
    const auto bounded = repository.value()->capture(allowedControl(), limits); QVERIFY(!bounded);
    QCOMPARE(bounded.error().code, persistence::DbErrorCode::CapacityExceeded);
    limits.maximumEntities = 0;
    const auto invalidLimits = repository.value()->capture(allowedControl(), limits); QVERIFY(!invalidLimits);
    QCOMPARE(invalidLimits.error().code, persistence::DbErrorCode::InvalidData);
    const auto healthy = repository.value()->capture(allowedControl());
    QVERIFY2(healthy, healthy ? "" : qPrintable(healthy.error().diagnosticCode));
}

void MySqlPackageRecoveryTargetTest::authenticatedSourcePlansAgainstRealTargetAndRechecksCurrentEvidence() {
    if (!m_available) QSKIP("Disposable fixture unavailable");
#ifndef Q_OS_UNIX
    QSKIP("Private owned staging requires the verified POSIX adapter");
#else
    using namespace project;
    QTemporaryDir privateRoot; QVERIFY(privateRoot.isValid());
    const QByteArray key(32, '\x41'); QString error;
    PackageParticipantRegistry registry; QVERIFY(registerProductionPackageParticipants(&registry));
    const auto sourcePath = privateRoot.filePath("source.pcspkg");
    auto encrypted = EncryptedPackageCaptureWriter::open(sourcePath, key, registry, {}, &error);
    QVERIFY2(encrypted, qPrintable(error));
    auto source = MySqlPackageSnapshotRepository::connect(m_config, {}); QVERIFY(source);
    const auto captured = source.value()->captureInstance([&](QStringView id, QByteArrayView bytes, QString *why) {
        return encrypted->append(id, bytes, why);
    });
    QVERIFY2(captured, captured ? "" : qPrintable(captured.error().diagnosticCode));
    PackageManifest manifest;
    manifest.formatVersion = 2; manifest.scope = PackageScope::Instance; manifest.packageType = PackageCoverage::FullBackup;
    manifest.packageId = captured.value().captureId; manifest.producerVersion = "mysql-recovery-plan-test";
    manifest.sourceDeploymentId = "authenticated-source-deployment"; manifest.sourceIdentityDomainId = "source-identity-domain";
    manifest.sourceSchemaVersion = quint32(captured.value().sourceSchemaVersion);
    manifest.exportBoundaryUtc = captured.value().boundaryUtc; manifest.security = {true, "AES-256-GCM", "test:ephemeral-key"};
    manifest.projects = captured.value().projects; manifest.identitySnapshot = captured.value().identitySnapshot;
    manifest.watermarks = captured.value().watermarks; manifest.externalSecretRefs = captured.value().externalSecretRefs;
    for (const auto &descriptor : productionPackageParticipantDescriptors())
        manifest.modules.append({descriptor.participantId, productionPackageParticipantSchemaVersion(descriptor,manifest.sourceSchemaVersion), true});
    manifest.entries = encrypted->entries(); QVERIFY2(encrypted->finish(manifest, &error), qPrintable(error)); encrypted.reset();
    auto identities = MySqlIdentityRepository::connect(m_config, {}); QVERIFY(identities);
    const auto account = identities.value()->findById(u"global-user"); QVERIFY(account && account.value());
    const auto issued = identity::SessionTokenService{}.issue(account.value()->user, QDateTime::currentDateTimeUtc()); QVERIFY(issued);
    auto sessions = MySqlSessionRepository::connect(m_config, {}); QVERIFY(sessions);
    QVERIFY(sessions.value()->create(issued->record));
    PackageOperationActor actor{account.value()->user.userId, issued->record.sessionId, account.value()->user.authzVersion};
    const auto now = QDateTime::currentDateTimeUtc();
    InstanceGrantConfiguration grants{1, m_binding.instanceId, {{"target-plan-grant", m_binding.instanceId, actor.subjectId,
        PackageOperationAuthorization::requiredPermissions(InstancePackageOperation::BackupRestore), actor.authzVersion,
        now.addSecs(-60), now.addSecs(900), true}}};
    const auto grantPath = privateRoot.filePath("instance-grants.json");
    const auto saveGrant = [&] {
        QSaveFile file(grantPath); const auto bytes = InstanceGrantConfigurationCodec::encode(grants);
        return !bytes.isEmpty() && file.open(QIODevice::WriteOnly)
            && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
            && file.write(bytes) == bytes.size() && file.commit();
    };
    QVERIFY(saveGrant());
    DeploymentInstanceGrantProvider provider(m_binding.instanceId,
        DeploymentInstanceGrantProvider::humanSessionReader(*identities.value(), *sessions.value()),
        DeploymentInstanceGrantProvider::protectedFileReader(grantPath));
    PackageOperationAuthorization authorization(provider);
    const auto cipherRoot = privateRoot.filePath("ciphertext"); QVERIFY(QDir().mkdir(cipherRoot));
    QVERIFY(QFile::setPermissions(cipherRoot, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    auto staging = PackageImportStaging::open(cipherRoot, registry, {}, &error); QVERIFY2(staging, qPrintable(error));
    auto jobs = MySqlPackageJobRepository::connect(m_config, {}); QVERIFY(jobs);
    PackageImportPreparationService preparation(m_binding.instanceId, *staging, *jobs.value(), authorization);
    const auto startup = preparation.reconcileInterrupted(); QVERIFY(startup); QCOMPARE(startup.value(), quint64(0));
    QFile ciphertext(sourcePath); QVERIFY(ciphertext.open(QIODevice::ReadOnly));
    OwnedPackageArtifactRef artifact;
    QVERIFY2(preparation.upload(actor, ciphertext, nullptr, &artifact, &error), qPrintable(error));
    PackageJob job;
    QVERIFY2(preparation.createUploaded(u"recovery-plan-operation", actor, artifact, nullptr, &job, &error), qPrintable(error));
    PackageImportPreflightReport preflight;
    QVERIFY2(preparation.prepare(job.jobId, actor, key, nullptr, &job, &preflight, &error), qPrintable(error));
    QCOMPARE(job.state, PackageJobState::Staged); QVERIFY(!preflight.commitEligible);
    auto target = connectTarget(); QVERIFY(target);
    UnresolvedPackageRecoveryDependencies dependencies;
    PackageRecoveryPlanningService planning(m_binding.instanceId, *staging, *jobs.value(), *target.value(), dependencies, authorization);
    PackageRecoveryPlan plan;
    QVERIFY2(planning.createPlan(job.jobId, actor, key, nullptr, &plan, &error), qPrintable(error));
    QVERIFY2(validatePackageRecoveryPlan(plan, &error), qPrintable(error));
    QVERIFY(!plan.executionEligible); QVERIFY(!plan.activationEligible); QVERIFY(!plan.blockers.isEmpty());
    QCOMPARE(plan.target.binding.identityDomainId, m_binding.identityDomainId);
    QCOMPARE(plan.source.identityDomainId, manifest.sourceIdentityDomainId);
    QVERIFY(!plan.decisions.isEmpty());
    PackageRecoveryCommitCheck current;
    QVERIFY2(planning.checkBeforeCommit(plan, actor, key, nullptr, &current, &error), qPrintable(error));
    QVERIFY(current.evidenceCurrent); QVERIFY(!current.executionEligible); QVERIFY(!current.activationEligible);
    QVERIFY(current.inventoryUnchanged);
    identity::audit::AuditEvent appendOnly;
    appendOnly.actorId = actor.subjectId; appendOnly.moduleId = "identity"; appendOnly.action = "identity.after_recovery_plan";
    appendOnly.subjectType = "human_user"; appendOnly.subjectId = actor.subjectId; appendOnly.outcome = "success";
    appendOnly.occurredAtUtc = QDateTime::currentDateTimeUtc(); appendOnly.context.sourceId = "recovery.fixture";
    QVERIFY(m_writer.transaction()); QVERIFY(appendAuditWithinTransaction(m_writer, appendOnly)); QVERIFY(m_writer.commit());
    QJsonObject nextEvent;
    { QSqlQuery query(m_writer);
      QVERIFY(query.exec("SELECT event_bytes FROM event_inputs WHERE project_id='snapshot-a' AND node_id='node-a' AND stream_id='event-stream-a' AND sequence=3"));
      QVERIFY(query.next()); nextEvent = QJsonDocument::fromJson(query.value(0).toByteArray()).object(); }
    nextEvent["eventId"] = "source-event-4"; nextEvent["sequence"] = "4";
    auto inbox = MySqlEventInboxRepository::connect(m_config, {}); QVERIFY(inbox);
    QVERIFY(inbox.value()->persist({"snapshot-a", "node-a", "event-stream-a", {nextEvent}}));
    QVERIFY2(planning.checkBeforeCommit(plan, actor, key, nullptr, &current, &error), qPrintable(error));
    QVERIFY(current.evidenceCurrent); QVERIFY(!current.executionEligible); QVERIFY(!current.inventoryUnchanged);
    QVERIFY(current.currentInventorySha256 != plan.target.inventorySha256);
    QVERIFY(execute("UPDATE projects SET name='Changed after planning',row_version=3 WHERE project_id='snapshot-a'"));
    const bool acceptedChange = planning.checkBeforeCommit(plan, actor, key, nullptr, &current, &error);
    QVERIFY(execute("UPDATE projects SET name='Project a new',row_version=2 WHERE project_id='snapshot-a'"));
    QVERIFY(!acceptedChange); QVERIFY(!current.evidenceCurrent); QVERIFY(!current.executionEligible);
    grants.grants[0].enabled = false; QVERIFY(saveGrant());
    QVERIFY(!planning.checkBeforeCommit(plan, actor, key, nullptr, &current, &error));
    QVERIFY(!current.evidenceCurrent); QVERIFY(!current.executionEligible);
    grants.grants[0].enabled = true; QVERIFY(saveGrant());
    const auto persisted = jobs.value()->find(job.jobId, actor.subjectId); QVERIFY(persisted && persisted.value());
    QCOMPARE(persisted.value()->state, PackageJobState::Staged); QCOMPARE(persisted.value()->rowVersion, job.rowVersion);
    const auto reportPath = qEnvironmentVariable("POWERCOMMSCADA_TEST_RECOVERY_PLAN_REPORT");
    if (!reportPath.isEmpty()) {
        const auto bytes = encodePackageRecoveryPlan(plan); QVERIFY(!bytes.isEmpty());
        QSaveFile file(reportPath); QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QCOMPARE(file.write(bytes), qint64(bytes.size())); QVERIFY(file.commit());
    }
    PackageCancellationToken cancellation;
    QVERIFY2(preparation.cancel(job.jobId, actor, &cancellation, &job, &error), qPrintable(error));
    QCOMPARE(job.state, PackageJobState::Cancelled);
    const auto currentTarget = target.value()->capture(allowedControl()); QVERIFY(currentTarget);
    QCOMPARE(currentTarget.value().catalog.projects.size(), 2); // no restored project or activation
#endif
}

void MySqlPackageRecoveryTargetTest::cleanupTestCase() {
    if (m_writer.isValid()) {
        m_writer.close(); m_writer = {}; QSqlDatabase::removeDatabase("package-recovery-target-writer");
    }
}
QTEST_GUILESS_MAIN(MySqlPackageRecoveryTargetTest)
#include "test_mysql_package_recovery_target.moc"
