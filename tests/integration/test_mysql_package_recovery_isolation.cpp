#include "powercommscada/persistence/mysql/MySqlPackageRecoveryIsolationRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageRecoveryTargetRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageJobRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/identity/Session.h"
#include "powercommscada/project/PackageRecoveryIsolationService.h"
#include "powercommscada/project/PackageRecoveryStoredSourceService.h"
#include "powercommscada/project/PackageImportPreparationService.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryAuthorizationPrivate.h"
#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryLockedSourcePrivate.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <limits>
#include <stdexcept>

using namespace powercommscada;
using namespace persistence::mysql;
using namespace project;
namespace {
PackageCaptureControl allowed(){PackageCaptureControl c;c.authorize=[](QString*){return true;};return c;}
QByteArray largeBlankPdf(){
    // A complete one-page PDF with an uncompressed, whitespace-filled content
    // stream. Its xref and lengths remain valid; base64 makes the typed setup
    // larger than the former 16 MiB record / sixteen-chunk SQL boundary.
    QByteArray stream("q\n");stream.append(QByteArray(13*1024*1024,' '));stream.append("\nQ\n");
    QByteArray pdf("%PDF-1.4\n");QVector<qsizetype> offsets{0};
    const auto object=[&](const QByteArray &body){offsets.append(pdf.size());pdf.append(QByteArray::number(offsets.size()-1)+" 0 obj\n"+body+"\nendobj\n");};
    object("<< /Type /Catalog /Pages 2 0 R >>");
    object("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    object("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << >> /Contents 4 0 R >>");
    object("<< /Length "+QByteArray::number(stream.size())+" >>\nstream\n"+stream+"endstream");
    const auto xref=pdf.size();pdf.append("xref\n0 5\n0000000000 65535 f \n");
    for(qsizetype i=1;i<offsets.size();++i)pdf.append(QByteArray::number(offsets[i]).rightJustified(10,'0')+" 00000 n \n");
    pdf.append("trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n"+QByteArray::number(xref)+"\n%%EOF\n");
    return pdf;
}
class Keys final : public IPackageRecoveryIsolationKeyProvider {
public:
    PackageRecoveryIsolationKey value;
    std::function<void(int)> onRead;
    int reads=0;
    persistence::DbResult<PackageRecoveryIsolationKey> readCurrent(const PackageRecoveryTargetBinding&)override{
        ++reads;if(onRead)onRead(reads);return persistence::DbResult<PackageRecoveryIsolationKey>::success(value);
    }
};
}
class MySqlPackageRecoveryIsolationTest final:public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void authenticatedRecordsPersistOnlyToIsolationAndSurviveRestart();
    void authenticatedTypedHistoryMismatchRejectsBeforeIsolation();
    void sealedSourceReopensAndPlansWithoutOriginalStagingOrSourceKey();
    void reopenedSealedSourceRejectsTamperOwnerRevocationAndKeyChanges();
    void exactPacketReplayAndOrderedCasAreBoundedAndOwnerExact();
    void lifecycleAuditFailureRollsBackBothJobAndGeneration();
    void latestKeyTargetGrantAndReadbackTamperFailClosed();
    void startupInterruptsBothRowsAndBacksUpPartialCiphertext();
    void emptyAuthenticatedInstanceSealsWithFinalGateAndEmptyDigest();
    void largeEngineeringOriginalCapturesIsolatesAndReopensAcrossMigratedSqlBoundary();
    void cleanupTestCase();
private:
    MySqlProbeConfig config;QSqlDatabase writer;bool available=false;
    QTemporaryDir root;
    const PackageRecoveryTargetBinding binding{"target-instance","target-deployment","target-identity-domain"};
    const QByteArray sourceKey=QByteArray(32,'\x41');
    QString sourcePath,grantPath;PackageParticipantRegistry registry;PackageManifest sourceManifest;
    PackageOperationActor actor;InstanceGrantConfiguration grants;
    std::unique_ptr<MySqlIdentityRepository> identities;
    std::unique_ptr<MySqlSessionRepository> sessions;
    std::unique_ptr<DeploymentInstanceGrantProvider> provider;
    std::unique_ptr<PackageOperationAuthorization> authorization;
    std::unique_ptr<PackageImportStaging> staging;
    std::unique_ptr<MySqlPackageJobRepository> jobs;
    std::unique_ptr<MySqlPackageRecoveryTargetRepository> target;
    std::unique_ptr<MySqlPackageRecoveryIsolationRepository> repository;
    std::unique_ptr<PackageImportPreparationService> preparation;
    std::unique_ptr<PackageRecoveryPlanningService> planning;
    std::unique_ptr<PackageRecoveryIsolationService> service;
    UnresolvedPackageRecoveryDependencies dependencies;Keys keys;
    int operation=0;
    bool sql(const QString&s){QSqlQuery q(writer);return q.exec(s);}
    quint64 scalar(const QString&s){QSqlQuery q(writer);if(!q.exec(s)||!q.next())return std::numeric_limits<quint64>::max();return q.value(0).toULongLong();}
    bool saveGrant(){QSaveFile f(grantPath);auto b=InstanceGrantConfigurationCodec::encode(grants);return !b.isEmpty()&&f.open(QIODevice::WriteOnly)&&f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)&&f.write(b)==b.size()&&f.commit();}
    bool stage(PackageJob*job,PackageRecoveryPlan*plan,QString*error){
        QFile f(sourcePath);if(!f.open(QIODevice::ReadOnly))return false;OwnedPackageArtifactRef artifact;
        if(!preparation->upload(actor,f,nullptr,&artifact,error)||!preparation->createUploaded(QStringLiteral("isolation-operation-%1").arg(++operation),actor,artifact,nullptr,job,error))return false;
        PackageImportPreflightReport report;
        return preparation->prepare(job->jobId,actor,sourceKey,nullptr,job,&report,error)&&planning->createPlan(job->jobId,actor,sourceKey,nullptr,plan,error);
    }
    PackageRecoveryGeneration initial(const PackageJob&job,const PackageRecoveryPlan&plan){
        PackageRecoveryGeneration g;g.generationId=QStringLiteral("generation-%1").arg(operation);g.jobId=job.jobId;g.ownerActorId=actor.subjectId;
        g.source={plan.source.packageId,plan.source.deploymentId,plan.source.identityDomainId,plan.source.schemaVersion,plan.source.encryptedSha256,plan.source.manifestSha256,plan.source.validationReportSha256,plan.source.stagingReportSha256,plan.source.catalogSha256};
        g.target=plan.target;g.targetKeyReference=keys.value.reference;g.targetKeyVersion=keys.value.versionId;g.planSha256=plan.planSha256;g.sourceManifest=PackageManifestCodec::encode(sourceManifest);g.blockers=plan.blockers;g.createdAtUtc=g.updatedAtUtc=QDateTime::currentDateTimeUtc();
        for(const auto&e:sourceManifest.entries){g.expectedRecords+=e.recordCount;g.expectedPayloadBytes+=e.uncompressedBytes-e.recordCount;}return g;
    }
    PackageRecoveryEncryptedChunk firstChunk(const PackageRecoveryGeneration&g){
        PackageRecoveryEncryptedChunk chunk;bool seen=false;QString error;PackageManifest authenticated;QFile file(sourcePath);file.open(QIODevice::ReadOnly);
        EncryptedPackageCaptureVerifier::visitAuthenticated(file,sourceKey,registry,[&](QStringView id,QByteArrayView payload,QString*why){if(!seen){seen=true;return PackageRecoveryChunkCipher::encrypt(g,1,id,quint64(payload.size()),QCryptographicHash::hash(payload.toByteArray(),QCryptographicHash::Sha256).toHex(),1,1,payload,keys.value.key,&chunk,why);}return true;},&authenticated,allowed(),{},&error);return chunk;
    }
    identity::audit::AuditContext context(){identity::audit::AuditContext c;c.requestId=QStringLiteral("a45dcb20-0175-4419-b597-00d80bca4950");c.sessionId=actor.sessionId;c.sourceId=grants.grants[0].grantId;c.authzVersion=actor.authzVersion;return c;}
};

