#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/app/ForwardConnectionJournal.h"
#include "powercommscada/app/ForwardNetworkJournal.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTest>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QUuid>
#include <QJsonArray>
#include <QFile>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSemaphore>
#include <future>
#include <vector>
using namespace powercommscada;
class TestMySqlSharedAudit:public QObject {
 Q_OBJECT
private slots:
 void connectionJournalPersistsAcrossRepositoryReconnect(){
    const auto name=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!name.startsWith("powercommscada_audit_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    persistence::mysql::MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=name;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const auto migrations=persistence::mysql::loadMySqlMigrations();QVERIFY(migrations);
    persistence::mysql::MySqlMigrationOptions options;options.connection=config;options.actor="connection-journal-test";options.backupConfirmed=true;
    QVERIFY(persistence::mysql::MySqlMigrationRunner::apply(options,password,migrations.value()));
    auto projects=persistence::mysql::MySqlProjectRepository::connect(config,password);QVERIFY(projects);
    project::Project project;project.projectId="connection-project";project.name="Connection observations";project.status=project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(project));
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;
    settings.mysql.databaseName=name;settings.mysql.username=config.username;settings.mysql.allowEmptyPassword=password.isEmpty();
    settings.mysql.passwordSecretRef="env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD";
    auto journal=app::createForwardConnectionJournal(settings,std::make_shared<app::EnvironmentSecretProvider>());
    const auto generation=journal->generation(),now=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QVERIFY(journal->observe(project.projectId,"","node-1",{app::ForwardNodeConnectionObservation::Status::Connected,11,QDateTime::fromString(now,Qt::ISODateWithMs)}));
    QVERIFY(journal->observe(project.projectId,"","node-1",{app::ForwardNodeConnectionObservation::Status::Disconnected,11,QDateTime::fromString(now,Qt::ISODateWithMs),integration::forward_::ForwardSessionCloseReason::TransportDisconnected}));
    journal->stop();QCOMPARE(journal->stats().committed,quint64(4));QCOMPARE(journal->stats().failed,quint64(0));journal.reset();
    auto reader=persistence::mysql::MySqlAuditRepository::connect(config,password);QVERIFY(reader);
    auto page=reader.value()->readPage({project.projectId,0,0,10});QVERIFY(page);QCOMPARE(page.value().records.size(),2);
    const auto &first=page.value().records[0].record;const auto &second=page.value().records[1].record;
    QCOMPARE(first.event.details["phase"].toString(),QString("connected"));QCOMPARE(second.event.details["phase"].toString(),QString("disconnected"));
    QCOMPARE(second.event.context.reasonCode,QString("transport_disconnected"));QCOMPARE(second.event.context.requestId,QString("epoch:11"));QCOMPARE(second.event.context.sourceId,generation);
    QVERIFY(identity::audit::AuditWriter::verify(first));QVERIFY(identity::audit::AuditWriter::verify(second));
    auto snapshot=persistence::mysql::MySqlPackageSnapshotRepository::connect(config,password);QVERIFY(snapshot);
    int archived=0;
    auto captured=snapshot.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString *) {
        if(participant!=u"identity.administrationAudit")return true;
        std::optional<project::IdentityAuditPackageRecord> restored;
        if(!project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored)||!restored)return false;
        if(restored->record.auditContext.sourceId==generation)++archived;
        return true;
    });
    QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(archived,4);
    const QString failureConnection="connection-journal-refusal";
    {auto db=QSqlDatabase::addDatabase("QMYSQL",failureConnection);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(name);QVERIFY(db.open(config.username,password));
     QSqlQuery sql(db);QVERIFY(sql.exec("CREATE TRIGGER journal_reject_insert BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='journal unavailable'"));
     auto failing=app::createForwardConnectionJournal(settings,std::make_shared<app::EnvironmentSecretProvider>());
     QTRY_VERIFY_WITH_TIMEOUT(failing->stats().stopped,5000);QCOMPARE(failing->stats().failed,quint64(1));QCOMPARE(failing->stats().committed,quint64(0));
     QCOMPARE(failing->stats().retries,quint64(2));QVERIFY(failing->stats().deliveryBlocked);
     QVERIFY(!failing->observe(project.projectId,"","node-1",{app::ForwardNodeConnectionObservation::Status::Connected,12,QDateTime::currentDateTimeUtc()}));
     QCOMPARE(failing->stats().rejected,quint64(1));failing->stop();QVERIFY(sql.exec("DROP TRIGGER journal_reject_insert"));db.close();}
    QSqlDatabase::removeDatabase(failureConnection);
 }
 void concurrentObservationWritersReconcileStableIds(){
    using namespace identity::audit;
    using namespace persistence::mysql;
    const auto name=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!name.startsWith("powercommscada_audit_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;
    config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName=name;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);
    MySqlMigrationOptions options;options.connection=config;options.actor="concurrent-audit";options.backupConfirmed=true;
    QVERIFY(MySqlMigrationRunner::apply(options,password,migrations.value()));
    const QString connection="concurrent-audit";
    const auto remove=qScopeGuard([&]{QSqlDatabase::removeDatabase(connection);});
    auto db=QSqlDatabase::addDatabase("QMYSQL",connection);
    db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(name);
    QVERIFY(db.open(config.username,password));
    QSqlQuery sql(db);
    // Widen the interval between probing the empty index range and the
    // actual INSERT. Both distinct startup events and duplicate replays race.
    QVERIFY(sql.exec("CREATE TRIGGER audit_pause_insert BEFORE INSERT ON iam_administration_audit "
                     "FOR EACH ROW DO SLEEP(0.2)"));
    const auto cleanup=qScopeGuard([&]{sql.exec("DROP TRIGGER audit_pause_insert");});
    AuditEvent e;e.actorId="scada-runtime";e.action="audit.journal";e.moduleId="diagnostics";
    e.subjectType="audit";e.subjectId="concurrent-journal";e.outcome="success";
    e.context.sourceId=e.subjectId;e.occurredAtUtc=QDateTime::currentDateTimeUtc();
    e.details={{"phase","started"},{"count",0}};
    for (const bool duplicate : {false,true}) {
        QSemaphore ready,release;
        std::vector<std::future<persistence::DbResult<quint64>>> results;
        for (int i=0;i<4;++i) {
            PreparedAuditEvent record;
            QVERIFY(AuditWriter::prepare(e,&record,nullptr,QStringLiteral("race-journal-%1").arg(duplicate?4:i)));
            results.push_back(std::async(std::launch::async,[&,record] {
                auto repository=MySqlAuditRepository::connect(config,password);
                ready.release();
                if (!repository) return persistence::DbResult<quint64>::failure(repository.error());
                if (!release.tryAcquire(1,10000)) return persistence::DbResult<quint64>::failure({});
                return repository.value()->appendPrepared(record);
            }));
        }
        const bool aligned=ready.tryAcquire(4,5000);
        release.release(4);
        QVERIFY(aligned);
        QSet<quint64> sequences;
        for (auto &result : results) {
            const auto delivered=result.get();
            QVERIFY2(delivered,delivered?"":qPrintable(delivered.error().diagnosticCode));
            sequences.insert(delivered.value());
        }
        QCOMPARE(sequences.size(),duplicate?1:4);
    }
    QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE source_id='concurrent-journal'"));
    QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),5);sql.finish();
 }
 void durableRetryReconcilesStableIdAndFullContent(){
#ifndef Q_OS_LINUX
    QSKIP("Durable audit spool is explicitly Linux-only");
#endif
    const auto name=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!name.startsWith("powercommscada_audit_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    persistence::mysql::MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=name;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    auto repository=persistence::mysql::MySqlAuditRepository::connect(config,password);QVERIFY(repository);
    identity::audit::AuditEvent e;e.actorId="anonymous";e.moduleId="security.authentication";e.action="identity.login.rejected";
    e.subjectType="session";e.subjectId="login";e.outcome="denied";e.occurredAtUtc=QDateTime::currentDateTimeUtc();e.context.sourceId="durable-retry-test";
    identity::audit::PreparedAuditEvent r;QVERIFY(identity::audit::AuditWriter::prepare(e,&r));
    const auto first=repository.value()->appendPrepared(r);QVERIFY(first);
    auto reconnect=persistence::mysql::MySqlAuditRepository::connect(config,password);QVERIFY(reconnect);
    const auto duplicate=reconnect.value()->appendPrepared(r);QVERIFY(duplicate);QCOMPARE(duplicate.value(),first.value());
    auto changed=e;changed.context.reasonCode="DIFFERENT_CONTENT";identity::audit::PreparedAuditEvent mismatch;
    QVERIFY(identity::audit::AuditWriter::prepare(changed,&mismatch,nullptr,r.stableId));
    const auto refused=reconnect.value()->appendPrepared(mismatch);QVERIFY(!refused);QCOMPARE(refused.error().code,persistence::DbErrorCode::Conflict);
    const QString connection="durable-audit-faults";
    {auto db=QSqlDatabase::addDatabase("QMYSQL",connection);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(name);QVERIFY(db.open(config.username,password));
     QSqlQuery sql(db);QVERIFY(sql.exec("CREATE TRIGGER durable_audit_refuse BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"));
     app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;
     settings.mysql.databaseName=name;settings.mysql.username=config.username;settings.mysql.allowEmptyPassword=password.isEmpty();settings.mysql.passwordSecretRef="env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD";
     const auto factory=app::createMySqlReliableAuditSinkFactory(settings,std::make_shared<app::EnvironmentSecretProvider>());
     QTemporaryDir directory;const app::AuditSpool::Options options{directory.path(),"test-instance","runtime",64*1024*1024};
     {app::AuditJournal journal(factory,options);QVERIFY(journal.append(e));QTRY_VERIFY(journal.stats().durablePending>=2);
      QTRY_VERIFY(journal.stats().deliveryBlocked);journal.stop();QCOMPARE(journal.stats().failed,quint64(0));QCOMPARE(journal.stats().durablePending,quint64(3));}
     QVERIFY(sql.exec("DROP TRIGGER durable_audit_refuse"));
     bool loseReceipt=true;
     {app::AuditJournal journal([&]()->app::AuditJournal::ReliableSink {
         auto sink=factory();return [&,sink=std::move(sink)](const auto &p){
             if(!sink)return app::AuditJournal::Delivery::Retry;
             const auto delivered=sink(p);if(loseReceipt&&delivered==app::AuditJournal::Delivery::Committed){loseReceipt=false;return app::AuditJournal::Delivery::Retry;}return delivered;
         };},options);
      QTRY_VERIFY_WITH_TIMEOUT(journal.stats().committed>=4,10000);journal.stop();QCOMPARE(journal.stats().committed,quint64(5));
      QVERIFY(journal.stats().retries>=1);QCOMPARE(journal.stats().pending,quint64(0));QCOMPARE(journal.stats().failed,quint64(0));}
     sql.prepare("SELECT COUNT(*),COUNT(DISTINCT audit_id) FROM iam_administration_audit WHERE source_id=?");sql.addBindValue(e.context.sourceId);
     QVERIFY(sql.exec());QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),2);QCOMPARE(sql.value(1).toInt(),2);
     sql.prepare("UPDATE iam_administration_audit SET actor_id='tampered' WHERE audit_id=?");sql.addBindValue(r.stableId);QVERIFY(sql.exec());
     const auto damaged=reconnect.value()->appendPrepared(r);QVERIFY(!damaged);QCOMPARE(damaged.error().code,persistence::DbErrorCode::InvalidData);
     sql.prepare("UPDATE iam_administration_audit SET actor_id='anonymous',detail_json='[]' WHERE audit_id=?");sql.addBindValue(r.stableId);QVERIFY(sql.exec());
     const auto invalidDetails=reconnect.value()->appendPrepared(r);QVERIFY(!invalidDetails);QCOMPARE(invalidDetails.error().code,persistence::DbErrorCode::InvalidData);
     sql.prepare("UPDATE iam_administration_audit SET detail_json='{}' WHERE audit_id=?");sql.addBindValue(r.stableId);QVERIFY(sql.exec());db.close();}
    QSqlDatabase::removeDatabase(connection);
 }
 void retentionIsAtomicIdempotentAndKeepsReplayEvidence(){
    using namespace identity::audit;using namespace persistence::mysql;
    const auto name=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!name.startsWith("powercommscada_audit_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=name;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="retention-test";options.backupConfirmed=true;
    QVERIFY(MySqlMigrationRunner::apply(options,password,migrations.value()));
    auto projects=MySqlProjectRepository::connect(config,password);QVERIFY(projects);
    project::Project p;p.projectId="retention-project";p.name="Retention";p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
    auto repository=MySqlAuditRepository::connect(config,password);QVERIFY(repository);
    AuditEvent e;e.projectId=p.projectId;e.actorId="system";e.action="network.test";e.moduleId="runtime";e.subjectType="channel";e.subjectId="channel-a";e.outcome="success";e.occurredAtUtc=QDateTime::currentDateTimeUtc().addDays(-40);
    PreparedAuditEvent first,second;QVERIFY(AuditWriter::prepare(e,&first,nullptr,"retention-original-a"));QVERIFY(AuditWriter::prepare(e,&second,nullptr,"retention-original-b"));
    const auto firstSeq=repository.value()->appendPrepared(first),secondSeq=repository.value()->appendPrepared(second);QVERIFY(firstSeq);QVERIFY(secondSeq);
    AuditRetentionArchive a;a.archiveId=QUuid::createUuid().toString(QUuid::WithoutBraces);a.targetSha256=MySqlAuditRepository::targetDigest(config);a.capturedAtUtc=QDateTime::currentDateTimeUtc();
    a.policy={true,{{"operation",0},{"event",180},{"security",0},{"performance",7},{"network",30},{"system",30}},200,0};
    a.scannedThrough=secondSeq.value();a.records={{firstSeq.value(),first,false},{secondSeq.value(),second,false}};
    const auto hash=[](const AuditRetentionArchive &v){return QCryptographicHash::hash(AuditRetention::encode(v),QCryptographicHash::Sha256).toHex();};
    const auto pin=hash(a);QVERIFY(!AuditRetention::encode(a).isEmpty());
    const QString connection="retention-faults";
    {auto db=QSqlDatabase::addDatabase("QMYSQL",connection);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(name);QVERIFY(db.open(config.username,password));QSqlQuery sql(db);
     QVERIFY(sql.exec("CREATE TRIGGER retention_refuse_delete BEFORE DELETE ON iam_administration_audit FOR EACH ROW BEGIN IF OLD.audit_id='retention-original-b' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='delete unavailable'; END IF; END"));
     QVERIFY(!repository.value()->retireArchived(a,pin,"operator-a"));
     QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE action='audit.retention.record'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
     QVERIFY(sql.exec("DROP TRIGGER retention_refuse_delete"));
     auto changed=a;changed.targetSha256=QByteArray(64,'0');QVERIFY(!repository.value()->retireArchived(changed,hash(changed),"operator-a"));
     changed=a;changed.policy.cleanupEnabled=false;QVERIFY(!repository.value()->retireArchived(changed,hash(changed),"operator-a"));
     QVERIFY(sql.exec("CREATE TEMPORARY TABLE audit_saved_original AS SELECT * FROM iam_administration_audit WHERE audit_id='retention-original-a'"));
     const auto removed=repository.value()->retireArchived(a,pin,"operator-a");QVERIFY2(removed,removed?"":qPrintable(removed.error().diagnosticCode));QCOMPARE(removed.value(),2);
     const auto repeated=repository.value()->retireArchived(a,pin,"operator-a");QVERIFY(repeated);QCOMPARE(repeated.value(),0);
     const auto retry=repository.value()->appendPrepared(first);QVERIFY(retry);QCOMPARE(retry.value(),firstSeq.value());
     QVERIFY(db.transaction());QVERIFY(sql.exec("UPDATE projects SET name='MustRollbackRetiredAudit' WHERE project_id='retention-project'"));
     const auto businessReplay=appendPreparedAuditWithinTransaction(db,first);QVERIFY(!businessReplay);QCOMPARE(businessReplay.error().code,persistence::DbErrorCode::Conflict);
     QVERIFY(db.rollback());QVERIFY(sql.exec("SELECT name FROM projects WHERE project_id='retention-project'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toString(),QString("Retention"));sql.finish();
#ifdef Q_OS_LINUX
     // A restored pre-cleanup disk copy must drain without resurrecting its payload.
     QTemporaryDir spoolDirectory;const app::AuditSpool::Options spoolOptions{spoolDirectory.path(),"retention-instance","runtime",64*1024*1024};
     {app::AuditSpool spool(spoolOptions);QVERIFY(spool.open());QCOMPARE(spool.put(first),app::AuditSpool::PutResult::Stored);}
     app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;
     settings.mysql.databaseName=name;settings.mysql.username=config.username;settings.mysql.allowEmptyPassword=password.isEmpty();settings.mysql.passwordSecretRef="env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD";
     app::AuditJournal restored(app::createMySqlReliableAuditSinkFactory(settings,std::make_shared<app::EnvironmentSecretProvider>()),spoolOptions);
     QTRY_VERIFY_WITH_TIMEOUT(restored.stats().committed>=2&&restored.stats().durablePending==0,10000);restored.stop();QCOMPARE(restored.stats().conflicts,quint64(0));
#endif
     auto different=first;different.event.context.reasonCode="DIFFERENT_CONTENT";QVERIFY(AuditWriter::prepare(different.event,&different,nullptr,first.stableId));
     const auto conflict=repository.value()->appendPrepared(different);QVERIFY(!conflict);QCOMPARE(conflict.error().code,persistence::DbErrorCode::Conflict);
     QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE audit_id IN ('retention-original-a','retention-original-b')"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
     // The runtime role is only allowed to read and append, not to retire.
     QVERIFY(sql.exec("CREATE USER 'retention_append_only'@'127.0.0.1' IDENTIFIED BY 'disposable-only'"));
     QVERIFY(sql.exec("GRANT SELECT,INSERT ON `"+name+"`.iam_administration_audit TO 'retention_append_only'@'127.0.0.1'"));
     const auto connections=QSqlDatabase::connectionNames();
     auto appendConfig=config;appendConfig.username="retention_append_only";
     appendConfig.connectOptions="MYSQL_OPT_RECONNECT=TRUE; mysql_opt_reconnect =1;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_RECONNECT";
     auto appendOnly=MySqlAuditRepository::connect(appendConfig,u"disposable-only");QVERIFY(appendOnly);
     int checked=0;
     for (const auto &id:QSqlDatabase::connectionNames()) {
         if (connections.contains(id)||!id.startsWith("powercommscada-audit-")) continue;
         QCOMPARE(QSqlDatabase::database(id,false).connectOptions(),QString("MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_RECONNECT=0"));
         ++checked;
     }
     QCOMPARE(checked,1);
     PreparedAuditEvent third;QVERIFY(AuditWriter::prepare(e,&third,nullptr,"retention-original-c"));
     const auto thirdSeq=appendOnly.value()->appendPrepared(third);QVERIFY(thirdSeq);
     const auto replay=appendOnly.value()->appendPrepared(third);QVERIFY(replay);QCOMPARE(replay.value(),thirdSeq.value());
     PreparedAuditEvent wrong;QVERIFY(AuditWriter::prepare(different.event,&wrong,nullptr,third.stableId));
     const auto mismatch=appendOnly.value()->appendPrepared(wrong);QVERIFY(!mismatch);QCOMPARE(mismatch.error().code,persistence::DbErrorCode::Conflict);
     const auto archived=appendOnly.value()->appendPrepared(first);QVERIFY(archived);QCOMPARE(archived.value(),firstSeq.value());
     const auto retiredMismatch=appendOnly.value()->appendPrepared(different);QVERIFY(!retiredMismatch);QCOMPARE(retiredMismatch.error().code,persistence::DbErrorCode::Conflict);
     // Even an exact original must not be acknowledged alongside its receipt.
     QVERIFY(sql.exec("INSERT INTO iam_administration_audit SELECT * FROM audit_saved_original"));
     const auto both=appendOnly.value()->appendPrepared(first);QVERIFY(!both);
     QCOMPARE(both.error().code,persistence::DbErrorCode::Conflict);
     QCOMPARE(both.error().diagnosticCode,QString("AUDIT_RETENTION_RECEIPT_CONFLICT"));
     QVERIFY(sql.exec("DELETE FROM iam_administration_audit WHERE audit_id='retention-original-a'"));
     auto denied=a;denied.records={{thirdSeq.value(),third,false}};denied.scannedThrough=thirdSeq.value();
     QVERIFY(!appendOnly.value()->retireArchived(denied,hash(denied),"operator-a"));
     QVERIFY(sql.exec("DROP USER 'retention_append_only'@'127.0.0.1'"));
     QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE action='audit.retention.record'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),2);sql.finish();
     // Tampering without updating the digest blocks the entire cleanup.
     QVERIFY(sql.exec("UPDATE iam_administration_audit SET reason_code='TAMPERED' WHERE audit_id='retention-original-c'"));
     QVERIFY(!repository.value()->retireArchived(denied,hash(denied),"operator-a"));
     QVERIFY(sql.exec("UPDATE iam_administration_audit SET reason_code='' WHERE audit_id='retention-original-c'"));
     // A lower auto-increment record may commit after another record was archived.
     QVERIFY(db.transaction());PreparedAuditEvent late;QVERIFY(AuditWriter::prepare(e,&late,nullptr,"retention-late-commit"));const auto lateSeq=appendPreparedAuditWithinTransaction(db,late);QVERIFY(lateSeq);
     PreparedAuditEvent higher;QVERIFY(AuditWriter::prepare(e,&higher,nullptr,"retention-higher-commit"));const auto higherSeq=repository.value()->appendPrepared(higher);QVERIFY(higherSeq);QVERIFY(higherSeq.value()>lateSeq.value());
     auto exact=a;exact.records={{higherSeq.value(),higher,false}};exact.scannedThrough=higherSeq.value();QVERIFY(repository.value()->retireArchived(exact,hash(exact),"operator-a"));
     QVERIFY(db.commit());const auto latePage=repository.value()->readPage({p.projectId,lateSeq.value()-1,lateSeq.value(),1,true});QVERIFY(latePage);QCOMPARE(latePage.value().records.size(),1);QCOMPARE(latePage.value().records[0].record.stableId,late.stableId);
     db.close();}
    QSqlDatabase::removeDatabase(connection);
    auto snapshot=MySqlPackageSnapshotRepository::connect(config,password);QVERIFY(snapshot);int receiptCount=0;
    const auto captured=snapshot.value()->captureInstance([&](QStringView id,QByteArrayView bytes,QString*){
        if(id!=u"identity.administrationAudit")return true;std::optional<project::IdentityAuditPackageRecord> decoded;
        if(!project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&decoded)||!decoded)return false;
        if(decoded->record.action==u"audit.retention.record")++receiptCount;return true;
    });QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(receiptCount,3);
 }
 void sampledNetworkJournalPersistsAndArchivesSafeFacts(){
    using namespace persistence::mysql;const auto name=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!name.startsWith("powercommscada_audit_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=name;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");const auto migrations=loadMySqlMigrations();QVERIFY(migrations);
    MySqlMigrationOptions options;options.connection=config;options.actor="network-journal-test";options.backupConfirmed=true;QVERIFY(MySqlMigrationRunner::apply(options,password,migrations.value()));
    auto projects=MySqlProjectRepository::connect(config,password);QVERIFY(projects);project::Project p;p.projectId="network-project";p.name="Network observations";p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
    app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=name;settings.mysql.username=config.username;
    settings.mysql.allowEmptyPassword=password.isEmpty();settings.mysql.passwordSecretRef="env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD";
    QTemporaryDir directory;app::AppConfig::AuditJournalSettings spool;spool.directory=directory.path();spool.instanceId="network-test-instance";
    auto journal=app::createForwardNetworkJournal(settings,std::make_shared<app::EnvironmentSecretProvider>(),spool);
    qint64 now=0;app::ForwardNetworkObservations observed([&](identity::audit::AuditEvent e){return journal->append(std::move(e));},[&]{return now;});
    QJsonObject channel{{"channelId","channel-a"},{"generation","9"},{"state","running"}};
    auto row=channel;row["receivedPoints"]="9007199254740993";row["submittedRequests"]="0";row["completedRequests"]="0";row["failedRequests"]="0";row["queuedRequests"]=0;row["lastReceiveTime"]=QJsonValue::Null;row["lastSubmitTime"]=QJsonValue::Null;row["udp"]=QJsonValue::Null;
    row["network"]=QJsonObject{{"protocol","iec104"},{"role","client"},{"receivedBytes","9007199254740993"},{"sentBytes","0"},{"reconnectCount","0"},{"errorCount","0"},
        {"timedOutRequests","0"},{"cancelledRequests","0"},{"droppedRequests","0"},{"inFlightRequests",0},{"lastErrorCode","none"}};
    QJsonObject b{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateBatch"},{"projectId",p.projectId},{"configRevision","network-revision"},
        {"nodeId","network-node"},{"instanceId","forward-instance"},{"sessionEpoch","7"},{"sequence","1"},{"requestId","11111111-2222-4333-8444-555555555555"},
        {"sampledTime",QJsonObject{{"seconds","-9223372036854775808"},{"nanos",999999999}}},{"channels",QJsonArray{channel}},{"runtimeStatistics",QJsonArray{row}}};
    QVERIFY(observed.observe(b,0));
    for(int i=1;i<=30;++i){now=i*2000;b["sequence"]=QString::number(i+1);auto n=row["network"].toObject();n["receivedBytes"]=QString::number(9007199254740993ULL+i);row["network"]=n;b["runtimeStatistics"]=QJsonArray{row};QVERIFY(observed.observe(b,0));}
    observed.invalidate(u"network-node",7,u"session_unavailable");journal->stop();QVERIFY(journal->stats().durable);QCOMPARE(journal->stats().failed,quint64(0));QCOMPARE(journal->stats().durablePending,quint64(0));
    QFile identityFile(directory.path()+"/network/identity.json");QVERIFY(identityFile.open(QIODevice::ReadOnly));QCOMPARE(QJsonDocument::fromJson(identityFile.readAll()).object()["journalId"],QJsonValue("network"));
    auto reader=MySqlAuditRepository::connect(config,password);QVERIFY(reader);const auto page=reader.value()->readPage({p.projectId,0,0,20});QVERIFY(page);QCOMPARE(page.value().records.size(),3);
    QCOMPARE(page.value().records[0].record.event.details["receivedBytes"],QJsonValue("9007199254740993"));
    QCOMPARE(page.value().records[1].record.event.details["receivedBytes"],QJsonValue("30"));QCOMPARE(page.value().records[1].record.event.action,QString("network.channel.window"));
    QCOMPARE(page.value().records[2].record.event.details["toState"],QJsonValue("unknown"));
    for(const auto &r:page.value().records){QVERIFY(identity::audit::AuditWriter::verify(r.record));QVERIFY(r.record.event.details.size()<=32);QCOMPARE(r.record.event.details["sampledNanos"],QJsonValue(999999999));}
    auto snapshot=MySqlPackageSnapshotRepository::connect(config,password);QVERIFY(snapshot);int capturedNetwork=0;
    const auto captured=snapshot.value()->captureInstance([&](QStringView id,QByteArrayView bytes,QString*){
        if(id!=u"identity.administrationAudit")return true;std::optional<project::IdentityAuditPackageRecord> restored;
        if(!project::IdentityAuditPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored)||!restored)return false;
        if(restored->record.projectId==p.projectId)++capturedNetwork;return true;
    });QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(capturedNetwork,3);
 }
 void boundedSharedPageIntegrityAndTransactionalRefusal(){
    const auto name=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!name.startsWith("powercommscada_audit_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("A disposable shared-audit MySQL database is required");
    persistence::mysql::MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=name;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const auto migrations=persistence::mysql::loadMySqlMigrations();QVERIFY(migrations);
    persistence::mysql::MySqlMigrationOptions options;options.connection=config;options.actor="shared-audit-test";options.backupConfirmed=true;
    const auto applied=persistence::mysql::MySqlMigrationRunner::apply(options,password,migrations.value());QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));
    QCOMPARE(applied.value().versionAfter,quint64(migrations.value().last().logicalVersion));
    auto projectRepo=persistence::mysql::MySqlProjectRepository::connect(config,password);QVERIFY(projectRepo);
    project::Project project;project.projectId="audit-project";project.name="Original";project.status=project::ProjectStatus::PendingActivation;
    QVERIFY(projectRepo.value()->create(project));
    auto repository=persistence::mysql::MySqlAuditRepository::connect(config,password);QVERIFY(repository);
    identity::audit::AuditEvent event;event.projectId=project.projectId;event.actorId="user-a";event.subjectType="project";event.subjectId=project.projectId;
    event.outcome="success";event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context.sourceId="test.worker";
    for(const auto &module:{"identity","equipment","alarm","project"}){event.moduleId=module;event.action=QString(module)+".test";QVERIFY(repository.value()->append(event));}
    auto first=repository.value()->readPage({project.projectId,0,0,1});QVERIFY(first);QCOMPARE(first.value().records.size(),1);QVERIFY(first.value().hasMore);
    const auto through=first.value().throughSequence;quint64 cursor=first.value().records.front().sequence;int count=1;
    event.action="project.after_snapshot";const auto after=repository.value()->append(event);QVERIFY(after);QVERIFY(after.value()>through);
    while(cursor<through){auto next=repository.value()->readPage({project.projectId,cursor,through,1});QVERIFY(next);if(next.value().records.isEmpty())break;
        QVERIFY(next.value().records.front().sequence>cursor);QVERIFY(identity::audit::AuditWriter::verify(next.value().records.front().record));cursor=next.value().records.front().sequence;++count;if(!next.value().hasMore)break;}
    QCOMPARE(count,4);
    const QString connection="shared-audit-refusal";
    {auto db=QSqlDatabase::addDatabase("QMYSQL",connection);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);QVERIFY(db.open(config.username,password));
     QSqlQuery sql(db);QVERIFY2(sql.exec("CREATE TRIGGER audit_reject_insert BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"),qPrintable(sql.lastError().text()));
     QVERIFY(db.transaction());QVERIFY(sql.exec("UPDATE projects SET name='MustRollback' WHERE project_id='audit-project'"));
     QVERIFY(!persistence::mysql::appendAuditWithinTransaction(db,event));QVERIFY(db.rollback());
     QVERIFY(sql.exec("DROP TRIGGER audit_reject_insert"));QVERIFY(sql.exec("SELECT name FROM projects WHERE project_id='audit-project'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toString(),QStringLiteral("Original"));
     QVERIFY(sql.exec("UPDATE iam_administration_audit SET reason_code='TAMPERED' WHERE project_id='audit-project'"));db.close();}
    QSqlDatabase::removeDatabase(connection);
    const auto damaged=repository.value()->readPage({project.projectId,0,through,1});QVERIFY(!damaged);QCOMPARE(damaged.error().diagnosticCode,QStringLiteral("AUDIT_INTEGRITY_FAILED"));
 }
};
QTEST_GUILESS_MAIN(TestMySqlSharedAudit)
#include "test_mysql_shared_audit.moc"
