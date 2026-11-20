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
#include <QElapsedTimer>
#include <future>
#include <powercomm/controlwire/ProtocolRecovery.h>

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
    void resourceClaimsKeepUnknownAndSerializePhysicalAliases();
    void executionEvidenceAndReleaseRecordsStayAtomic();
    void deviceOperationCapacityStorageAndPages();
    void cleanupTestCase();
private:
    ControlCommand command(QString id,QString key,QString actor="operator-1");
    void resourceFixture(QString projectId,QString revisionId,QString nodeId,QString channelId,quint16 port,ControlTargetSet *result);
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
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);QVERIFY(migrations.value().last().logicalVersion>=quint64(64));QVERIFY(std::any_of(migrations.value().cbegin(),migrations.value().cend(),[](const auto &m){return m.logicalVersion==64;}));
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
 QVERIFY(q.exec("INSERT INTO iam_subject_role_scope_bindings (binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,valid_from,valid_until,enabled,row_version,created_at,updated_at) VALUES ('auto-grant','system','rules','auto-role','control-project','point','point-1',NULL,NULL,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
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
 QVERIFY(q.exec("DELETE FROM control_recovery_records"));
 QVERIFY(q.exec("DELETE FROM control_commands"));
 const auto start=QDateTime::currentDateTimeUtc();auto clock=start;
 ControlRuntimeState state{"control-next","1",9,true,true,true,true};state.streamId="feedback-stream";
 realtime::PointState observation;observation.pointId=p.pointId;observation.bindingId="feedback-binding";observation.sourceGeneration=1;observation.value=false;
 observation.quality.validity=realtime::Validity::Good;observation.quality.freshness=realtime::Freshness::Fresh;observation.receivedTime={start.addSecs(-1).toSecsSinceEpoch(),0};state.observation=observation;
 ControlService service(*m_repository,[](const auto&,auto,const auto&,auto,const auto&){return true;},[&](auto,const ControlTarget &t){auto input=state;input.observation->pointId=t.pointId;input.observation->bindingId=t.targetBindingId;input.observation->value=t.pointId!=p.pointId;return std::optional<ControlRuntimeState>{input};},[](const auto&){return ControlDispatchOutcome::Sent;},true,[&]{return clock;});
 ControlActor actor{"operator-1","11111111-1111-4111-8111-111111111111",1};
 ControlRequest request{m_targets.projectId,"feedback-command","feedback-key",set.targets[0].targetId,{},"control-next","1",start.addSecs(30)};
 auto created=service.request(request,actor,clock);QVERIFY2(created.succeeded(),qPrintable(created.reasonCode));auto dispatched=service.dispatch(request.projectId,request.commandId,created.command->rowVersion,clock);QVERIFY(dispatched.succeeded());QCOMPARE(dispatched.command->status,ControlStatus::Sent);
 // Input loss monitoring starts at send, before the protocol completion receipt.
 auto beforeReceipt=m_repository->pendingFeedback();QVERIFY(beforeReceipt);QCOMPARE(beforeReceipt.value().size(),1);QVERIFY(!beforeReceipt.value().first().feedbackEvidence->protocolCompletedAtUtc.isValid());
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
    QSqlQuery q(m_fixture);QVERIFY(q.exec("DELETE FROM control_recovery_records"));
 QVERIFY(q.exec("DELETE FROM control_commands"));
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
        q.prepare("INSERT INTO iam_subject_role_scope_bindings (binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,valid_from,valid_until,enabled,row_version,created_at,updated_at) VALUES (?,'human_user',?,'wire-role','control-project','project','control-project',NULL,NULL,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        q.addBindValue(QString("wire-binding-%1").arg(i));q.addBindValue(user);QVERIFY(q.exec());
        q.prepare("INSERT INTO iam_sessions VALUES (?,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 1 HOUR),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 8 HOUR),NULL,NULL,1)");
        q.addBindValue(i==1?"11111111-1111-4111-8111-111111111111":"22222222-2222-4222-8222-222222222222");q.addBindValue(user);q.addBindValue(QByteArray(32,char('a'+i)));QVERIFY(q.exec());
    }
    QVERIFY(q.exec("INSERT INTO iam_project_roles VALUES ('control-project','wire-role')"));
    verifyProtocolControlLoop(m_config,*loaded.value(),[&]{return q.exec("DELETE FROM control_recovery_records")&&q.exec("DELETE FROM control_commands");},
        [&]{return q.exec("UPDATE iam_users SET authz_version=authz_version+1,row_version=row_version+1 WHERE user_id='operator-2'");});
    for(int i=0;i<3;++i){q.prepare("SELECT COUNT(*) FROM iam_administration_audit WHERE module_id='control' AND command_id=?");
        q.addBindValue(QString("wire-command-%1").arg(i));QVERIFY(q.exec());QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),i==0?5:4);q.finish();}

}


