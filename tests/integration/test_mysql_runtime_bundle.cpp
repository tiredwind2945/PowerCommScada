#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/RuntimeBundlePackageCodec.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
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
        const auto task=tasks.value()->createPendingFromStored(request,u"test-actor");QVERIFY2(task,qPrintable(task?QString{}:task.error().diagnosticCode));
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
        QVERIFY(!history); QCOMPARE(history.error().diagnosticCode, "REALTIME_BUNDLE_HISTORY_UNSUPPORTED");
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
        qInfo() << "100000-point repository preparation only, no publication or acquisition; elapsed ms" << elapsed.elapsed();
    }
};
QTEST_GUILESS_MAIN(MySqlRuntimeBundleTest)
#include "test_mysql_runtime_bundle.moc"