void MySqlPackageRecoveryIsolationTest::initTestCase(){
    config.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!config.databaseName.startsWith("powercommscada_package_snapshot_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("A disposable package-snapshot real MySQL fixture is required");
#ifndef Q_OS_UNIX
    QSKIP("Private staging requires POSIX adapter");
#endif
    QVERIFY(root.isValid());config.username="root";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5";
    writer=QSqlDatabase::addDatabase("QMYSQL","package-isolation-test-writer");writer.setHostName(config.host);writer.setPort(config.port);writer.setDatabaseName(config.databaseName);QVERIFY(writer.open("root",{}));QVERIFY(sql("SET time_zone='+00:00'"));
    QVERIFY(registerProductionPackageParticipants(&registry));QString error;sourcePath=root.filePath("source.pcspkg");auto capture=EncryptedPackageCaptureWriter::open(sourcePath,sourceKey,registry,{},&error);QVERIFY2(capture,qPrintable(error));auto source=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(source);
    const auto result=source.value()->captureInstance([&](QStringView id,QByteArrayView b,QString*why){return capture->append(id,b,why);});QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QCOMPARE(result.value().sourceSchemaVersion,quint64(46));
    sourceManifest.formatVersion=2;sourceManifest.scope=PackageScope::Instance;sourceManifest.packageType=PackageCoverage::FullBackup;sourceManifest.packageId=result.value().captureId;sourceManifest.producerVersion="mysql-isolation-test";sourceManifest.sourceDeploymentId="authenticated-source-deployment";sourceManifest.sourceIdentityDomainId="source-identity-domain";sourceManifest.sourceSchemaVersion=quint32(result.value().sourceSchemaVersion);sourceManifest.exportBoundaryUtc=result.value().boundaryUtc;sourceManifest.security={true,"AES-256-GCM","test:ephemeral-key"};sourceManifest.projects=result.value().projects;sourceManifest.identitySnapshot=result.value().identitySnapshot;sourceManifest.watermarks=result.value().watermarks;sourceManifest.externalSecretRefs=result.value().externalSecretRefs;sourceManifest.externalSecretRefs.append("vault:unused-recovery-dependency");
    for(const auto&d:productionPackageParticipantDescriptors())sourceManifest.modules.append({d.participantId,productionPackageParticipantSchemaVersion(d,sourceManifest.sourceSchemaVersion),true});sourceManifest.entries=capture->entries();QVERIFY2(capture->finish(sourceManifest,&error),qPrintable(error));capture.reset();
    auto i=MySqlIdentityRepository::connect(config,{});QVERIFY(i);identities=i.takeValue();auto s=MySqlSessionRepository::connect(config,{});QVERIFY(s);sessions=s.takeValue();auto account=identities->findById(u"global-user");QVERIFY(account&&account.value());auto issued=identity::SessionTokenService{}.issue(account.value()->user,QDateTime::currentDateTimeUtc());QVERIFY(issued);QVERIFY(sessions->create(issued->record));actor={account.value()->user.userId,issued->record.sessionId,account.value()->user.authzVersion};
    const auto now=QDateTime::currentDateTimeUtc();grants={1,binding.instanceId,{{"isolation-test-grant",binding.instanceId,actor.subjectId,PackageOperationAuthorization::requiredPermissions(InstancePackageOperation::BackupRestore),actor.authzVersion,now.addSecs(-60),now.addSecs(1800),true}}};grantPath=root.filePath("instance-grants.json");QVERIFY(saveGrant());
    provider=std::make_unique<DeploymentInstanceGrantProvider>(binding.instanceId,DeploymentInstanceGrantProvider::humanSessionReader(*identities,*sessions),DeploymentInstanceGrantProvider::protectedFileReader(grantPath));authorization=std::make_unique<PackageOperationAuthorization>(*provider);
    const auto privatePath=root.filePath("ciphertext");QVERIFY(QDir().mkdir(privatePath));QVERIFY(QFile::setPermissions(privatePath,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));staging=PackageImportStaging::open(privatePath,registry,{},&error);QVERIFY2(staging,qPrintable(error));auto j=MySqlPackageJobRepository::connect(config,{});QVERIFY(j);jobs=j.takeValue();auto t=MySqlPackageRecoveryTargetRepository::connect(config,{},binding);QVERIFY(t);target=t.takeValue();auto r=MySqlPackageRecoveryIsolationRepository::connect(config,{},binding);QVERIFY(r);repository=r.takeValue();
    preparation=std::make_unique<PackageImportPreparationService>(binding.instanceId,*staging,*jobs,*authorization);auto ready=preparation->reconcileInterrupted();QVERIFY(ready);QCOMPARE(ready.value(),quint64(0));planning=std::make_unique<PackageRecoveryPlanningService>(binding.instanceId,*staging,*jobs,*target,dependencies,*authorization);
    keys.value={binding,"vault:target-isolation-key","key-version-1",QByteArray(32,'\x62')};service=std::make_unique<PackageRecoveryIsolationService>(binding.instanceId,*staging,*jobs,*repository,*target,dependencies,keys,*authorization);auto started=service->reconcileInterrupted();QVERIFY(started);QCOMPARE(started.value(),quint64(0));available=true;
}

void MySqlPackageRecoveryIsolationTest::authenticatedRecordsPersistOnlyToIsolationAndSurviveRestart(){
    if(!available)QSKIP("Disposable fixture unavailable");PackageJob job;PackageRecoveryPlan plan;QString error;QVERIFY2(stage(&job,&plan,&error),qPrintable(error));const auto before=target->capture(allowed());QVERIFY(before);auto commands=scalar("SELECT COUNT(*) FROM control_commands");
    PackageRecoveryIsolationReceipt receipt;QVERIFY2(service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error),qPrintable(error));QCOMPARE(receipt.job.state,PackageJobState::Isolated);QCOMPARE(receipt.job.rowVersion,quint64(5));QCOMPARE(receipt.generation.state,PackageRecoveryGenerationState::Sealed);QVERIFY(receipt.isolatedDataPersisted);QVERIFY(!receipt.liveDataInstalled&&!receipt.pendingRegistrationComplete&&!receipt.activationEligible);QVERIFY(receipt.blockers.contains("RECOVERY_SQL_COMMIT_UNIMPLEMENTED"));
    const auto after=target->capture(allowed());QVERIFY2(after,after?"":qPrintable(after.error().diagnosticCode));QCOMPARE(after.value().configurationSha256,before.value().configurationSha256);QCOMPARE(after.value().identitySha256,before.value().identitySha256);QCOMPARE(after.value().authzVectorSha256,before.value().authzVectorSha256);QVERIFY(after.value().inventorySha256!=before.value().inventorySha256);QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),commands);QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(2));
    QSqlQuery audits(writer);audits.prepare("SELECT action,request_id,session_id,source_id,authz_version,task_id,detail_json FROM iam_administration_audit WHERE subject_type='package_job' AND subject_id=? ORDER BY occurred_at,audit_id");audits.addBindValue(job.jobId);QVERIFY(audits.exec());int count=0;while(audits.next()){++count;QVERIFY(!audits.value(1).toString().isEmpty());QCOMPARE(audits.value(2).toString(),actor.sessionId);QCOMPARE(audits.value(3).toString(),grants.grants[0].grantId);QCOMPARE(audits.value(4).toULongLong(),actor.authzVersion);QCOMPARE(audits.value(5).toString(),job.jobId);QVERIFY(!audits.value(6).toByteArray().contains("targetKeyReference"));}QCOMPARE(count,5);
    const auto archivePath=qEnvironmentVariable("POWERCOMMSCADA_TEST_ISOLATION_RECEIPT_REPORT");if(!archivePath.isEmpty()){auto bytes=encodePackageRecoveryIsolationReceipt(receipt);QVERIFY(!bytes.isEmpty());QSaveFile f(archivePath);QVERIFY(f.open(QIODevice::WriteOnly));QVERIFY(f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner));QCOMPARE(f.write(bytes),qint64(bytes.size()));QVERIFY(f.commit());}
    // Replay queries existing sealed data. It neither creates another generation
    // nor appends another lifecycle audit or promotes a live project.
    const auto rows=scalar("SELECT COUNT(*) FROM recovery_chunks");QVERIFY2(service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error),qPrintable(error));QCOMPARE(scalar("SELECT COUNT(*) FROM recovery_chunks"),rows);
    PackageCancellationToken legacyCancel;PackageJob legacyOutput;QVERIFY(!preparation->cancel(job.jobId,actor,&legacyCancel,&legacyOutput,&error));QVERIFY(!legacyCancel.cancelled());QCOMPARE(error,QStringLiteral("PACKAGE_JOB_ISOLATION_SERVICE_REQUIRED"));
    const PackageJobTransition bypass{job.jobId,actor.subjectId,receipt.job.rowVersion,PackageJobState::Isolated,PackageJobState::Cancelled};auto refused=jobs->transition(bypass);QVERIFY(!refused);QCOMPARE(refused.error().diagnosticCode,QStringLiteral("PACKAGE_JOB_ISOLATION_REPOSITORY_REQUIRED"));
    auto restart=std::make_unique<PackageRecoveryIsolationService>(binding.instanceId,*staging,*jobs,*repository,*target,dependencies,keys,*authorization);auto reconciled=restart->reconcileInterrupted();QVERIFY(reconciled);QCOMPARE(reconciled.value(),quint64(0));QVERIFY(restart->query(job.jobId,actor,&receipt,&error));QVERIFY(receipt.isolatedDataPersisted);
    grants.grants[0].enabled=false;QVERIFY(saveGrant());QVERIFY(!restart->query(job.jobId,actor,&receipt,&error));QVERIFY(!receipt.isolatedDataPersisted);grants.grants[0].enabled=true;QVERIFY(saveGrant());
    QVERIFY2(restart->cancel(job.jobId,actor,&receipt,&error),qPrintable(error));QCOMPARE(receipt.job.state,PackageJobState::Cancelled);QCOMPARE(receipt.generation.state,PackageRecoveryGenerationState::Cancelled);QVERIFY(!receipt.isolatedDataPersisted);QCOMPARE(receipt.generation.encryptedChunksSha256.size(),64);QCOMPARE(scalar("SELECT COUNT(*) FROM recovery_chunks"),rows);
}

