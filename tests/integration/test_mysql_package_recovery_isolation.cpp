#include "powercommscada/persistence/mysql/MySqlPackageRecoveryIsolationRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageRecoveryTargetRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageJobRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/identity/Session.h"
#include "powercommscada/project/PackageRecoveryIsolationService.h"
#include "powercommscada/project/PackageImportPreparationService.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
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
    void exactPacketReplayAndOrderedCasAreBoundedAndOwnerExact();
    void lifecycleAuditFailureRollsBackBothJobAndGeneration();
    void latestKeyTargetGrantAndReadbackTamperFailClosed();
    void startupInterruptsBothRowsAndBacksUpPartialCiphertext();
    void emptyAuthenticatedInstanceSealsWithFinalGateAndEmptyDigest();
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
    const auto result=source.value()->captureInstance([&](QStringView id,QByteArrayView b,QString*why){return capture->append(id,b,why);});QVERIFY2(result,result?"":qPrintable(result.error().diagnosticCode));QCOMPARE(result.value().sourceSchemaVersion,quint64(37));
    sourceManifest.formatVersion=2;sourceManifest.scope=PackageScope::Instance;sourceManifest.packageType=PackageCoverage::FullBackup;sourceManifest.packageId=result.value().captureId;sourceManifest.producerVersion="mysql-isolation-test";sourceManifest.sourceDeploymentId="authenticated-source-deployment";sourceManifest.sourceIdentityDomainId="source-identity-domain";sourceManifest.sourceSchemaVersion=34;sourceManifest.exportBoundaryUtc=result.value().boundaryUtc;sourceManifest.security={true,"AES-256-GCM","test:ephemeral-key"};sourceManifest.projects=result.value().projects;sourceManifest.identitySnapshot=result.value().identitySnapshot;sourceManifest.watermarks=result.value().watermarks;sourceManifest.externalSecretRefs=result.value().externalSecretRefs;sourceManifest.externalSecretRefs.append("vault:unused-recovery-dependency");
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
    const auto snapshot=[&](PackageRecoveryGenerationState expected){auto native=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(native);quint64 headers=0,packets=0;auto capture=native.value()->captureInstance([&](QStringView participant,QByteArrayView payload,QString*why){if(participant!=u"project.recoveryGenerations")return true;const auto o=QJsonDocument::fromJson(payload.toByteArray()).object();if(o["recordType"]=="generation"){PackageRecoveryGenerationArchive archive;if(!PackageRecoveryGenerationPackageCodec::decodeGeneration(payload,&archive,why))return false;if(archive.original.generationId==started.value().generation.generationId){++headers;if(archive.original.state!=expected)return false;}}else{PackageRecoveryEncryptedChunk packet;if(!PackageRecoveryGenerationPackageCodec::decodeChunk(payload,&packet,why))return false;if(packet.generationId==started.value().generation.generationId)++packets;}return true;});QVERIFY2(capture,capture?"":qPrintable(capture.error().diagnosticCode));QCOMPARE(headers,quint64(1));QCOMPARE(packets,quint64(1));QCOMPARE(capture.value().tableCounts.size(),54);QVERIFY(capture.value().externalSecretRefs.contains(keys.value.reference));};
    snapshot(PackageRecoveryGenerationState::Writing);
    {QSqlQuery q(writer);q.prepare("UPDATE recovery_chunks SET participant_id='unknown.participant' WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");q.addBindValue(started.value().generation.generationId);QVERIFY(q.exec());auto native=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(native);auto rejected=native.value()->captureInstance([](QStringView,QByteArrayView,QString*){return true;});q.prepare("UPDATE recovery_chunks SET participant_id=? WHERE generation_id=? AND record_ordinal=1 AND chunk_index=1");q.addBindValue(first.participantId);q.addBindValue(started.value().generation.generationId);QVERIFY(q.exec());QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_SOURCE_RECORD_UNDECLARED"));}
    auto interrupted=jobs->reconcileInterrupted();QVERIFY(interrupted);QCOMPARE(interrupted.value(),quint64(1));auto stored=repository->findByJob(job.jobId,actor.subjectId);QVERIFY(stored&&stored.value());QCOMPARE(stored.value()->job.state,PackageJobState::Interrupted);QCOMPARE(stored.value()->generation.state,PackageRecoveryGenerationState::Interrupted);QCOMPARE(stored.value()->generation.writtenChunks,quint64(1));snapshot(PackageRecoveryGenerationState::Interrupted);auto again=repository->reconcileInterrupted();QVERIFY(again);QCOMPARE(again.value(),quint64(0));
}
void MySqlPackageRecoveryIsolationTest::emptyAuthenticatedInstanceSealsWithFinalGateAndEmptyDigest(){
    if(!available)QSKIP("Disposable fixture unavailable");
    QString error;const auto previousPath=sourcePath;sourcePath=root.filePath("empty.pcspkg");
    PackageParticipantRegistry legacyRegistry;for(const auto &descriptor:registry.descriptors())if(descriptor.introducedSourceSchemaVersion<=36)QVERIFY(legacyRegistry.add(descriptor));
    auto cipher=EncryptedPackageCaptureWriter::open(sourcePath,sourceKey,legacyRegistry,{},&error);QVERIFY2(cipher,qPrintable(error));
    PackageManifest manifest;manifest.formatVersion=2;manifest.scope=PackageScope::Instance;manifest.packageType=PackageCoverage::FullBackup;manifest.packageId="empty-authenticated-instance";manifest.producerVersion="mysql-isolation-empty-test";manifest.sourceDeploymentId="authenticated-source-deployment";manifest.sourceIdentityDomainId="source-identity-domain";manifest.sourceSchemaVersion=34;manifest.exportBoundaryUtc=QDateTime::currentDateTimeUtc();manifest.security={true,"AES-256-GCM","test:ephemeral-key"};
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
void MySqlPackageRecoveryIsolationTest::cleanupTestCase(){service.reset();planning.reset();preparation.reset();repository.reset();target.reset();jobs.reset();staging.reset();authorization.reset();provider.reset();sessions.reset();identities.reset();if(writer.isValid()){writer.close();writer={};QSqlDatabase::removeDatabase("package-isolation-test-writer");}}
QTEST_GUILESS_MAIN(MySqlPackageRecoveryIsolationTest)
#include "test_mysql_package_recovery_isolation.moc"