void MySqlControlTest::resourceFixture(QString projectId,QString revisionId,QString nodeId,QString channelId,quint16 port,ControlTargetSet *result) {
    auto projects=MySqlProjectRepository::connect(m_config,{});QVERIFY(projects);
    project::Project project;project.projectId=projectId;project.name="资源互斥隔离工程";project.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(project));
    auto revisions=MySqlProjectRevisionRepository::connect(m_config,{});QVERIFY(revisions);
    project::ProjectRevision revision;revision.projectId=projectId;revision.revisionId=revisionId;QVERIFY(revisions.value()->createDraft(revision,1,0));
    auto channels=MySqlChannelRepository::connect(m_config,{});QVERIFY(channels);
    project::Channel channel;channel.projectId=projectId;channel.revisionId=revisionId;channel.channelId=channelId;channel.nodeId=nodeId;channel.protocolId="iec104";channel.enabled=true;
    project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.port=port;channel.iec104Client=settings;QVERIFY(channels.value()->createInDraft(channel,1));
    auto points=MySqlLogicalPointRepository::connect(m_config,{});QVERIFY(points);
    for(int i=0;i<2;++i){project::LogicalPoint point;point.projectId=projectId;point.revisionId=revisionId;point.pointId=QString("resource-point-%1").arg(i);point.name="资源互斥状态";point.iec104Inputs={{QString("resource-binding-%1").arg(i),channelId,quint32(100+i),1,true}};QVERIFY(points.value()->createInDraft(point,2+i));}
    equipment::EquipmentDirectory directory;directory.projectId=projectId;directory.stations={{"station","测试站",{},{}}};
    equipment::Equipment fan;fan.equipmentId="resource-fan";fan.stationId="station";fan.name="同设备多目标风机";fan.category="fan";
    fan.pointSlots={{"first","第一来源",{equipment::PointSemantic::SinglePoint},{},true},{"second","第二来源",{equipment::PointSemantic::SinglePoint},{},true}};
    fan.pointBindings={{"equipment-first","first","resource-point-0"},{"equipment-second","second","resource-point-1"}};directory.equipment={fan};
    QSqlQuery q(m_fixture);q.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES(?,1,?)");q.addBindValue(revisionId);q.addBindValue(equipment::encodeEquipmentDirectory(directory));QVERIFY(q.exec());
    ControlTargetSet set;set.projectId=projectId;set.revisionId=revisionId;
    for(int i=0;i<2;++i){ControlTarget target;target.targetId=QString("resource-target-%1").arg(i);target.equipmentId=fan.equipmentId;target.nodeId=nodeId;target.pointId=QString("resource-point-%1").arg(i);target.targetBindingId=QString("resource-binding-%1").arg(i);target.action=ControlAction::Start;target.approvalRequired=false;target.configRevision=revisionId;target.sourceGeneration="1";target.enabled=true;target.executionMode="protocol";target.protocolControl=ControlProtocol{channelId,1,500+i,true};set.targets.append(target);}
    auto saved=m_repository->saveDraft(set,0,4,QString("resource-save-%1").arg(projectId),u"engineer",[]{return true;});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
    q.prepare("UPDATE project_revisions SET revision_status='published' WHERE revision_id=?");q.addBindValue(revisionId);QVERIFY(q.exec());
    q.prepare("UPDATE projects SET project_status='active',active_revision_id=?,row_version=row_version+1 WHERE project_id=?");q.addBindValue(revisionId);q.addBindValue(projectId);QVERIFY(q.exec());
    *result=saved.value();
}

