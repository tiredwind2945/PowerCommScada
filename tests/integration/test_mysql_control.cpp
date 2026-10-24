#include "powercommscada/control/Control.h"
#include "powercommscada/control/ControlService.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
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
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
using namespace control;

void verifyProtocolControlLoop(const MySqlProbeConfig &,const ControlTargetSet &,const std::function<bool()> &,const std::function<bool()> &);

class MySqlControlTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void targetCasReplayReferenceAuthorizationAndAuditRollback();
    void commandsBindApprovalAuditAndRestartUnknown();
    void inheritedTargetsAndArchivedHistoryCannotDispatch();
    void internalSystemAuthorization();
    void feedbackLifecycleAndAuditAtomicity();
    void protocolDurableAuthorization();
    void protocolWireLoop();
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
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);QCOMPARE(migrations.value().last().logicalVersion,quint64(37));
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
    equipment::EquipmentDirectory directory;directory.projectId=project.projectId;
    directory.stations={{"station","测试站",{}, {}}};
    equipment::Equipment fan;fan.equipmentId="fan";fan.stationId="station";fan.name="测试风机";fan.category="fan";
    fan.pointSlots={{"remote","远方状态",{equipment::PointSemantic::SinglePoint},{},true}};
    fan.pointBindings={{"fan-remote","remote",point.pointId}};directory.equipment={fan};
    const auto directoryBytes=equipment::encodeEquipmentDirectory(directory);QVERIFY(!directoryBytes.isEmpty());
    QSqlQuery fixture(m_fixture);fixture.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?)");
    fixture.addBindValue(draft.revisionId);fixture.addBindValue(directoryBytes);QVERIFY(fixture.exec());

    m_targets.projectId=project.projectId;m_targets.revisionId=draft.revisionId;
    ControlTarget target;target.targetId="open-1";target.nodeId=channel.nodeId;target.pointId=point.pointId;
    target.targetBindingId="binding-1";target.configRevision=draft.revisionId;target.sourceGeneration="1";target.enabled=true;
    target.equipmentId="fan";target.permissives={{"remote",point.pointId,"binding-1","1",true}};
    auto close=target;close.targetId="close-1";close.action=ControlAction::Close;
    m_targets.targets={target,close};m_targets.scenes={{"scene-1","设备控制场景",false,{{"open-1",{}}}}};m_available=true;
}
void MySqlControlTest::targetCasReplayReferenceAuthorizationAndAuditRollback() {
    if(!m_available)QSKIP("Disposable fixture unavailable");
    const auto empty=m_repository->findTargets(m_targets.projectId,m_targets.revisionId);
    QVERIFY(empty&&empty.value());QCOMPARE(empty.value()->rowVersion,quint64(0));
    QCOMPARE(empty.value()->revisionRowVersion,quint64(3));QVERIFY(empty.value()->targets.isEmpty());
    auto input=m_targets;input.targets[0].executionMode="protocol";input.targets[0].protocolControl=ControlProtocol{"input-1",1,500,true};auto saved=m_repository->saveDraft(input,0,3,u"save-1",u"engineer",[]{return true;});
    QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));QCOMPARE(saved.value().rowVersion,quint64(1));
    QCOMPARE(saved.value().revisionRowVersion,quint64(4));
    QCOMPARE(saved.value().targets[0].permissives[0].expectedValue,true);
    QCOMPARE(saved.value().targets[0].protocolControl->ioa,500);
    const auto readback=m_repository->findTargets(input.projectId,input.revisionId);QVERIFY(readback&&readback.value());
    QCOMPARE(readback.value()->targets[0].protocolControl->channelId,QStringLiteral("input-1"));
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
    invalid=input;invalid.targets[0].protocolControl->channelId="other-channel";
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-command-channel",u"engineer");QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_PROTOCOL_CHANNEL_MISMATCH"));
    invalid=input;invalid.targets[0].protocolControl->commonAddress=2;
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-command-ca",u"engineer");QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_PROTOCOL_CHANNEL_MISMATCH"));
    invalid=input;invalid.targets[0].equipmentId="missing-equipment";
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-equipment",u"engineer");QVERIFY(!rejected);
    invalid=input;invalid.targets[0].permissives[0].pointId="not-on-device";
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-permissive-point",u"engineer");QVERIFY(!rejected);
    invalid=input;invalid.targets[0].permissives[0].bindingId="wrong-condition-binding";
    rejected=m_repository->saveDraft(invalid,1,4,u"bad-permissive-binding",u"engineer");QVERIFY(!rejected);
    rejected=m_repository->saveDraft(input,1,4,u"revoked",u"engineer",[]{return false;});QVERIFY(!rejected);
    auto noOperation=m_repository->findTargetOperation(input.projectId,u"revoked",u"engineer");QVERIFY(noOperation);QVERIFY(!noOperation.value());
    QSqlQuery fixture(m_fixture);
    QVERIFY(fixture.exec("CREATE TRIGGER control_fail_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated audit failure'"));
    rejected=m_repository->saveDraft(input,1,4,u"audit-failure",u"engineer");QVERIFY(!rejected);
    QVERIFY(fixture.exec("DROP TRIGGER control_fail_audit"));
    auto unchanged=m_repository->findTargets(input.projectId,input.revisionId);QVERIFY(unchanged&&unchanged.value());
    QCOMPARE(unchanged.value()->rowVersion,quint64(1));QCOMPARE(unchanged.value()->revisionRowVersion,quint64(4));
    input.targets[0].protocolControl.reset();input.targets[0].executionMode="simulation";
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
void MySqlControlTest::feedbackLifecycleAndAuditAtomicity(){
 if(!m_available)QSKIP("Disposable fixture unavailable");
 auto draft=m_repository->findTargets(m_targets.projectId,u"control-next");QVERIFY(draft&&draft.value());
 auto points=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(points);
 project::LogicalPoint p;p.projectId=m_targets.projectId;p.revisionId="control-next";p.pointId="feedback";p.name="独立反馈";p.iec104Inputs={{"feedback-binding","input-1",101,1,true}};
 QVERIFY(points.value()->createInDraft(p,draft.value()->revisionRowVersion));
 QSqlQuery q(m_fixture);q.prepare("SELECT directory_json FROM project_equipment_directories WHERE revision_id='control-next'");QVERIFY(q.exec());QVERIFY(q.next());
 equipment::EquipmentDirectory directory;QVERIFY(equipment::decodeEquipmentDirectory(q.value(0).toByteArray(),&directory));q.finish();
 directory.equipment[0].pointSlots.append({"feedback","运行反馈",{equipment::PointSemantic::SinglePoint},{},true});directory.equipment[0].pointBindings.append({"feedback-equipment-binding","feedback",p.pointId});
 q.prepare("UPDATE project_equipment_directories SET directory_json=? WHERE revision_id='control-next'");q.addBindValue(equipment::encodeEquipmentDirectory(directory));QVERIFY(q.exec());
 draft=m_repository->findTargets(m_targets.projectId,u"control-next");QVERIFY(draft&&draft.value());auto set=*draft.value();set.targets[0].feedback=ControlFeedback{p.pointId,"feedback-binding","1",true,5000};set.targets[0].approvalRequired=false;
 auto saved=m_repository->saveDraft(set,set.rowVersion,set.revisionRowVersion,u"feedback-save",u"engineer",[]{return true;});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
 QVERIFY(q.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='control-next'"));
 QVERIFY(q.exec("UPDATE projects SET active_revision_id='control-next',row_version=row_version+1 WHERE project_id='control-project'"));
 // Earlier test receipts are removed only in this disposable fixture to isolate its binding lock.
 QVERIFY(q.exec("DELETE FROM control_commands"));
 const auto start=QDateTime::currentDateTimeUtc();auto clock=start;
 ControlRuntimeState state{"control-next","1",9,true,true,true,true};state.streamId="feedback-stream";
 realtime::PointState observation;observation.pointId=p.pointId;observation.bindingId="feedback-binding";observation.sourceGeneration=1;observation.value=false;
 observation.quality.validity=realtime::Validity::Good;observation.quality.freshness=realtime::Freshness::Fresh;observation.receivedTime={start.addSecs(-1).toSecsSinceEpoch(),0};state.observation=observation;
 ControlService service(*m_repository,[](const auto&,auto,const auto&,auto,const auto&){return true;},[&](auto,const ControlTarget &t){auto input=state;input.observation->pointId=t.pointId;input.observation->bindingId=t.targetBindingId;input.observation->value=t.pointId!=p.pointId;return std::optional<ControlRuntimeState>{input};},[](const auto&){return ControlDispatchOutcome::Sent;},true,[&]{return clock;});
 ControlActor actor{"operator-1","11111111-1111-4111-8111-111111111111",1};
 ControlRequest request{m_targets.projectId,"feedback-command","feedback-key",set.targets[0].targetId,{},"control-next","1",start.addSecs(30)};
 auto created=service.request(request,actor,clock);QVERIFY2(created.succeeded(),qPrintable(created.reasonCode));auto dispatched=service.dispatch(request.projectId,request.commandId,created.command->rowVersion,clock);QVERIFY(dispatched.succeeded());QCOMPARE(dispatched.command->status,ControlStatus::Sent);
 auto receipt=service.receipt(request.projectId,request.commandId,9,ControlStatus::ProtocolCompleted,"CONTROL_SIMULATION_COMPLETED",clock);QVERIFY(receipt.succeeded());QCOMPARE(receipt.command->reasonCode,QStringLiteral("CONTROL_FEEDBACK_PENDING"));
 auto waiting=m_repository->pendingFeedback();QVERIFY(waiting);QCOMPARE(waiting.value().size(),1);
 auto tampered=*receipt.command;tampered.feedbackEvidence->streamId="different";tampered.status=ControlStatus::ResultUnknown;++tampered.rowVersion;
 QVERIFY(!m_repository->transitionCommand(tampered,receipt.command->rowVersion));
 clock=start.addSecs(1);observation.value=true;observation.receivedTime={clock.toSecsSinceEpoch(),quint32(clock.time().msec()*1000000)};
 realtime::PointPartitionBatch batch;batch.identity={request.projectId,"node-1","instance","control-next","feedback-stream"};batch.sessionEpoch=9;batch.updates={{3,observation}};
 QVERIFY(q.exec("CREATE TRIGGER feedback_fail_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='feedback audit failure'"));
 QVERIFY(!service.observeFeedback(request.projectId,request.commandId,&batch,clock).succeeded());
 auto stillPending=m_repository->findCommand(request.projectId,request.commandId);QVERIFY(stillPending&&stillPending.value());QCOMPARE(stillPending.value()->status,ControlStatus::Sent);QVERIFY(stillPending.value()->feedbackEvidence->sample.isEmpty());
 QVERIFY(q.exec("DROP TRIGGER feedback_fail_audit"));auto matched=service.observeFeedback(request.projectId,request.commandId,&batch,clock);QVERIFY2(matched.succeeded(),qPrintable(matched.reasonCode));QCOMPARE(matched.command->status,ControlStatus::ProtocolCompleted);
 waiting=m_repository->pendingFeedback();QVERIFY(waiting);QVERIFY(waiting.value().isEmpty());
 std::optional<ControlCommand> restored;QVERIFY(project::ControlCommandPackageCodec::decode(project::ControlCommandPackageCodec::encode(*matched.command),project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored&&restored->archived);QCOMPARE(restored->feedbackEvidence->sample,matched.command->feedbackEvidence->sample);
}

void MySqlControlTest::protocolDurableAuthorization(){
    if(!m_available)QSKIP("Disposable fixture unavailable");
    auto loaded=m_repository->findPublishedTargets(m_targets.projectId);QVERIFY(loaded&&loaded.value());auto set=*loaded.value();
    auto &target=set.targets[0];target.feedback.reset();target.executionMode="protocol";target.approvalRequired=true;
    target.protocolControl=ControlProtocol{"input-1",1,500,true};QVERIFY(validateControlTargetSet(set));
    // Fixture-only replacement of the published baseline; no product activation or device access.
    QSqlQuery q(m_fixture);q.prepare("UPDATE project_control_targets SET targets_json=? WHERE revision_id=?");
    q.addBindValue(encodeControlTargetSet(set));q.addBindValue(set.revisionId);QVERIFY(q.exec());
    const auto start=QDateTime::currentDateTimeUtc();
    ControlRuntimeState state{set.revisionId,"1",9,true,true,true,false};state.supportsProtocol=true;state.streamId="protocol-stream";
    realtime::PointState observation;observation.sourceGeneration=1;observation.value=true;
    observation.quality.validity=realtime::Validity::Good;observation.quality.freshness=realtime::Freshness::Fresh;
    observation.receivedTime={start.toSecsSinceEpoch(),quint32(start.time().msec()*1000000)};state.observation=observation;
    for(bool reconcile:{false,true}){
        const auto id=reconcile?QStringLiteral("protocol-interrupted"):QStringLiteral("protocol-complete");
        bool before=false,after=false;int sends=0;ControlCommand intent;
        ControlService service(*m_repository,[](const auto&,auto,const auto&,auto,const auto&){return true;},
            [&](auto,const ControlTarget &t){auto input=state;input.observation->pointId=t.pointId;input.observation->bindingId=t.targetBindingId;return std::optional<ControlRuntimeState>{input};},
            [&](const ControlCommand &c){++sends;intent=c;
                before=service.dispatchAuthorizationBlockReason(c,start).isEmpty();
                if(reconcile)m_repository->reconcileInterrupted(start.addSecs(1));
                after=service.dispatchAuthorizationBlockReason(c,start).isEmpty();
                return after?ControlDispatchOutcome::Sent:ControlDispatchOutcome::ResultUnknown;
            },true,[&]{return start;},ProtocolExecutionPolicy::HumanDiscrete);
        ControlActor actor{"operator-1","11111111-1111-4111-8111-111111111111",1},approver{"operator-2","22222222-2222-4222-8222-222222222222",1};
        ControlRequest request{set.projectId,id,id,target.targetId,{},set.revisionId,"1",start.addSecs(60)};
        auto created=service.request(request,actor,start);QVERIFY2(created.succeeded(),qPrintable(created.reasonCode));
        auto approved=service.approve(set.projectId,id,created.command->rowVersion,approver,start);QVERIFY2(approved.succeeded(),qPrintable(approved.reasonCode));
        const auto dispatched=service.dispatch(set.projectId,id,approved.command->rowVersion,start);
        QVERIFY(before);QCOMPARE(after,!reconcile);QCOMPARE(sends,1);
        if(!reconcile){QVERIFY2(dispatched.succeeded(),qPrintable(dispatched.reasonCode));
            auto result=service.receipt(set.projectId,id,9,ControlStatus::ProtocolCompleted,"CONTROL_PROTOCOL_COMPLETED",start);QVERIFY(result.succeeded());
        }else QVERIFY(!dispatched.succeeded()); // Recovery has already consumed the row version.
        auto stored=m_repository->findCommand(set.projectId,id);QVERIFY(stored&&stored.value());
        QCOMPARE(stored.value()->status,reconcile?ControlStatus::ResultUnknown:ControlStatus::ProtocolCompleted);
        QVERIFY(!service.dispatchAuthorizationBlockReason(intent,start).isEmpty());
        QVERIFY(service.request(request,actor,start).succeeded());QCOMPARE(sends,1);
        q.prepare("SELECT COUNT(*) FROM iam_administration_audit WHERE module_id='control' AND command_id=?");q.addBindValue(id);
        QVERIFY(q.exec());QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),reconcile?4:5);q.finish();
    }
}