void MySqlPackageRecoveryIsolationTest::authenticatedTypedHistoryMismatchRejectsBeforeIsolation(){
    if(!available)QSKIP("Disposable fixture unavailable");
    QString error;const auto path=root.filePath("relationally-inconsistent.pcspkg");
    auto capture=EncryptedPackageCaptureWriter::open(path,sourceKey,registry,{},&error);QVERIFY2(capture,qPrintable(error));
    auto native=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(native);quint64 changed=0;
    const auto captured=native.value()->captureInstance([&](QStringView id,QByteArrayView payload,QString*why){
        if(id!=u"history.eventSamples")return capture->append(id,payload,why);
        std::optional<history::EventHistorySample> sample;
        if(!EventHistorySamplePackageCodec::decode(payload,ProjectPackageImportMode::BackupRestore,&sample)||!sample)return false;
        auto received=sample->event["receivedTime"].toObject();received["nanos"]=(received["nanos"].toInt()+1)%1000000000;
        sample->event["receivedTime"]=received;const auto changedPayload=EventHistorySamplePackageCodec::encode(*sample);
        if(changedPayload.isEmpty())return false;++changed;return capture->append(id,changedPayload,why);
    });
    QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QVERIFY(changed>0);
    auto manifest=sourceManifest;manifest.packageId=captured.value().captureId;
    manifest.exportBoundaryUtc=captured.value().boundaryUtc;manifest.projects=captured.value().projects;
    manifest.identitySnapshot=captured.value().identitySnapshot;manifest.externalSecretRefs=captured.value().externalSecretRefs;
    manifest.watermarks=captured.value().watermarks;manifest.entries=capture->entries();
    // Recompute all affected authenticated summaries. This is a fully valid
    // encrypted package, not a ciphertext/digest or individual codec failure.
    for(auto &watermark:manifest.watermarks)if(watermark.participantId==u"history.eventSamples"&&watermark.projectId.isEmpty())
        for(const auto &entry:manifest.entries)if(entry.participantId==watermark.participantId){watermark.recordCount=entry.recordCount;watermark.contentSha256=entry.sha256;}
    QVERIFY2(capture->finish(manifest,&error),qPrintable(error));capture.reset();
    const auto before=target->capture(allowed());QVERIFY(before);
    const auto generations=scalar("SELECT COUNT(*) FROM recovery_generations"),chunks=scalar("SELECT COUNT(*) FROM recovery_chunks");
    const auto samples=scalar("SELECT COUNT(*) FROM history_event_samples"),commands=scalar("SELECT COUNT(*) FROM control_commands");
    QFile input(path);QVERIFY(input.open(QIODevice::ReadOnly));OwnedPackageArtifactRef artifact;
    QVERIFY2(preparation->upload(actor,input,nullptr,&artifact,&error),qPrintable(error));PackageJob job;
    QVERIFY(preparation->createUploaded(QStringLiteral("isolation-operation-%1").arg(++operation),actor,artifact,nullptr,&job,&error));
    PackageImportPreflightReport preflight;
    QVERIFY2(preparation->prepare(job.jobId,actor,sourceKey,nullptr,&job,&preflight,&error),qPrintable(error));
    QCOMPARE(job.state,PackageJobState::Staged);QVERIFY(!preflight.commitEligible);
    PackageRecoveryPlan plan;QVERIFY(!planning->createPlan(job.jobId,actor,sourceKey,nullptr,&plan,&error));
    QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_SOURCE_CONTENT_MISMATCH"));
    QVERIFY(plan.planSha256.isEmpty());QVERIFY(!plan.executionEligible&&!plan.activationEligible);
    const auto isolated=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(isolated);QVERIFY(!isolated.value());
    QCOMPARE(scalar("SELECT COUNT(*) FROM recovery_generations"),generations);QCOMPARE(scalar("SELECT COUNT(*) FROM recovery_chunks"),chunks);
    QCOMPARE(scalar("SELECT COUNT(*) FROM history_event_samples"),samples);QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),commands);
    const auto after=target->capture(allowed());QVERIFY(after);
    QCOMPARE(after.value().configurationSha256,before.value().configurationSha256);
    QCOMPARE(after.value().identitySha256,before.value().identitySha256);QCOMPARE(after.value().authzVectorSha256,before.value().authzVectorSha256);
    PackageJob cancelled;QVERIFY2(preparation->cancel(job.jobId,actor,nullptr,&cancelled,&error),qPrintable(error));
    QCOMPARE(cancelled.state,PackageJobState::Cancelled);
}