void MySqlControlTest::resourceClaimsKeepUnknownAndSerializePhysicalAliases() {
    if(!m_available)QSKIP("Disposable fixture unavailable");
    ControlTargetSet equipmentSet;resourceFixture("resource-equipment","resource-equipment-rev","resource-node","resource-channel",12404,&equipmentSet);QCOMPARE(equipmentSet.targets.size(),2);
    auto ready=[&](const ControlTargetSet &set,int target,QString id){auto c=command(id,id);c.projectId=set.projectId;c.target=set.targets[target];c.status=ControlStatus::Ready;c.requestSha256=controlCommandDigest(c);return c;};
    auto first=ready(equipmentSet,0,"equipment-first-command"),other=ready(equipmentSet,1,"equipment-other-command");
    auto createdFirst=m_repository->createCommand(first,MaximumPendingControlCommands,[]{return true;});QVERIFY2(createdFirst,createdFirst?"":qPrintable(createdFirst.error().diagnosticCode));auto createdOther=m_repository->createCommand(other,MaximumPendingControlCommands,[]{return true;});QVERIFY2(createdOther,createdOther?"":qPrintable(createdOther.error().diagnosticCode));
    first.status=ControlStatus::Dispatching;first.rowVersion=2;first.executionGeneration=71;QVERIFY(m_repository->transitionCommand(first,1,[]{return true;}));
    other.status=ControlStatus::Dispatching;other.rowVersion=2;other.executionGeneration=72;
    auto rejected=m_repository->transitionCommand(other,1,[]{return true;});QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_TARGET_BUSY"));
    first.status=ControlStatus::ResultUnknown;first.rowVersion=3;first.reasonCode="CONTROL_TEST_UNKNOWN";QVERIFY(m_repository->transitionCommand(first,2,[]{return true;}));
    rejected=m_repository->transitionCommand(other,1,[]{return true;});QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CONTROL_TARGET_BUSY"));
    auto records=m_repository->recoveryRecords(first.projectId,first.commandId);QVERIFY(records);int occupied=0;for(const auto&r:records.value())if(r.kind=="occupancy"&&r.occupied)++occupied;QCOMPARE(occupied,3);
    auto untouched=m_repository->findCommand(other.projectId,other.commandId);QVERIFY(untouched&&untouched.value());QCOMPARE(untouched.value()->status,ControlStatus::Ready);QCOMPARE(untouched.value()->executionGeneration,quint64(0));

    // Two owning threads/connections race on the same physical address while
    // project, node, channel, device and source-binding identities all differ.
    ControlTargetSet a,b;resourceFixture("resource-alias-a","resource-alias-rev-a","alias-node-a","alias-channel-a",12405,&a);resourceFixture("resource-alias-b","resource-alias-rev-b","alias-node-b","alias-channel-b",12405,&b);QCOMPARE(a.targets.size(),2);QCOMPARE(b.targets.size(),2);
    auto left=ready(a,0,"physical-left"),right=ready(b,0,"physical-right");QVERIFY(m_repository->createCommand(left,MaximumPendingControlCommands,[]{return true;}));QVERIFY(m_repository->createCommand(right,MaximumPendingControlCommands,[]{return true;}));
    left.status=right.status=ControlStatus::Dispatching;left.rowVersion=right.rowVersion=2;left.executionGeneration=81;right.executionGeneration=82;
    std::promise<void> start;auto gate=start.get_future().share();
    auto compete=[configuration=m_config,gate](ControlCommand candidate)->DbResult<ControlCommand>{auto connection=MySqlControlRepository::connect(configuration,{});if(!connection)return DbResult<ControlCommand>::failure(connection.error());gate.wait();return connection.value()->transitionCommand(candidate,1,[]{return true;});};
    auto leftFuture=std::async(std::launch::async,compete,left),rightFuture=std::async(std::launch::async,compete,right);start.set_value();const auto leftResult=leftFuture.get(),rightResult=rightFuture.get();
    QVERIFY(bool(leftResult)!=bool(rightResult));const auto &loser=leftResult?rightResult:leftResult;QCOMPARE(loser.error().diagnosticCode,QStringLiteral("CONTROL_TARGET_BUSY"));
    const auto winner=leftResult?left:right;auto held=m_repository->recoveryRecords(winner.projectId,winner.commandId);QVERIFY(held);occupied=0;for(const auto&r:held.value())if(r.kind=="occupancy"&&r.occupied)++occupied;QCOMPARE(occupied,3);
}

