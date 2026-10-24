#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/app/ForwardConnectionJournal.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTest>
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
     QVERIFY(!failing->observe(project.projectId,"","node-1",{app::ForwardNodeConnectionObservation::Status::Connected,12,QDateTime::currentDateTimeUtc()}));
     QCOMPARE(failing->stats().rejected,quint64(1));failing->stop();QVERIFY(sql.exec("DROP TRIGGER journal_reject_insert"));db.close();}
    QSqlDatabase::removeDatabase(failureConnection);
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
