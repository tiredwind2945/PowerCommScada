#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryTransactionPrivate.h"
#include "../../server/persistence/adapters/mysql/src/package/InstanceStoragePrivate.h"
#include "../../server/persistence/adapters/mysql/src/infrastructure/MySqlDriverRegistration.h"
#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryAuthorizationPrivate.h"
#include "../../server/persistence/adapters/mysql/src/package/PackageRecoveryMaintenancePrivate.h"
#include "powercommscada/persistence/mysql/MySqlIdentityMaintenance.h"
#include "powercommscada/app/Application.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageRecoveryTargetRepository.h"
#include <QTemporaryDir>
#include <QSaveFile>
#include <QSqlQuery>
#include <QSqlError>
#include <QTest>
#include <QThread>
#include <stdexcept>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
using package_recovery::ExclusiveTransaction;
namespace {
project::PackageCaptureControl allowed(){project::PackageCaptureControl c;c.authorize=[](QString*){return true;};return c;}
bool execute(QSqlDatabase &db,const QString &sql){QSqlQuery q(db);return q.exec(sql);}
QString name(QSqlDatabase &db){QSqlQuery q(db);if(!q.exec("SELECT name FROM projects WHERE project_id='snapshot-a'")||!q.next())return {};return q.value(0).toString();}
bool rename(QSqlDatabase &db){return execute(db,"UPDATE projects SET name='uncommitted-recovery' WHERE project_id='snapshot-a'");}
bool insert(QSqlDatabase &db){return execute(db,"INSERT INTO projects VALUES('barrier-committed','Barrier commit','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");}
quint64 connection(QSqlDatabase &db){QSqlQuery q(db);if(!q.exec("SELECT CONNECTION_ID()")||!q.next())return 0;return q.value(0).toULongLong();}
}
class RecoveryStorageTest final:public QObject {
    Q_OBJECT
    MySqlProbeConfig config;QSqlDatabase writer;bool available=false;
    QTemporaryDir root;
    project::PackageOperationActor actor;project::InstanceGrantConfiguration grants;
    QDateTime authNow=QDateTime::currentDateTimeUtc();QString grantPath;
    const project::PackageRecoveryTargetBinding binding{"locked-instance","locked-deployment","locked-domain"};
    bool saveGrant(){QSaveFile f(grantPath);const auto bytes=project::InstanceGrantConfigurationCodec::encode(grants);return !bytes.isEmpty()&&f.open(QIODevice::WriteOnly)&&f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)&&f.write(bytes)==bytes.size()&&f.commit();}
    auto request(){return project::PackageOperationAuthorizationRequest{binding.instanceId,actor,project::InstancePackageOperation::BackupRestore,project::PackageAuthorizationStage::Commit,actor.subjectId};}
    auto grantReader(){return project::DeploymentInstanceGrantProvider::protectedFileReader(grantPath);}
    auto bound(const project::PackageCaptureControl &control=allowed()){
        return ExclusiveTransaction::acquire(config,{},control,{},package_recovery::recoverySqlAuthorization(request(),grantReader(),"locked-grant",[this]{return authNow;}));
    }
    auto acquire(const project::PackageCaptureControl &control=allowed(),package_recovery::StorageTransactionOptions options={}){
        return ExclusiveTransaction::acquire(config,{},control,options);
    }
    auto application(){
        app::AppConfig settings;settings.http.port=0;settings.identity.enabled=true;
        settings.identity.mysql.host=config.host;settings.identity.mysql.port=config.port;
        settings.identity.mysql.databaseName=config.databaseName;settings.identity.mysql.username=config.username;
        settings.identity.mysql.allowEmptyPassword=true;settings.identity.mysql.connectOptions=config.connectOptions;
        settings.identity.passwordPepperSecretRefs.insert("identity.password.pepper.v1","env:POWERCOMMSCADA_RECOVERY_RUNTIME_TEST_PEPPER");
        return std::make_unique<app::Application>(settings);
    }