void MySqlPackageRecoveryIsolationTest::sealedSourceReopensAndPlansWithoutOriginalStagingOrSourceKey(){
    if(!available)QSKIP("Disposable fixture unavailable");
    PackageJob job;PackageRecoveryPlan originalPlan;QString error;
    QVERIFY2(stage(&job,&originalPlan,&error),qPrintable(error));
    PackageRecoveryIsolationReceipt receipt;
    QVERIFY2(service->isolate(originalPlan,actor,sourceKey,nullptr,&receipt,&error),qPrintable(error));
    QVERIFY(staging->remove({job.artifactId,actor.subjectId,job.artifactSha256},&error));
    QVERIFY(!staging->verifyOwnership({job.artifactId,actor.subjectId,job.artifactSha256},allowed(),&error));

    // Drop the writer service and its SQL connection. This reader knows only
    // the target-protected sealed generation, not the source artifact or key.
    service.reset();repository.reset();
    auto reopened=MySqlPackageRecoveryIsolationRepository::connect(config,{},binding);
    QVERIFY(reopened);repository=reopened.takeValue();
    service=std::make_unique<PackageRecoveryIsolationService>(binding.instanceId,*staging,*jobs,*repository,*target,dependencies,keys,*authorization);
    const auto reconciled=service->reconcileInterrupted();QVERIFY(reconciled);QCOMPARE(reconciled.value(),quint64(0));
    PackageRecoveryStoredSourceService reader(binding.instanceId,*repository,*target,dependencies,keys,*authorization);
    const auto before=target->capture(allowed());QVERIFY(before);
    const auto chunks=scalar("SELECT COUNT(*) FROM recovery_chunks");
    const auto commands=scalar("SELECT COUNT(*) FROM control_commands");
    const auto audits=scalar("SELECT COUNT(*) FROM iam_administration_audit");
    PackageRecoveryStoredSource source;
    QVERIFY2(reader.analyse(job.jobId,actor,nullptr,&source,&error),qPrintable(error));
    QCOMPARE(source.job.state,PackageJobState::Isolated);
    QCOMPARE(source.job.rowVersion,receipt.job.rowVersion);
    QCOMPARE(source.generation.generationId,receipt.generation.generationId);
    QCOMPARE(source.generation.state,PackageRecoveryGenerationState::Sealed);
    QCOMPARE(source.generation.encryptedChunksSha256,receipt.generation.encryptedChunksSha256);
    QCOMPARE(PackageManifestCodec::encode(source.manifest),PackageManifestCodec::encode(sourceManifest));
    QVERIFY(validatePackageRecoveryCatalog(source.catalog,&error));
    QCOMPARE(source.catalog.catalogSha256,originalPlan.source.catalogSha256);
    quint64 records=0;
    for(const auto &participant:source.catalog.participants)records+=participant.recordCount;
    QCOMPARE(records,receipt.generation.expectedRecords);

    PackageRecoveryStoredPlan storedPlan;
    QVERIFY2(reader.createPlan(job.jobId,actor,nullptr,&storedPlan,&error),qPrintable(error));
    QCOMPARE(storedPlan.generationId,receipt.generation.generationId);
    QCOMPARE(storedPlan.generationRowVersion,receipt.generation.rowVersion);
    QCOMPARE(storedPlan.encryptedChunksSha256,receipt.generation.encryptedChunksSha256);
    QCOMPARE(storedPlan.plan.source.catalogSha256,source.catalog.catalogSha256);
    QVERIFY(!storedPlan.plan.executionEligible&&!storedPlan.plan.activationEligible);
    QVERIFY(storedPlan.plan.blockers.contains("RECOVERY_SQL_COMMIT_UNIMPLEMENTED"));
    PackageRecoveryCommitCheck checked;
    QVERIFY2(reader.checkBeforeCommit(storedPlan,actor,nullptr,&checked,&error),qPrintable(error));
    // Reuse that exact evidence under one exclusive connection. The old
    // source upload has already been removed and the source key is not passed.
    using namespace persistence::mysql::package_recovery;
    const PackageOperationAuthorizationRequest request{binding.instanceId,actor,InstancePackageOperation::BackupRestore,PackageAuthorizationStage::Commit,actor.subjectId};
    const auto grantReader=DeploymentInstanceGrantProvider::protectedFileReader(grantPath);
    const auto acquire=[&]{return ExclusiveTransaction::acquire(config,{},allowed(),{},recoverySqlAuthorization(request,grantReader,grants.grants[0].grantId));};
    {
        auto locked=acquire();QVERIFY(locked);
        const auto result=checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,storedPlan,dependencies,keys,allowed());
        QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));
        QVERIFY(result.value().evidenceCurrent&&result.value().inventoryUnchanged);
        QVERIFY(!result.value().executionEligible&&!result.value().activationEligible);
        QVERIFY(locked.value()->check(allowed()));QVERIFY(locked.value()->rollback());
    }
    // Every valid SQL mutation below is uncommitted on the held connection.
    // Failure must close it and roll back, keeping the sealed source reusable.
    const QStringList mutations{
        QStringLiteral("UPDATE recovery_chunks SET tag=REPEAT(0x00,16) WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1"),
        QStringLiteral("UPDATE recovery_generations SET immutable_header=0x7b7d WHERE generation_id=?"),
        QStringLiteral("UPDATE recovery_generations SET row_version=row_version+1 WHERE generation_id=?"),
        QStringLiteral("UPDATE package_jobs SET row_version=row_version+1 WHERE job_id=?"),
        QStringLiteral("UPDATE projects SET name=CONCAT(name,' altered') WHERE project_id='snapshot-a'")};
    for(const auto &mutation:mutations){
        auto locked=acquire();QVERIFY(locked);
        {QSqlQuery q(locked.value()->database());QVERIFY(q.prepare(mutation));
            if(mutation.contains(u'?'))q.addBindValue(mutation.contains(u"package_jobs")?job.jobId:storedPlan.generationId);
            QVERIFY(q.exec());QVERIFY(q.numRowsAffected()>0);}
        const auto result=checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,storedPlan,dependencies,keys,allowed());
        QVERIFY2(!result,qPrintable(mutation));QVERIFY(!locked.value()->check(allowed()));
    }
    {
        auto locked=acquire();QVERIFY(locked);
        auto stale=storedPlan;++stale.generationRowVersion;
        QVERIFY(!checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,stale,dependencies,keys,allowed()));
        QVERIFY(!locked.value()->check(allowed()));
    }
    {
        auto locked=acquire();QVERIFY(locked);
        QVERIFY(!checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,storedPlan,dependencies,keys,allowed(),nullptr,{},[&]{return storedPlan.plan.expiresAtUtc;}));
        QVERIFY(!locked.value()->check(allowed()));
    }
    const auto keyBefore=keys.value;keys.reads=0;
    keys.onRead=[&](int n){if(n==3)keys.value.key=QByteArray(32,'x');};
    {
        auto locked=acquire();QVERIFY(locked);
        QVERIFY(!checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,storedPlan,dependencies,keys,allowed()));
        QVERIFY(!locked.value()->check(allowed()));
    }
    keys.value=keyBefore;keys.onRead={};keys.reads=0;
    keys.onRead=[&](int n){if(n==3){grants.grants[0].enabled=false;QVERIFY(saveGrant());}};
    {
        auto locked=acquire();QVERIFY(locked);
        QVERIFY(!checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,storedPlan,dependencies,keys,allowed()));
        QVERIFY(!locked.value()->check(allowed()));
    }
    keys.onRead={};grants.grants[0].enabled=true;QVERIFY(saveGrant());keys.reads=0;
    bool cancel=false;keys.onRead=[&](int n){if(n==3)cancel=true;};
    {
        auto c=allowed();c.isCancelled=[&]{return cancel;};auto locked=acquire();QVERIFY(locked);
        QVERIFY(!checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,storedPlan,dependencies,keys,c));
        QVERIFY(!locked.value()->check(allowed()));
    }
    keys.onRead={};
    {
        auto locked=ExclusiveTransaction::acquire(config,{},allowed());QVERIFY(locked);
        QVERIFY(!checkLockedStoredPlan(*locked.value(),binding,request,grantReader,grants.grants[0].grantId,storedPlan,dependencies,keys,allowed()));
        QVERIFY(!locked.value()->check(allowed()));
    }
    QVERIFY2(reader.checkBeforeCommit(storedPlan,actor,nullptr,&checked,&error),qPrintable(error));
    QVERIFY(checked.evidenceCurrent);
    QVERIFY(!checked.executionEligible&&!checked.activationEligible);
    QVERIFY(checked.blockers.contains("RECOVERY_SQL_COMMIT_UNIMPLEMENTED"));
    auto stalePlan=storedPlan;++stalePlan.generationRowVersion;
    QVERIFY(!reader.checkBeforeCommit(stalePlan,actor,nullptr,&checked,&error));
    QVERIFY(!checked.evidenceCurrent&&!checked.executionEligible&&!checked.activationEligible);
    QVERIFY2(reader.checkBeforeCommit(storedPlan,actor,nullptr,&checked,&error),qPrintable(error));
    const auto after=target->capture(allowed());QVERIFY(after);
    QCOMPARE(after.value().configurationSha256,before.value().configurationSha256);
    QCOMPARE(after.value().identitySha256,before.value().identitySha256);
    QCOMPARE(after.value().authzVectorSha256,before.value().authzVectorSha256);
    QCOMPARE(scalar("SELECT COUNT(*) FROM recovery_chunks"),chunks);
    QCOMPARE(scalar("SELECT COUNT(*) FROM control_commands"),commands);
    QCOMPARE(scalar("SELECT COUNT(*) FROM iam_administration_audit"),audits);
    QCOMPARE(scalar("SELECT COUNT(*) FROM projects"),quint64(2));
}

