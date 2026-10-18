#include "powercommscada/control/Control.h"
#include "powercommscada/persistence/mysql/MySqlControlRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"
#include "powercommscada/identity/Authorization.h"
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
using namespace control;

class MySqlControlTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void targetCasReplayReferenceAuthorizationAndAuditRollback();
    void commandsBindApprovalAuditAndRestartUnknown();
    void inheritedTargetsAndArchivedHistoryCannotDispatch();
    void internalSystemAuthorization();
    void cleanupTestCase();
private:
    ControlCommand command(QString id,QString key,QString actor="operator-1");
    MySqlProbeConfig m_config;
    std::unique_ptr<MySqlControlRepository> m_repository;
    QSqlDatabase m_fixture;
    ControlTargetSet m_targets;
    bool m_available=false;
};
void MySqlControlTest::initTestCase() {
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_control_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A new disposable real MySQL control database is required");
    m_config.databaseName=database;m_config.username="root";
    m_config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);QCOMPARE(migrations.value().last().logicalVersion,quint64(34));
    MySqlMigrationOptions options;options.connection=m_config;options.actor="control-test";options.backupConfirmed=true;
    auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());
    QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    auto projects=MySqlProjectRepository::connect(m_config,{});QVERIFY(projects);
    project::Project project;project.projectId="control-project";project.name="控制隔离回归";
    project.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(project));
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);
    project::ProjectRevision draft;draft.projectId=project.projectId;draft.revisionId="control-revision";
    QVERIFY(revisions.value()->createDraft(draft,1,0));
    auto channels=MySqlChannelRepository::connect(m_config,{});QVERIFY(channels);
    project::Channel channel;channel.projectId=project.projectId;channel.revisionId=draft.revisionId;
    channel.channelId="input-1";channel.nodeId="node-1";channel.protocolId="iec104";channel.enabled=true;
    project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";channel.iec104Client=settings;
    QVERIFY(channels.value()->createInDraft(channel,1));
    auto points=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(points);
    project::LogicalPoint point;point.projectId=project.projectId;point.revisionId=draft.revisionId;
    point.pointId="point-1";point.name="模拟位置";point.iec104Inputs={{"binding-1",channel.channelId,100,1,true}};
    QVERIFY(points.value()->createInDraft(point,2));
    auto repository=MySqlControlRepository::connect(m_config,{});QVERIFY(repository);m_repository=repository.takeValue();
    m_fixture=QSqlDatabase::addDatabase("QMYSQL","control-test-fixture");
    m_fixture.setHostName(m_config.host);m_fixture.setPort(m_config.port);m_fixture.setDatabaseName(database);
    QVERIFY(m_fixture.open(m_config.username,{}));
    m_targets.projectId=project.projectId;m_targets.revisionId=draft.revisionId;
    ControlTarget target;target.targetId="open-1";target.nodeId=channel.nodeId;target.pointId=point.pointId;
    target.targetBindingId="binding-1";target.configRevision=draft.revisionId;target.sourceGeneration="1";target.enabled=true;
    auto close=target;close.targetId="close-1";close.action=ControlAction::Close;
    m_targets.targets={target,close};m_targets.scenes={{"scene-1","设备控制场景",false,{{"open-1",{}}}}};m_available=true;
}
void MySqlControlTest::targetCasReplayReferenceAuthorizationAndAuditRollback() {
    if(!m_available)QSKIP("Disposable fixture unavailable");
    const auto empty=m_repository->findTargets(m_targets.projectId,m_targets.revisionId);
    QVERIFY(empty&&empty.value());QCOMPARE(empty.value()->rowVersion,quint64(0));
    QCOMPARE(empty.value()->revisionRowVersion,quint64(3));QVERIFY(empty.value()->targets.isEmpty());
    const auto input=m_targets;auto saved=m_repository->saveDraft(input,0,3,u"save-1",u"engineer",[]{return true;});
    QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));QCOMPARE(saved.value().rowVersion,quint64(1));
    QCOMPARE(saved.value().revisionRowVersion,quint64(4));
    QVERIFY(!m_repository->findPublishedTargets(input.projectId).value());
    auto replay=m_repository->saveDraft(input,0,3,u"save-1",u"engineer");QVERIFY(replay);QCOMPARE(replay.value().rowVersion,quint64(1));
    auto denied=m_repository->findTargetOperation(input.projectId,u"save-1",u"other-actor");QVERIFY(denied);QVERIFY(!denied.value());
    auto changed=input;changed.targets[0].action=ControlAction::Close;
    auto rejected=m_repository->saveDraft(changed,0,3,u"save-1",u"engineer");QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::Conflict);
    rejected=m_repository->saveDraft(input,0,4,u"stale-set",u"engineer");QVERIFY(!rejected);
    rejected=m_repository->saveDraft(input,1,3,u"stale-revision",u"engineer");QVERIFY(!rejected);
    auto invalid=input;invalid.targets[0].nodeId="other-node";
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-node",u"engineer");QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_TARGET_NODE_MISMATCH"));
    invalid=input;invalid.targets[0].targetBindingId="wrong-binding";
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-binding",u"engineer");QVERIFY(!rejected);
    invalid=input;invalid.targets[0].equipmentId="missing-equipment";
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-equipment",u"engineer");QVERIFY(!rejected);
    rejected=m_repository->saveDraft(input,1,4,u"revoked",u"engineer",[]{return false;});QVERIFY(!rejected);
    auto noOperation=m_repository->findTargetOperation(input.projectId,u"revoked",u"engineer");QVERIFY(noOperation);QVERIFY(!noOperation.value());
    QSqlQuery fixture(m_fixture);
    QVERIFY(fixture.exec("CREATE TRIGGER control_fail_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated audit failure'"));
    rejected=m_repository->saveDraft(input,1,4,u"audit-failure",u"engineer");QVERIFY(!rejected);
    QVERIFY(fixture.exec("DROP TRIGGER control_fail_audit"));
    auto unchanged=m_repository->findTargets(input.projectId,input.revisionId);QVERIFY(unchanged&&unchanged.value());
    QCOMPARE(unchanged.value()->rowVersion,quint64(1));QCOMPARE(unchanged.value()->revisionRowVersion,quint64(4));
    saved=m_repository->saveDraft(input,1,4,u"save-2",u"engineer");QVERIFY(saved);m_targets=saved.value();
    auto original=m_repository->findTargetOperation(input.projectId,u"save-1",u"engineer");QVERIFY(original&&original.value());
    QCOMPARE(original.value()->rowVersion,quint64(1));QCOMPARE(original.value()->revisionRowVersion,quint64(4));
    // Only this disposable fixture installs a published baseline; no runtime,
    // network endpoint or physical device is started by this persistence test.
    QVERIFY(fixture.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='control-revision'"));
    QVERIFY(fixture.exec("UPDATE projects SET project_status='active',active_revision_id='control-revision',row_version=row_version+1 WHERE project_id='control-project'"));
    auto published=m_repository->findPublishedTargets(input.projectId);QVERIFY(published&&published.value());m_targets=*published.value();QCOMPARE(m_targets.scenes.size(),1);QCOMPARE(m_targets.scenes.first().name,QStringLiteral("设备控制场景"));
}
ControlCommand MySqlControlTest::command(QString id,QString key,QString actor) {
    ControlCommand result;result.projectId=m_targets.projectId;result.commandId=std::move(id);result.idempotencyKey=std::move(key);
    result.target=m_targets.targets.first();result.actor={std::move(actor),"83111e8b-98f2-4a0f-a3b4-453cb72ab7b2",1};
    result.createdAtUtc=result.updatedAtUtc=QDateTime::currentDateTimeUtc();result.deadlineUtc=result.createdAtUtc.addSecs(120);
    result.requestSha256=controlCommandDigest(result);return result;
}
void MySqlControlTest::commandsBindApprovalAuditAndRestartUnknown() {
    if(!m_available)QSKIP("Disposable fixture unavailable");
    auto original=command("command-1","key-1");auto created=m_repository->createCommand(original,1,[]{return true;});
    QVERIFY2(created,created?"":qPrintable(created.error().diagnosticCode));
    auto replay=original;replay.createdAtUtc=replay.updatedAtUtc=original.createdAtUtc.addMSecs(1);
    auto duplicate=m_repository->createCommand(replay,1,[]{return true;});QVERIFY(duplicate);QCOMPARE(duplicate.value().rowVersion,quint64(1));
    auto changed=original;changed.target.action=ControlAction::Close;changed.requestSha256=controlCommandDigest(changed);
    auto rejected=m_repository->createCommand(changed,1);QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::Conflict);
    auto overflow=command("capacity","capacity");rejected=m_repository->createCommand(overflow,1);QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::CapacityExceeded);
    auto crossProject=m_repository->findCommand(u"other-project",original.commandId);QVERIFY(crossProject&&!crossProject.value());
    auto approve=original;approve.status=ControlStatus::Ready;approve.rowVersion=2;approve.updatedAtUtc=approve.approvedAtUtc=QDateTime::currentDateTimeUtc();
    approve.approver={"operator-2","b6efc105-a340-42df-97b5-ea8f0a5c3fea",2};approve.auditActorId=approve.approver.actorId;
    auto transitioned=m_repository->transitionCommand(approve,1,[]{return true;});QVERIFY2(transitioned,transitioned?"":qPrintable(transitioned.error().diagnosticCode));
    auto intent=approve;intent.status=ControlStatus::Dispatching;intent.rowVersion=3;intent.executionGeneration=42;intent.updatedAtUtc=QDateTime::currentDateTimeUtc();
    auto altered=intent;altered.approver.authzVersion=3;
    rejected=m_repository->transitionCommand(altered,2);QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_APPROVAL_IMMUTABLE"));
    rejected=m_repository->transitionCommand(intent,2,[]{return false;});QVERIFY(!rejected);
    QSqlQuery fixture(m_fixture);
    QVERIFY(fixture.exec("CREATE TRIGGER control_fail_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated audit failure'"));
    rejected=m_repository->transitionCommand(intent,2);QVERIFY(!rejected);QVERIFY(fixture.exec("DROP TRIGGER control_fail_audit"));
    auto afterFailure=m_repository->findCommand(original.projectId,original.commandId);QVERIFY(afterFailure&&afterFailure.value());
    QCOMPARE(afterFailure.value()->status,ControlStatus::Ready);QCOMPARE(afterFailure.value()->rowVersion,quint64(2));
    transitioned=m_repository->transitionCommand(intent,2);QVERIFY(transitioned);
    auto sent=intent;sent.status=ControlStatus::Sent;sent.rowVersion=4;sent.updatedAtUtc=QDateTime::currentDateTimeUtc();
    QVERIFY(m_repository->transitionCommand(sent,3));
    auto pending=command("command-2","key-2");pending.target=m_targets.targets.last();
    pending.requestSha256=controlCommandDigest(pending);QVERIFY(m_repository->createCommand(pending,16));
    auto competing=pending;competing.status=ControlStatus::Ready;competing.rowVersion=2;
    competing.approver=approve.approver;competing.approvedAtUtc=competing.updatedAtUtc=QDateTime::currentDateTimeUtc();
    QVERIFY(m_repository->transitionCommand(competing,1));
    auto competingIntent=competing;competingIntent.status=ControlStatus::Dispatching;competingIntent.rowVersion=3;
    competingIntent.executionGeneration=42;competingIntent.updatedAtUtc=QDateTime::currentDateTimeUtc();
    rejected=m_repository->transitionCommand(competingIntent,2);QVERIFY(!rejected);
    QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_TARGET_BUSY"));
    m_repository.reset();auto reconnect=MySqlControlRepository::connect(m_config,{});QVERIFY(reconnect);m_repository=reconnect.takeValue();
    auto recovered=m_repository->reconcileInterrupted(QDateTime::currentDateTimeUtc());QVERIFY(recovered);QCOMPARE(recovered.value(),quint64(1));
    auto unknown=m_repository->findCommand(sent.projectId,sent.commandId);QVERIFY(unknown&&unknown.value());QCOMPARE(unknown.value()->status,ControlStatus::ResultUnknown);
    QCOMPARE(unknown.value()->executionGeneration,quint64(42));QCOMPARE(unknown.value()->approver.actorId,approve.approver.actorId);
    competingIntent.updatedAtUtc=QDateTime::currentDateTimeUtc();
    rejected=m_repository->transitionCommand(competingIntent,2);QVERIFY(!rejected);
    QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_TARGET_BUSY"));
    QVERIFY(m_repository->reconcileInterrupted(QDateTime::currentDateTimeUtc()));
    recovered=m_repository->reconcileInterrupted(pending.deadlineUtc.addMSecs(1));QVERIFY(recovered);QCOMPARE(recovered.value(),quint64(1));
    auto expired=m_repository->findCommand(pending.projectId,pending.commandId);QVERIFY(expired&&expired.value());QCOMPARE(expired.value()->status,ControlStatus::Expired);
    auto terminal=*unknown.value();terminal.status=ControlStatus::Sent;++terminal.rowVersion;terminal.updatedAtUtc=QDateTime::currentDateTimeUtc();
    rejected=m_repository->transitionCommand(terminal,unknown.value()->rowVersion);QVERIFY(!rejected);
    QVERIFY(fixture.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE module_id='control' AND command_id='command-1'"));
    QVERIFY(fixture.next());QCOMPARE(fixture.value(0).toInt(),5);
    fixture.finish();
    QVERIFY(fixture.exec("SELECT outcome FROM iam_administration_audit WHERE module_id='control' AND command_id='command-1' AND reason_code='CONTROL_RESTART_RESULT_UNKNOWN'"));
    QVERIFY(fixture.next());QCOMPARE(fixture.value(0).toString(),QStringLiteral("failed"));
}
void MySqlControlTest::inheritedTargetsAndArchivedHistoryCannotDispatch() {
    if(!m_available)QSKIP("Disposable fixture unavailable");
    auto projects=MySqlProjectRepository::connect(m_config,{});QVERIFY(projects);auto foundProject=projects.value()->findById(m_targets.projectId);QVERIFY(foundProject&&foundProject.value());
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);
    project::ProjectRevision draft;draft.projectId=m_targets.projectId;draft.revisionId="control-next";draft.basedOnRevisionId=m_targets.revisionId;
    auto made=revisions.value()->createDraft(draft,foundProject.value()->rowVersion,m_targets.revisionRowVersion);QVERIFY2(made,made?"":qPrintable(made.error().diagnosticCode));
    auto inherited=m_repository->findTargets(draft.projectId,draft.revisionId);QVERIFY(inherited&&inherited.value());
    QCOMPARE(inherited.value()->rowVersion,quint64(1));QCOMPARE(inherited.value()->targets.first().configRevision,draft.revisionId);
    auto live=m_repository->findCommand(m_targets.projectId,u"command-1");QVERIFY(live&&live.value());
    std::optional<ControlCommand> archive;
    QVERIFY(project::ControlCommandPackageCodec::decode(project::ControlCommandPackageCodec::encode(*live.value()),
        project::ProjectPackageImportMode::BackupRestore,&archive));QVERIFY(archive&&archive->archived);
    archive->rowVersion=live.value()->rowVersion+1;
    auto rejected=m_repository->transitionCommand(*archive,live.value()->rowVersion);QVERIFY(!rejected);
    rejected=m_repository->createCommand(*archive,16);QVERIFY(!rejected);
}
void MySqlControlTest::internalSystemAuthorization(){
 if(!m_available)QSKIP("Disposable fixture unavailable");
 QSqlQuery q(m_fixture);
 QVERIFY(q.exec("INSERT INTO iam_system_subjects VALUES ('rules','control-project','自动联动',1,1,1,'','','scada.rules','internal_rules',UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
 QVERIFY(q.exec("INSERT INTO iam_roles VALUES ('auto-role','自动控制',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
 QVERIFY(q.exec("INSERT INTO iam_role_permissions VALUES ('auto-role','control.request',UTC_TIMESTAMP(6)),('auto-role','point.read',UTC_TIMESTAMP(6))"));
 QVERIFY(q.exec("INSERT INTO iam_subject_role_scope_bindings VALUES ('auto-grant','system','rules','auto-role','control-project','point','point-1',NULL,NULL,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
 auto roles=MySqlAuthorizationRepository::connect(m_config,{});QVERIFY(roles);
 auto loaded=roles.value()->loadForInternalSystem(u"rules",u"control-project");QVERIFY2(loaded,loaded?"":qPrintable(loaded.error().diagnosticCode));QCOMPARE(loaded.value().bindings.size(),1);
 identity::ResourceContext resource;resource.projectId="control-project";resource.scopeIds.insert(identity::ScopeType::Point,"point-1");
 QVERIFY(identity::AuthorizationEvaluator{}.allows(u"rules",loaded.value().bindings,u"control.request",resource,QDateTime::currentDateTimeUtc()));
 resource.scopeIds[identity::ScopeType::Point]="point-2";QVERIFY(!identity::AuthorizationEvaluator{}.allows(u"rules",loaded.value().bindings,u"control.request",resource,QDateTime::currentDateTimeUtc()));
 QVERIFY(!roles.value()->loadForInternalSystem(u"rules",u"other-project"));
 QVERIFY(q.exec("UPDATE iam_system_subjects SET enabled=0,authz_version=2 WHERE system_id='rules'"));QVERIFY(!roles.value()->loadForInternalSystem(u"rules",u"control-project"));
 QVERIFY(q.exec("UPDATE iam_system_subjects SET enabled=1,trust_mode='certificate_fingerprint',peer_identity=REPEAT('a',64) WHERE system_id='rules'"));QVERIFY(!roles.value()->loadForInternalSystem(u"rules",u"control-project"));
}
void MySqlControlTest::cleanupTestCase() {
    m_repository.reset();m_fixture.close();m_fixture=QSqlDatabase();QSqlDatabase::removeDatabase("control-test-fixture");
}
QTEST_GUILESS_MAIN(MySqlControlTest)
#include "test_mysql_control.moc"