private slots:
    void initTestCase(){
        config.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!config.databaseName.startsWith("powercommscada_package_snapshot_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
            QSKIP("A disposable package-snapshot real MySQL fixture is required");
        config.username="root";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
        config.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5";
        writer=registerMySqlDatabase("recovery-storage-test-writer");writer.setHostName(config.host);writer.setPort(config.port);
        writer.setDatabaseName(config.databaseName);writer.setConnectOptions(config.connectOptions);QVERIFY(writer.open("root",{}));QVERIFY(!name(writer).isEmpty());
        QVERIFY(execute(writer,"SET SESSION lock_wait_timeout=1"));QVERIFY(root.isValid());
        auto identities=MySqlIdentityRepository::connect(config,{});QVERIFY(identities);const auto account=identities.value()->findById(u"global-user");QVERIFY(account&&account.value());
        const auto issued=identity::SessionTokenService{}.issue(account.value()->user,authNow);QVERIFY(issued);
        auto sessions=MySqlSessionRepository::connect(config,{});QVERIFY(sessions);QVERIFY(sessions.value()->create(issued->record));
        actor={account.value()->user.userId,issued->record.sessionId,account.value()->user.authzVersion};
        grants={1,binding.instanceId,{{"locked-grant",binding.instanceId,actor.subjectId,project::PackageOperationAuthorization::requiredPermissions(project::InstancePackageOperation::BackupRestore),actor.authzVersion,authNow.addSecs(-60),authNow.addSecs(600),true}}};
        grantPath=root.filePath("grants.json");QVERIFY(saveGrant());
        QVERIFY(qputenv("POWERCOMMSCADA_RECOVERY_RUNTIME_TEST_PEPPER",QByteArray(32,'p')));available=true;
    }
    void fullTableBoundaryBlocksOtherConnectionsAndRollsBack(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);auto tx=acquire();
        QVERIFY2(tx,tx?"":qPrintable(tx.error().diagnosticCode));QVERIFY(tx.value()->check(allowed()));
        const auto id=connection(tx.value()->database());QVERIFY(id);
        QSqlQuery locks(writer);locks.prepare("SELECT OBJECT_NAME FROM performance_schema.metadata_locks WHERE OBJECT_SCHEMA=DATABASE() AND LOCK_STATUS='GRANTED' AND LOCK_TYPE='SHARED_NO_READ_WRITE' AND OWNER_THREAD_ID=(SELECT THREAD_ID FROM performance_schema.threads WHERE PROCESSLIST_ID=?)");
        locks.addBindValue(id);QVERIFY(locks.exec());QSet<QString> actual;while(locks.next())actual.insert(locks.value(0).toString());locks.finish();
        const auto &tables=instanceStorageTables();QCOMPARE(actual,QSet<QString>(tables.begin(),tables.end()));QCOMPARE(tables.size(),qsizetype(47));
        QVERIFY(rename(tx.value()->database()));
        QStringList errors;bool ready=false;
        auto worker=std::unique_ptr<QThread>(QThread::create([&]{
            auto db=registerMySqlDatabase("recovery-storage-contender");db.setHostName(config.host);db.setPort(config.port);
            db.setDatabaseName(config.databaseName);db.setConnectOptions(config.connectOptions);
            ready=db.open("root",{})&&execute(db,"SET SESSION lock_wait_timeout=1");
            if(ready)for(const auto &sql:QStringList{
                "SELECT name FROM projects WHERE project_id='snapshot-a'",
                "UPDATE projects SET name=name WHERE 1=0",
                "DELETE FROM iam_sessions WHERE 1=0","DELETE FROM event_inputs WHERE 1=0",
                "DELETE FROM history_samples WHERE 1=0","DELETE FROM control_commands WHERE 1=0",
                "DELETE FROM control_recovery_records WHERE 1=0","DELETE FROM control_resource_guards WHERE 1=0",
                "DELETE FROM iam_administration_audit WHERE 1=0","DELETE FROM recovery_chunks WHERE 1=0"}){
                QSqlQuery q(db);if(q.exec(sql))errors.append("UNEXPECTED_SUCCESS");else errors.append(q.lastError().nativeErrorCode());
            }
            db.close();db={};removeMySqlDatabase("recovery-storage-contender");
        }));worker->start();QVERIFY(worker->wait(20000));QVERIFY(ready);QCOMPARE(errors.size(),10);
        for(const auto &error:errors)QCOMPARE(error,QStringLiteral("1205"));
        QVERIFY(tx.value()->rollback());QCOMPARE(name(writer),before);QVERIFY(!tx.value()->check(allowed()));
        auto again=acquire();QVERIFY(again);QVERIFY(again.value()->rollback());
    }
    void existingTransactionAndMigrationLeaseHaveBoundedWaits(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);
        QVERIFY(writer.transaction());QVERIFY(rename(writer));
        const auto busy=acquire(allowed(),{1,10000});QVERIFY(!busy);QCOMPARE(busy.error().code,DbErrorCode::Timeout);
        QCOMPARE(busy.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_LOCK_FAILED"));QVERIFY(writer.rollback());QCOMPARE(name(writer),before);
        {QSqlQuery q(writer);q.prepare("SELECT GET_LOCK(?,0)");q.addBindValue(instanceMigrationLockName(config.databaseName));QVERIFY(q.exec()&&q.next());QCOMPARE(q.value(0).toInt(),1);}
        const auto migration=acquire(allowed(),{1,10000});QVERIFY(!migration);QCOMPARE(migration.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_MIGRATION_LOCK_BUSY"));
        {QSqlQuery q(writer);q.prepare("SELECT RELEASE_LOCK(?)");q.addBindValue(instanceMigrationLockName(config.databaseName));QVERIFY(q.exec()&&q.next());QCOMPARE(q.value(0).toInt(),1);}
        auto tx=acquire();QVERIFY(tx);QVERIFY(tx.value()->rollback());
    }
    void commitUsesSameConnectionFinalGateAndDoesNotReleaseEarly(){
        if(!available)QSKIP("Fixture unavailable");auto tx=acquire();QVERIFY(tx);QVERIFY(insert(tx.value()->database()));
        bool checked=false;const auto id=connection(tx.value()->database());
        const auto committed=tx.value()->commit(allowed(),[&](QSqlDatabase &db,QString*){
            checked=connection(db)==id;QSqlQuery q(db);return checked&&q.exec("SELECT COUNT(*) FROM projects WHERE project_id='barrier-committed'")&&q.next()&&q.value(0).toInt()==1;
        });
        QVERIFY(committed);QCOMPARE(committed.value(),CommitState::Committed);QVERIFY(checked);
        {QSqlQuery q(writer);QVERIFY(q.exec("SELECT COUNT(*) FROM projects WHERE project_id='barrier-committed'")&&q.next());QCOMPARE(q.value(0).toInt(),1);}
        QVERIFY(execute(writer,"DELETE FROM projects WHERE project_id='barrier-committed'"));QVERIFY(!tx.value()->commit(allowed(),{}));
    }
    void denialCancellationExceptionsAndDestructionRollback(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);
        for(int variant=0;variant<6;++variant){
            auto tx=acquire();QVERIFY(tx);QVERIFY(rename(tx.value()->database()));auto control=allowed();
            ExclusiveTransaction::FinalGate gate=[](QSqlDatabase&,QString*){return true;};
            if(variant==0)gate={};
            if(variant==1)gate=[](QSqlDatabase&,QString*){return false;};
            if(variant==2)control.isCancelled=[] {return true;};
            if(variant==3)control.authorize=[](QString*){return false;};
            if(variant==4)gate=[](QSqlDatabase&,QString*)->bool{throw std::runtime_error("gate");};
            if(variant<5){const auto result=tx.value()->commit(control,gate);QVERIFY(!result);}
            else tx.takeValue().reset();
            QCOMPARE(name(writer),before);auto next=acquire();QVERIFY(next);QVERIFY(next.value()->rollback());
        }
        auto denied=allowed();denied.authorize={};QVERIFY(!acquire(denied));
        denied.authorize=[](QString*)->bool{throw std::runtime_error("provider");};QVERIFY(!acquire(denied));
    }
    void lateAuthorizationFailureAfterCommitIsUnknownAndNotRollback(){
        if(!available)QSKIP("Fixture unavailable");auto tx=acquire();QVERIFY(tx);QVERIFY(insert(tx.value()->database()));
        auto control=allowed();control.authorize=[&](QString*){
            QSqlQuery q(tx.value()->database());return q.exec("SHOW SESSION STATUS LIKE 'Com_commit'")&&q.next()&&q.value(1).toULongLong()==0;
        };
        const auto result=tx.value()->commit(control,[](QSqlDatabase&,QString*){return true;});
        QVERIFY(result);QCOMPARE(result.value(),CommitState::Unknown);
        {QSqlQuery q(writer);QVERIFY(q.exec("SELECT COUNT(*) FROM projects WHERE project_id='barrier-committed'")&&q.next());QCOMPARE(q.value(0).toInt(),1);}
        QVERIFY(execute(writer,"DELETE FROM projects WHERE project_id='barrier-committed'"));
    }
    void lostConnectionDeadlineAndWrongThreadCannotCommit(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);
        auto tx=acquire();QVERIFY(tx);QVERIFY(rename(tx.value()->database()));const auto id=connection(tx.value()->database());
        QVERIFY(execute(writer,QStringLiteral("KILL CONNECTION %1").arg(id)));QVERIFY(!tx.value()->commit(allowed(),[](QSqlDatabase&,QString*){return true;}));
        QCOMPARE(name(writer),before);
        auto expired=acquire(allowed(),{1,1000});QVERIFY(expired);QVERIFY(rename(expired.value()->database()));QTest::qSleep(1050);
        const auto timeout=expired.value()->check(allowed());QVERIFY(!timeout);QCOMPARE(timeout.error().code,DbErrorCode::Timeout);QCOMPARE(name(writer),before);
        auto owner=acquire();QVERIFY(owner);bool rejected=false;
        auto worker=std::unique_ptr<QThread>(QThread::create([&]{
            const auto a=owner.value()->check(allowed());const auto b=owner.value()->rollback();const auto c=owner.value()->commit(allowed(),{});
            rejected=!a&&!b&&!c&&a.error().code==DbErrorCode::ThreadViolation&&b.error().code==DbErrorCode::ThreadViolation&&c.error().code==DbErrorCode::ThreadViolation;
        }));worker->start();QVERIFY(worker->wait(5000));QVERIFY(rejected);QVERIFY(owner.value()->check(allowed()));QVERIFY(owner.value()->rollback());
    }
    void unknownObjectsTriggersAndMigrationTamperAreRefused(){
        if(!available)QSKIP("Fixture unavailable");
        QVERIFY(execute(writer,"ALTER TABLE powercommscada_schema_migration_runs ENGINE=MyISAM"));const auto engine=acquire();
        QVERIFY(!engine);QCOMPARE(engine.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_NON_TRANSACTIONAL_TABLE"));
        QVERIFY(execute(writer,"ALTER TABLE powercommscada_schema_migration_runs ENGINE=InnoDB"));
        QVERIFY(execute(writer,"CREATE TABLE recovery_unrecognized(id INT) ENGINE=InnoDB"));auto table=acquire();
        QVERIFY(!table);QCOMPARE(table.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_UNKNOWN_OBJECT"));QVERIFY(execute(writer,"DROP TABLE recovery_unrecognized"));
        QVERIFY(execute(writer,"CREATE VIEW recovery_unrecognized AS SELECT project_id FROM projects"));auto view=acquire();
        QVERIFY(!view);QCOMPARE(view.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_UNKNOWN_OBJECT"));QVERIFY(execute(writer,"DROP VIEW recovery_unrecognized"));
        QVERIFY(execute(writer,"CREATE TRIGGER recovery_unrecognized BEFORE UPDATE ON projects FOR EACH ROW SET NEW.name=NEW.name"));auto trigger=acquire();
        QVERIFY(!trigger);QCOMPARE(trigger.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_UNSUPPORTED_TRIGGER"));QVERIFY(execute(writer,"DROP TRIGGER recovery_unrecognized"));
        QByteArray checksum;{QSqlQuery q(writer);QVERIFY(q.exec("SELECT checksum FROM powercommscada_schema_migrations WHERE logical_version=35")&&q.next());checksum=q.value(0).toByteArray();}
        QVERIFY(execute(writer,"UPDATE powercommscada_schema_migrations SET checksum=REPEAT('0',64) WHERE logical_version=35"));const auto changed=acquire();
        QVERIFY(!changed);QCOMPARE(changed.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_SCHEMA_UNSUPPORTED"));
        {QSqlQuery q(writer);q.prepare("UPDATE powercommscada_schema_migrations SET checksum=? WHERE logical_version=35");q.addBindValue(checksum);QVERIFY(q.exec());}
        auto restored=acquire();QVERIFY(restored);QVERIFY(restored.value()->rollback());
    }
    void triggerVisibilityPrivilegeIsRequired(){
        if(!available)QSKIP("Fixture unavailable");
        for(const auto options:QVector<package_recovery::StorageTransactionOptions>{{0,30000},{6,30000},{1,0},{1,30001}}){
            const auto invalid=acquire(allowed(),options);QVERIFY(!invalid);QCOMPARE(invalid.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_OPTIONS_INVALID"));
        }
        QVERIFY(execute(writer,"CREATE USER 'recovery_storage_limited'@'127.0.0.1' IDENTIFIED BY ''"));
        QVERIFY(execute(writer,QStringLiteral("GRANT SELECT,LOCK TABLES ON `%1`.* TO 'recovery_storage_limited'@'127.0.0.1'").arg(config.databaseName)));
        auto limited=config;limited.username="recovery_storage_limited";const auto refused=ExclusiveTransaction::acquire(limited,{},allowed());
        QVERIFY(!refused);QCOMPARE(refused.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_TRIGGER_VISIBILITY_REQUIRED"));
        // CURRENT_USER is user@host; embedded @ in a legitimate account must
        // not truncate the user portion during the visibility proof.
        QVERIFY(execute(writer,"CREATE USER 'recovery_storage@direct'@'127.0.0.1' IDENTIFIED BY ''"));
        QVERIFY(execute(writer,QStringLiteral("GRANT SELECT,LOCK TABLES,TRIGGER ON `%1`.* TO 'recovery_storage@direct'@'127.0.0.1'").arg(config.databaseName)));
        limited.username="recovery_storage@direct";auto direct=ExclusiveTransaction::acquire(limited,{},allowed());
        QVERIFY2(direct,direct?"":qPrintable(direct.error().diagnosticCode));QVERIFY(direct.value()->rollback());
        QVERIFY(execute(writer,"DROP USER 'recovery_storage@direct'@'127.0.0.1'"));
        QVERIFY(execute(writer,"DROP USER 'recovery_storage_limited'@'127.0.0.1'"));
    }
    void lockedSnapshotSharesBoundaryAndMatchesNormalNative(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);
        auto normal=MySqlPackageRecoveryTargetRepository::connect(config,{},binding);QVERIFY(normal);
        const auto expected=normal.value()->capture(allowed());QVERIFY(expected);
        int bootstrapCalls=0;auto control=allowed();control.authorize=[&](QString*){return ++bootstrapCalls==1;};
        auto tx=bound(control);QVERIFY2(tx,tx?"":qPrintable(tx.error().diagnosticCode));
        const auto id=connection(tx.value()->database());const auto captured=tx.value()->captureTarget(binding,control);
        QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));
        QCOMPARE(bootstrapCalls,1);QCOMPARE(captured.value().inventorySha256,expected.value().inventorySha256);
        QCOMPARE(captured.value().configurationSha256,expected.value().configurationSha256);
        QCOMPARE(captured.value().identitySha256,expected.value().identitySha256);QCOMPARE(captured.value().authzVectorSha256,expected.value().authzVectorSha256);
        QCOMPARE(captured.value().catalog.participants.size(),36);QVERIFY(!captured.value().catalog.configurationReferencesVerified);
        QVERIFY(rename(tx.value()->database()));const auto changed=tx.value()->captureTarget(binding,allowed());
        QVERIFY2(changed,changed?"":qPrintable(changed.error().diagnosticCode));
        QVERIFY(changed.value().configurationSha256!=expected.value().configurationSha256);
        QCOMPARE(changed.value().identitySha256,expected.value().identitySha256);QCOMPARE(connection(tx.value()->database()),id);
        {QSqlQuery q(writer);QVERIFY(!q.exec("SELECT name FROM projects WHERE project_id='snapshot-a'"));QCOMPARE(q.lastError().nativeErrorCode(),QStringLiteral("1205"));}
        QVERIFY(tx.value()->rollback());QCOMPARE(name(writer),before);
        const auto after=normal.value()->capture(allowed());QVERIFY(after);QCOMPARE(after.value().inventorySha256,expected.value().inventorySha256);
    }
    void boundHumanAndPinnedGrantAreRecheckedOnEveryPhase(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);
        const QStringList changes{
            "UPDATE iam_users SET enabled=0 WHERE user_id='global-user'",
            "UPDATE iam_users SET password_change_required=1 WHERE user_id='global-user'",
            "UPDATE iam_users SET authz_version=authz_version+1 WHERE user_id='global-user'",
            "DELETE FROM iam_password_credentials WHERE user_id='global-user'",
            QStringLiteral("UPDATE iam_sessions SET revoked_at=UTC_TIMESTAMP(6),revoke_reason='locked-test' WHERE session_id='%1'").arg(actor.sessionId),
            QStringLiteral("UPDATE iam_sessions SET idle_expires_at=DATE_ADD(created_at,INTERVAL 1 SECOND) WHERE session_id='%1'").arg(actor.sessionId),
            QStringLiteral("UPDATE iam_sessions SET authz_version_at_issue=authz_version_at_issue+1 WHERE session_id='%1'").arg(actor.sessionId)};
        for(const auto &sql:changes){auto tx=bound();QVERIFY(tx);QVERIFY(rename(tx.value()->database()));
            {QSqlQuery q(tx.value()->database());QVERIFY2(q.exec(sql),qPrintable(q.lastError().nativeErrorCode()));}
            const auto now=authNow;if(sql.contains("idle_expires_at"))authNow=authNow.addSecs(2);
            const auto denied=tx.value()->check(allowed());authNow=now;QVERIFY(!denied);QCOMPARE(name(writer),before);
            auto restored=bound();QVERIFY(restored);QVERIFY(restored.value()->rollback());}
        const auto original=grants;
        auto earlier=grants.grants[0];earlier.grantId="another-valid-grant";grants.grants.prepend(earlier);QVERIFY(saveGrant());
        {auto pinned=bound();QVERIFY(pinned);QVERIFY(pinned.value()->rollback());}grants=original;QVERIFY(saveGrant());
        for(int variant=0;variant<3;++variant){
            auto tx=bound();QVERIFY(tx);QVERIFY(rename(tx.value()->database()));
            if(variant==0)grants.grants[0].enabled=false;
            if(variant==1)grants.grants[0].grantId="replacement-grant";
            if(variant==2){auto second=grants.grants[0];second.grantId="split-grant";second.permissions={"iam.import","secret.import"};grants.grants[0].permissions={"backup.full.restore"};grants.grants.append(second);}
            QVERIFY(saveGrant());QVERIFY(!tx.value()->check(allowed()));QCOMPARE(name(writer),before);grants=original;QVERIFY(saveGrant());
        }
        auto wrong=request();wrong.actor.authzVersion++;QVERIFY(!ExclusiveTransaction::acquire(config,{},allowed(),{},package_recovery::recoverySqlAuthorization(wrong,grantReader(),"locked-grant")));
        wrong=request();wrong.taskOwnerSubjectId="other-owner";QVERIFY(!ExclusiveTransaction::acquire(config,{},allowed(),{},package_recovery::recoverySqlAuthorization(wrong,grantReader(),"locked-grant")));
    }
    void boundCancellationDeadlineAndFinalGateCannotBeWidened(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);
        bool cancelled=false;auto control=allowed();control.isCancelled=[&]{return cancelled;};
        auto tx=bound(control);QVERIFY(tx);QVERIFY(rename(tx.value()->database()));cancelled=true;
        const auto denied=tx.value()->check(allowed());QVERIFY(!denied);QCOMPARE(denied.error().code,DbErrorCode::Conflict);QCOMPARE(name(writer),before);
        control=allowed();control.deadline=QDeadlineTimer(1000);auto expired=bound(control);QVERIFY(expired);QVERIFY(rename(expired.value()->database()));QTest::qSleep(1050);
        const auto timeout=expired.value()->check(allowed());QVERIFY(!timeout);QCOMPARE(timeout.error().code,DbErrorCode::Timeout);QCOMPARE(name(writer),before);
        auto final=bound();QVERIFY(final);QVERIFY(rename(final.value()->database()));
        const auto result=final.value()->commit(allowed(),[](QSqlDatabase &db,QString*){return execute(db,"UPDATE iam_users SET enabled=0 WHERE user_id='global-user'");});
        QVERIFY(!result);QCOMPARE(name(writer),before);auto restored=bound();QVERIFY(restored);QVERIFY(restored.value()->rollback());
    }
    void lockedCaptureFailureRollsBackAndReturnsNoPartialSnapshot(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);
        auto tx=bound();QVERIFY(tx);QVERIFY(rename(tx.value()->database()));project::PackageRecoveryCatalogLimits limits;limits.maximumEntities=1;
        const auto partial=tx.value()->captureTarget(binding,allowed(),limits);QVERIFY(!partial);QCOMPARE(name(writer),before);QVERIFY(!tx.value()->check(allowed()));
        bool revoke=false;const auto reader=grantReader();const auto original=grants;
        auto changing=[&]()->DbResult<QByteArray>{const auto bytes=reader();if(revoke){grants.grants[0].enabled=false;if(!saveGrant())return DbResult<QByteArray>::failure({DbErrorCode::Unavailable,"fixture","TEST",false});}return bytes;};
        auto guarded=ExclusiveTransaction::acquire(config,{},allowed(),{},package_recovery::recoverySqlAuthorization(request(),changing,"locked-grant"));QVERIFY(guarded);
        QVERIFY(rename(guarded.value()->database()));revoke=true;const auto refused=guarded.value()->captureTarget(binding,allowed());QVERIFY(!refused);QCOMPARE(name(writer),before);
        revoke=false;grants=original;QVERIFY(saveGrant());
    }
    void boundGrantRevocationAfterCommitRemainsUnknown(){
        if(!available)QSKIP("Fixture unavailable");QSqlDatabase *current=nullptr;const auto reader=grantReader();const auto original=grants;
        auto changing=[&]()->DbResult<QByteArray>{
            if(current){QSqlQuery q(*current);if(q.exec("SHOW SESSION STATUS LIKE 'Com_commit'")&&q.next()&&q.value(1).toULongLong()>0){grants.grants[0].enabled=false;if(!saveGrant())return DbResult<QByteArray>::failure({DbErrorCode::Unavailable,"fixture","TEST",false});}}
            return reader();};
        auto tx=ExclusiveTransaction::acquire(config,{},allowed(),{},package_recovery::recoverySqlAuthorization(request(),changing,"locked-grant"));QVERIFY(tx);
        current=&tx.value()->database();QVERIFY(insert(*current));
        const auto result=tx.value()->commit(allowed(),[](QSqlDatabase&,QString*){return true;});QVERIFY(result);QCOMPARE(result.value(),CommitState::Unknown);
        QVERIFY(!grants.grants[0].enabled);current=nullptr;grants=original;QVERIFY(saveGrant());
        {QSqlQuery q(writer);QVERIFY(q.exec("SELECT COUNT(*) FROM projects WHERE project_id='barrier-committed'")&&q.next());QCOMPARE(q.value(0).toInt(),1);}
        QVERIFY(execute(writer,"DELETE FROM projects WHERE project_id='barrier-committed'"));
    }
    void actualApplicationStopsAndGuardsMaintenanceTransaction(){
        if(!available)QSKIP("Fixture unavailable");const auto before=name(writer);QString error;
        auto owner=application();QVERIFY2(owner->start(&error),qPrintable(error));QVERIFY(owner->listeningPort());
        // Running identity service excludes maintenance, without table locks.
        package_recovery::StorageTransactionOptions offline;offline.requireIdentityExclusion=true;
        auto running=ExclusiveTransaction::acquire(config,{},allowed(),offline,package_recovery::recoverySqlAuthorization(request(),grantReader(),"locked-grant"));
        QVERIFY(!running);QCOMPARE(running.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_IDENTITY_LEASE_BUSY"));
        auto runtime=owner->stopForRecovery(QDeadlineTimer(120000),&error);QVERIFY2(runtime,qPrintable(error));
        const auto locator=project::packageRecoveryStorageLocator(config.host,config.port,config.databaseName);
        QVERIFY(runtime->check(locator));QVERIFY(!owner->start(&error));
        auto tx=package_recovery::acquireMaintenanceTransaction(config,{},runtime,allowed(),package_recovery::recoverySqlAuthorization(request(),grantReader(),"locked-grant"));
        QVERIFY2(tx,tx?"":qPrintable(tx.error().diagnosticCode));
        const auto inventory=tx.value()->captureTarget(binding,allowed());QVERIFY(inventory);
        QVERIFY(rename(tx.value()->database()));runtime.reset();QVERIFY(tx.value()->check(allowed()));
        const auto blocked=MySqlIdentityMaintenance::acquire(config,{});QVERIFY(!blocked);
        auto other=application();QVERIFY(!other->start(&error));
        owner.reset();QVERIFY(!tx.value()->check(allowed()));QCOMPARE(name(writer),before);
        const auto released=MySqlIdentityMaintenance::acquire(config,{});QVERIFY(released);QVERIFY(released.value()->verifyLease());
    }
    void maintenanceRejectsMissingMismatchBusyAndLostLease(){
        if(!available)QSKIP("Fixture unavailable");QString error;const auto before=name(writer);
        auto owner=application();QVERIFY2(owner->start(&error),qPrintable(error));
        auto runtime=owner->stopForRecovery(QDeadlineTimer(120000),&error);QVERIFY2(runtime,qPrintable(error));
        const auto auth=package_recovery::recoverySqlAuthorization(request(),grantReader(),"locked-grant");
        QVERIFY(!package_recovery::acquireMaintenanceTransaction(config,{},nullptr,allowed(),auth));
        QVERIFY(!package_recovery::acquireMaintenanceTransaction(config,{},runtime,allowed(),{}));
        auto mismatch=config;mismatch.host="localhost";
        QVERIFY(!package_recovery::acquireMaintenanceTransaction(mismatch,{},runtime,allowed(),auth));
        {
            auto lease=MySqlIdentityMaintenance::acquire(config,{});QVERIFY(lease);
            const auto busy=package_recovery::acquireMaintenanceTransaction(config,{},runtime,allowed(),auth);
            QVERIFY(!busy);QCOMPARE(busy.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_IDENTITY_LEASE_BUSY"));
        }
        QString lock;
        {QSqlQuery q(writer);QVERIFY(q.exec("SELECT CONCAT(@@server_uuid,':',DATABASE())")&&q.next());lock=instanceIdentityLockName(q.value(0).toString());}
        auto tx=package_recovery::acquireMaintenanceTransaction(config,{},runtime,allowed(),auth);QVERIFY(tx);
        QVERIFY(rename(tx.value()->database()));
        {QSqlQuery q(tx.value()->database());q.prepare("SELECT RELEASE_LOCK(?)");q.addBindValue(lock);QVERIFY(q.exec()&&q.next());QCOMPARE(q.value(0).toInt(),1);}
        const auto lost=tx.value()->check(allowed());QVERIFY(!lost);QCOMPARE(lost.error().diagnosticCode,QStringLiteral("RECOVERY_STORAGE_IDENTITY_LEASE_LOST"));
        QCOMPARE(name(writer),before);QVERIFY(!owner->start(&error));
    }
    void maintenanceOwnerLostAfterActualCommitReportsUnknown(){
        if(!available)QSKIP("Fixture unavailable");QString error;auto owner=application();QVERIFY2(owner->start(&error),qPrintable(error));
        auto runtime=owner->stopForRecovery(QDeadlineTimer(120000),&error);QVERIFY2(runtime,qPrintable(error));
        auto auth=package_recovery::recoverySqlAuthorization(request(),grantReader(),"locked-grant");
        auto late=[&](QSqlDatabase &db,QString *why){
            {QSqlQuery q(db);if(q.exec("SHOW SESSION STATUS LIKE 'Com_commit'")&&q.next()&&q.value(1).toULongLong()>0)owner.reset();}
            return auth(db,why);
        };
        auto tx=package_recovery::acquireMaintenanceTransaction(config,{},runtime,allowed(),late);QVERIFY(tx);QVERIFY(insert(tx.value()->database()));
        auto result=tx.value()->commit(allowed(),[](QSqlDatabase&,QString*){return true;});QVERIFY(result);QCOMPARE(result.value(),CommitState::Unknown);
        QVERIFY(!owner);
        {QSqlQuery q(writer);QVERIFY(q.exec("SELECT COUNT(*) FROM projects WHERE project_id='barrier-committed'")&&q.next());QCOMPARE(q.value(0).toInt(),1);}
        QVERIFY(execute(writer,"DELETE FROM projects WHERE project_id='barrier-committed'"));
    }
    void cleanupTestCase(){if(writer.isValid()){
        if(!actor.sessionId.isEmpty()){QSqlQuery q(writer);q.prepare("DELETE FROM iam_sessions WHERE session_id=?");q.addBindValue(actor.sessionId);q.exec();}
        writer.close();writer={};removeMySqlDatabase("recovery-storage-test-writer");}qunsetenv("POWERCOMMSCADA_RECOVERY_RUNTIME_TEST_PEPPER");}
};
QTEST_GUILESS_MAIN(RecoveryStorageTest)
#include "test_mysql_package_recovery_transaction.moc"