void MySqlPackageRecoveryIsolationTest::reopenedSealedSourceRejectsTamperOwnerRevocationAndKeyChanges(){
    if(!available)QSKIP("Disposable fixture unavailable");
    PackageJob job;PackageRecoveryPlan plan;QString error;
    QVERIFY2(stage(&job,&plan,&error),qPrintable(error));
    PackageRecoveryIsolationReceipt receipt;
    QVERIFY2(service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error),qPrintable(error));
    QVERIFY(staging->remove({job.artifactId,actor.subjectId,job.artifactSha256},&error));
    auto reopened=MySqlPackageRecoveryIsolationRepository::connect(config,{},binding);QVERIFY(reopened);
    PackageRecoveryStoredSourceService reader(binding.instanceId,*reopened.value(),*target,dependencies,keys,*authorization);
    PackageRecoveryStoredSource source;
    QVERIFY2(reader.analyse(job.jobId,actor,nullptr,&source,&error),qPrintable(error));
    auto foreign=actor;foreign.subjectId="Global-user";
    QVERIFY(!reader.analyse(job.jobId,foreign,nullptr,&source,&error));
    QVERIFY(source.generation.generationId.isEmpty());QVERIFY(source.catalog.catalogSha256.isEmpty());
    PackageCancellationToken cancellation;cancellation.cancel();
    QVERIFY(!reader.analyse(job.jobId,actor,&cancellation,&source,&error));
    QVERIFY(source.catalog.catalogSha256.isEmpty());
    QVERIFY(reader.analyse(job.jobId,actor,nullptr,&source,&error));
    grants.grants[0].enabled=false;QVERIFY(saveGrant());
    const bool revokedAccepted=reader.analyse(job.jobId,actor,nullptr,&source,&error);
    grants.grants[0].enabled=true;QVERIFY(saveGrant());
    QVERIFY(!revokedAccepted);QVERIFY(source.generation.generationId.isEmpty());
    QVERIFY(source.catalog.catalogSha256.isEmpty());

    QSqlQuery packet(writer);
    packet.prepare("SELECT ciphertext,tag FROM recovery_chunks WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");
    packet.addBindValue(receipt.generation.generationId);QVERIFY(packet.exec()&&packet.next());
    const auto originalCiphertext=packet.value(0).toByteArray(),originalTag=packet.value(1).toByteArray();packet.finish();
    QVERIFY(!originalCiphertext.isEmpty());QCOMPARE(originalTag.size(),16);
    for(const auto &column:{QStringLiteral("ciphertext"),QStringLiteral("tag")}){
        const auto original=column==u"ciphertext"?originalCiphertext:originalTag;
        auto altered=original;altered[0]^=1;
        QSqlQuery update(writer);
        update.prepare(QStringLiteral("UPDATE recovery_chunks SET ")+column+QStringLiteral("=? WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1"));
        update.addBindValue(altered);update.addBindValue(receipt.generation.generationId);QVERIFY(update.exec());
        const bool accepted=reader.analyse(job.jobId,actor,nullptr,&source,&error);
        update.bindValue(0,original);QVERIFY(update.exec());
        QVERIFY(!accepted);QVERIFY(source.generation.generationId.isEmpty());QVERIFY(source.catalog.catalogSha256.isEmpty());
        QVERIFY2(reader.analyse(job.jobId,actor,nullptr,&source,&error),qPrintable(error));
    }
    QSqlQuery reorder(writer);
    reorder.prepare("UPDATE recovery_chunks SET record_ordinal=? WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");
    reorder.addBindValue(QVariant::fromValue(receipt.generation.expectedRecords+1));
    reorder.addBindValue(receipt.generation.generationId);QVERIFY(reorder.exec());
    const bool reorderedAccepted=reader.analyse(job.jobId,actor,nullptr,&source,&error);
    reorder.prepare("UPDATE recovery_chunks SET record_ordinal=1 WHERE generation_id=? AND record_ordinal=? AND chunk_index=1");
    reorder.addBindValue(receipt.generation.generationId);reorder.addBindValue(QVariant::fromValue(receipt.generation.expectedRecords+1));QVERIFY(reorder.exec());
    QVERIFY(!reorderedAccepted);QVERIFY(source.catalog.catalogSha256.isEmpty());
    QVERIFY2(reader.analyse(job.jobId,actor,nullptr,&source,&error),qPrintable(error));

    // Rotate after the initial key read, without relying on the number of
    // authorization boundaries used by the complete record scan.
    keys.reads=0;keys.onRead=[&](int count){if(count>1)keys.value.versionId="changed-during-stored-read";};
    const bool changedKeyAccepted=reader.analyse(job.jobId,actor,nullptr,&source,&error);
    keys.onRead={};keys.value.versionId="key-version-1";
    QVERIFY(!changedKeyAccepted);QVERIFY(source.generation.generationId.isEmpty());QVERIFY(source.catalog.catalogSha256.isEmpty());
    QVERIFY2(reader.analyse(job.jobId,actor,nullptr,&source,&error),qPrintable(error));
    bool revokedDuringRead=false,revocationWritten=false;
    keys.reads=0;keys.onRead=[&](int count){if(count>1&&!revokedDuringRead){revokedDuringRead=true;grants.grants[0].enabled=false;revocationWritten=saveGrant();}};
    const bool changedGrantAccepted=reader.analyse(job.jobId,actor,nullptr,&source,&error);
    keys.onRead={};grants.grants[0].enabled=true;QVERIFY(saveGrant());
    QVERIFY(revokedDuringRead&&revocationWritten);QVERIFY(!changedGrantAccepted);
    QVERIFY(source.generation.generationId.isEmpty());QVERIFY(source.catalog.catalogSha256.isEmpty());
    QVERIFY2(reader.analyse(job.jobId,actor,nullptr,&source,&error),qPrintable(error));
    QCOMPARE(source.generation.state,PackageRecoveryGenerationState::Sealed);
    QCOMPARE(source.job.state,PackageJobState::Isolated);
}

void MySqlPackageRecoveryIsolationTest::exactPacketReplayAndOrderedCasAreBoundedAndOwnerExact(){
    if(!available)QSKIP("Disposable fixture unavailable");PackageJob job;PackageRecoveryPlan plan;QString error;QVERIFY2(stage(&job,&plan,&error),qPrintable(error));PackageRecoveryIsolationLimits tiny;tiny.maximumGenerationPayloadBytes=1;auto bounded=MySqlPackageRecoveryIsolationRepository::connect(config,{},binding,tiny);QVERIFY(bounded);const auto oversized=bounded.value()->begin({initial(job,plan),job,context()},allowed());QVERIFY(!oversized);QCOMPARE(oversized.error().code,persistence::DbErrorCode::CapacityExceeded);const auto begin=repository->begin({initial(job,plan),job,context()},allowed());QVERIFY2(begin,begin?"":qPrintable(begin.error().diagnosticCode));auto g=begin.value().generation;auto packet=firstChunk(g);QVERIFY(validatePackageRecoveryEncryptedChunk(packet));
    PackageRecoveryIsolationAppend request{g.generationId,actor.subjectId,g.rowVersion,begin.value().job.rowVersion,packet};const auto appended=repository->append(request,allowed());QVERIFY2(appended,appended?"":qPrintable(appended.error().diagnosticCode));const auto replay=repository->append(request,allowed());QVERIFY(replay);QCOMPARE(replay.value().rowVersion,appended.value().rowVersion);
    auto tampered=request;tampered.chunk.tag[0]^=1;QVERIFY(!repository->append(tampered,allowed()));auto skip=request;skip.chunk.recordOrdinal=3;skip.expectedGenerationRowVersion=appended.value().rowVersion;QVERIFY(!repository->append(skip,allowed()));auto other=request;other.actorId="Global-user";auto denied=repository->append(other,allowed());QVERIFY(!denied);QCOMPARE(denied.error().code,persistence::DbErrorCode::NotFound);
    bool rejected=false;auto thread=std::unique_ptr<QThread>(QThread::create([&]{auto x=repository->append(request,allowed());rejected=!x&&x.error().code==persistence::DbErrorCode::ThreadViolation;}));thread->start();QVERIFY(thread->wait(5000));QVERIFY(rejected);QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM recovery_chunks WHERE generation_id='%1'").arg(g.generationId)),quint64(1));
    auto throwing=allowed();throwing.authorize=[](QString*)->bool{throw std::runtime_error("test");};auto callbackFailure=repository->append(request,throwing);QVERIFY(!callbackFailure);QCOMPARE(callbackFailure.error().diagnosticCode,QStringLiteral("CAPTURE_AUTHORIZATION_FAILED"));QVERIFY(repository->findByJob(job.jobId,actor.subjectId));
    bool wrongReadThread=false;auto readerThread=std::unique_ptr<QThread>(QThread::create([&]{auto result=repository->visitChunks(g.generationId,actor.subjectId,appended.value().rowVersion,allowed(),[](const auto&,QString*){return true;});wrongReadThread=!result&&result.error().code==persistence::DbErrorCode::ThreadViolation;}));readerThread->start();QVERIFY(readerThread->wait(5000));QVERIFY(wrongReadThread);
    auto thrownVisitor=repository->visitChunks(g.generationId,actor.subjectId,appended.value().rowVersion,allowed(),[](const auto&,QString*)->bool{throw std::runtime_error("test");});QVERIFY(!thrownVisitor);QCOMPARE(thrownVisitor.error().diagnosticCode,QStringLiteral("ISOLATION_CALLBACK_FAILED"));QVERIFY(repository->findByJob(job.jobId,actor.subjectId));
    PackageRecoveryIsolationSeal premature{g.generationId,actor.subjectId,appended.value().rowVersion,begin.value().job.rowVersion,QByteArray(64,'a'),context()};QVERIFY(!repository->seal(premature,allowed()));
    auto auditControl=allowed();int gates=0;auditControl.authorize=[&](QString*){return ++gates<3;};PackageRecoveryIsolationAbort abort{g.generationId,actor.subjectId,appended.value().rowVersion,begin.value().job.rowVersion,"RECOVERY_ISOLATION_CANCELLED",true,context()};QVERIFY(!repository->abort(abort,&auditControl));auto still=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(still&&still.value());QCOMPARE(still.value()->generation.state,PackageRecoveryGenerationState::Writing);QCOMPARE(still.value()->job.state,PackageJobState::Isolating);
    QVERIFY(sql("CREATE TRIGGER deny_isolation_cancel BEFORE INSERT ON iam_administration_audit FOR EACH ROW BEGIN IF NEW.action='package.isolation.cancelled' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test'; END IF; END"));const auto auditDenied=repository->abort(abort);QVERIFY(sql("DROP TRIGGER deny_isolation_cancel"));QVERIFY(!auditDenied);still=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(still&&still.value());QCOMPARE(still.value()->generation.state,PackageRecoveryGenerationState::Writing);QCOMPARE(still.value()->job.state,PackageJobState::Isolating);QVERIFY(repository->abort(abort));
}

