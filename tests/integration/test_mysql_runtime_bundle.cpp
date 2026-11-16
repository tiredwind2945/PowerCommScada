#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/DraftArtifactComposition.h"
#include "powercommscada/app/PartitionHistoryComposition.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/ForwardNodeTrustRuntime.h"
#include "powercommscada/app/ScopeRuntime.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/app/PublicationBatchService.h"
#include "powercommscada/persistence/mysql/MySqlPublicationBatchRepository.h"
#include "powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h"
#include "powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h"
#include "powercommscada/persistence/mysql/MySqlForwardingRepository.h"
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QTcpServer>
#include <powercomm/iec104/iec104server.h>
#include <QSslCertificate>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QScopeGuard>
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/RuntimeBundlePackageCodec.h"
#include "powercommscada/project/PublicationBatchPackageCodec.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/project/PublicationPreparationWorker.h"
#include "powercommscada/app/PublicationComposition.h"
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QRegularExpression>
#include <QTest>
#include "../support/FormalMixed104Receiver.h"

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
namespace {
// Disposable SQL identity fixture; this is not a login bypass in product code.
identity::CurrentSessionResult installPublisher(QSqlDatabase &db, const QString &projectId,
                                               const QString &userId,QString *rawToken=nullptr)
{
    const auto now = QDateTime::currentDateTimeUtc();
    identity::UserAccount user;
    user.userId = user.username = user.normalizedUsername = user.displayName = userId;
    user.authzVersion = 1;
    const auto issued = identity::SessionTokenService{}.issue(user, now);
    if (!issued) return {};
    if(rawToken)*rawToken=issued->rawToken;
    auto execute = [&](const QString &sql, const QVariantList &values) {
        QSqlQuery q(db); q.prepare(sql);
        for (const auto &v : values) q.addBindValue(v);
        if (q.exec()) return true;
        qWarning() << "Publisher fixture failed" << q.lastError().nativeErrorCode(); return false;
    };
    const auto role = userId + "-role";
    if (!execute("INSERT INTO iam_users VALUES(?,?,?,?,1,0,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))", {userId,userId,userId,userId})
        || !execute("INSERT INTO iam_project_users VALUES(?,?)", {projectId,userId})
        || !execute("INSERT INTO iam_roles VALUES(?,?,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))", {role,role})
        || !execute("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES(?,'human_user',?,?,?,'project',?,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))", {userId+"-binding",userId,role,projectId,projectId})) return {};
    if (!execute("INSERT INTO iam_password_credentials VALUES(?,?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",
        {userId,identity::PasswordHasher::algorithmId(),identity::PasswordHasher::formatVersion(),600000,
         QByteArray(16,'s'),QByteArray(32,'h'),QStringLiteral("identity.password.pepper.v1")})) return {};
    identity::RoleBinding binding;
    binding.subjectId=userId; binding.roleId=role; binding.projectId=projectId;
    binding.scopeType=identity::ScopeType::Project; binding.scopeId=projectId;
    for (const auto *permission : {"workspace.engineering.enter", "project.publish", "project.activate", "project.edit"}) {
        const auto key=QString::fromLatin1(permission);
        if (!execute("INSERT INTO iam_role_permissions VALUES(?,?,UTC_TIMESTAMP(6))", {role,key})) return {};
        binding.permissions.insert(key);
    }
    const auto &session=issued->record;
    if (!execute("INSERT INTO iam_sessions(session_id,user_id,token_hash,authz_version_at_issue,created_at,last_activity_at,idle_expires_at,absolute_expires_at,row_version) VALUES(?,?,?,1,?,?,?,?,1)",
        {session.sessionId,userId,session.tokenHash,session.createdAtUtc,session.lastActivityAtUtc,session.idleExpiresAtUtc,session.absoluteExpiresAtUtc})) return {};
    identity::CurrentSessionSuccess success;
    success.user=user; success.session=session; success.authorization.authzVersion=1;
    success.authorization.bindings.append(binding);
    return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,success,now};
}
}
class MySqlRuntimeBundleTest : public QObject {
    Q_OBJECT
private slots:
    void interruptedMigrationDoesNotReplayOrDropLegacyFk()
    {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_runtime_bundle_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Requires disposable MySQL");
        const auto scratch=database+"_interrupted";QVERIFY(scratch.size()<=64);
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto setup=QSqlDatabase::addDatabase("QMYSQL","bundle-migration-fixture");setup.setHostName(config.host);setup.setPort(config.port);setup.setDatabaseName(database);setup.setUserName(config.username);QVERIFY(setup.open());
        QSqlQuery admin(setup);QVERIFY(admin.exec("CREATE DATABASE `"+scratch+"` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs"));
        auto all=loadMySqlMigrations();QVERIFY(all);QVector<MigrationDefinition> earlier;std::optional<MigrationDefinition> partitionMigration;
        for(const auto &migration:all.value()){
            if(migration.logicalVersion<50)earlier.append(migration);
            else if(migration.logicalVersion==50)partitionMigration=migration;
        }
        QVERIFY(partitionMigration);const auto version50=*partitionMigration;QCOMPARE(version50.statements.size(),qsizetype(7));
        config.databaseName=scratch;MySqlMigrationOptions options;options.connection=config;options.actor="interruption-test";options.backupConfirmed=true;
        const auto migrated=MySqlMigrationRunner::apply(options,{},earlier);QVERIFY2(migrated,qPrintable(migrated?QString{}:migrated.error().diagnosticCode));
        auto partial=QSqlDatabase::addDatabase("QMYSQL","bundle-migration-partial");partial.setHostName(config.host);partial.setPort(config.port);partial.setDatabaseName(scratch);partial.setUserName(config.username);QVERIFY(partial.open());QSqlQuery q(partial);
        QVERIFY(q.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('legacy-project','legacy','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('legacy-revision','legacy-project',1,'draft','test',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('legacy-revision','legacy-node',1,'{}',REPEAT('a',64),1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at) VALUES('legacy-task','legacy-project','legacy-revision','legacy-node','actor','',1,1,REPEAT('a',64),1,'pending_authorization',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        for(int i=0;i<6;++i)QVERIFY2(q.exec(version50.statements[i]),qPrintable(q.lastError().text()));
        QVERIFY(q.exec("SELECT artifact_format,legacy_revision_id,legacy_node_id FROM project_publication_tasks WHERE publication_id='legacy-task'")&&q.next());QCOMPARE(q.value(0).toString(),QString("legacy"));QCOMPARE(q.value(1).toString(),QString("legacy-revision"));QCOMPARE(q.value(2).toString(),QString("legacy-node"));q.finish();
        QVERIFY(q.exec("INSERT INTO powercommscada_schema_migration_runs(run_id,logical_version,migration_id,checksum,started_at,started_by,run_status,recovery_action) VALUES('interrupted-test',50,'0050-partition-runtime',REPEAT('0',64),UTC_TIMESTAMP(6),'test','RUNNING','inspect')"));
        q.prepare("SELECT COUNT(*) FROM information_schema.referential_constraints WHERE constraint_schema=DATABASE() AND table_name='project_publication_tasks' AND constraint_name='fk_publication_artifact'");QVERIFY(q.exec()&&q.next());QCOMPARE(q.value(0).toInt(),1);q.finish();
        const auto refused=MySqlMigrationRunner::apply(options,{},all.value());QVERIFY(!refused);QCOMPARE(refused.error().diagnosticCode,QString("MYSQL_MIGRATION_50_RECOVERY_REQUIRED"));
        q.prepare("SELECT COUNT(*) FROM information_schema.referential_constraints WHERE constraint_schema=DATABASE() AND table_name='project_publication_tasks' AND constraint_name='fk_publication_artifact'");QVERIFY(q.exec()&&q.next());QCOMPARE(q.value(0).toInt(),1);q.finish();
        // In this disposable fixture, apply the final atomic statement to
        // prove a migrated legacy task retains its deletion protection.
        QVERIFY2(q.exec(version50.statements[6]),qPrintable(q.lastError().text()));
        q.prepare("SELECT COUNT(*) FROM information_schema.referential_constraints WHERE constraint_schema=DATABASE() AND table_name='project_publication_tasks' AND constraint_name IN ('fk_publication_legacy_artifact','fk_publication_bundle_artifact')");QVERIFY(q.exec()&&q.next());QCOMPARE(q.value(0).toInt(),2);q.finish();
        QVERIFY(!q.exec("DELETE FROM project_node_runtime_artifacts WHERE revision_id='legacy-revision' AND node_id='legacy-node'"));
        partial.close();partial=QSqlDatabase();QSqlDatabase::removeDatabase("bundle-migration-partial");
        QVERIFY(admin.exec("DROP DATABASE `"+scratch+"`"));admin.finish();setup.close();setup=QSqlDatabase();QSqlDatabase::removeDatabase("bundle-migration-fixture");
    }
    void singleModelCapacityMigrationPreservesAndExtendsConstraints()
    {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_runtime_bundle_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Requires disposable MySQL");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="single-capacity-test";options.backupConfirmed=true;
        QVector<MigrationDefinition> previous;for(const auto &migration:migrations.value())if(migration.logicalVersion<61)previous.append(migration);
        auto applied=MySqlMigrationRunner::apply(options,{},previous);QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));QCOMPARE(applied.value().versionAfter,quint64(60));
        auto db=QSqlDatabase::addDatabase("QMYSQL","single-model-capacity");db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());QSqlQuery q(db);
        QVERIFY(q.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('capacity-project','capacity','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('capacity-revision','capacity-project',1,'draft','test',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('capacity-revision','capacity-node',1,'{}',REPEAT('a',64),1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        applied=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));QCOMPARE(applied.value().versionAfter,quint64(61));
        QVERIFY(q.exec("SELECT model_json FROM project_node_runtime_artifacts WHERE revision_id='capacity-revision' AND node_id='capacity-node'")&&q.next());QCOMPARE(q.value(0).toByteArray(),QByteArray("{}"));
        QVERIFY2(q.exec("UPDATE project_node_runtime_artifacts SET model_json=REPEAT('x',52428800) WHERE revision_id='capacity-revision' AND node_id='capacity-node'"),qPrintable(q.lastError().text()));
        QVERIFY(q.exec("SELECT OCTET_LENGTH(model_json) FROM project_node_runtime_artifacts WHERE revision_id='capacity-revision' AND node_id='capacity-node'")&&q.next());QCOMPARE(q.value(0).toLongLong(),qint64(52428800));
        QVERIFY(q.exec("SELECT CHECK_CLAUSE FROM information_schema.CHECK_CONSTRAINTS WHERE CONSTRAINT_SCHEMA=DATABASE() AND CONSTRAINT_NAME='chk_node_runtime_model_size'")&&q.next());QVERIFY(q.value(0).toString().contains("268435456"));
        QVERIFY(q.exec("SELECT CHECK_CLAUSE FROM information_schema.CHECK_CONSTRAINTS WHERE CONSTRAINT_SCHEMA=DATABASE() AND CONSTRAINT_NAME='chk_recovery_chunk_record_bytes'")&&q.next());QVERIFY(q.value(0).toString().contains("402653184"));
        QVERIFY(q.exec("SELECT CHECK_CLAUSE FROM information_schema.CHECK_CONSTRAINTS WHERE CONSTRAINT_SCHEMA=DATABASE() AND CONSTRAINT_NAME='chk_recovery_chunk_indices'")&&q.next());QVERIFY(q.value(0).toString().contains("384"));
    }

    void publicationBundleBindingAndStaleSource()
    {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_runtime_bundle_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Requires disposable MySQL");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="bundle-publication-test";options.backupConfirmed=true;
        QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
        auto projects=MySqlProjectRepository::connect(config,{});auto revisions=MySqlProjectRevisionRepository::connect(config,{});auto channels=MySqlChannelRepository::connect(config,{});auto points=MySqlLogicalPointRepository::connect(config,{});auto tasks=MySqlPublicationTaskRepository::connect(config,{});
        QVERIFY(projects&&revisions&&channels&&points&&tasks);
        project::Project p;p.projectId="bundle-publication-project";p.name="bundle publication";p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
        project::ProjectRevision r;r.projectId=p.projectId;r.revisionId="bundle-publication-revision";QVERIFY(revisions.value()->createDraft(r,1,0));
        project::Channel c;c.projectId=p.projectId;c.revisionId=r.revisionId;c.channelId="channel";c.nodeId="node";c.protocolId="iec104";c.enabled=true;project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.port=2404;c.iec104Client=settings;QVERIFY(channels.value()->createInDraft(c,1));
        project::LogicalPoint point;point.projectId=p.projectId;point.revisionId=r.revisionId;point.pointId="point";point.name="point";point.iec104Inputs={{"binding","channel",1,1,true}};
        const auto created=points.value()->createBatchInDraft({point},2);QVERIFY(created);const auto version=created.value();
        const auto artifact=revisions.value()->prepareRuntimeBundle(r.revisionId,version,u"node",0);QVERIFY2(artifact,qPrintable(artifact?QString{}:artifact.error().diagnosticCode));
        const auto hint=tasks.value()->publicationSource(p.projectId,r.revisionId,u"node");QVERIFY2(hint,qPrintable(hint?QString{}:hint.error().diagnosticCode));QCOMPARE(hint.value().sourceRowVersion,version);
        project::PublicationTaskCreationRequest request;request.publicationId="bundle-publication-task";request.projectId=p.projectId;request.revisionId=r.revisionId;request.nodeId="node";request.sourceRowVersion=version;request.artifactRowVersion=1;request.activationRequired=true;
        const auto closed=tasks.value()->createPendingFromStoredForDispatch(request,u"test-actor");QVERIFY(!closed);QCOMPARE(closed.error().diagnosticCode,QString("PUBLICATION_BUNDLE_NOT_READY"));
        const auto noTask=tasks.value()->find(request.publicationId);QVERIFY(noTask&&!noTask.value());
        auto stale=request;stale.publicationId="bundle-stale-task";stale.artifactRowVersion=2;QVERIFY(!tasks.value()->createPendingFromStored(stale,u"test-actor"));
        auto authDb=QSqlDatabase::addDatabase("QMYSQL","bundle-create-authority");
        authDb.setHostName(config.host);authDb.setPort(config.port);authDb.setDatabaseName(database);authDb.setUserName(config.username);QVERIFY(authDb.open());
        auto publisher=installPublisher(authDb,p.projectId,"test-actor");QVERIFY(publisher.succeeded());
        using Budget=PowerComm::ForwardWire::RuntimeBundleBudget;
        Budget creationBudget(Budget::MaximumBytes);
        auto create=[&] {
            publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
            return tasks.value()->createPendingAuthorizedBounded(request,publisher,creationBudget);
        };
        auto assertAbsent=[&] {
            const auto missing=tasks.value()->find(request.publicationId);
            return missing && !missing.value() && creationBudget.snapshot().leases==0;
        };
        auto occupied=creationBudget.tryAcquire(Budget::MaximumBytes);QVERIFY(occupied);
        const auto exhausted=create();QVERIFY(!exhausted);QCOMPARE(exhausted.error().diagnosticCode,QString("PUBLICATION_BUNDLE_BUDGET_EXHAUSTED"));occupied.reset();QVERIFY(assertAbsent());
        auto split=publisher;auto binding=split.success->authorization.bindings[0];
        split.success->authorization.bindings[0].permissions.remove("project.activate");binding.permissions={"project.activate"};split.success->authorization.bindings.append(binding);
        QVERIFY(!tasks.value()->createPendingAuthorizedBounded(request,split,creationBudget));QVERIFY(assertAbsent());
        QSqlQuery authSql(authDb);
        // Cached permission and session snapshots are deliberately left valid.
        QVERIFY(authSql.exec("DELETE FROM iam_role_permissions WHERE role_id='test-actor-role' AND permission_key='project.activate'"));
        const auto revoked=create();QVERIFY(!revoked);QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);QVERIFY(assertAbsent());
        QVERIFY(authSql.exec("INSERT INTO iam_role_permissions VALUES('test-actor-role','project.activate',UTC_TIMESTAMP(6))"));
        QVERIFY(authSql.exec("UPDATE iam_sessions SET revoked_at=UTC_TIMESTAMP(6),revoke_reason='isolated_test' WHERE user_id='test-actor'"));
        QVERIFY(!create());QVERIFY(assertAbsent());
        QVERIFY(authSql.exec("UPDATE iam_sessions SET revoked_at=NULL,revoke_reason=NULL WHERE user_id='test-actor'"));
        // Inject an authority loss after the first locked authorization check.
        QVERIFY(authSql.exec("CREATE TRIGGER bundle_create_revoke AFTER INSERT ON project_publication_tasks FOR EACH ROW UPDATE iam_sessions SET revoked_at=UTC_TIMESTAMP(6),revoke_reason='isolated_test' WHERE user_id='test-actor'"));
        const auto lateRevoked=create();QVERIFY(!lateRevoked);QCOMPARE(lateRevoked.error().code,DbErrorCode::PermissionDenied);QVERIFY(assertAbsent());
        QVERIFY(authSql.exec("DROP TRIGGER bundle_create_revoke"));
        QVERIFY(authSql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE subject_id='bundle-publication-task'")&&authSql.next());QCOMPARE(authSql.value(0).toInt(),0);authSql.finish();
        QVERIFY(authSql.exec("CREATE TRIGGER bundle_create_audit_failure BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated audit failure'"));
        QVERIFY(!create());QVERIFY(assertAbsent());QVERIFY(authSql.exec("DROP TRIGGER bundle_create_audit_failure"));
        const auto task=create();QVERIFY2(task,qPrintable(task?QString{}:task.error().diagnosticCode));
        QCOMPARE(task.value().artifactFormat,QString("bundle_v1"));QCOMPARE(task.value().status,project::PublicationTaskStatus::PendingAuthorization);
        QCOMPARE(creationBudget.snapshot().leases,qsizetype(0));
        const auto duplicate=create();QVERIFY(!duplicate);QCOMPARE(duplicate.error().code,DbErrorCode::Conflict);
        auto reopened=MySqlPublicationTaskRepository::connect(config,{});QVERIFY(reopened);
        const auto recovered=reopened.value()->find(request.publicationId);QVERIFY(recovered&&recovered.value());QCOMPARE(*recovered.value(),task.value());
        const auto active=projects.value()->findById(p.projectId);QVERIFY(active&&active.value());QVERIFY(active.value()->activeRevisionId.isEmpty());
        authSql.finish();authDb.close();authDb=QSqlDatabase();QSqlDatabase::removeDatabase("bundle-create-authority");
        const auto source=tasks.value()->loadCurrentSource(request.publicationId);QVERIFY2(source,qPrintable(source?QString{}:source.error().diagnosticCode));QVERIFY(source.value().runtimeBundle);QCOMPARE(source.value().task.modelSha256,task.value().modelSha256);
        const auto legacyClosed=tasks.value()->loadCurrentLegacyDispatchSource(request.publicationId,project::PublicationTaskStatus::PendingAuthorization);
        QVERIFY(!legacyClosed);QCOMPARE(legacyClosed.error().diagnosticCode,QString("PUBLICATION_BUNDLE_NOT_READY"));
        using PowerComm::ForwardWire::RuntimeBundleBudget;
        RuntimeBundleBudget tooSmall(RuntimeBundleBudget::MaximumBytes-1);
        QVERIFY(!tasks.value()->loadCurrentSourceBounded(request.publicationId,project::PublicationTaskStatus::PendingAuthorization,tooSmall));
        RuntimeBundleBudget budget(RuntimeBundleBudget::MaximumBytes);
        {
            const auto bounded=tasks.value()->loadCurrentSourceBounded(request.publicationId,project::PublicationTaskStatus::PendingAuthorization,budget);
            QVERIFY2(bounded,qPrintable(bounded?QString{}:bounded.error().diagnosticCode));
            QVERIFY(bounded.value().runtimeBundle);QVERIFY(budget.owns(bounded.value().runtimeBundle->publicationLease));
            QVERIFY(!tasks.value()->loadCurrentSourceBounded(request.publicationId,project::PublicationTaskStatus::PendingAuthorization,budget));
        }
        QCOMPARE(budget.snapshot().leases,qsizetype(0));
        project::PublicationBundleStamp stamp;stamp.publicationId=request.publicationId;stamp.taskStatus=task.value().status;stamp.taskRowVersion=task.value().rowVersion;
        stamp.projectRowVersion=source.value().projectRowVersion;stamp.sourceRowVersion=task.value().sourceRowVersion;stamp.artifactRowVersion=task.value().artifactRowVersion;
        stamp.manifestSha256=task.value().modelSha256;stamp.planSha256=artifact.value().bundle.manifest.planSha256;
        QVERIFY(tasks.value()->verifyBundleStamp(stamp));auto staleStamp=stamp;++staleStamp.taskRowVersion;QVERIFY(!tasks.value()->verifyBundleStamp(staleStamp));
        auto backup=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(backup);int bindings=0;
        const auto captured=backup.value()->captureInstance([&](QStringView participant,QByteArrayView payload,QString*){
            if(participant!=u"project.publicationBundleBindings")return true;
            ++bindings;std::optional<project::PublicationBundleBindingRecord> binding;
            return project::RuntimeBundlePackageCodec::decodeBinding(payload,&binding,project::ProjectPackageImportMode::BackupRestore)&&binding&&binding->publicationId==request.publicationId&&binding->manifestSha256==task.value().modelSha256;
        });
        QVERIFY2(captured,qPrintable(captured?QString{}:captured.error().diagnosticCode));QCOMPARE(bindings,1);
        auto db=QSqlDatabase::addDatabase("QMYSQL","bundle-publication-corruption");db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);db.setUserName(config.username);QVERIFY(db.open());
        QSqlQuery update(db);update.prepare("UPDATE project_publication_bundle_bindings SET plan_sha256=? WHERE publication_id=?");update.addBindValue(QByteArray(64,'0'));update.addBindValue(request.publicationId);QVERIFY(update.exec());
        QVERIFY(!tasks.value()->loadCurrentSource(request.publicationId));QVERIFY(!tasks.value()->verifyBundleStamp(stamp));
        update.prepare("UPDATE project_publication_bundle_bindings SET plan_sha256=? WHERE publication_id=?");update.addBindValue(artifact.value().bundle.manifest.planSha256);update.addBindValue(request.publicationId);QVERIFY(update.exec());
        QVERIFY(tasks.value()->loadCurrentSource(request.publicationId));
        update.prepare("DELETE FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=? AND block_index=0");update.addBindValue(r.revisionId);update.addBindValue("node");QVERIFY(update.exec());
        QVERIFY(!tasks.value()->loadCurrentSource(request.publicationId));
        update.prepare("INSERT INTO project_runtime_bundle_blocks(revision_id,node_id,block_index,block_bytes,block_sha256) VALUES(?,?,0,?,?)");update.addBindValue(r.revisionId);update.addBindValue("node");update.addBindValue(artifact.value().bundle.blocks[0]);update.addBindValue(artifact.value().bundle.manifest.blocks[0].sha256);QVERIFY(update.exec());
        QVERIFY(tasks.value()->loadCurrentSource(request.publicationId));
        update.prepare("DELETE FROM project_publication_bundle_bindings WHERE publication_id=?");update.addBindValue(request.publicationId);QVERIFY(update.exec());
        QVERIFY(!tasks.value()->loadCurrentSource(request.publicationId));
        update.prepare("INSERT INTO project_publication_bundle_bindings(publication_id,manifest_sha256,plan_sha256) VALUES(?,?,?)");update.addBindValue(request.publicationId);update.addBindValue(task.value().modelSha256);update.addBindValue(artifact.value().bundle.manifest.planSha256);QVERIFY(update.exec());
        // Simulate an unknown activation; a leased source and matching version
        // are required even for a read-only rejection of a wrong observation.
        update.prepare("UPDATE project_publication_tasks SET task_status='actual_unknown',row_version=row_version+1 WHERE publication_id=?");update.addBindValue(request.publicationId);QVERIFY(update.exec());
        const auto closedUnknown=tasks.value()->loadCurrentLegacyDispatchSource(request.publicationId,project::PublicationTaskStatus::ActualUnknown);
        QVERIFY(!closedUnknown);QCOMPARE(closedUnknown.error().diagnosticCode,QString("PUBLICATION_BUNDLE_NOT_READY"));
        {
            const auto unknown=tasks.value()->loadReconciliationSourceBounded(request.publicationId,budget);
            QVERIFY2(unknown,qPrintable(unknown?QString{}:unknown.error().diagnosticCode));
            auto unknownStamp=stamp;unknownStamp.taskStatus=project::PublicationTaskStatus::ActualUnknown;
            unknownStamp.taskRowVersion=unknown.value().task.rowVersion;
            QVERIFY(tasks.value()->verifyBundleStamp(unknownStamp));
            auto staleUnknown=unknownStamp;++staleUnknown.taskRowVersion;
            QVERIFY(!tasks.value()->verifyBundleStamp(staleUnknown));
            RuntimeBundleBudget otherBudget(RuntimeBundleBudget::MaximumBytes);
            QVERIFY(!tasks.value()->reconcileObservedBundle(unknownStamp,otherBudget,
                unknown.value().runtimeBundle->publicationLease,false,u"wrong-revision",u"wrong-publication",QByteArray(64,'0')));
            QVERIFY(!tasks.value()->reconcileObservedBundle(staleUnknown,budget,
                unknown.value().runtimeBundle->publicationLease,false,u"wrong-revision",u"wrong-publication",QByteArray(64,'0')));
            QVERIFY(!tasks.value()->reconcileObservedBundle(unknownStamp,budget,
                unknown.value().runtimeBundle->publicationLease,false,u"wrong-revision",u"wrong-publication",QByteArray(64,'0')));
            const auto stillUnknown=tasks.value()->find(request.publicationId);QVERIFY(stillUnknown&&stillUnknown.value());
            QCOMPARE(stillUnknown.value()->status,project::PublicationTaskStatus::ActualUnknown);
        }
        QCOMPARE(budget.snapshot().leases,qsizetype(0));
        update.prepare("UPDATE project_publication_tasks SET task_status='pending_authorization',row_version=row_version+1 WHERE publication_id=?");update.addBindValue(request.publicationId);QVERIFY(update.exec());
        // This fixture creates the committed SQL state directly; it exercises
        // the reader, not node activation or the real publication commit.
        QVERIFY(!tasks.value()->loadCommittedBundleBounded(request.publicationId,budget));
        QVERIFY(db.transaction());
        update.prepare("UPDATE project_revisions SET revision_status='published',row_version=row_version+1 WHERE revision_id=?");update.addBindValue(r.revisionId);QVERIFY(update.exec());
        update.prepare("UPDATE projects SET project_status='active',active_revision_id=?,row_version=row_version+1 WHERE project_id=?");update.addBindValue(r.revisionId);update.addBindValue(p.projectId);QVERIFY(update.exec());
        update.prepare("UPDATE project_publication_tasks SET task_status='completed',row_version=row_version+1 WHERE publication_id=?");update.addBindValue(request.publicationId);QVERIFY(update.exec());
        QVERIFY(db.commit());
        update.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,1,?)");
        update.addBindValue(r.revisionId);update.addBindValue(QByteArrayLiteral("{\"scheme\":\"forward\"}"));QVERIFY(update.exec());
        auto catalog=MySqlRuntimeCatalogRepository::connect(config,{});QVERIFY(catalog);
        // Null/default first cursors must bind the empty string, not SQL NULL.
        const auto firstPage=catalog.value()->partitionPage(p.projectId,{});
        QVERIFY(firstPage&&firstPage.value());QCOMPARE(firstPage.value()->points.size(),1);
        QVERIFY(catalog.value()->verifyBaseline(firstPage.value()->project));
        update.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id=?");
        update.addBindValue(QByteArrayLiteral("{\"scheme\":\"central\"}"));update.addBindValue(r.revisionId);QVERIFY(update.exec());
        const auto cachedPage=catalog.value()->partitionPage(p.projectId,{});QVERIFY(cachedPage&&cachedPage.value());
        const auto changedSetup=catalog.value()->verifyBaseline(firstPage.value()->project);
        QVERIFY(!changedSetup);QCOMPARE(changedSetup.error().code,DbErrorCode::Conflict);
        update.prepare("DELETE FROM project_engineering_setups WHERE revision_id=?");update.addBindValue(r.revisionId);QVERIFY(update.exec());
        QVERIFY(!catalog.value()->verifyBaseline(firstPage.value()->project));
        auto absentCatalog=MySqlRuntimeCatalogRepository::connect(config,{});QVERIFY(absentCatalog);
        const auto absentPage=absentCatalog.value()->partitionPage(p.projectId,{});QVERIFY(absentPage&&absentPage.value());
        QVERIFY(absentCatalog.value()->verifyBaseline(absentPage.value()->project));
        update.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,1,?)");
        update.addBindValue(r.revisionId);update.addBindValue(QByteArrayLiteral("{\"scheme\":\"forward\"}"));QVERIFY(update.exec());
        QVERIFY(!absentCatalog.value()->verifyBaseline(absentPage.value()->project));
        QVERIFY(catalog.value()->verifyBaseline(firstPage.value()->project));
        QCOMPARE(firstPage.value()->points.first().pointId,point.pointId);
        QCOMPARE(firstPage.value()->points.first().sourceStatus,QString("active"));
        const auto searched=catalog.value()->partitionPage(p.projectId,{},u"POINT");
        QVERIFY(searched&&searched.value());QCOMPARE(searched.value()->points.size(),1);
        const auto literal=catalog.value()->partitionPage(p.projectId,{},u"%");
        QVERIFY(literal&&literal.value());QVERIFY(literal.value()->points.isEmpty());
        const auto exact=catalog.value()->partitionPage(p.projectId,{}, {},point.pointId);
        QVERIFY(exact&&exact.value());QCOMPARE(exact.value()->points.size(),1);
        const auto exhaustedPage=catalog.value()->partitionPage(p.projectId,point.pointId);
        QVERIFY(exhaustedPage&&exhaustedPage.value());QVERIFY(exhaustedPage.value()->points.isEmpty());
        const auto blockedStartup=tasks.value()->activeRevisions({p.projectId});
        QVERIFY(!blockedStartup);QCOMPARE(blockedStartup.error().diagnosticCode,QString("PUBLICATION_ACTIVE_BUNDLE_NOT_READY"));
        QVERIFY(update.exec("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) VALUES('legacy-startup-project','legacy startup','pending_activation',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(update.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('legacy-startup-revision','legacy-startup-project',1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(update.exec("UPDATE projects SET project_status='active',active_revision_id='legacy-startup-revision' WHERE project_id='legacy-startup-project'"));
        const auto legacyStartup=tasks.value()->activeRevisions({QStringLiteral("legacy-startup-project")});
        QVERIFY(legacyStartup);QCOMPARE(legacyStartup.value().value("legacy-startup-project"),QString("legacy-startup-revision"));
        project::PublicationCommittedBundleStamp committedStamp;
        {
            const auto committed=tasks.value()->loadCommittedBundleBounded(request.publicationId,budget);
            QVERIFY2(committed,qPrintable(committed?QString{}:committed.error().diagnosticCode));
            QCOMPARE(committed.value().task.status,project::PublicationTaskStatus::Completed);
            QCOMPARE(committed.value().revisionRowVersion,version+1);
            QVERIFY(budget.owns(committed.value().runtimeBundle->publicationLease));
            committedStamp.publicationId=request.publicationId;
            committedStamp.taskRowVersion=committed.value().task.rowVersion;
            committedStamp.projectRowVersion=committed.value().projectRowVersion;
            committedStamp.revisionRowVersion=committed.value().revisionRowVersion;
            committedStamp.sourceRowVersion=version;
            committedStamp.artifactRowVersion=committed.value().runtimeBundle->rowVersion;
            committedStamp.manifestSha256=committed.value().task.modelSha256;
            committedStamp.planSha256=committed.value().runtimeBundle->bundle.manifest.planSha256;
            QVERIFY(tasks.value()->verifyCommittedBundleStamp(committedStamp));
            auto staleCommitted=committedStamp;++staleCommitted.taskRowVersion;
            QVERIFY(!tasks.value()->verifyCommittedBundleStamp(staleCommitted));
            QVERIFY(!tasks.value()->loadCommittedBundleBounded(request.publicationId,budget));
        }
        QCOMPARE(budget.snapshot().leases,qsizetype(0));
        update.prepare("UPDATE project_publication_bundle_bindings SET plan_sha256=? WHERE publication_id=?");update.addBindValue(QByteArray(64,'0'));update.addBindValue(request.publicationId);QVERIFY(update.exec());
        QVERIFY(!tasks.value()->loadCommittedBundleBounded(request.publicationId,budget));
        QVERIFY(!tasks.value()->verifyCommittedBundleStamp(committedStamp));
        update.prepare("UPDATE project_publication_bundle_bindings SET plan_sha256=? WHERE publication_id=?");update.addBindValue(artifact.value().bundle.manifest.planSha256);update.addBindValue(request.publicationId);QVERIFY(update.exec());
        update.prepare("DELETE FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=? AND block_index=0");update.addBindValue(r.revisionId);update.addBindValue("node");QVERIFY(update.exec());
        QVERIFY(!tasks.value()->loadCommittedBundleBounded(request.publicationId,budget));
        update.prepare("INSERT INTO project_runtime_bundle_blocks(revision_id,node_id,block_index,block_bytes,block_sha256) VALUES(?,?,0,?,?)");update.addBindValue(r.revisionId);update.addBindValue("node");update.addBindValue(artifact.value().bundle.blocks[0]);update.addBindValue(artifact.value().bundle.manifest.blocks[0].sha256);QVERIFY(update.exec());
        QVERIFY(tasks.value()->loadCommittedBundleBounded(request.publicationId,budget));
        update.prepare("UPDATE project_revisions SET row_version=row_version+1 WHERE revision_id=?");update.addBindValue(r.revisionId);QVERIFY(update.exec());
        QVERIFY(!tasks.value()->loadCommittedBundleBounded(request.publicationId,budget));
        QVERIFY(!tasks.value()->verifyCommittedBundleStamp(committedStamp));
        db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase("bundle-publication-corruption");
        // The production creation entry also serves existing legacy projects.
        const auto currentProject=projects.value()->findById(p.projectId);QVERIFY(currentProject&&currentProject.value());
        const auto currentRevision=revisions.value()->findById(r.revisionId);QVERIFY(currentRevision&&currentRevision.value());
        project::ProjectRevision legacyDraft;legacyDraft.projectId=p.projectId;
        legacyDraft.revisionId="legacy-compatible-draft";legacyDraft.basedOnRevisionId=r.revisionId;
        const auto draft=revisions.value()->createDraft(legacyDraft,currentProject.value()->rowVersion,currentRevision.value()->rowVersion);
        QVERIFY2(draft,qPrintable(draft?QString{}:draft.error().diagnosticCode));
        integration::forward_::FrameworkAppRuntimeModelBuilder builder;
        project::DraftRuntimeModelService models(*revisions.value(),builder);
        const auto model=models.buildForNode(legacyDraft.revisionId,draft.value().rowVersion,u"node");QVERIFY(model);
        auto artifacts=MySqlNodeRuntimeArtifactRepository::connect(config,{});QVERIFY(artifacts);
        const auto legacyArtifact=artifacts.value()->saveFromDraft(model.value(),0);QVERIFY(legacyArtifact);
        auto legacyRequest=request;legacyRequest.publicationId="legacy-compatible-task";
        legacyRequest.revisionId=legacyDraft.revisionId;legacyRequest.sourceRowVersion=draft.value().rowVersion;
        legacyRequest.expectedActualRevision=r.revisionId;legacyRequest.activationRequired=false;
        publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
        const auto legacyTask=tasks.value()->createPendingAuthorizedBounded(legacyRequest,publisher,creationBudget);
        QVERIFY2(legacyTask,qPrintable(legacyTask?QString{}:legacyTask.error().diagnosticCode));
        QCOMPARE(legacyTask.value().artifactFormat,QString("legacy"));
        QCOMPARE(legacyTask.value().status,project::PublicationTaskStatus::PendingAuthorization);
        const auto legacySource=tasks.value()->loadCurrentLegacyDispatchSource(legacyRequest.publicationId,project::PublicationTaskStatus::PendingAuthorization);
        QVERIFY2(legacySource,qPrintable(legacySource?QString{}:legacySource.error().diagnosticCode));
        project::PublicationLegacyStamp legacyStamp{legacyRequest.publicationId,legacyTask.value().status,
            legacyTask.value().rowVersion,legacySource.value().projectRowVersion,legacyTask.value().sourceRowVersion,
            legacyTask.value().artifactRowVersion,legacyTask.value().modelSha256};
        QVERIFY(tasks.value()->verifyLegacyStamp(legacyStamp));
        auto staleLegacy=legacyStamp;++staleLegacy.projectRowVersion;QVERIFY(!tasks.value()->verifyLegacyStamp(staleLegacy));
        staleLegacy=legacyStamp;++staleLegacy.taskRowVersion;QVERIFY(!tasks.value()->verifyLegacyStamp(staleLegacy));
        staleLegacy=legacyStamp;staleLegacy.modelSha256=QByteArray(64,'0');QVERIFY(!tasks.value()->verifyLegacyStamp(staleLegacy));
        {
            auto inspect=QSqlDatabase::addDatabase("QMYSQL","legacy-reconcile-fixture");
            inspect.setHostName(config.host);inspect.setPort(config.port);inspect.setDatabaseName(database);inspect.setUserName(config.username);QVERIFY(inspect.open());
            QSqlQuery sql(inspect);
            QVERIFY(sql.exec("UPDATE project_publication_tasks SET task_status='actual_unknown',row_version=row_version+1 WHERE publication_id='legacy-compatible-task'"));
            const auto summary=tasks.value()->loadLegacyReconciliationSource(legacyRequest.publicationId);
            QVERIFY2(summary,qPrintable(summary?QString{}:summary.error().diagnosticCode));
            QVERIFY(summary.value().reconciliationMetadataOnly);QVERIFY(summary.value().artifact.modelJson.isEmpty());
            QCOMPARE(summary.value().artifact.modelSha256,legacyTask.value().modelSha256);
            QVERIFY(sql.exec("UPDATE project_node_runtime_artifacts SET row_version=row_version+1 WHERE revision_id='legacy-compatible-draft' AND node_id='node'"));
            QVERIFY(!tasks.value()->loadLegacyReconciliationSource(legacyRequest.publicationId));
            QVERIFY(sql.exec("UPDATE project_node_runtime_artifacts SET row_version=row_version-1 WHERE revision_id='legacy-compatible-draft' AND node_id='node'"));
            QVERIFY(sql.exec("UPDATE project_publication_tasks SET task_status='pending_authorization',row_version=row_version-1 WHERE publication_id='legacy-compatible-task'"));
            sql.finish();inspect.close();
        }
        QSqlDatabase::removeDatabase("legacy-reconcile-fixture");
        auto staleCancel=publisher;staleCancel.evaluatedAtUtc=QDateTime::currentDateTimeUtc().addSecs(-3);
        QVERIFY(!tasks.value()->cancelPendingAuthorized(legacyRequest,staleCancel));
        publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
        auto wrongProject=legacyRequest;wrongProject.projectId="other-project";
        QVERIFY(!tasks.value()->cancelPendingAuthorized(wrongProject,publisher));
        QVERIFY(!tasks.value()->cancelPendingAuthorized(request,publisher)); // completed tasks stay intact
        auto cancelDb=QSqlDatabase::addDatabase("QMYSQL","cancel-authority");
        cancelDb.setHostName(config.host);cancelDb.setPort(config.port);cancelDb.setDatabaseName(database);cancelDb.setUserName(config.username);QVERIFY(cancelDb.open());
        QSqlQuery cancelSql(cancelDb);
        QVERIFY(cancelSql.exec("DELETE FROM iam_role_permissions WHERE role_id='test-actor-role' AND permission_key='project.publish'"));
        publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
        QVERIFY(!tasks.value()->cancelPendingAuthorized(legacyRequest,publisher)); // SQL rechecks snapshot authorization
        QVERIFY(cancelSql.exec("INSERT INTO iam_role_permissions VALUES('test-actor-role','project.publish',UTC_TIMESTAMP(6))"));
        publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
        const auto cancelled=tasks.value()->cancelPendingAuthorized(legacyRequest,publisher);
        QVERIFY2(cancelled,qPrintable(cancelled?QString{}:cancelled.error().diagnosticCode));
        QCOMPARE(cancelled.value().status,project::PublicationTaskStatus::Expired);
        QCOMPARE(cancelled.value().rowVersion,legacyTask.value().rowVersion+1);
        const auto again=tasks.value()->cancelPendingAuthorized(legacyRequest,publisher);QVERIFY(again);
        QCOMPARE(again.value().rowVersion,cancelled.value().rowVersion);
        const auto afterCancel=revisions.value()->findById(legacyDraft.revisionId);QVERIFY(afterCancel&&afterCancel.value());
        QCOMPARE(afterCancel.value()->rowVersion,draft.value().rowVersion);
        QVERIFY(!tasks.value()->transition(legacyRequest.publicationId,project::PublicationTaskStatus::PendingAuthorization,project::PublicationTaskStatus::Preparing,legacyTask.value().rowVersion));
        cancelSql.finish();cancelDb.close();cancelDb=QSqlDatabase();QSqlDatabase::removeDatabase("cancel-authority");

    }
    void forwardSingleModelSourceCapacity()
    {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if (!database.startsWith("powercommscada_runtime_bundle_")
            || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
            QSKIP("Requires a disposable runtime_bundle MySQL database");
        MySqlProbeConfig config; config.host="127.0.0.1";
        config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
        config.databaseName=database;config.username="root";
        auto migrations=loadMySqlMigrations();QVERIFY(migrations);
        MySqlMigrationOptions options;options.connection=config;options.actor="single-model-capacity-test";options.backupConfirmed=true;
        const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY(migrated);
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);
        auto revisions=MySqlProjectRevisionRepository::connect(config,{});QVERIFY(revisions);
        project::Project p;p.projectId="single-model-project";p.name="单体容量隔离测试";
        p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
        project::ProjectRevision r;r.projectId=p.projectId;r.revisionId="single-model-draft";
        QVERIFY(revisions.value()->createDraft(r,1,0));
        auto channels=MySqlChannelRepository::connect(config,{});QVERIFY(channels);
        project::Channel channel;channel.projectId=p.projectId;channel.revisionId=r.revisionId;
        channel.channelId="channel";channel.nodeId="node";channel.protocolId="iec104";channel.enabled=true;
        project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.port=2404;
        channel.iec104Client=settings;QVERIFY(channels.value()->createInDraft(channel,1));
        {
            auto db=QSqlDatabase::addDatabase("QMYSQL","single-model-capacity-fixture");
            db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName(config.username);QVERIFY(db.open());
            QSqlQuery query(db);
            auto insertPoints=[&](int begin,int end) {
                for(int first=begin;first<end;first+=1000){
                    QStringList values;
                    for(int i=first;i<qMin(first+1000,end);++i)
                        values.append(QString("('single-model-draft','p%1','single_point','Point','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'[{\"bindingId\":\"b%1\",\"channelId\":\"channel\",\"ioa\":%2,\"typeId\":1,\"enabled\":true}]')").arg(i,6,10,QChar('0')).arg(i+1));
                    if(!query.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES "+values.join(',')))return false;
                }
                return true;
            };
            QVERIFY2(insertPoints(0,40001),qPrintable(query.lastError().text()));
            const auto original=revisions.value()->loadDraftRuntimeModelSource(r.revisionId);
            QVERIFY(!original);QCOMPARE(original.error().diagnosticCode,QString("MODEL_SOURCE_POINT_LIMIT"));
            QVERIFY(query.exec("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('single-model-draft',1,'{\"scheme\":\"forward\"}')"));
            {const auto forward=revisions.value()->loadDraftRuntimeModelSource(r.revisionId);QVERIFY2(forward,qPrintable(forward?QString{}:forward.error().diagnosticCode));QCOMPARE(forward.value().points.size(),qsizetype(40001));}
            {
                integration::forward_::FrameworkAppRuntimeModelBuilder builder;
                project::DraftRuntimeModelService service(*revisions.value(),builder);
                const auto model=service.buildForNode(r.revisionId,2,u"node");
                QVERIFY2(model,qPrintable(model?QString{}:model.error().diagnosticCode));
                QVERIFY(!model.value().modelJson.isEmpty());
            }
            QVERIFY2(insertPoints(40001,168744),qPrintable(query.lastError().text()));
            {
                integration::forward_::FrameworkAppRuntimeModelBuilder builder;
                project::DraftRuntimeModelService service(*revisions.value(),builder);
                const auto model=service.buildForNode(r.revisionId,2,u"node");
                QVERIFY2(model,qPrintable(model?QString{}:model.error().diagnosticCode));
                QVERIFY(!model.value().modelJson.isEmpty());
            }
            QVERIFY2(insertPoints(168744,200000),qPrintable(query.lastError().text()));
            {const auto forward=revisions.value()->loadDraftRuntimeModelSource(r.revisionId);QVERIFY2(forward,qPrintable(forward?QString{}:forward.error().diagnosticCode));QCOMPARE(forward.value().points.size(),qsizetype(200000));}
            QVERIFY(insertPoints(200000,200001));
            const auto overflow=revisions.value()->loadDraftRuntimeModelSource(r.revisionId);
            QVERIFY(!overflow);QCOMPARE(overflow.error().diagnosticCode,QString("MODEL_SOURCE_POINT_LIMIT"));
            QVERIFY(query.exec("UPDATE project_engineering_setups SET setup_json='{\"scheme\":\"auxiliary\"}' WHERE revision_id='single-model-draft'"));
            const auto auxiliary=revisions.value()->loadDraftRuntimeModelSource(r.revisionId);
            QVERIFY(!auxiliary);QCOMPARE(auxiliary.error().diagnosticCode,QString("MODEL_SOURCE_POINT_LIMIT"));
            query.finish();db.close();
        }
        QSqlDatabase::removeDatabase("single-model-capacity-fixture");
    }

    void pagedCapacitySourceAndPolicyIsolation()
    {
        const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if (!database.startsWith("powercommscada_runtime_bundle_")
            || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
            QSKIP("Requires a disposable runtime_bundle MySQL database");
        MySqlProbeConfig config; config.host = "127.0.0.1";
        config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
        config.databaseName = database; config.username = "root";
        auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
        MySqlMigrationOptions options; options.connection = config;
        options.actor = "runtime-bundle-test"; options.backupConfirmed = true;
        QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
        auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
        auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
        auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
        auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
        project::Project project; project.projectId = "capacity-project"; project.name = "隔离容量工程";
        project.status = project::ProjectStatus::PendingActivation; QVERIFY(projects.value()->create(project));
        project::ProjectRevision revision; revision.projectId = project.projectId; revision.revisionId = "capacity-draft";
        QVERIFY(revisions.value()->createDraft(revision, 1, 0));
        quint64 version = 1;
        for (int i = 0; i < 80; ++i) {
            project::Channel channel; channel.projectId = project.projectId; channel.revisionId = revision.revisionId;
            channel.channelId = QString("c-%1").arg(i); channel.nodeId = "node";
            channel.protocolId = "iec104"; channel.enabled = true;
            project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; settings.port = quint16(2404 + i);
            channel.iec104Client = settings;
            const auto created = channels.value()->createInDraft(channel, version++);
            QVERIFY2(created, qPrintable(created ? QString{} : created.error().diagnosticCode));
        }
        QElapsedTimer elapsed; elapsed.start();
        project::LogicalPoint first;
        QVector<project::LogicalPoint> batch;
        for (int i = 0; i < 100000; ++i) {
            project::LogicalPoint point; point.projectId = project.projectId; point.revisionId = revision.revisionId;
            point.pointId = QString("p-%1").arg(i, 6, 10, QChar('0')); point.name = point.pointId;
            point.iec104Inputs = {{QString("b-%1").arg(i), QString("c-%1").arg(i % 80), quint32(i / 80 + 1), 1, true}};
            if (!i) first = point;
            batch.append(point);
            if (batch.size() == 500) {
                const auto created = points.value()->createBatchInDraft(batch, version);
                QVERIFY2(created, qPrintable(created ? QString{} : created.error().diagnosticCode));
                version = created.value(); batch.clear();
            }
            if ((i + 1) % 25000 == 0) qInfo() << "Repository-created draft points" << i + 1 << "elapsed ms" << elapsed.elapsed();
        }
        const auto legacy = revisions.value()->loadDraftRuntimeModelSource(revision.revisionId);
        QVERIFY(!legacy); QCOMPARE(legacy.error().code, DbErrorCode::CapacityExceeded);
        integration::forward_::FrameworkAppRuntimeModelBuilder builder;
        project::DraftRuntimeModelService service(*revisions.value(), builder);
        const auto bundle = service.buildRealtimeBundleForNode(revision.revisionId, version, u"node");
        QVERIFY2(bundle, qPrintable(bundle ? QString{} : bundle.error().diagnosticCode));
        QCOMPARE(bundle.value().blocks.size(), 240); QCOMPARE(bundle.value().manifest.partitions.size(), 80);
        QCOMPARE(bundle.value().manifest.sourceRowVersion, version);
        const auto storedBundle=revisions.value()->prepareRuntimeBundle(revision.revisionId,version,u"node",0);
        QVERIFY2(storedBundle,qPrintable(storedBundle?QString{}:storedBundle.error().diagnosticCode));
        QCOMPARE(storedBundle.value().rowVersion,quint64(1));
        const auto loadedBundle=revisions.value()->runtimeBundle(revision.revisionId,u"node");
        QVERIFY2(loadedBundle,qPrintable(loadedBundle?QString{}:loadedBundle.error().diagnosticCode));QVERIFY(loadedBundle.value());
        QCOMPARE(loadedBundle.value()->bundle.blocks,bundle.value().blocks);
        const auto mixedLegacy = revisions.value()->saveDraftForwardRuntimeModel(
            revision.revisionId, version, QByteArrayLiteral("{\"schemaVersion\":6}"));
        QVERIFY(!mixedLegacy); QCOMPARE(mixedLegacy.error().diagnosticCode, QString("FORWARD_RUNTIME_MIXED_FORMATS"));
        QVERIFY(!revisions.value()->prepareRuntimeBundle(revision.revisionId,version-1,u"node",1));
        const auto oldArtifact=revisions.value()->prepareRuntimeBundle(revision.revisionId,version,u"node",0);
        QVERIFY(!oldArtifact);QCOMPARE(oldArtifact.error().diagnosticCode,QString("BUNDLE_ARTIFACT_CAS"));
        project::RuntimeBundleArtifact header;
        const auto headerBytes=project::RuntimeBundlePackageCodec::encode(storedBundle.value());
        QVERIFY(project::RuntimeBundlePackageCodec::decode(headerBytes,&header));
        QCOMPARE(PowerComm::ForwardWire::runtimePartitionPlanDigest(header.plan),bundle.value().manifest.planSha256);
        auto backup=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(backup);
        quint64 headers=0,blocks=0;
        PackageSnapshotOptions backupOptions;backupOptions.timeoutMilliseconds=120000;
        const auto capture=backup.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString*){
            if(participant==u"project.runtimeBundles") {project::RuntimeBundleArtifact decoded;if(!project::RuntimeBundlePackageCodec::decode(bytes,&decoded))return false;if(decoded.plan.projectId!=project.projectId)return true;++headers;return project::RuntimeBundlePackageCodec::encode(decoded)==headerBytes;}
            if(participant==u"project.runtimeBundleBlocks") {project::RuntimeBundleBlockRecord decoded;if(!project::RuntimeBundlePackageCodec::decodeBlock(bytes,&decoded))return false;if(decoded.projectId!=project.projectId)return true;++blocks;return decoded.bytes==bundle.value().blocks[decoded.index];}
            return true;
        },backupOptions);
        QVERIFY2(capture,qPrintable(capture?QString{}:capture.error().diagnosticCode));
        QCOMPARE(headers,quint64(1));QCOMPARE(blocks,quint64(240));

        // A partial or tampered artifact is never returned as a publishable
        // source, even if the header and all other chunks remain intact.
        {
            auto corruptDb = QSqlDatabase::addDatabase("QMYSQL", "bundle-corruption-test");
            corruptDb.setHostName(config.host); corruptDb.setPort(config.port);
            corruptDb.setDatabaseName(config.databaseName); corruptDb.setUserName(config.username);
            QVERIFY(corruptDb.open());
            QSqlQuery mutate(corruptDb);
            mutate.prepare("UPDATE project_runtime_bundle_blocks SET block_sha256=? WHERE revision_id=? AND node_id=? AND block_index=0");
            mutate.addBindValue(QByteArray(64, '0')); mutate.addBindValue(revision.revisionId); mutate.addBindValue("node");
            QVERIFY(mutate.exec()); QCOMPARE(mutate.numRowsAffected(), qint64(1));
            auto corrupt = revisions.value()->runtimeBundle(revision.revisionId, u"node");
            QVERIFY(!corrupt); QCOMPARE(corrupt.error().diagnosticCode, QString("BUNDLE_BLOCK_MISSING"));
            mutate.prepare("UPDATE project_runtime_bundle_blocks SET block_sha256=? WHERE revision_id=? AND node_id=? AND block_index=0");
            mutate.addBindValue(bundle.value().manifest.blocks[0].sha256); mutate.addBindValue(revision.revisionId); mutate.addBindValue("node");
            QVERIFY(mutate.exec()); QCOMPARE(mutate.numRowsAffected(), qint64(1));
            mutate.prepare("DELETE FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=? AND block_index=0");
            mutate.addBindValue(revision.revisionId); mutate.addBindValue("node");
            QVERIFY(mutate.exec()); QCOMPARE(mutate.numRowsAffected(), qint64(1));
            auto missing = revisions.value()->runtimeBundle(revision.revisionId, u"node");
            QVERIFY(!missing); QCOMPARE(missing.error().diagnosticCode, QString("BUNDLE_BLOCK_MISSING"));
            mutate.prepare("INSERT INTO project_runtime_bundle_blocks(revision_id,node_id,block_index,block_bytes,block_sha256) VALUES(?,?,0,?,?)");
            mutate.addBindValue(revision.revisionId); mutate.addBindValue("node");
            mutate.addBindValue(bundle.value().blocks[0]); mutate.addBindValue(bundle.value().manifest.blocks[0].sha256);
            QVERIFY(mutate.exec());
            alarm::AlarmRule rule;
            rule.projectId = project.projectId; rule.configRevision = revision.revisionId;
            rule.ruleId = "disabled-rule"; rule.ruleVersion = "v1"; rule.nodeId = "node";
            rule.pointId = "p-000000"; rule.bindingId = "b-0"; rule.channelId = "c-0";
            QVERIFY(alarm::validateAlarmRule(rule));
            auto conditions = QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object();
            for (const auto *field : {"projectId", "configRevision", "ruleId", "nodeId", "ruleVersion", "pointId", "bindingId", "channelId"})
                conditions.remove(field);
            mutate.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES(?,?,?,?,?,?,?,0,1,?)");
            for (const auto &field : {rule.configRevision, rule.ruleId, rule.nodeId, rule.ruleVersion, rule.pointId, rule.bindingId, rule.channelId})
                mutate.addBindValue(field);
            mutate.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));
            QVERIFY(mutate.exec());
            const auto disabledAlarm = revisions.value()->loadDraftRealtimeBundleSource(revision.revisionId);
            QVERIFY(!disabledAlarm);
            QCOMPARE(disabledAlarm.error().diagnosticCode, QString("REALTIME_BUNDLE_ALARM_UNSUPPORTED"));
            mutate.prepare("DELETE FROM project_alarm_rules WHERE revision_id=? AND rule_id=?");
            mutate.addBindValue(revision.revisionId); mutate.addBindValue(rule.ruleId);
            QVERIFY(mutate.exec());
            corruptDb.close();
        }
        QSqlDatabase::removeDatabase("bundle-corruption-test");
        QVERIFY(revisions.value()->runtimeBundle(revision.revisionId, u"node"));

        // Use the production composition, including its separate inert-create
        // budget and still-disabled dispatch gate, against real MySQL.
        auto authDb=QSqlDatabase::addDatabase("QMYSQL","capacity-publication-authority");
        authDb.setHostName(config.host);authDb.setPort(config.port);authDb.setDatabaseName(database);authDb.setUserName(config.username);QVERIFY(authDb.open());
        auto publisher=installPublisher(authDb,project.projectId,"capacity-publisher");QVERIFY(publisher.succeeded());
        app::AppConfig::IdentitySettings identitySettings;
        identitySettings.enabled=true;identitySettings.mysql.host=config.host;identitySettings.mysql.port=config.port;
        identitySettings.mysql.databaseName=database;identitySettings.mysql.username=config.username;identitySettings.mysql.allowEmptyPassword=true;
        QString workerError;
        auto worker=app::createMySqlPublicationPreparationWorker(identitySettings,
            std::make_shared<app::EnvironmentSecretProvider>(),{project.projectId},&workerError);
        QVERIFY2(worker,qPrintable(workerError));QVERIFY2(worker->start(&workerError),qPrintable(workerError));
        project::PublicationTaskCreationRequest request;
        request.publicationId="capacity-publication-task";request.projectId=project.projectId;request.revisionId=revision.revisionId;
        request.nodeId="node";request.sourceRowVersion=version;request.artifactRowVersion=1;request.activationRequired=true;
        publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
        QElapsedTimer creationTime;creationTime.start();
        auto submitted=worker->submitCreatePending(request,publisher);QVERIFY(submitted.accepted());
        submitted.result.waitForFinished();const auto createdTask=submitted.result.result();
        QVERIFY2(createdTask,qPrintable(createdTask?QString{}:createdTask.error().diagnosticCode));
        QCOMPARE(createdTask.value().artifactFormat,QString("bundle_v1"));
        QCOMPARE(createdTask.value().status,project::PublicationTaskStatus::PendingAuthorization);
        qInfo()<<"Production worker 100000-point inert task creation ms"<<creationTime.elapsed();
        for (auto status : {project::PublicationTaskStatus::PendingAuthorization,project::PublicationTaskStatus::ActualUnknown}) {
            publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();
            auto dispatch=worker->submit(request.publicationId,publisher,{}, {},status);
            QVERIFY(dispatch.accepted());dispatch.result.waitForFinished();
            const auto refused=dispatch.result.result();QVERIFY(!refused);
            QCOMPARE(refused.error().diagnosticCode,QString("PUBLICATION_BUNDLE_NOT_READY"));
        }
        QVERIFY(worker->stop());worker.reset();
        auto tasks=MySqlPublicationTaskRepository::connect(config,{});QVERIFY(tasks);
        const auto recovered=tasks.value()->find(request.publicationId);QVERIFY(recovered&&recovered.value());
        QCOMPARE(*recovered.value(),createdTask.value());
        const auto legacyDispatch=tasks.value()->loadCurrentLegacyDispatchSource(request.publicationId,project::PublicationTaskStatus::PendingAuthorization);
        QVERIFY(!legacyDispatch);QCOMPARE(legacyDispatch.error().diagnosticCode,QString("PUBLICATION_BUNDLE_NOT_READY"));
        const auto currentProject=projects.value()->findById(project.projectId);QVERIFY(currentProject&&currentProject.value());
        QVERIFY(currentProject.value()->activeRevisionId.isEmpty());
        authDb.close();authDb=QSqlDatabase();QSqlDatabase::removeDatabase("capacity-publication-authority");

        auto rollbackPoint = first; rollbackPoint.pointId = "rollback-point"; rollbackPoint.name = "rollback";
        rollbackPoint.iec104Inputs = {{"rollback-binding", "c-0", 99998, 1, true}};
        QVERIFY(!points.value()->createBatchInDraft({rollbackPoint, first}, version));
        const auto absent = points.value()->find(revision.revisionId, rollbackPoint.pointId);
        QVERIFY(absent && !absent.value());
        QVERIFY(!points.value()->createBatchInDraft({rollbackPoint}, version - 1));
        QVERIFY(!points.value()->createBatchInDraft(QVector<project::LogicalPoint>(501, rollbackPoint), version));
        const auto stillVersion = revisions.value()->findById(revision.revisionId);
        QVERIFY(stillVersion && stillVersion.value()); QCOMPARE(stillVersion.value()->rowVersion, version);
        const auto oldCas = service.buildRealtimeBundleForNode(revision.revisionId, version - 1, u"node");
        QVERIFY(!oldCas); QCOMPARE(oldCas.error().code, DbErrorCode::Conflict);
        first.historyPolicy = history::HistoryRecordPolicy{};
        const auto changed = points.value()->updateInDraft(first, version++, first.rowVersion); QVERIFY(changed);
        const auto history = revisions.value()->loadDraftRealtimeBundleSource(revision.revisionId);
        QVERIFY(history); QVERIFY(history.value().points.first().historyPolicy);
        const auto unchanged = points.value()->find(revision.revisionId, first.pointId);
        QVERIFY(unchanged && unchanged.value()); QVERIFY(unchanged.value()->historyPolicy);
        first = *unchanged.value(); first.historyPolicy.reset();
        QVERIFY(points.value()->updateInDraft(first, version++, first.rowVersion));
        auto extra = first; extra.pointId = "p-extra"; extra.name = extra.pointId; extra.rowVersion = 1;
        extra.iec104Inputs = {{"b-extra", "c-0", 99999, 1, true}};
        QVERIFY(points.value()->createInDraft(extra, version++));
        const auto oversized = revisions.value()->loadDraftRealtimeBundleSource(revision.revisionId);
        QVERIFY(!oversized); QCOMPARE(oversized.error().code, DbErrorCode::CapacityExceeded);
        const auto storedProject = projects.value()->findById(project.projectId); QVERIFY(storedProject && storedProject.value());
        QVERIFY(storedProject.value()->activeRevisionId.isEmpty());
        qInfo() << "100000-point preparation and inert task only, no activation or acquisition; elapsed ms" << elapsed.elapsed();
    }
    void browserBundlePreparation()
    {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_runtime_bundle_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Requires disposable MySQL");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="browser-preparation-test";options.backupConfirmed=true;
        QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
        auto projects=MySqlProjectRepository::connect(config,{});auto revisions=MySqlProjectRevisionRepository::connect(config,{});auto channels=MySqlChannelRepository::connect(config,{});auto points=MySqlLogicalPointRepository::connect(config,{});QVERIFY(projects&&revisions&&channels&&points);
        project::Project p;p.projectId="browser-prepare";p.name=p.projectId;p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
        project::ProjectRevision r;r.projectId=p.projectId;r.revisionId="browser-prepare-draft";QVERIFY(revisions.value()->createDraft(r,1,0));
        project::Channel channel;channel.projectId=p.projectId;channel.revisionId=r.revisionId;channel.channelId="channel";channel.nodeId="node";channel.protocolId="iec104";channel.enabled=true;project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.port=2404;settings.stationTimeZone="UTC";channel.iec104Client=settings;QVERIFY(channels.value()->createInDraft(channel,1));
        project::LogicalPoint point;point.projectId=p.projectId;point.revisionId=r.revisionId;point.pointId="point";point.name="point";point.iec104Inputs={{"binding","channel",1,1,true}};point.historyPolicy=history::HistoryRecordPolicy{};
        auto analog=point;analog.pointId="analog";analog.name="analog";analog.type=project::LogicalPointType::Analog;
        analog.iec104Inputs={{"analog-binding","channel",2,13,true}};analog.historyPolicy->onValueChange=false;analog.historyPolicy->periodicMillis=60000;
        auto disabledPoint=point;disabledPoint.pointId="disabled";disabledPoint.name="disabled";disabledPoint.historyPolicy.reset();disabledPoint.iec104Inputs={{"disabled-binding","channel",3,1,true}};
        auto eventPoint=point;eventPoint.pointId="event";eventPoint.name="event";
        eventPoint.iec104Inputs={{"event-binding","channel",4,30,true}};
        eventPoint.historyPolicy->inputSource=history::HistoryInputSource::Events;
        const auto created=points.value()->createBatchInDraft({point,analog,disabledPoint,eventPoint},2);QVERIFY2(created,qPrintable(created?QString{}:created.error().diagnosticCode));
        auto db=QSqlDatabase::addDatabase("QMYSQL","browser-prepare-authority");db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());
        auto publisher=installPublisher(db,p.projectId,"browser-publisher");QVERIFY(publisher.succeeded());
        app::AppConfig::IdentitySettings identity;identity.enabled=true;identity.mysql.host=config.host;identity.mysql.port=config.port;identity.mysql.databaseName=database;identity.mysql.username="root";identity.mysql.allowEmptyPassword=true;
        auto secrets=std::make_shared<app::EnvironmentSecretProvider>();QString error;
        project::DraftArtifactSaveRequest request;request.projectId=p.projectId;request.revisionId=r.revisionId;request.nodeId="node";request.expectedRevisionRowVersion=3;request.artifactFormat="bundle_v1";
        auto disabled=app::createMySqlDraftArtifactWorker(identity,secrets);QVERIFY(disabled->start(&error));
        auto rejected=disabled->submitBundle(request,publisher);QVERIFY(rejected.accepted());rejected.result.waitForFinished();QVERIFY(!rejected.result.result());QCOMPARE(rejected.result.result().error().diagnosticCode,QString("BUNDLE_PREPARATION_DISABLED"));disabled->stop();
        using Budget=PowerComm::ForwardWire::RuntimeBundleBudget;auto budget=std::make_shared<Budget>(Budget::MaximumBytes);
        auto worker=app::createMySqlDraftArtifactWorker(identity,secrets,budget);QVERIFY(worker->start(&error));
        const auto stop=qScopeGuard([&]{worker->stop();});
        QSqlQuery setup(db);setup.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,1,?)");
        setup.addBindValue(r.revisionId);setup.addBindValue(QByteArrayLiteral("{\"scheme\":\"forward\"}"));QVERIFY(setup.exec());
        auto bundleChoice=worker->submitVersions(p.projectId,r.revisionId,"node",publisher);QVERIFY(bundleChoice.accepted());bundleChoice.result.waitForFinished();
        QVERIFY(bundleChoice.result.result());QCOMPARE(bundleChoice.result.result().value().artifactFormat,QString("bundle_v1"));
        const auto legacyChoice=revisions.value()->runtimeBundleVersions(p.projectId,r.revisionId,u"node");QVERIFY(legacyChoice);QCOMPARE(legacyChoice.value().artifactFormat,QString("legacy"));
        setup.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id=?");
        setup.addBindValue(QByteArrayLiteral("{\"scheme\":\"central\"}"));setup.addBindValue(r.revisionId);QVERIFY(setup.exec());
        const auto centralChoice=revisions.value()->runtimeBundleVersions(p.projectId,r.revisionId,u"node",true);QVERIFY(centralChoice);QCOMPARE(centralChoice.value().artifactFormat,QString("bundle_v1"));
        const auto emptyNodeChoice=revisions.value()->runtimeBundleVersions(p.projectId,r.revisionId,u"other-node",true);QVERIFY(emptyNodeChoice);QCOMPARE(emptyNodeChoice.value().artifactFormat,QString("legacy"));
        setup.prepare("DELETE FROM project_engineering_setups WHERE revision_id=?");setup.addBindValue(r.revisionId);QVERIFY(setup.exec());
        auto prepare=[&]{publisher.evaluatedAtUtc=QDateTime::currentDateTimeUtc();auto submitted=worker->submitBundle(request,publisher);submitted.result.waitForFinished();return submitted.result.result();};
        auto held=budget->tryAcquire(Budget::MaximumBytes);const auto busy=prepare();QVERIFY(!busy);QCOMPARE(busy.error().code,DbErrorCode::CapacityExceeded);held.reset();
        QSqlQuery q(db);QVERIFY(q.exec("DELETE FROM iam_role_permissions WHERE role_id='browser-publisher-role' AND permission_key='project.edit'"));
        const auto revoked=prepare();QVERIFY(!revoked);QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);
        QVERIFY(q.exec("INSERT INTO iam_role_permissions VALUES('browser-publisher-role','project.edit',UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("CREATE TRIGGER browser_prepare_audit_fail BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test audit failure'"));
        const auto failed=prepare();QVERIFY(!failed);QVERIFY(q.exec("DROP TRIGGER browser_prepare_audit_fail"));
        auto absent=revisions.value()->runtimeBundleVersions(p.projectId,r.revisionId,u"node");QVERIFY(absent);QCOMPARE(absent.value().artifactRowVersion,quint64(0));
        const auto saved=prepare();QVERIFY2(saved,qPrintable(saved?QString{}:saved.error().diagnosticCode));QCOMPARE(saved.value().artifactRowVersion,quint64(1));QVERIFY(saved.value().artifactCurrent);QCOMPARE(saved.value().artifactFormat,QString("bundle_v1"));QCOMPARE(budget->snapshot().leases,qsizetype(0));
        const auto stale=prepare();QVERIFY(!stale);QCOMPARE(stale.error().code,DbErrorCode::Conflict);
        const auto metadata=revisions.value()->runtimeBundleVersions(p.projectId,r.revisionId,u"node");QVERIFY(metadata&&metadata.value().artifactCurrent);QCOMPARE(metadata.value().artifactRowVersion,quint64(1));
        const auto bundle=revisions.value()->runtimeBundle(r.revisionId,u"node");QVERIFY(bundle&&bundle.value());
        QCOMPARE(bundle.value()->bundle.manifest.schemaVersion,2);
        auto metrics=std::make_shared<app::PartitionHistoryMetrics>();
        // History is explicit in a forwarding revision under the current design.
        q.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,1,?)");
        q.addBindValue(r.revisionId);q.addBindValue(QByteArrayLiteral("{\"scheme\":\"auxiliary\",\"historyRecordingEnabled\":true}"));QVERIFY(q.exec());
        auto factory=app::createMySqlPartitionHistoryFactory(identity,secrets,metrics);
        auto consumer=factory(bundle.value()->plan);QVERIFY(consumer&&*consumer);
        realtime::PointPartitionBatch batch;batch.identity={p.projectId,"node","instance",r.revisionId,"history-stream"};batch.sessionEpoch=1;
        realtime::PointState value;value.pointId="point";value.bindingId="binding";value.channelId="channel";value.sourceGeneration=1;value.value=true;value.receivedTime={100,0};
        batch.updates={{1,value}};
        const auto partition=bundle.value()->plan.partitions.first().partitionId;
        QVERIFY(q.exec("CREATE TRIGGER partition_history_fail BEFORE INSERT ON history_samples FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='test history failure'"));
        QVERIFY(!(*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(0));
        QVERIFY(q.exec("DROP TRIGGER partition_history_fail"));
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(1));
        batch.updates[0].sequence=2;batch.updates[0].point.receivedTime.seconds=101;
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(1));
        batch.updates[0].sequence=3;batch.updates[0].point.value=false;
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(2));
        QVERIFY(q.exec("SELECT COUNT(*) FROM history_samples WHERE project_id='browser-prepare'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),2);q.finish();
        batch.updates[0].sequence=4;batch.updates[0].point.pointId="disabled";batch.updates[0].point.bindingId="disabled-binding";
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(2));
        batch.updates[0].sequence=5;batch.updates[0].point.pointId="analog";batch.updates[0].point.bindingId="analog-binding";
        batch.updates[0].point.value=12.25;batch.updates[0].point.receivedTime.seconds=200;
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(3));
        batch.updates[0].sequence=6;batch.updates[0].point.value=13.25;batch.updates[0].point.receivedTime.seconds=259;
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(3));
        batch.updates[0].sequence=7;batch.updates[0].point.value=14.25;batch.updates[0].point.receivedTime.seconds=260;
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(4));
        // Event policy is preserved by bundle preparation but never duplicated into realtime history.
        batch.updates[0].sequence=8;batch.updates[0].point.pointId="event";batch.updates[0].point.bindingId="event-binding";
        batch.updates[0].point.value=true;
        QVERIFY((*consumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(4));
        auto invalid=bundle.value()->plan;invalid.partitions.first().points.first().bindingId="wrong-binding";
        QVERIFY(!factory(invalid));
        auto subset=bundle.value()->plan;subset.partitions.first().points.removeLast();
        QVERIFY(factory(subset)); // Unrelated points in the same immutable revision belong to other node plans.

        // Isolated SQL fixture: reassembly observes the revision's history gate,
        // without overwriting point policies or making history SQL calls when off.
        q.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES(?,1,?) ON DUPLICATE KEY UPDATE setup_json=VALUES(setup_json)");
        q.addBindValue(r.revisionId);q.addBindValue(QByteArrayLiteral("{\"historyRecordingEnabled\":false}"));QVERIFY(q.exec());
        auto gatedConsumer=factory(bundle.value()->plan);QVERIFY(gatedConsumer&&*gatedConsumer);
        batch.updates[0].point=value;batch.updates[0].sequence=9;
        QVERIFY(q.exec("CREATE TRIGGER partition_history_gate_fail BEFORE INSERT ON history_samples FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='history gate must bypass writes'"));
        QVERIFY((*gatedConsumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(4));
        QVERIFY(q.exec("DROP TRIGGER partition_history_gate_fail"));
        // A forwarding revision never records history, even with a stored true.
        q.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id=?");
        q.addBindValue(QByteArrayLiteral("{\"scheme\":\"forward\",\"historyRecordingEnabled\":true}"));q.addBindValue(r.revisionId);QVERIFY(q.exec());
        auto forwardConsumer=factory(bundle.value()->plan);QVERIFY(forwardConsumer&&*forwardConsumer);
        QVERIFY((*forwardConsumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(4));
        q.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id=?");
        q.addBindValue(QByteArrayLiteral("{\"historyRecordingEnabled\":true}"));q.addBindValue(r.revisionId);QVERIFY(q.exec());
        // Existing consumers stay pinned; only new runtime assembly sees a setting.
        QVERIFY((*gatedConsumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(4));
        auto reopenedConsumer=factory(bundle.value()->plan);QVERIFY(reopenedConsumer&&*reopenedConsumer);
        QVERIFY((*reopenedConsumer)(partition,batch));QCOMPARE(metrics->samples.load(),quint64(5));
        QVERIFY(q.exec("SELECT COUNT(*) FROM history_samples WHERE project_id='browser-prepare'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),5);q.finish();

    }
    void formalPartitionPublication_data();
    void formalPartitionPublication();
};
#include "runtime_bundle_formal_publication.inc"
QTEST_GUILESS_MAIN(MySqlRuntimeBundleTest)
#include "test_mysql_runtime_bundle.moc"
