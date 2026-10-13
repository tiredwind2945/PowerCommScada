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