void MySqlPackageRecoveryIsolationTest::lifecycleAuditFailureRollsBackBothJobAndGeneration(){
    if(!available)QSKIP("Disposable fixture unavailable");PackageJob job;PackageRecoveryPlan plan;QString error;QVERIFY2(stage(&job,&plan,&error),qPrintable(error));QVERIFY(sql("CREATE TRIGGER deny_isolation_begin BEFORE INSERT ON iam_administration_audit FOR EACH ROW BEGIN IF NEW.action='package.isolation.started' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test'; END IF; END"));
    auto denied=repository->begin({initial(job,plan),job,context()},allowed());QVERIFY(sql("DROP TRIGGER deny_isolation_begin"));QVERIFY(!denied);auto still=jobs->find(job.jobId,actor.subjectId);QVERIFY(still&&still.value());QCOMPARE(still.value()->state,PackageJobState::Staged);QVERIFY(repository->findByJob(job.jobId,actor.subjectId));QVERIFY(!repository->findByJob(job.jobId,actor.subjectId).value());
    QVERIFY(sql("CREATE TRIGGER deny_isolation_seal BEFORE INSERT ON iam_administration_audit FOR EACH ROW BEGIN IF NEW.action='package.isolation.sealed' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test'; END IF; END"));PackageRecoveryIsolationReceipt receipt;bool accepted=service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error);QVERIFY(sql("DROP TRIGGER deny_isolation_seal"));QVERIFY(!accepted);auto retained=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(retained&&retained.value());QCOMPARE(retained.value()->generation.state,PackageRecoveryGenerationState::Writing);QCOMPARE(retained.value()->job.state,PackageJobState::Isolating);QCOMPARE(retained.value()->generation.writtenRecords,retained.value()->generation.expectedRecords);QVERIFY(retained.value()->generation.encryptedChunksSha256.isEmpty());
    QVERIFY(sql("CREATE TRIGGER deny_isolation_startup BEFORE INSERT ON iam_administration_audit FOR EACH ROW BEGIN IF NEW.action='package.isolation.interrupted' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test'; END IF; END"));auto restart=repository->reconcileInterrupted();QVERIFY(sql("DROP TRIGGER deny_isolation_startup"));QVERIFY(!restart);retained=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(retained&&retained.value());QCOMPARE(retained.value()->generation.state,PackageRecoveryGenerationState::Writing);QCOMPARE(retained.value()->job.state,PackageJobState::Isolating);
    restart=repository->reconcileInterrupted();QVERIFY(restart);QCOMPARE(restart.value(),quint64(1));retained=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(retained&&retained.value());QCOMPARE(retained.value()->generation.state,PackageRecoveryGenerationState::Interrupted);QCOMPARE(retained.value()->job.state,PackageJobState::Interrupted);QVERIFY(retained.value()->generation.writtenChunks>0);
}

void MySqlPackageRecoveryIsolationTest::latestKeyTargetGrantAndReadbackTamperFailClosed(){
    if(!available)QSKIP("Disposable fixture unavailable");QString error;
    for(int failure=0;failure<3;++failure){PackageJob job;PackageRecoveryPlan plan;QVERIFY2(stage(&job,&plan,&error),qPrintable(error));keys.reads=0;keys.onRead=[&](int count){if(count!=4)return;if(failure==0)keys.value.versionId="changed-version";if(failure==1)QVERIFY(sql("UPDATE projects SET name='changed-during-isolation',row_version=row_version+1 WHERE project_id='snapshot-a'"));if(failure==2){grants.grants[0].enabled=false;QVERIFY(saveGrant());}};PackageRecoveryIsolationReceipt receipt;const bool success=service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error);keys.onRead={};keys.value.versionId="key-version-1";if(failure==1)QVERIFY(sql("UPDATE projects SET name='Project a new',row_version=2 WHERE project_id='snapshot-a'"));if(failure==2){grants.grants[0].enabled=true;QVERIFY(saveGrant());}QVERIFY(!success);QVERIFY(!receipt.isolatedDataPersisted);auto stored=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(stored&&stored.value());QCOMPARE(stored.value()->generation.state,PackageRecoveryGenerationState::Interrupted);QCOMPARE(stored.value()->job.state,PackageJobState::Interrupted);}
    // Rotate at the final SQL seal gate, after the complete readback and seal
    // packet scan. The committed metadata count determines the bounded scan
    // length; failed final authorization must roll back sealed/job/audit rows.
    { PackageJob tailJob;PackageRecoveryPlan tailPlan;QVERIFY2(stage(&tailJob,&tailPlan,&error),qPrintable(error));
      quint64 fullReads=0,packets=0;bool rotatedAtFinalGate=false;keys.onRead=[&](int){QSqlQuery progress(writer);progress.prepare("SELECT written_records,written_chunks FROM recovery_generations WHERE job_id=?");progress.addBindValue(tailJob.jobId);if(!progress.exec()||!progress.next()||progress.value(0).toULongLong()!=initial(tailJob,tailPlan).expectedRecords)return;packets=progress.value(1).toULongLong();if(++fullReads==2*packets+5){rotatedAtFinalGate=true;keys.value.versionId="rotated-at-seal-gate";}};
      PackageRecoveryIsolationReceipt tail;const bool accepted=service->isolate(tailPlan,actor,sourceKey,nullptr,&tail,&error);keys.onRead={};keys.value.versionId="key-version-1";QVERIFY(rotatedAtFinalGate);QVERIFY(!accepted);QCOMPARE(error,QStringLiteral("CAPTURE_AUTHORIZATION_REVOKED"));QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM iam_administration_audit WHERE subject_type='package_job' AND subject_id='%1'").arg(tailJob.jobId)),quint64(4));auto pending=repository->findByJob(tailJob.jobId,actor.subjectId);QVERIFY(pending&&pending.value());QCOMPARE(pending.value()->generation.state,PackageRecoveryGenerationState::Writing);QCOMPARE(pending.value()->job.state,PackageJobState::Isolating);QVERIFY(pending.value()->generation.encryptedChunksSha256.isEmpty());auto interrupted=repository->reconcileInterrupted();QVERIFY(interrupted);QCOMPARE(interrupted.value(),quint64(1)); }
    PackageJob job;PackageRecoveryPlan plan;QVERIFY2(stage(&job,&plan,&error),qPrintable(error));PackageRecoveryIsolationReceipt receipt;QVERIFY2(service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error),qPrintable(error));const auto id=receipt.generation.generationId;QSqlQuery q(writer);q.prepare("SELECT tag FROM recovery_chunks WHERE generation_id=? ORDER BY record_ordinal,chunk_index LIMIT 1");q.addBindValue(id);QVERIFY(q.exec()&&q.next());const auto original=q.value(0).toByteArray();q.finish();auto bad=original;bad[0]^=1;q.prepare("UPDATE recovery_chunks SET tag=? WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");q.addBindValue(bad);q.addBindValue(id);QVERIFY(q.exec());bool decryptFailed=false;auto visited=repository->visitChunks(id,actor.subjectId,receipt.generation.rowVersion,allowed(),[&](const PackageRecoveryEncryptedChunk&packet,QString*why){QByteArray plain;const bool valid=PackageRecoveryChunkCipher::decrypt(receipt.generation,packet,keys.value.key,&plain,why);plain.fill('\0');if(!valid)decryptFailed=true;return valid;});QVERIFY(!visited);QVERIFY(decryptFailed);q.prepare("UPDATE recovery_chunks SET tag=? WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");q.addBindValue(original);q.addBindValue(id);QVERIFY(q.exec());
}