void MySqlControlTest::protocolWireLoop(){
    if(!m_available)QSKIP("Disposable fixture unavailable");
    auto loaded=m_repository->findPublishedTargets(m_targets.projectId);QVERIFY(loaded&&loaded.value());
    QSqlQuery q(m_fixture);QVERIFY(q.exec("DELETE FROM control_commands"));
    auto accounts=MySqlIdentityRepository::connect(m_config,{});QVERIFY(accounts);
    for(const auto user:{"operator-1","operator-2"}){
        identity::LoginIdentityRecord record;record.user.userId=user;record.user.username=user;record.user.normalizedUsername=user;record.user.displayName=user;
        record.user.passwordChangeRequired=false;record.password.algorithm=identity::PasswordHasher::algorithmId();record.password.formatVersion=identity::PasswordHasher::formatVersion();
        record.password.iterations=600000;record.password.salt=QByteArray(16,'s');record.password.derivedKey=QByteArray(32,'h');record.password.pepperRef="fixture.pepper.v1";
        QVERIFY(accounts.value()->create(record));
    }
    QVERIFY(q.exec("INSERT INTO iam_roles VALUES ('wire-role','wire fixture',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
    for(const auto permission:{"workspace.ops.enter","control.request","control.approve","control.read","point.read"}){
        q.prepare("INSERT INTO iam_role_permissions VALUES ('wire-role',?,UTC_TIMESTAMP(6))");q.addBindValue(permission);QVERIFY(q.exec());
    }
    for(int i=1;i<=2;++i){const auto user=QString("operator-%1").arg(i);
        q.prepare("INSERT INTO iam_project_users VALUES ('control-project',?)");q.addBindValue(user);QVERIFY(q.exec());
        q.prepare("INSERT INTO iam_subject_role_scope_bindings VALUES (?,'human_user',?,'wire-role','control-project','project','control-project',NULL,NULL,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        q.addBindValue(QString("wire-binding-%1").arg(i));q.addBindValue(user);QVERIFY(q.exec());
        q.prepare("INSERT INTO iam_sessions VALUES (?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 1 HOUR),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 8 HOUR),NULL,NULL,1)");
        q.addBindValue(i==1?"11111111-1111-4111-8111-111111111111":"22222222-2222-4222-8222-222222222222");q.addBindValue(user);q.addBindValue(QByteArray(32,char('a'+i)));QVERIFY(q.exec());
    }
    QVERIFY(q.exec("INSERT INTO iam_project_roles VALUES ('control-project','wire-role')"));
    verifyProtocolControlLoop(m_config,*loaded.value(),[&]{return q.exec("DELETE FROM control_commands");},
        [&]{return q.exec("UPDATE iam_users SET authz_version=authz_version+1,row_version=row_version+1 WHERE user_id='operator-2'");});
    for(int i=0;i<3;++i){q.prepare("SELECT COUNT(*) FROM iam_administration_audit WHERE module_id='control' AND command_id=?");
        q.addBindValue(QString("wire-command-%1").arg(i));QVERIFY(q.exec());QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),i==0?5:4);q.finish();}

}

void MySqlControlTest::cleanupTestCase() {
    m_repository.reset();m_fixture.close();m_fixture=QSqlDatabase();QSqlDatabase::removeDatabase("control-test-fixture");
}
QTEST_GUILESS_MAIN(MySqlControlTest)
#include "test_mysql_control.moc"