void MySqlControlTest::executionEvidenceAndReleaseRecordsStayAtomic() {
    if(!m_available)QSKIP("Disposable fixture unavailable");
    ControlTargetSet set;resourceFixture("resource-release","resource-release-rev","release-node","release-channel",12406,&set);QCOMPARE(set.targets.size(),2);
    auto original=command("release-original","release-original-key");original.projectId=set.projectId;original.target=set.targets[0];original.status=ControlStatus::Ready;original.deadlineUtc=original.createdAtUtc.addSecs(2);original.requestSha256=controlCommandDigest(original);
    auto createdOriginal=m_repository->createCommand(original,MaximumPendingControlCommands,[]{return true;});QVERIFY2(createdOriginal,createdOriginal?"":qPrintable(createdOriginal.error().diagnosticCode));original.status=ControlStatus::Dispatching;original.rowVersion=2;original.executionGeneration=91;QVERIFY(m_repository->transitionCommand(original,1,[]{return true;}));
    const PowerComm::ControlWire::Execution wire{original.projectId,original.commandId,original.target.nodeId,original.target.protocolControl->channelId,original.target.configRevision,original.target.targetBindingId,original.target.sourceGeneration,91,1,1,500,true,original.deadlineUtc,controlCommandToJson(original)};QVERIFY(wire.valid());
    QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",original.projectId},{"commandId",original.commandId},{"nodeId",original.target.nodeId},{"instanceId","isolated-instance"},{"sessionEpoch","91"},{"channelGeneration","1"},{"executionSha256",QString::fromLatin1(wire.digest().toHex())},{"command",controlCommandToJson(original)}};
    QVERIFY(m_repository->saveExecutionEvidence(original,request,[]{return true;}));auto changed=request;changed["executionSha256"]=QString(64,'b');QVERIFY(!m_repository->saveExecutionEvidence(original,changed,[]{return true;}));
    auto records=m_repository->recoveryRecords(original.projectId,original.commandId);QVERIFY(records);ControlRecoveryRecord execution;int occupied=0;for(const auto&r:records.value()){if(r.kind=="execution")execution=r;if(r.kind=="occupancy"&&r.occupied)++occupied;}QCOMPARE(occupied,3);QCOMPARE(execution.payload["request"],QJsonValue(request));
    auto rewritten=execution;rewritten.rowVersion=2;rewritten.payload["request"]=changed;rewritten.payload["executionSha256"]=QString(64,'b');QVERIFY(!m_repository->saveRecoveryRecord(rewritten,1,[]{return true;}));
    original.status=ControlStatus::ResultUnknown;original.rowVersion=3;original.reasonCode="CONTROL_FEEDBACK_TIMEOUT";QVERIFY(m_repository->transitionCommand(original,2,[]{return true;}));
    const auto wait=QDateTime::currentDateTimeUtc().msecsTo(original.deadlineUtc)+20;if(wait>0)QTest::qWait(int(wait));
    const QJsonObject journalPayload{{"schemaVersion",1},{"projectId",original.projectId},{"commandId",original.commandId},{"targetKey",wire.targetKey()},{"deadline",original.deadlineUtc.toString(Qt::ISODateWithMs)},{"command",wire.routedCommand()}};
    const auto payloadBytes=recoveryCanonical(journalPayload);
    const QJsonObject sourceJournal{{"schemaVersion",2},{"projectId",original.projectId},{"commandId",original.commandId},{"targetKey",wire.targetKey()},{"deadline",original.deadlineUtc.toString(Qt::ISODateWithMs)},{"command",wire.routedCommand()},
        {"payloadBase64",QString::fromLatin1(payloadBytes.toBase64())},{"payloadSha256",QString::fromLatin1(QCryptographicHash::hash(payloadBytes,QCryptographicHash::Sha256).toHex())},{"state","result_unknown"},{"version","4"},{"selectionRequestId","1"},{"reasonCode","CONTROL_TEST_UNKNOWN"},
        {"endpointKey",PowerComm::ControlWire::protocolEndpointKey("127.0.0.1",12406,1,500)},{"equipmentKey",PowerComm::ControlWire::protocolEquipmentKey(original.projectId,original.target.equipmentId)},{"legacyUnmapped",false},{"released",false},{"releaseId",""},{"releaseSha256",""},{"releaseReviewVersion","0"},{"releasedAt",""},{"journalId","12345678-1234-4234-8234-123456789abc"}};
    QVERIFY(PowerComm::ControlWire::validJournalRecord(sourceJournal));
    ControlRecoveryRecord release;release.projectId=original.projectId;release.commandId=original.commandId;release.recordId="release-two-person";release.kind="release";
    const QJsonObject requester{{"actorId","operator-1"},{"sessionId","11111111-1111-4111-8111-111111111111"},{"authzVersion","1"}},approver{{"actorId","operator-2"},{"sessionId","22222222-2222-4222-8222-222222222222"},{"authzVersion","1"}};
    release.payload={{"schemaVersion",1},{"projectId",release.projectId},{"operationId",release.recordId},{"commandId",release.commandId},{"rowVersion","1"},{"reviewVersion","1"},{"status","awaiting_approval"},{"requestedBy","operator-1"},{"approvedBy",""},{"requestedActor",requester},{"approvedActor",QJsonObject{}},{"deadline",QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODateWithMs)},{"verificationMethod","on_site_check"},{"observedState","isolated fan stopped"},{"evidenceReference","mysql-test:independent-check"},{"reason","unknown command independently checked"},{"reasonCode","CONTROL_RELEASE_AWAITING_APPROVAL"},{"evidence",QJsonObject{{"nodeId",original.target.nodeId},{"instanceId","isolated-instance"},{"sessionEpoch","91"},{"journalId",sourceJournal["journalId"]},{"journalVersion",sourceJournal["version"]},{"journalSha256",QString::fromLatin1(PowerComm::ControlWire::journalRecordDigest(sourceJournal))},{"state",sourceJournal["state"]},{"held",true},{"executionSha256",request["executionSha256"]},{"legacyCorrelated",false},{"record",sourceJournal}}},{"reviews",QJsonArray{}},{"auditActorId","operator-1"},{"releaseIdentity",QString(64,'c')},{"reviewSha256",QString(64,'d')}};
    QSqlQuery q(m_fixture);
    // Imported history is inspectable but is not executable evidence and cannot
    // release any live claim, even if its archived status says completed.
    auto archived=release;archived.recordId="archived-release";archived.archived=true;archived.payload["operationId"]=archived.recordId;archived.payload["status"]="completed";archived.payload["nodeReceipt"]=QJsonObject{{"record",QJsonObject{{"released",true}}}};QVERIFY(validateControlRecoveryRecord(archived));QVERIFY(!m_repository->saveRecoveryRecord(archived,0,[]{return true;}));
    q.prepare("INSERT INTO control_recovery_records(project_id,record_kind,record_id,command_id,row_version,archived,occupied,resource_key,record_json) VALUES(?,'release',?,?,1,TRUE,FALSE,'',?)");q.addBindValue(archived.projectId);q.addBindValue(archived.recordId);q.addBindValue(archived.commandId);q.addBindValue(recoveryCanonical(controlRecoveryRecordToJson(archived)));QVERIFY(q.exec());
    auto released=m_repository->commandInterlockReleased(original.projectId,original.commandId);QVERIFY(released);QVERIFY(!released.value());
    QVERIFY(!m_repository->saveRecoveryRecord(release,0,[]{return false;}));auto absent=m_repository->findRelease(release.projectId,release.recordId);QVERIFY(absent&&!absent.value());
    auto saved=m_repository->saveRecoveryRecord(release,0,[]{return true;});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
    auto advance=[&](QString status){const auto expected=release.rowVersion++;release.payload["rowVersion"]=QString::number(release.rowVersion);release.payload["status"]=status;release.payload["auditActorId"]="operator-2";return m_repository->saveRecoveryRecord(release,expected,[]{return true;});};
    release.payload["approvedBy"]="operator-2";release.payload["approvedActor"]=approver;QVERIFY(advance("applying"));QVERIFY(advance("node_released"));
    auto journal=sourceJournal;journal["version"]="5";journal["released"]=true;journal["releaseId"]=release.recordId;journal["releaseSha256"]=release.payload["reviewSha256"];journal["releaseReviewVersion"]="1";journal["releasedAt"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QVERIFY(PowerComm::ControlWire::validJournalRecord(journal));
    const QJsonObject releaseWire{{"protocolVersion",1},{"messageType","ProtocolControlReleaseRequest"},{"requestId","23456789-1234-4234-8234-123456789abc"},{"projectId",original.projectId},{"commandId",original.commandId},{"nodeId",original.target.nodeId},{"instanceId","isolated-instance"},{"sessionEpoch","91"},{"requestSha256",QString::fromLatin1(original.requestSha256)},
        {"releaseId",release.recordId},{"reviewVersion","1"},{"expectedJournalVersion",sourceJournal["version"]},{"expectedJournalSha256",QString::fromLatin1(PowerComm::ControlWire::journalRecordDigest(sourceJournal))},{"releaseSha256",release.payload["reviewSha256"]},{"deadline",release.payload["deadline"]}};
    QVERIFY(PowerComm::ControlWire::validReleaseRequest(releaseWire));
    const auto nodeReceipt=PowerComm::ControlWire::releaseResult(releaseWire,true,true,journal);QVERIFY(PowerComm::ControlWire::releaseResultMatchesRequest(nodeReceipt,releaseWire));
    auto forged=release;forged.rowVersion=release.rowVersion+1;forged.payload["rowVersion"]=QString::number(forged.rowVersion);forged.payload["status"]="completed";forged.payload["nodeReceipt"]=QJsonObject{{"record",QJsonObject{{"released",true}}}};
    QVERIFY(!m_repository->saveRecoveryRecord(forged,release.rowVersion,[]{return true;}));
    auto wrongReceipt=journal;wrongReceipt["releaseId"]="another-operation";forged.payload["nodeReceipt"]=PowerComm::ControlWire::releaseResult(releaseWire,true,true,wrongReceipt);QVERIFY(!m_repository->saveRecoveryRecord(forged,release.rowVersion,[]{return true;}));
    forged.payload["nodeReceipt"]=nodeReceipt;forged.payload["approvedBy"]="operator-1";forged.payload["approvedActor"]=requester;QVERIFY(!m_repository->saveRecoveryRecord(forged,release.rowVersion,[]{return true;}));
    for(int kind=0;kind<3;++kind){
        auto mismatched=journal;
        if(kind==0)mismatched["journalId"]="34567890-1234-4234-8234-123456789abc";
        else if(kind==1){auto routed=mismatched["command"].toObject();routed["channelGeneration"]="2";mismatched["command"]=routed;QJsonObject payload;for(const auto key:{"projectId","commandId","targetKey","deadline","command"})payload[key]=mismatched[key];payload["schemaVersion"]=1;const auto bytes=recoveryCanonical(payload);mismatched["payloadBase64"]=QString::fromLatin1(bytes.toBase64());mismatched["payloadSha256"]=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());}
        else mismatched["releaseReviewVersion"]="2";
        QVERIFY(PowerComm::ControlWire::validJournalRecord(mismatched));auto bad=release;bad.rowVersion=release.rowVersion+1;bad.payload["rowVersion"]=QString::number(bad.rowVersion);bad.payload["status"]="completed";bad.payload["nodeReceipt"]=PowerComm::ControlWire::releaseResult(releaseWire,true,true,mismatched);QVERIFY(!m_repository->saveRecoveryRecord(bad,release.rowVersion,[]{return true;}));
        auto held=m_repository->recoveryRecords(original.projectId,original.commandId);QVERIFY(held);int count=0;for(const auto&r:held.value())if(r.kind=="occupancy"&&r.occupied)++count;QCOMPARE(count,3);
    }
    release.payload["nodeReceipt"]=nodeReceipt;
    QVERIFY(q.exec("CREATE TRIGGER release_fail_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated release audit failure'"));
    auto failed=advance("completed");QVERIFY(!failed);QVERIFY(q.exec("DROP TRIGGER release_fail_audit"));
    records=m_repository->recoveryRecords(original.projectId,original.commandId);QVERIFY(records);occupied=0;for(const auto&r:records.value())if(r.kind=="occupancy"&&r.occupied)++occupied;QCOMPARE(occupied,3);
    --release.rowVersion;release.payload["rowVersion"]=QString::number(release.rowVersion);QVERIFY(advance("completed"));
    records=m_repository->recoveryRecords(original.projectId,original.commandId);QVERIFY(records);occupied=0;for(const auto&r:records.value())if(r.kind=="occupancy"&&r.occupied)++occupied;QCOMPARE(occupied,0);
    auto retained=m_repository->findCommand(original.projectId,original.commandId);QVERIFY(retained&&retained.value());QCOMPARE(retained.value()->status,ControlStatus::ResultUnknown);QCOMPARE(retained.value()->rowVersion,original.rowVersion);QCOMPARE(retained.value()->requestSha256,original.requestSha256);QCOMPARE(retained.value()->executionGeneration,original.executionGeneration);
    released=m_repository->commandInterlockReleased(original.projectId,original.commandId);QVERIFY(released&&released.value());auto completed=m_repository->findRelease(release.projectId,release.recordId);QVERIFY(completed&&completed.value());QCOMPARE(completed.value()->payload["approvedBy"].toString(),QStringLiteral("operator-2"));
    auto next=command("release-next","release-next-key");next.projectId=set.projectId;next.target=set.targets[1];next.status=ControlStatus::Ready;next.requestSha256=controlCommandDigest(next);QVERIFY(m_repository->createCommand(next,MaximumPendingControlCommands,[]{return true;}));next.status=ControlStatus::Dispatching;next.rowVersion=2;next.executionGeneration=92;QVERIFY(m_repository->transitionCommand(next,1,[]{return true;}));
    auto after=m_repository->recoveryRecords(original.projectId,original.commandId);QVERIFY(after);for(const auto&r:after.value())if(r.kind=="execution")QCOMPARE(r.payload["request"],QJsonValue(request));
}

#include "device_control_storage_cases.inc"

void MySqlControlTest::cleanupTestCase() {
    m_repository.reset();m_fixture.close();m_fixture=QSqlDatabase();QSqlDatabase::removeDatabase("control-test-fixture");
}
QTEST_GUILESS_MAIN(MySqlControlTest)
#include "test_mysql_control.moc"