void MySqlPackageRecoveryIsolationTest::startupInterruptsBothRowsAndBacksUpPartialCiphertext(){
    if(!available)QSKIP("Disposable fixture unavailable");PackageJob job;PackageRecoveryPlan plan;QString error;QVERIFY2(stage(&job,&plan,&error),qPrintable(error));auto started=repository->begin({initial(job,plan),job,context()},allowed());QVERIFY(started);auto first=firstChunk(started.value().generation);auto appended=repository->append({started.value().generation.generationId,actor.subjectId,started.value().generation.rowVersion,started.value().job.rowVersion,first},allowed());QVERIFY(appended);
    const auto snapshot=[&](PackageRecoveryGenerationState expected){auto native=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(native);quint64 headers=0,packets=0;auto capture=native.value()->captureInstance([&](QStringView participant,QByteArrayView payload,QString*why){if(participant!=u"project.recoveryGenerations")return true;const auto o=QJsonDocument::fromJson(payload.toByteArray()).object();if(o["recordType"]=="generation"){PackageRecoveryGenerationArchive archive;if(!PackageRecoveryGenerationPackageCodec::decodeGeneration(payload,&archive,why))return false;if(archive.original.generationId==started.value().generation.generationId){++headers;if(archive.original.state!=expected)return false;}}else{PackageRecoveryEncryptedChunk packet;if(!PackageRecoveryGenerationPackageCodec::decodeChunk(payload,&packet,why))return false;if(packet.generationId==started.value().generation.generationId)++packets;}return true;});QVERIFY2(capture,capture?"":qPrintable(capture.error().diagnosticCode));QCOMPARE(headers,quint64(1));QCOMPARE(packets,quint64(1));QCOMPARE(capture.value().tableCounts.size(),81);QVERIFY(capture.value().externalSecretRefs.contains(keys.value.reference));};
    snapshot(PackageRecoveryGenerationState::Writing);
    {QSqlQuery q(writer);q.prepare("UPDATE recovery_chunks SET participant_id='unknown.participant' WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");q.addBindValue(started.value().generation.generationId);QVERIFY(q.exec());auto native=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(native);auto rejected=native.value()->captureInstance([](QStringView,QByteArrayView,QString*){return true;});q.prepare("UPDATE recovery_chunks SET participant_id=? WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");q.addBindValue(first.participantId);q.addBindValue(started.value().generation.generationId);QVERIFY(q.exec());QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_SOURCE_RECORD_UNDECLARED"));}
    auto interrupted=jobs->reconcileInterrupted();QVERIFY(interrupted);QCOMPARE(interrupted.value(),quint64(1));auto stored=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(stored&&stored.value());QCOMPARE(stored.value()->job.state,PackageJobState::Interrupted);QCOMPARE(stored.value()->generation.state,PackageRecoveryGenerationState::Interrupted);QCOMPARE(stored.value()->generation.writtenChunks,quint64(1));snapshot(PackageRecoveryGenerationState::Interrupted);auto again=repository->reconcileInterrupted();QVERIFY(again);QCOMPARE(again.value(),quint64(0));
}
void MySqlPackageRecoveryIsolationTest::emptyAuthenticatedInstanceSealsWithFinalGateAndEmptyDigest(){
    if(!available)QSKIP("Disposable fixture unavailable");
    QString error;const auto previousPath=sourcePath;sourcePath=root.filePath("empty.pcspkg");
    PackageParticipantRegistry legacyRegistry;for(const auto &descriptor:registry.descriptors())if(descriptor.introducedSourceSchemaVersion<=36)QVERIFY(legacyRegistry.add(descriptor));
    auto cipher=EncryptedPackageCaptureWriter::open(sourcePath,sourceKey,legacyRegistry,{},&error);QVERIFY2(cipher,qPrintable(error));
    PackageManifest manifest;manifest.formatVersion=2;manifest.scope=PackageScope::Instance;manifest.packageType=PackageCoverage::FullBackup;manifest.packageId="empty-authenticated-instance";manifest.producerVersion="mysql-isolation-empty-test";manifest.sourceDeploymentId="authenticated-source-deployment";manifest.sourceIdentityDomainId="source-identity-domain";manifest.sourceSchemaVersion=36;manifest.exportBoundaryUtc=QDateTime::currentDateTimeUtc();manifest.security={true,"AES-256-GCM","test:ephemeral-key"};
    const auto empty=QCryptographicHash::hash(QByteArrayView{},QCryptographicHash::Sha256).toHex();manifest.identitySnapshot={0,0,0,empty,empty};manifest.entries=cipher->entries();
    for(const auto&d:legacyRegistry.descriptors())manifest.modules.append({d.participantId,productionPackageParticipantSchemaVersion(d,manifest.sourceSchemaVersion),true});
    for(const auto&e:manifest.entries)manifest.watermarks.append({e.participantId,{},{},{},0,0,empty});
    QVERIFY2(cipher->finish(manifest,&error),qPrintable(error));cipher.reset();
    PackageJob job;PackageRecoveryPlan plan;const bool staged=stage(&job,&plan,&error);sourcePath=previousPath;QVERIFY2(staged,qPrintable(error));
    PackageRecoveryIsolationReceipt receipt;QVERIFY2(service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error),qPrintable(error));
    QCOMPARE(receipt.job.state,PackageJobState::Isolated);QCOMPARE(receipt.generation.state,PackageRecoveryGenerationState::Sealed);QVERIFY(receipt.isolatedDataPersisted);QVERIFY(!receipt.liveDataInstalled&&!receipt.pendingRegistrationComplete&&!receipt.activationEligible);
    QCOMPARE(receipt.generation.expectedRecords,quint64(0));QCOMPARE(receipt.generation.expectedPayloadBytes,quint64(0));QCOMPARE(receipt.generation.writtenChunks,quint64(0));QCOMPARE(receipt.generation.encryptedChunksSha256,empty);
    QCOMPARE(scalar(QStringLiteral("SELECT COUNT(*) FROM iam_administration_audit WHERE subject_type='package_job' AND subject_id='%1'").arg(job.jobId)),quint64(5));
}

void MySqlPackageRecoveryIsolationTest::largeEngineeringOriginalCapturesIsolatesAndReopensAcrossMigratedSqlBoundary(){
    if(!available)QSKIP("Disposable fixture unavailable");
    QString error;
    QCOMPARE(scalar("SELECT COUNT(*) FROM powercommscada_schema_migrations WHERE logical_version=35"),quint64(1));
    auto pdf=largeBlankPdf();const auto pdfSha=QCryptographicHash::hash(pdf,QCryptographicHash::Sha256).toHex();
    const auto pdfBytes=pdf.size();
    QJsonObject drawing{{"fileId","large-pdf"},{"name","blank-large.pdf"},{"format","pdf"},
        {"contentBase64",QString::fromLatin1(pdf.toBase64())},{"sha256",QString::fromLatin1(pdfSha)},
        {"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
    pdf.clear();
    auto setup=emptyEngineeringSetup(u"large-source-project",u"auxiliary");setup["drawings"]=QJsonArray{drawing};
    const EngineeringSetupRecord original{"large-source-project","large-source-revision",1,QJsonDocument(setup).toJson(QJsonDocument::Compact)};
    QVERIFY2(validateEngineeringSetupRecord(original,&error),qPrintable(error));
    const auto typed=EngineeringSetupPackageCodec::encode(original);
    QVERIFY(typed.size()>16*1024*1024);QVERIFY(typed.size()<20*1024*1024);
    const auto typedSha=QCryptographicHash::hash(typed,QCryptographicHash::Sha256).toHex();
    QCryptographicHash participantHash(QCryptographicHash::Sha256);participantHash.addData(typed);participantHash.addData(QByteArrayView("\n",1));
    const auto participantSha=participantHash.result().toHex();
    // A separate, fully migrated disposable source avoids recursively including
    // the earlier lifecycle fixture's archived generations in this size test.
    // Both source and target use the normal migration runner, including 37.
    QVERIFY(sql("CREATE DATABASE powercommscada_package_snapshot_large_source CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"));
    auto sourceConfig=config;sourceConfig.databaseName="powercommscada_package_snapshot_large_source";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);
    MySqlMigrationOptions migration; migration.connection=sourceConfig;migration.actor="large-original-source";migration.backupConfirmed=true;
    const auto migrated=MySqlMigrationRunner::apply(migration,{},migrations.value());
    QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));QCOMPARE(migrated.value().versionAfter,quint64(37));
    auto sourceWriter=QSqlDatabase::addDatabase("QMYSQL","package-large-original-source");
    sourceWriter.setHostName(sourceConfig.host);sourceWriter.setPort(sourceConfig.port);sourceWriter.setDatabaseName(sourceConfig.databaseName);
    QVERIFY(sourceWriter.open("root",{}));
    {QSqlQuery q(sourceWriter);
        QVERIFY(q.exec("SET time_zone='+00:00'"));
        QVERIFY(q.exec("INSERT INTO projects VALUES('large-source-project','Large PDF source','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('large-source-revision','large-source-project',NULL,1,'draft','large original fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        q.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('large-source-revision',1,?)");
        q.addBindValue(original.setupJson);QVERIFY(q.exec());}
    sourceWriter.close();sourceWriter={};QSqlDatabase::removeDatabase("package-large-original-source");
    const auto largePath=root.filePath("large-engineering.pcspkg");
    auto capture=EncryptedPackageCaptureWriter::open(largePath,sourceKey,registry,{},&error);QVERIFY2(capture,qPrintable(error));
    auto native=MySqlPackageSnapshotRepository::connect(sourceConfig,{});QVERIFY(native);
    quint64 largeRecords=0;
    const auto captured=native.value()->captureInstance([&](QStringView id,QByteArrayView payload,QString*why){
        if(id==u"project.engineeringSetups"){
            ++largeRecords;
            if(payload.size()!=typed.size()||QCryptographicHash::hash(payload.toByteArray(),QCryptographicHash::Sha256).toHex()!=typedSha)return false;
        }
        return capture->append(id,payload,why);
    });
    QVERIFY(sql("DROP DATABASE powercommscada_package_snapshot_large_source"));
    QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(largeRecords,quint64(1));
    QCOMPARE(captured.value().sourceSchemaVersion,quint64(46));
    auto manifest=sourceManifest;manifest.packageId=captured.value().captureId;
    manifest.sourceSchemaVersion=quint32(captured.value().sourceSchemaVersion);manifest.exportBoundaryUtc=captured.value().boundaryUtc;
    manifest.projects=captured.value().projects;manifest.identitySnapshot=captured.value().identitySnapshot;
    manifest.watermarks=captured.value().watermarks;manifest.externalSecretRefs=captured.value().externalSecretRefs;
    manifest.entries=capture->entries();QVERIFY2(capture->finish(manifest,&error),qPrintable(error));capture.reset();
    const auto previousPath=sourcePath;sourcePath=largePath;PackageJob job;PackageRecoveryPlan plan;
    const bool staged=stage(&job,&plan,&error);sourcePath=previousPath;QVERIFY2(staged,qPrintable(error));
    const auto before=target->capture(allowed());QVERIFY(before);
    PackageRecoveryIsolationReceipt receipt;
    QVERIFY2(service->isolate(plan,actor,sourceKey,nullptr,&receipt,&error),qPrintable(error));
    QVERIFY(receipt.isolatedDataPersisted);QVERIFY(!receipt.liveDataInstalled&&!receipt.pendingRegistrationComplete&&!receipt.activationEligible);
    QSqlQuery chunks(writer);chunks.prepare("SELECT COUNT(*),MAX(record_bytes),MAX(chunk_count),MIN(record_sha256),MAX(record_sha256),MAX(OCTET_LENGTH(ciphertext)) FROM recovery_chunks WHERE generation_id=? AND participant_id='project.engineeringSetups'");
    chunks.addBindValue(receipt.generation.generationId);QVERIFY(chunks.exec()&&chunks.next());
    const auto expectedChunks=quint64((typed.size()+RecoveryChunkMaximumBytes-1)/RecoveryChunkMaximumBytes);
    QVERIFY(expectedChunks>16);QCOMPARE(chunks.value(0).toULongLong(),expectedChunks);
    QCOMPARE(chunks.value(1).toULongLong(),quint64(typed.size()));QCOMPARE(chunks.value(2).toULongLong(),expectedChunks);
    QCOMPARE(chunks.value(3).toByteArray(),typedSha);QCOMPARE(chunks.value(4).toByteArray(),typedSha);
    QCOMPARE(chunks.value(5).toULongLong(),quint64(RecoveryChunkMaximumBytes));chunks.finish();
    QVERIFY(staging->remove({job.artifactId,actor.subjectId,job.artifactSha256},&error));
    QVERIFY(!staging->verifyOwnership({job.artifactId,actor.subjectId,job.artifactSha256},allowed(),&error));
    auto reopened=MySqlPackageRecoveryIsolationRepository::connect(config,{},binding);QVERIFY(reopened);
    PackageRecoveryStoredSourceService reader(binding.instanceId,*reopened.value(),*target,dependencies,keys,*authorization);
    PackageRecoveryStoredSource stored;
    QVERIFY2(reader.analyse(job.jobId,actor,nullptr,&stored,&error),qPrintable(error));
    QCOMPARE(stored.catalog.catalogSha256,plan.source.catalogSha256);
    bool found=false;
    for(const auto &summary:stored.catalog.participants)if(summary.participantId==u"project.engineeringSetups"){
        found=true;QCOMPARE(summary.recordCount,quint64(1));QCOMPARE(summary.bytes,quint64(typed.size()+1));QCOMPARE(summary.contentSha256,participantSha);
    }
    QVERIFY(found);
    // Independently reconstruct all >16 SQL chunks and decode the original
    // typed record, checking the complete embedded PDF rather than its header.
    QByteArray readback;
    const auto visited=reopened.value()->visitChunks(receipt.generation.generationId,actor.subjectId,receipt.generation.rowVersion,allowed(),[&](const PackageRecoveryEncryptedChunk &chunk,QString*why){
        if(chunk.participantId!=u"project.engineeringSetups")return true;
        QByteArray plaintext;if(!PackageRecoveryChunkCipher::decrypt(receipt.generation,chunk,keys.value.key,&plaintext,why))return false;
        readback.append(plaintext);plaintext.fill('\0');return true;
    });
    QVERIFY2(visited,visited?"":qPrintable(visited.error().diagnosticCode));
    QCOMPARE(QCryptographicHash::hash(readback,QCryptographicHash::Sha256).toHex(),typedSha);
    EngineeringSetupRecord restored;
    QVERIFY2(EngineeringSetupPackageCodec::decode(readback,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
    QCOMPARE(restored.setupJson,original.setupJson);
    const auto restoredDrawing=QJsonDocument::fromJson(restored.setupJson).object()["drawings"].toArray().first().toObject();
    const auto restoredPdf=QByteArray::fromBase64(restoredDrawing["contentBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    QCOMPARE(restoredPdf.size(),pdfBytes);QCOMPARE(QCryptographicHash::hash(restoredPdf,QCryptographicHash::Sha256).toHex(),pdfSha);
    const auto after=target->capture(allowed());QVERIFY(after);
    QCOMPARE(after.value().configurationSha256,before.value().configurationSha256);
    QCOMPARE(after.value().identitySha256,before.value().identitySha256);
    QCOMPARE(after.value().authzVectorSha256,before.value().authzVectorSha256);
    QCOMPARE(scalar("SELECT COUNT(*) FROM project_engineering_setups"),quint64(0));
    PackageRecoveryStoredPlan largePlan;
    QVERIFY2(reader.createPlan(job.jobId,actor,nullptr,&largePlan,&error),qPrintable(error));
    // The held target catalog also reads all retained SQL generation/chunk
    // archives, including the actual >16 MiB record, on its own lock owner.
    const PackageOperationAuthorizationRequest request{binding.instanceId,actor,InstancePackageOperation::BackupRestore,PackageAuthorizationStage::Commit,actor.subjectId};
    auto locked=persistence::mysql::package_recovery::ExclusiveTransaction::acquire(config,{},allowed(),{},
        persistence::mysql::package_recovery::recoverySqlAuthorization(request,DeploymentInstanceGrantProvider::protectedFileReader(grantPath),grants.grants[0].grantId));
    QVERIFY2(locked,locked?"":qPrintable(locked.error().diagnosticCode));
    const auto inventory=locked.value()->captureTarget(binding,allowed());
    QVERIFY2(inventory,inventory?"":qPrintable(inventory.error().diagnosticCode));
    QCOMPARE(inventory.value().inventorySha256,after.value().inventorySha256);
    QCOMPARE(inventory.value().configurationSha256,after.value().configurationSha256);
    QCOMPARE(inventory.value().identitySha256,after.value().identitySha256);
    QCOMPARE(inventory.value().authzVectorSha256,after.value().authzVectorSha256);
    const auto lockedCheck=persistence::mysql::package_recovery::checkLockedStoredPlan(*locked.value(),binding,request,
        DeploymentInstanceGrantProvider::protectedFileReader(grantPath),grants.grants[0].grantId,largePlan,dependencies,keys,allowed());
    QVERIFY2(lockedCheck,lockedCheck?"":qPrintable(lockedCheck.error().diagnosticCode));
    QVERIFY(lockedCheck.value().evidenceCurrent&&lockedCheck.value().inventoryUnchanged);
    QVERIFY(!lockedCheck.value().executionEligible&&!lockedCheck.value().activationEligible);
    QVERIFY(locked.value()->rollback());
    qInfo().nospace()<<"Large engineering SQL evidence: typedBytes="<<typed.size()<<"; pdfBytes="<<pdfBytes<<"; chunks="<<expectedChunks;
}
void MySqlPackageRecoveryIsolationTest::cleanupTestCase(){service.reset();planning.reset();preparation.reset();repository.reset();target.reset();jobs.reset();staging.reset();authorization.reset();provider.reset();sessions.reset();identities.reset();if(writer.isValid()){writer.close();writer={};QSqlDatabase::removeDatabase("package-isolation-test-writer");}}
QTEST_GUILESS_MAIN(MySqlPackageRecoveryIsolationTest)
#include "test_mysql_package_recovery_isolation.moc"
