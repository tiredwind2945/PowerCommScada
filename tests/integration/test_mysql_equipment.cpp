#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;

class MySqlEquipmentTest final : public QObject
{
    Q_OBJECT
private slots:
    void customTemplateApplicationCommitsDirectoryAndPoliciesAtomically();
    void scopeAssignmentsPlansInstallationAndBackup();
    void policyDistributionStopsOnExternalRevisionAndKeepsCommittedTargets();
    void rolePolicyReuseKeepsIndependentSourceAndTarget();
    void pinnedTemplateUpgradeUsesOriginalCasAuditAndRepository();
    void atomicDraftCasAuditReplayPublishedInheritanceAndReferences();
    void validatesReferencesAcrossBoundedPointBatches();
    void artifactGenerationRequiresCurrentEquipmentReferences();
};
void MySqlEquipmentTest::customTemplateApplicationCommitsDirectoryAndPoliciesAtomically()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_equipment_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("A disposable equipment MySQL database is required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";options.actor="atomic-template-test";options.backupConfirmed=true;QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);project::Project p;p.projectId="custom-template-atomic";p.name="模板原子回归";p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
    auto revisions=MySqlProjectRevisionRepository::connect(config,{});QVERIFY(revisions);project::ProjectRevision revision;revision.projectId=p.projectId;revision.revisionId="custom-template-draft";QVERIFY(revisions.value()->createDraft(revision,1,0));
    auto channels=MySqlChannelRepository::connect(config,{});QVERIFY(channels);project::Channel channel;channel.projectId=p.projectId;channel.revisionId=revision.revisionId;channel.channelId="custom-template-input";channel.nodeId="node-1";channel.protocolId="iec104";channel.enabled=true;project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";channel.iec104Client=settings;QVERIFY(channels.value()->createInDraft(channel,1));
    auto points=MySqlLogicalPointRepository::connect(config,{});QVERIFY(points);project::LogicalPoint point;point.projectId=p.projectId;point.revisionId=revision.revisionId;point.pointId="custom-template-point";point.name="反馈";point.iec104Inputs={{"custom-template-binding",channel.channelId,200,1,true}};QVERIFY(points.value()->createInDraft(point,2));
    equipment::EquipmentDirectory d;d.projectId=p.projectId;d.stations.append({"custom-station","站","",""});equipment::Equipment device;device.equipmentId="custom-fan";device.stationId="custom-station";device.name="风机";device.category="environment";device.pointSlots.append({"feedback","反馈",{equipment::PointSemantic::SinglePoint},"",true});device.pointBindings.append({"custom-reference","feedback",point.pointId});d.equipment.append(device);
    QJsonObject alarmHint{{"kind","booleanEquals"},{"booleanValue",false},{"severity","major"},{"guidance","核查风机"},{"activationDelayMillis",0},{"recoveryDelayMillis",0}};
    QJsonObject historyHint{{"schemaVersion",1},{"onValueChange",true},{"onQualityChange",true},{"periodicMillis",QJsonValue::Null},{"maximumGapMillis",QJsonValue::Null},{"floatDeadband",0},{"inputSource","events"}};
    QJsonObject definition{{"schemaVersion",1},{"name","工程风机"},{"category","environment"},{"attributeDefinitions",QJsonArray{}},{"slots",equipment::equipmentDirectoryToJson(d)["equipment"].toArray()[0].toObject()["slots"]},{"roles",QJsonArray{QJsonObject{{"roleId","running"},{"slotId","feedback"},{"activeValue",false}}}},{"suggestions",QJsonArray{QJsonObject{{"slotId","feedback"},{"alarm",alarmHint},{"history",historyHint}}}}};
    const auto hash=equipment::projectTemplateDefinitionDigest(definition);
    d.projectTemplates=QJsonObject{{"schemaVersion",1},{"versions",QJsonArray{QJsonObject{{"templateId","custom-template"},{"versionId",hash},{"disabled",false},{"definition",definition}}}}};
    d.equipment[0].projectTemplate=QJsonObject{{"schemaVersion",1},{"templateId","custom-template"},{"versionId",hash},{"slots",QJsonArray{QJsonObject{{"definitionId","feedback"},{"slotId","feedback"}}}},{"attributes",QJsonArray{}}};
    equipment::EquipmentDirectoryRecord record;record.projectId=p.projectId;record.revisionId=revision.revisionId;record.directoryJson=equipment::encodeEquipmentDirectory(d);QVERIFY(!record.directoryJson.isEmpty());
    QJsonObject historyApplication{{"equipmentId","custom-fan"},{"slotId","feedback"},{"mode","history"},{"targetId",point.pointId},{"expectedPointRowVersion","1"},{"replaceHistory",false}};
    QJsonObject alarmApplication{{"equipmentId","custom-fan"},{"slotId","feedback"},{"mode","alarm"},{"targetId","custom-generated-alarm"},{"expectedPointRowVersion","1"},{"replaceHistory",false}};
    auto repository=MySqlEquipmentRepository::connect(config,{});QVERIFY(repository);auto alarms=MySqlAlarmRuleRepository::connect(config,{});QVERIFY(alarms);
    auto bad=alarmApplication;bad["slotId"]="missing-slot";record.templateApplications={historyApplication,bad};
    auto saved=repository.value()->saveDraft(record,0,3,u"custom-atomic-rejected",u"engineer",[]{return true;});QVERIFY(!saved);
    auto unchanged=points.value()->find(revision.revisionId,point.pointId);QVERIFY(unchanged&&unchanged.value());QVERIFY(!unchanged.value()->historyPolicy);QCOMPARE(unchanged.value()->rowVersion,quint64(1));QVERIFY(!repository.value()->find(p.projectId,revision.revisionId).value());QVERIFY(!repository.value()->findOperation(p.projectId,u"custom-atomic-rejected").value());
    record.templateApplications={historyApplication,alarmApplication};saved=repository.value()->saveDraft(record,0,3,u"custom-atomic-revoked",u"engineer",[]{return false;});QVERIFY(!saved);unchanged=points.value()->find(revision.revisionId,point.pointId);QVERIFY(unchanged&&!unchanged.value()->historyPolicy);QVERIFY(!alarms.value()->find(p.projectId,revision.revisionId,u"custom-generated-alarm").value());
    saved=repository.value()->saveDraft(record,0,3,u"custom-atomic-success",u"engineer",[]{return true;});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));QCOMPARE(saved.value().revisionRowVersion,quint64(4));QCOMPARE(saved.value().directoryRowVersion,quint64(1));
    const auto stored=points.value()->find(revision.revisionId,point.pointId);QVERIFY(stored&&stored.value()->historyPolicy);QCOMPARE(stored.value()->rowVersion,quint64(2));QCOMPARE(stored.value()->iec104Inputs,point.iec104Inputs);
    const auto rule=alarms.value()->find(p.projectId,revision.revisionId,u"custom-generated-alarm");QVERIFY(rule&&rule.value());QVERIFY(!rule.value()->enabled);QVERIFY(!rule.value()->rule.booleanValue);QCOMPARE(rule.value()->rule.pointId,point.pointId);
    auto replay=repository.value()->saveDraft(record,0,3,u"custom-atomic-success",u"engineer",[]{return true;});QVERIFY(replay&&replay.value().replayed);QCOMPARE(alarms.value()->list(p.projectId,revision.revisionId).value().size(),1);
    auto changed=record;auto apps=changed.templateApplications;auto v=apps[1].toObject();v["targetId"]="other-id";apps[1]=v;changed.templateApplications=apps;QVERIFY(!repository.value()->saveDraft(changed,0,3,u"custom-atomic-success",u"engineer",[]{return true;}));
    QVERIFY(!repository.value()->findPublished(p.projectId).value());
}

void MySqlEquipmentTest::atomicDraftCasAuditReplayPublishedInheritanceAndReferences()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_equipment_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable equipment MySQL database is required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1"; config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";
    options.actor = "equipment-test"; options.backupConfirmed = true;
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "equipment-project"; p.name = "设备工程回归";
    p.status = project::ProjectStatus::PendingActivation; QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "draft-1";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = draft.revisionId;
    c.channelId = "input-1"; c.nodeId = "node-1"; c.protocolId = "iec104"; c.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; c.iec104Client = settings;
    QVERIFY(channels.value()->createInDraft(c, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
    point.pointId = "point-1"; point.name = "断路器位置";
    point.iec104Inputs = {{"binding-1", c.channelId, 100, 1, true}};
    QVERIFY(points.value()->createInDraft(point, 2));
    project::LogicalPoint temperature; temperature.projectId = p.projectId; temperature.revisionId = draft.revisionId;
    temperature.pointId = "temperature"; temperature.name = "环境温度"; temperature.type = project::LogicalPointType::Analog;
    temperature.unit = "degC"; temperature.iec104Inputs = {{"temperature-input", c.channelId, 101, 13, true}};
    QVERIFY(points.value()->createInDraft(temperature, 3));
    auto connected = MySqlEquipmentRepository::connect(config, {}); QVERIFY(connected); auto repository = connected.takeValue();
    auto empty = repository->find(p.projectId, draft.revisionId); QVERIFY(empty && !empty.value());
    auto unpublished = repository->findPublished(p.projectId); QVERIFY(unpublished && !unpublished.value());
    equipment::EquipmentDirectory directory; directory.projectId = p.projectId;
    directory.auxiliaryModules = QStringList{"fire", "environment"};
    equipment::Station station; station.stationId = "station-1"; station.name = "回归变电站"; directory.stations.append(station);
    equipment::Area area; area.areaId = "bay-1"; area.stationId = station.stationId; area.name = "1号间隔";
    area.type = equipment::AreaType::Bay; directory.areas.append(area);
    equipment::Equipment breaker; breaker.equipmentId = "breaker-1"; breaker.stationId = station.stationId;
    breaker.areaId = area.areaId; breaker.name = "101断路器"; breaker.category = "breaker";
    breaker.configurationStatus = equipment::ConfigurationStatus::Ready;
    equipment::PointSlot position; position.slotId = "position"; position.name = "位置";
    position.allowedPointTypes = {equipment::PointSemantic::SinglePoint}; position.required = true;
    breaker.pointSlots.append(position); breaker.pointBindings.append({"position-ref", position.slotId, point.pointId});
    equipment::PointSlot ambient; ambient.slotId = "temperature"; ambient.name = "环境温度";
    ambient.allowedPointTypes = {equipment::PointSemantic::Analog}; ambient.unit = "degC";
    breaker.pointSlots.append(ambient); breaker.pointBindings.append({"ambient-ref", ambient.slotId, temperature.pointId});
    equipment::AuxiliaryMonitoring monitoring;
    monitoring.profileId = "access"; monitoring.zoneAreaId = area.areaId;
    monitoring.externalSystemId = "access-system"; monitoring.externalObjectId = "external-door-1";
    monitoring.signalBindings.append({"open", position.slotId, false});
    breaker.auxiliaryMonitoring = monitoring;
    directory.equipment.append(breaker);
    equipment::EquipmentDirectoryRecord record; record.projectId = p.projectId; record.revisionId = draft.revisionId;
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    record.auditContext.requestId = "equipment-save-request";
    record.auditContext.sessionId = "83111e8b-98f2-4a0f-a3b4-453cb72ab7b2";
    record.auditContext.sourceId = "http.test";
    record.auditContext.authzVersion = 7;
    auto saved = repository->saveDraft(record, 0, 4, u"create-equipment", u"engineer-1", [] { return true; });
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
    QCOMPARE(saved.value().directoryRowVersion, quint64(1)); QCOMPARE(saved.value().revisionRowVersion, quint64(5));
    QCOMPARE(saved.value().replayed, false);
    const auto firstDigest = saved.value().contentSha256;
    auto replay = repository->saveDraft(record, 0, 4, u"create-equipment", u"engineer-1"); QVERIFY(replay);
    QCOMPARE(replay.value().replayed, true); QCOMPARE(replay.value().revisionRowVersion, quint64(5));
    auto rejected = repository->saveDraft(record, 0, 4, u"create-equipment", u"other-engineer");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_OPERATION_CONFLICT"));
    directory.equipment[0].name = "101断路器修订"; record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    rejected = repository->saveDraft(record, 0, 4, u"create-equipment", u"engineer-1");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_OPERATION_CONFLICT"));
    rejected = repository->saveDraft(record, 0, 5, u"stale-directory", u"engineer-1");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_DIRECTORY_CONFLICT"));
    rejected = repository->saveDraft(record, 1, 4, u"stale-revision", u"engineer-1");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_REVISION_CONFLICT"));
    // Revocation immediately before commit rolls back both configuration and audit.
    rejected = repository->saveDraft(record, 1, 5, u"revoked", u"engineer-1", [] { return false; });
    QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::PermissionDenied);
    auto operation = repository->findOperation(p.projectId, u"revoked"); QVERIFY(operation && !operation.value());
    auto unchanged = repository->find(p.projectId, draft.revisionId); QVERIFY(unchanged && unchanged.value());
    QCOMPARE(unchanged.value()->rowVersion, quint64(1)); QCOMPARE(unchanged.value()->sha256, firstDigest);
    const auto fixtureName = QStringLiteral("equipment-persistence-fixture");
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {}));
        QSqlQuery query(fixture);
        QVERIFY(query.exec("CREATE TRIGGER equipment_fail_audit BEFORE INSERT ON project_equipment_operations FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected audit failure'"));
        rejected = repository->saveDraft(record, 1, 5, u"audit-failure", u"engineer-1");
        QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("MYSQL_EQUIPMENT_AUDIT_WRITE_FAILED"));
        QVERIFY(query.exec("DROP TRIGGER equipment_fail_audit"));
        QVERIFY(query.exec("SELECT request_id,session_id,source_id,authz_version FROM iam_administration_audit WHERE action='equipment.directory.save' AND task_id='create-equipment'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toString(), record.auditContext.requestId);
        QCOMPARE(query.value(1).toString(), record.auditContext.sessionId);
        QCOMPARE(query.value(2).toString(), record.auditContext.sourceId);
        QCOMPARE(query.value(3).toULongLong(), record.auditContext.authzVersion); QVERIFY(!query.next()); query.finish();
        QVERIFY(query.exec("CREATE TRIGGER equipment_fail_shared_audit BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected shared audit failure'"));
        rejected = repository->saveDraft(record, 1, 5, u"shared-audit-failure", u"engineer-1");
        QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("QMYSQL:1644"));
        QVERIFY(query.exec("DROP TRIGGER equipment_fail_shared_audit"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    unchanged = repository->find(p.projectId, draft.revisionId); QVERIFY(unchanged && unchanged.value());
    QCOMPARE(unchanged.value()->rowVersion, quint64(1));
    operation = repository->findOperation(p.projectId, u"audit-failure"); QVERIFY(operation && !operation.value());
    operation = repository->findOperation(p.projectId, u"shared-audit-failure"); QVERIFY(operation && !operation.value());
    const auto revisionUnchanged = revisions.value()->findById(draft.revisionId); QVERIFY(revisionUnchanged && revisionUnchanged.value());
    QCOMPARE(revisionUnchanged.value()->rowVersion, quint64(5));
    for (int index = 0; index < 3; ++index) {
        auto invalid = directory;
        if (index == 0) invalid.equipment[0].pointBindings[0].pointId = "missing-point";
        // Keep the monitoring slot valid; the actual target point has the wrong type.
        if (index == 1) invalid.equipment[0].pointBindings[0].pointId = "temperature";
        if (index == 2) invalid.equipment[0].pointSlots[1].unit = "K";
        auto invalidRecord = record; invalidRecord.directoryJson = equipment::encodeEquipmentDirectory(invalid);
        rejected = repository->saveDraft(invalidRecord, 1, 5, QStringLiteral("invalid-%1").arg(index), u"engineer-1");
        QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_POINT_REFERENCE_INVALID"));
    }
    // Even an internally valid empty replacement cannot cascade-delete a
    // previously non-empty station or area.
    auto removed = directory; removed.areas.clear(); removed.equipment.clear();
    auto removedRecord = record; removedRecord.directoryJson = equipment::encodeEquipmentDirectory(removed);
    rejected = repository->saveDraft(removedRecord, 1, 5, u"cascade-area", u"engineer-1");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_CONTAINER_NOT_EMPTY"));
    removed.stations.clear(); removedRecord.directoryJson = equipment::encodeEquipmentDirectory(removed);
    rejected = repository->saveDraft(removedRecord, 1, 5, u"cascade-station", u"engineer-1");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_CONTAINER_NOT_EMPTY"));
    saved = repository->saveDraft(record, 1, 5, u"rename-equipment", u"engineer-1"); QVERIFY(saved);
    QCOMPARE(saved.value().directoryRowVersion, quint64(2)); QCOMPARE(saved.value().revisionRowVersion, quint64(6));
    const auto hidden = repository->find(u"other-project", draft.revisionId); QVERIFY(hidden && !hidden.value());
    const auto hiddenOperation = repository->findOperation(u"other-project", u"create-equipment"); QVERIFY(hiddenOperation && !hiddenOperation.value());
    auto incompatible = temperature; incompatible.unit = "K";
    rejected = repository->saveDraft(record, 1, 6, u"stale-directory-2", u"engineer-1"); QVERIFY(!rejected);
    const auto pointRejected = points.value()->updateInDraft(incompatible, 6, 1);
    QVERIFY(!pointRejected); QCOMPARE(pointRejected.error().diagnosticCode, QStringLiteral("DRAFT_POINT_EQUIPMENT_REFERENCED"));
    // Publication pointer changes are only fixtures here, not acceptance of a
    // device or Forward activation. Production uses the publication workflow.
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {})); QSqlQuery query(fixture);
        QVERIFY(query.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='draft-1'"));
        QVERIFY(query.exec("UPDATE projects SET active_revision_id='draft-1',project_status='active' WHERE project_id='equipment-project'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    const auto published = repository->findPublished(p.projectId); QVERIFY(published && published.value());
    equipment::EquipmentDirectory publishedDirectory;
    QVERIFY(equipment::decodeEquipmentDirectory(published.value()->directoryJson, &publishedDirectory));
    QVERIFY(publishedDirectory.equipment[0].auxiliaryMonitoring.has_value());
    const auto &publishedMonitoring = *publishedDirectory.equipment[0].auxiliaryMonitoring;
    QCOMPARE(publishedMonitoring.profileId, QString("access"));
    QCOMPARE(publishedMonitoring.zoneAreaId, QString("bay-1"));
    QCOMPARE(*publishedMonitoring.signalBindings[0].activeValue, false);
    QCOMPARE(publishedMonitoring.externalObjectId, QString("external-door-1"));
    QVERIFY(publishedDirectory.auxiliaryModules.has_value());
    QCOMPARE(*publishedDirectory.auxiliaryModules, (QStringList{"fire", "environment"}));
    QCOMPARE(published.value()->rowVersion, quint64(2));
    rejected = repository->saveDraft(record, 2, 6, u"edit-published", u"engineer-1"); QVERIFY(!rejected);
    QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_REVISION_CONFLICT"));
    project::ProjectRevision next; next.projectId = p.projectId; next.revisionId = "draft-2"; next.basedOnRevisionId = draft.revisionId;
    QVERIFY(revisions.value()->createDraft(next, 2, 6));
    const auto inherited = repository->find(p.projectId, next.revisionId); QVERIFY(inherited && inherited.value());
    QCOMPARE(inherited.value()->rowVersion, quint64(1)); QCOMPARE(inherited.value()->directoryJson, published.value()->directoryJson);
    QCOMPARE(inherited.value()->revisionId, next.revisionId);
    record.revisionId = next.revisionId; directory.equipment[0].description = "新草稿不会改变生效设备";
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    saved = repository->saveDraft(record, 1, 1, u"edit-next-draft", u"engineer-1"); QVERIFY(saved);
    repository.reset(); connected = MySqlEquipmentRepository::connect(config, {}); QVERIFY(connected); repository = connected.takeValue();
    operation = repository->findOperation(p.projectId, u"create-equipment"); QVERIFY(operation && operation.value());
    QCOMPARE(operation.value()->directoryRowVersion, quint64(1)); QCOMPARE(operation.value()->contentSha256, firstDigest);
    auto original = record; original.revisionId = draft.revisionId;
    auto originalDirectory = directory; originalDirectory.equipment[0].name = "101断路器"; originalDirectory.equipment[0].description.clear();
    original.directoryJson = equipment::encodeEquipmentDirectory(originalDirectory);
    replay = repository->saveDraft(original, 0, 4, u"create-equipment", u"engineer-1"); QVERIFY(replay);
    QCOMPARE(replay.value().replayed, true); QCOMPARE(replay.value().directoryRowVersion, quint64(1));
    const auto restored = repository->find(p.projectId, next.revisionId); QVERIFY(restored && restored.value());
    QCOMPARE(restored.value()->rowVersion, quint64(2));
    // Disabled IAM bindings still refer to configuration identity. They cannot
    // be orphaned by deletion, even though this slice only authorizes project scope.
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {})); QSqlQuery query(fixture);
        QVERIFY(query.exec("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) VALUES('disabled-scope-role','范围引用回归',0,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        for (const auto &scope : {QStringLiteral("station"), QStringLiteral("area"), QStringLiteral("equipment")}) {
            const auto scopeId = scope == u"station" ? station.stationId : scope == u"area" ? area.areaId : breaker.equipmentId;
            query.prepare("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES(?,'human_user','retired-user','disabled-scope-role',?,?,?,0,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
            query.addBindValue(scope + "-reference"); query.addBindValue(p.projectId); query.addBindValue(scope); query.addBindValue(scopeId);
            QVERIFY2(query.exec(), qPrintable(query.lastError().nativeErrorCode())); query.finish();
        }
        // Explicit leaf-first removal preserves the logical points and active
        // directory, and each successful step has its own durable receipt.
        directory.equipment.clear(); record.directoryJson = equipment::encodeEquipmentDirectory(directory);
        rejected = repository->saveDraft(record, 2, 2, u"delete-scoped-equipment", u"engineer-1");
        QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_SCOPE_REFERENCED"));
        QVERIFY(query.exec("DELETE FROM iam_subject_role_scope_bindings WHERE binding_id='equipment-reference'")); query.finish();
        saved = repository->saveDraft(record, 2, 2, u"delete-leaf-equipment", u"engineer-1"); QVERIFY(saved);
        const auto retainedPoint = points.value()->find(next.revisionId, point.pointId); QVERIFY(retainedPoint && retainedPoint.value());
        directory.areas.clear(); record.directoryJson = equipment::encodeEquipmentDirectory(directory);
        rejected = repository->saveDraft(record, 3, 3, u"delete-scoped-area", u"engineer-1");
        QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_SCOPE_REFERENCED"));
        QVERIFY(query.exec("DELETE FROM iam_subject_role_scope_bindings WHERE binding_id='area-reference'")); query.finish();
        saved = repository->saveDraft(record, 3, 3, u"delete-empty-area", u"engineer-1"); QVERIFY(saved);
        directory.stations.clear(); record.directoryJson = equipment::encodeEquipmentDirectory(directory);
        rejected = repository->saveDraft(record, 4, 4, u"delete-scoped-station", u"engineer-1");
        QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_SCOPE_REFERENCED"));
        QVERIFY(query.exec("DELETE FROM iam_subject_role_scope_bindings WHERE binding_id='station-reference'")); query.finish();
        saved = repository->saveDraft(record, 4, 4, u"delete-empty-station", u"engineer-1"); QVERIFY(saved);
        fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    // A real server-side connection loss just before COMMIT exercises the
    // QMYSQL acknowledgement failure classification. Verify on a fresh session;
    // this injection loses an uncommitted transaction, not an acknowledged save.
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {}));
        bool killed = false;
        int authorizationChecks = 0;
        auto disconnectBeforeCommit = [&] {
            // The first check precedes shared audit; lose the connection only
            // after the final check so this remains a COMMIT failure test.
            if (++authorizationChecks == 1) return true;
            for (const auto &name : QSqlDatabase::connectionNames()) {
                if (!name.startsWith("powercommscada-equipment-")) continue;
                auto source = QSqlDatabase::database(name, false); QSqlQuery id(source);
                if (!id.exec("SELECT CONNECTION_ID()") || !id.next()) return false;
                const auto connectionId = id.value(0).toULongLong(); id.finish();
                QSqlQuery kill(fixture);
                killed = kill.exec(QStringLiteral("KILL CONNECTION %1").arg(connectionId));
                return killed;
            }
            return false;
        };
        rejected = repository->saveDraft(record, 5, 5, u"lost-commit-ack", u"engineer-1", disconnectBeforeCommit);
        QVERIFY(killed); QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::CommitResultUnknown);
        fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    repository.reset(); connected = MySqlEquipmentRepository::connect(config, {}); QVERIFY(connected); repository = connected.takeValue();
    operation = repository->findOperation(p.projectId, u"lost-commit-ack"); QVERIFY(operation && !operation.value());
    const auto afterLostCommit = repository->find(p.projectId, next.revisionId); QVERIFY(afterLostCommit && afterLostCommit.value());
    QCOMPARE(afterLostCommit.value()->rowVersion, quint64(5));
    const auto stillPublished = repository->findPublished(p.projectId); QVERIFY(stillPublished && stillPublished.value());
    QCOMPARE(stillPublished.value()->sha256, published.value()->sha256);
}
void MySqlEquipmentTest::validatesReferencesAcrossBoundedPointBatches()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_equipment_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable equipment MySQL database is required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1"; config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";
    options.actor = "equipment-batch-test"; options.backupConfirmed = true;
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "equipment-batches"; p.name = "设备点引用批边界回归";
    p.status = project::ProjectStatus::PendingActivation; QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "batch-draft";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel channel; channel.projectId = p.projectId; channel.revisionId = draft.revisionId;
    channel.channelId = "batch-input"; channel.nodeId = "batch-node"; channel.protocolId = "iec104"; channel.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; channel.iec104Client = settings;
    QVERIFY(channels.value()->createInDraft(channel, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    equipment::EquipmentDirectory directory; directory.projectId = p.projectId;
    equipment::Station station; station.stationId = "batch-station"; station.name = "批量回归站";
    directory.stations.append(station);
    quint64 revisionVersion = 2;
    for (int deviceIndex = 0; deviceIndex < 3; ++deviceIndex) {
        equipment::Equipment device; device.equipmentId = QStringLiteral("sensor-%1").arg(deviceIndex);
        device.stationId = station.stationId; device.name = QStringLiteral("温度设备 %1").arg(deviceIndex);
        device.category = "sensor"; device.configurationStatus = equipment::ConfigurationStatus::Ready;
        for (int slotIndex = 0; slotIndex < 100; ++slotIndex) {
            const auto index = deviceIndex * 100 + slotIndex;
            project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
            point.pointId = QStringLiteral("temperature-%1").arg(index); point.name = point.pointId;
            point.type = project::LogicalPointType::Analog; point.unit = "degC";
            point.iec104Inputs = {{QStringLiteral("input-%1").arg(index), channel.channelId, quint32(1000 + index), 13, true}};
            const auto created = points.value()->createInDraft(point, revisionVersion++);
            QVERIFY2(created, created ? "" : qPrintable(created.error().diagnosticCode));
            equipment::PointSlot slot; slot.slotId = QStringLiteral("slot-%1").arg(slotIndex); slot.name = slot.slotId;
            slot.allowedPointTypes = {equipment::PointSemantic::Analog}; slot.unit = "degC"; slot.required = true;
            device.pointSlots.append(slot); device.pointBindings.append({QStringLiteral("reference-%1").arg(index), slot.slotId, point.pointId});
        }
        directory.equipment.append(device);
    }
    auto repository = MySqlEquipmentRepository::connect(config, {}); QVERIFY(repository);
    equipment::EquipmentDirectoryRecord record; record.projectId = p.projectId; record.revisionId = draft.revisionId;
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    const auto saved = repository.value()->saveDraft(record, 0, revisionVersion, u"bind-300-points", u"engineer-1");
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
    QCOMPARE(saved.value().directoryRowVersion, quint64(1)); QCOMPARE(saved.value().revisionRowVersion, revisionVersion + 1);
    directory.equipment[2].pointSlots[99].unit = "K";
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    const auto rejected = repository.value()->saveDraft(record, 1, revisionVersion + 1, u"invalid-last-batch", u"engineer-1");
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_POINT_REFERENCE_INVALID"));
    const auto read = repository.value()->find(p.projectId, draft.revisionId); QVERIFY(read && read.value());
    QCOMPARE(read.value()->rowVersion, quint64(1)); QCOMPARE(read.value()->sha256, saved.value().contentSha256);
}
void MySqlEquipmentTest::artifactGenerationRequiresCurrentEquipmentReferences()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_equipment_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable equipment MySQL database is required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1"; config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";
    options.actor = "equipment-artifact-test"; options.backupConfirmed = true;
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "equipment-artifact-project"; p.name = "设备工件检查门禁";
    p.status = project::ProjectStatus::PendingActivation; QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "equipment-artifact-draft";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel channel; channel.projectId = p.projectId; channel.revisionId = draft.revisionId;
    channel.channelId = "artifact-input"; channel.nodeId = "artifact-node"; channel.protocolId = "iec104"; channel.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; channel.iec104Client = settings;
    QVERIFY(channels.value()->createInDraft(channel, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
    point.pointId = "artifact-point"; point.name = "断路器位置";
    point.iec104Inputs = {{"artifact-binding", channel.channelId, 100, 1, true}};
    QVERIFY(points.value()->createInDraft(point, 2));
    equipment::EquipmentDirectory directory; directory.projectId = p.projectId;
    equipment::Station station; station.stationId = "artifact-station"; station.name = "工件回归站"; directory.stations.append(station);
    equipment::Equipment device; device.equipmentId = "artifact-breaker"; device.stationId = station.stationId;
    device.name = "工件回归断路器"; device.category = "breaker"; device.configurationStatus = equipment::ConfigurationStatus::Ready;
    equipment::PointSlot slot; slot.slotId = "position"; slot.name = "位置"; slot.required = true;
    slot.allowedPointTypes = {equipment::PointSemantic::SinglePoint}; device.pointSlots.append(slot);
    device.pointBindings.append({"position-reference", slot.slotId, point.pointId}); directory.equipment.append(device);
    equipment::EquipmentDirectoryRecord record; record.projectId = p.projectId; record.revisionId = draft.revisionId;
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    auto equipmentRepository = MySqlEquipmentRepository::connect(config, {}); QVERIFY(equipmentRepository);
    QVERIFY(equipmentRepository.value()->saveDraft(record, 0, 3, u"artifact-directory", u"engineer-1"));
    const integration::forward_::FrameworkAppRuntimeModelBuilder builder;
    project::DraftRuntimeModelService models(*revisions.value(), builder);
    const auto model = models.buildForNode(draft.revisionId, 4, channel.nodeId);
    if (!model && model.error().diagnosticCode == u"FRAMEWORK_APP_BUILDER_UNAVAILABLE")
        QSKIP("Real Framework/app model validation is required for the artifact gate regression");
    QVERIFY2(model, model ? "" : qPrintable(model.error().diagnosticCode));
    auto artifacts = MySqlNodeRuntimeArtifactRepository::connect(config, {}); QVERIFY(artifacts);
    const auto fixtureName = QStringLiteral("equipment-artifact-corruption-fixture");
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {}));
        // Inject corrupt persisted configuration without advancing the revision,
        // reproducing a bad database/package input. A valid acquisition model
        // must not bypass equipment checks when derived artifacts are saved.
        for (int index = 0; index < 3; ++index) {
            auto broken = directory;
            if (index == 0) broken.equipment[0].pointBindings[0].pointId = "missing-point";
            if (index == 1) broken.equipment[0].pointSlots[0].allowedPointTypes = {equipment::PointSemantic::Analog};
            const auto payload = index == 2 ? QByteArray("{") : equipment::encodeEquipmentDirectory(broken);
            QSqlQuery write(fixture); write.prepare("UPDATE project_equipment_directories SET directory_json=? WHERE revision_id=?");
            write.addBindValue(payload); write.addBindValue(draft.revisionId); QVERIFY(write.exec()); write.finish();
            const auto rejected = artifacts.value()->saveFromDraft(model.value(), 0);
            QVERIFY(!rejected);
            QCOMPARE(rejected.error().diagnosticCode, index == 0 ? QStringLiteral("EQUIPMENT_POINT_MISSING")
                : index == 1 ? QStringLiteral("DRAFT_POINT_EQUIPMENT_REFERENCED") : QStringLiteral("EQUIPMENT_DIRECTORY_INVALID"));
            const auto absent = artifacts.value()->find(draft.revisionId, channel.nodeId); QVERIFY(absent && !absent.value());
        }
        QSqlQuery restore(fixture); restore.prepare("UPDATE project_equipment_directories SET directory_json=? WHERE revision_id=?");
        restore.addBindValue(record.directoryJson); restore.addBindValue(draft.revisionId); QVERIFY(restore.exec()); restore.finish();
        const auto saved = artifacts.value()->saveFromDraft(model.value(), 0);
        QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode)); QCOMPARE(saved.value().rowVersion, quint64(1));
        auto broken = directory; broken.equipment[0].pointSlots[0].unit = "incompatible-unit";
        restore.prepare("UPDATE project_equipment_directories SET directory_json=? WHERE revision_id=?");
        restore.addBindValue(equipment::encodeEquipmentDirectory(broken)); restore.addBindValue(draft.revisionId);
        QVERIFY(restore.exec()); restore.finish();
        const auto rejectedUpdate = artifacts.value()->saveFromDraft(model.value(), 1);
        QVERIFY(!rejectedUpdate); QCOMPARE(rejectedUpdate.error().diagnosticCode, QStringLiteral("DRAFT_POINT_EQUIPMENT_REFERENCED"));
        const auto retained = artifacts.value()->find(draft.revisionId, channel.nodeId); QVERIFY(retained && retained.value());
        QCOMPARE(retained.value()->rowVersion, quint64(1)); QCOMPARE(retained.value()->modelSha256, saved.value().modelSha256);
        auto tasks = MySqlPublicationTaskRepository::connect(config, {}); QVERIFY(tasks);
        const auto rejectedTask = tasks.value()->createPending(u"equipment-corrupt-publication", saved.value(), u"engineer-1", {}, true);
        QVERIFY(!rejectedTask); QCOMPARE(rejectedTask.error().diagnosticCode, QStringLiteral("DRAFT_POINT_EQUIPMENT_REFERENCED"));
        const auto absentTask = tasks.value()->find(u"equipment-corrupt-publication"); QVERIFY(absentTask && !absentTask.value());
        restore.prepare("UPDATE project_equipment_directories SET directory_json=? WHERE revision_id=?");
        restore.addBindValue(record.directoryJson); restore.addBindValue(draft.revisionId); QVERIFY(restore.exec()); restore.finish();
        const auto pending = tasks.value()->createPending(u"equipment-valid-publication", saved.value(), u"engineer-1", {}, true);
        QVERIFY2(pending, pending ? "" : qPrintable(pending.error().diagnosticCode));
        QCOMPARE(pending.value().status, project::PublicationTaskStatus::PendingAuthorization);
        const auto persistedTask = tasks.value()->find(u"equipment-valid-publication"); QVERIFY(persistedTask && persistedTask.value());
        fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    const auto revision = revisions.value()->findById(draft.revisionId); QVERIFY(revision && revision.value());
    QCOMPARE(revision.value()->rowVersion, quint64(4));
}

void MySqlEquipmentTest::pinnedTemplateUpgradeUsesOriginalCasAuditAndRepository()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_equipment_") || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable equipment MySQL database is required");
    MySqlProbeConfig config; config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT")); config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5"; options.actor = "template-test"; options.backupConfirmed = true;
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "template-project"; p.name = "设备模板回归"; p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "template-draft";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = draft.revisionId; c.channelId = "template-input";
    c.nodeId = "node-1"; c.protocolId = "iec104"; c.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; c.iec104Client = settings;
    QVERIFY(channels.value()->createInDraft(c, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
    point.pointId = "template-point"; point.name = "真实类型单点"; point.iec104Inputs = {{"template-binding", c.channelId, 200, 1, true}};
    QVERIFY(points.value()->createInDraft(point, 2));
    equipment::EquipmentDirectory d; d.projectId = p.projectId; d.stations.append({"template-station", "模板回归站", "", ""});
    equipment::Equipment e; e.equipmentId = "template-equipment"; e.stationId = "template-station";
    e.name = "水浸"; e.category = "aux.water.v1"; e.configurationStatus = equipment::ConfigurationStatus::Ready;
    e.pointSlots.append({"stable-alarm", "可人工改名", {equipment::PointSemantic::SinglePoint}, "", true});
    e.pointBindings.append({"stable-binding", "stable-alarm", point.pointId});
    e.cardTemplate = equipment::CardTemplateInstance{"water", 1, {{"alarm", "stable-alarm", false}}};
    d.equipment.append(e);
    equipment::EquipmentDirectoryRecord record; record.projectId = p.projectId; record.revisionId = draft.revisionId;
    record.directoryJson = equipment::encodeEquipmentDirectory(d);
    auto repository = MySqlEquipmentRepository::connect(config, {}); QVERIFY(repository);
    auto saved = repository.value()->saveDraft(record, 0, 3, u"template-adopt", u"engineer");
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
    QCOMPARE(saved.value().directoryRowVersion, quint64(1)); QCOMPARE(saved.value().revisionRowVersion, quint64(4));
    d.equipment[0].category = "aux.water.v2"; d.equipment[0].cardTemplate->version = 2;
    d.equipment[0].configurationStatus = equipment::ConfigurationStatus::Pending;
    record.directoryJson = equipment::encodeEquipmentDirectory(d);
    auto rejected = repository.value()->saveDraft(record, 1, 4, u"template-revoked", u"engineer", [] { return false; });
    QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::PermissionDenied);
    auto operation = repository.value()->findOperation(p.projectId, u"template-revoked"); QVERIFY(operation && !operation.value());
    saved = repository.value()->saveDraft(record, 1, 4, u"template-upgrade", u"engineer"); QVERIFY(saved);
    QCOMPARE(saved.value().directoryRowVersion, quint64(2)); QCOMPARE(saved.value().revisionRowVersion, quint64(5));
    rejected = repository.value()->saveDraft(record, 1, 4, u"template-stale", u"engineer"); QVERIFY(!rejected);
    const auto read = repository.value()->find(p.projectId, draft.revisionId); QVERIFY(read && read.value());
    equipment::EquipmentDirectory decoded; QVERIFY(equipment::decodeEquipmentDirectory(read.value()->directoryJson, &decoded));
    const auto &restored = decoded.equipment[0]; QCOMPARE(restored.cardTemplate->version, 2);
    QCOMPARE(restored.cardTemplate->roles[0].slotId, QString("stable-alarm")); QCOMPARE(*restored.cardTemplate->roles[0].activeValue, false);
    QCOMPARE(restored.pointBindings[0].bindingId, QString("stable-binding")); QCOMPARE(restored.pointBindings[0].pointId, point.pointId);
    const auto live = repository.value()->findPublished(p.projectId); QVERIFY(live && !live.value());
    const auto unchanged = points.value()->find(draft.revisionId, point.pointId); QVERIFY(unchanged && unchanged.value());
    QCOMPARE(unchanged.value()->rowVersion, quint64(1));
    operation = repository.value()->findOperation(p.projectId, u"template-upgrade"); QVERIFY(operation && operation.value());
    QCOMPARE(operation.value()->contentSha256, saved.value().contentSha256);

    // The role assistant composes the existing individual policy transactions.
    // Template/slot and protocol-source binding IDs intentionally differ.
    auto alarms = MySqlAlarmRuleRepository::connect(config, {}); QVERIFY(alarms);
    alarm::AlarmRuleRecord policy;
    auto &rule = policy.rule;
    rule.projectId = p.projectId; rule.configRevision = draft.revisionId;
    rule.nodeId = c.nodeId; rule.ruleId = "template-role-alarm"; rule.ruleVersion = "v1";
    rule.pointId = point.pointId; rule.channelId = c.channelId;
    rule.bindingId = point.iec104Inputs[0].bindingId;
    rule.booleanValue = *restored.cardTemplate->roles[0].activeValue;
    rule.severity = "major"; rule.guidance = "核对水浸现场";
    const auto alarmSaved = alarms.value()->saveDraft(policy, 0, 5);
    QVERIFY2(alarmSaved, alarmSaved ? "" : qPrintable(alarmSaved.error().diagnosticCode));
    QCOMPARE(alarmSaved.value().record.rowVersion, quint64(1));
    QCOMPARE(alarmSaved.value().revisionRowVersion, quint64(6));
    QVERIFY(!alarms.value()->saveDraft(policy, 0, 5));
    auto withHistory = *unchanged.value();
    withHistory.historyPolicy = history::HistoryRecordPolicy{};
    withHistory.historyPolicy->periodicMillis = 1000;
    const auto historySaved = points.value()->updateInDraft(withHistory, 6, 1);
    QVERIFY2(historySaved, historySaved ? "" : qPrintable(historySaved.error().diagnosticCode));
    QCOMPARE(historySaved.value().rowVersion, quint64(2));
    QCOMPARE(historySaved.value().iec104Inputs, point.iec104Inputs);
    QCOMPARE(historySaved.value().pointId, point.pointId);
    QCOMPARE(historySaved.value().type, point.type);
    QCOMPARE(historySaved.value().name, point.name);
    QVERIFY(!points.value()->updateInDraft(withHistory, 6, 1));
    const auto alarmRead = alarms.value()->find(p.projectId, draft.revisionId, rule.ruleId);
    QVERIFY(alarmRead && alarmRead.value()); QVERIFY(!alarmRead.value()->rule.booleanValue);
    QCOMPARE(alarm::alarmRuleFingerprint(alarmRead.value()->rule), alarm::alarmRuleFingerprint(rule));
    const auto directoryAfterPolicies = repository.value()->find(p.projectId, draft.revisionId);
    QVERIFY(directoryAfterPolicies && directoryAfterPolicies.value());
    QCOMPARE(directoryAfterPolicies.value()->directoryJson, read.value()->directoryJson);
    QCOMPARE(directoryAfterPolicies.value()->rowVersion, quint64(2));
    const auto revisionAfterPolicies = revisions.value()->findById(draft.revisionId);
    QVERIFY(revisionAfterPolicies && revisionAfterPolicies.value());
    QCOMPARE(revisionAfterPolicies.value()->rowVersion, quint64(7));
    const auto stillUnpublished = repository.value()->findPublished(p.projectId);
    QVERIFY(stillUnpublished && !stillUnpublished.value());
}

void MySqlEquipmentTest::rolePolicyReuseKeepsIndependentSourceAndTarget()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_equipment_") || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable equipment MySQL database is required");
    MySqlProbeConfig config; config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT")); config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5"; options.actor = "policy-reuse-test"; options.backupConfirmed = true;
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "reuse-project"; p.name = "同模板策略复用"; p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "reuse-draft";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = draft.revisionId; c.channelId = "reuse-input";
    c.nodeId = "reuse-node"; c.protocolId = "iec104"; c.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; c.iec104Client = settings;
    QVERIFY(channels.value()->createInDraft(c, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint source; source.projectId = p.projectId; source.revisionId = draft.revisionId;
    source.pointId = "reuse-source-point"; source.name = "来源点"; source.iec104Inputs = {{"reuse-source-input", c.channelId, 201, 1, true}};
    QVERIFY(points.value()->createInDraft(source, 2));
    auto target = source; target.pointId = "reuse-target-point"; target.name = "目标保留点名";
    target.iec104Inputs = {{"reuse-target-input", c.channelId, 202, 1, true}};
    QVERIFY(points.value()->createInDraft(target, 3));
    equipment::EquipmentDirectory d; d.projectId = p.projectId; d.stations.append({"reuse-station", "复用站", "", ""});
    for (bool isSource : {true, false}) {
        equipment::Equipment e; e.equipmentId = isSource ? "reuse-source-device" : "reuse-target-device";
        e.stationId = "reuse-station"; e.name = isSource ? "来源设备" : "目标设备";
        e.category = "aux.water.v2"; e.configurationStatus = equipment::ConfigurationStatus::Ready;
        const QString slot = isSource ? "reuse-source-slot" : "reuse-target-slot";
        e.pointSlots.append({slot, "人工槽名", {equipment::PointSemantic::SinglePoint}, "", true});
        e.pointBindings.append({isSource ? "reuse-source-link" : "reuse-target-link", slot, isSource ? source.pointId : target.pointId});
        e.cardTemplate = equipment::CardTemplateInstance{"water", 2, {{"alarm", slot, isSource}}}; d.equipment.append(e);
    }
    auto equipmentRepository = MySqlEquipmentRepository::connect(config, {}); QVERIFY(equipmentRepository);
    equipment::EquipmentDirectoryRecord directory; directory.projectId = p.projectId; directory.revisionId = draft.revisionId;
    directory.directoryJson = equipment::encodeEquipmentDirectory(d);
    QVERIFY(equipmentRepository.value()->saveDraft(directory, 0, 4, u"reuse-directory", u"engineer"));
    auto alarms = MySqlAlarmRuleRepository::connect(config, {}); QVERIFY(alarms);
    alarm::AlarmRuleRecord sourceRule; auto &r = sourceRule.rule;
    r.projectId = p.projectId; r.configRevision = draft.revisionId; r.nodeId = c.nodeId; r.channelId = c.channelId;
    r.pointId = source.pointId; r.bindingId = source.iec104Inputs[0].bindingId; r.ruleId = "reuse-source-alarm"; r.ruleVersion = "source-v3";
    r.severity = "major"; r.guidance = "核对设备状态"; r.activationDelayMillis = 500;
    QVERIFY(alarms.value()->saveDraft(sourceRule, 0, 5));
    source.historyPolicy = history::HistoryRecordPolicy{}; source.historyPolicy->periodicMillis = 1000;
    source.historyPolicy->inputSource = history::HistoryInputSource::Events;
    const auto sourceSaved = points.value()->updateInDraft(source, 6, 1); QVERIFY(sourceSaved);
    auto copied = sourceRule; copied.rule.ruleId = "reuse-target-alarm"; copied.rule.ruleVersion = "v1";
    copied.rule.pointId = target.pointId; copied.rule.bindingId = target.iec104Inputs[0].bindingId;
    copied.rule.booleanValue = *d.equipment[1].cardTemplate->roles[0].activeValue;
    const auto copiedSaved = alarms.value()->saveDraft(copied, 0, 7);
    QVERIFY2(copiedSaved, copiedSaved ? "" : qPrintable(copiedSaved.error().diagnosticCode));
    QCOMPARE(copiedSaved.value().revisionRowVersion, quint64(8)); QVERIFY(!copiedSaved.value().record.rule.booleanValue);
    QVERIFY(!alarms.value()->saveDraft(copied, 0, 7));
    target.historyPolicy = sourceSaved.value().historyPolicy;
    const auto targetSaved = points.value()->updateInDraft(target, 8, 1); QVERIFY(targetSaved);
    QCOMPARE(targetSaved.value().rowVersion, quint64(2)); QCOMPARE(targetSaved.value().iec104Inputs, target.iec104Inputs);
    QCOMPARE(targetSaved.value().name, target.name); QCOMPARE(targetSaved.value().pointId, target.pointId);
    QVERIFY(*targetSaved.value().historyPolicy == *sourceSaved.value().historyPolicy);
    const auto originalRule = alarms.value()->find(p.projectId, draft.revisionId, r.ruleId); QVERIFY(originalRule && originalRule.value());
    QVERIFY(originalRule.value()->rule.booleanValue); QCOMPARE(originalRule.value()->rowVersion, quint64(1));
    QCOMPARE(alarm::alarmRuleFingerprint(originalRule.value()->rule), alarm::alarmRuleFingerprint(r));
    const auto originalPoint = points.value()->find(draft.revisionId, source.pointId); QVERIFY(originalPoint && originalPoint.value());
    QCOMPARE(originalPoint.value()->rowVersion, quint64(2)); QCOMPARE(originalPoint.value()->iec104Inputs, source.iec104Inputs);
    QVERIFY(*originalPoint.value()->historyPolicy == *sourceSaved.value().historyPolicy);
    const auto directoryAfter = equipmentRepository.value()->find(p.projectId, draft.revisionId); QVERIFY(directoryAfter && directoryAfter.value());
    QCOMPARE(directoryAfter.value()->directoryJson, directory.directoryJson); QCOMPARE(directoryAfter.value()->rowVersion, quint64(1));
    const auto revisionAfter = revisions.value()->findById(draft.revisionId); QVERIFY(revisionAfter && revisionAfter.value());
    QCOMPARE(revisionAfter.value()->rowVersion, quint64(9));
    const auto published = equipmentRepository.value()->findPublished(p.projectId); QVERIFY(published && !published.value());
}

void MySqlEquipmentTest::policyDistributionStopsOnExternalRevisionAndKeepsCommittedTargets()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_equipment_") || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable equipment MySQL database is required");
    MySqlProbeConfig config; config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT")); config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5"; options.actor = "distribution-test"; options.backupConfirmed = true;
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "distribution-project"; p.name = "批量分发部分成功"; p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "distribution-draft";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = draft.revisionId; c.channelId = "distribution-input";
    c.nodeId = "distribution-node"; c.protocolId = "iec104"; c.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; c.iec104Client = settings;
    QVERIFY(channels.value()->createInDraft(c, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    QVector<project::LogicalPoint> definitions;
    equipment::EquipmentDirectory directory; directory.projectId = p.projectId;
    directory.stations.append({"distribution-station", "分发站", "", ""});
    for (int i = 0; i < 4; ++i) {
        const QString suffix = QString::number(i);
        project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
        point.pointId = "distribution-point-" + suffix; point.name = "保留点名" + suffix;
        point.iec104Inputs = {{"distribution-binding-" + suffix, c.channelId, quint32(300 + i), 1, true}};
        QVERIFY(points.value()->createInDraft(point, quint64(2 + i))); definitions.append(point);
        equipment::Equipment e; e.equipmentId = "distribution-device-" + suffix; e.stationId = "distribution-station";
        e.name = "设备" + suffix; e.category = "aux.water.v2"; e.configurationStatus = equipment::ConfigurationStatus::Ready;
        e.pointSlots.append({"slot-" + suffix, "人工槽名", {equipment::PointSemantic::SinglePoint}, "", true});
        e.pointBindings.append({"link-" + suffix, "slot-" + suffix, point.pointId});
        e.cardTemplate = equipment::CardTemplateInstance{"water", 2, {{"alarm", "slot-" + suffix, i == 0}}}; directory.equipment.append(e);
    }
    auto equipmentRepository = MySqlEquipmentRepository::connect(config, {}); QVERIFY(equipmentRepository);
    equipment::EquipmentDirectoryRecord record; record.projectId = p.projectId; record.revisionId = draft.revisionId;
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    QVERIFY(equipmentRepository.value()->saveDraft(record, 0, 6, u"distribution-directory", u"engineer"));
    auto alarms = MySqlAlarmRuleRepository::connect(config, {}); QVERIFY(alarms);
    alarm::AlarmRuleRecord source; auto &r = source.rule;
    r.projectId = p.projectId; r.configRevision = draft.revisionId; r.nodeId = c.nodeId; r.channelId = c.channelId;
    r.ruleId = "distribution-source"; r.ruleVersion = "v1"; r.pointId = definitions[0].pointId;
    r.bindingId = definitions[0].iec104Inputs[0].bindingId; r.severity = "major"; r.guidance = "核对水浸";
    QVERIFY(alarms.value()->saveDraft(source, 0, 7));
    quint64 expected = 8; int confirmed = 0;
    for (int i = 1; i < 4; ++i) {
        if (i == 2) {
            auto external = definitions[i]; external.historyPolicy = history::HistoryRecordPolicy{};
            QVERIFY(points.value()->updateInDraft(external, expected, 1));
        }
        auto candidate = source; candidate.rule.ruleId = "distributed-" + QString::number(i);
        candidate.rule.pointId = definitions[i].pointId; candidate.rule.bindingId = definitions[i].iec104Inputs[0].bindingId;
        candidate.rule.booleanValue = *directory.equipment[i].cardTemplate->roles[0].activeValue;
        const auto saved = alarms.value()->saveDraft(candidate, 0, expected);
        if (!saved) { QCOMPARE(saved.error().code, DbErrorCode::Conflict); break; }
        expected = saved.value().revisionRowVersion; ++confirmed;
    }
    QCOMPARE(confirmed, 1); QCOMPARE(expected, quint64(9));
    const auto first = alarms.value()->find(p.projectId, draft.revisionId, u"distributed-1");
    QVERIFY(first && first.value()); QVERIFY(!first.value()->rule.booleanValue);
    QCOMPARE(first.value()->rule.pointId, definitions[1].pointId);
    for (QStringView id : {QStringView(u"distributed-2"), QStringView(u"distributed-3")}) {
        const auto absent = alarms.value()->find(p.projectId, draft.revisionId, id); QVERIFY(absent && !absent.value());
    }
    const auto original = alarms.value()->find(p.projectId, draft.revisionId, r.ruleId); QVERIFY(original && original.value());
    QCOMPARE(alarm::alarmRuleFingerprint(original.value()->rule), alarm::alarmRuleFingerprint(r));
    const auto revision = revisions.value()->findById(draft.revisionId); QVERIFY(revision && revision.value());
    QCOMPARE(revision.value()->rowVersion, quint64(10));
    const auto unchanged = equipmentRepository.value()->find(p.projectId, draft.revisionId); QVERIFY(unchanged && unchanged.value());
    QCOMPARE(unchanged.value()->directoryJson, record.directoryJson); QCOMPARE(unchanged.value()->rowVersion, quint64(1));
    const auto live = equipmentRepository.value()->findPublished(p.projectId); QVERIFY(live && !live.value());
}

void MySqlEquipmentTest::scopeAssignmentsPlansInstallationAndBackup()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_equipment_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable real MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions migrationOptions;migrationOptions.connection=config;migrationOptions.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";migrationOptions.actor="equipment-scope-test";migrationOptions.backupConfirmed=true;auto migrated=MySqlMigrationRunner::apply(migrationOptions,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);project::Project p;p.projectId="scope-project";p.name="范围安全回归";p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
    auto revisions=MySqlProjectRevisionRepository::connect(config,{});QVERIFY(revisions);project::ProjectRevision r;r.projectId=p.projectId;r.revisionId="scope-revision";QVERIFY(revisions.value()->createDraft(r,1,0));
    auto channels=MySqlChannelRepository::connect(config,{});QVERIFY(channels);project::Channel c;c.projectId=p.projectId;c.revisionId=r.revisionId;c.channelId="scope-channel";c.nodeId="scope-node";c.protocolId="iec104";c.enabled=true;project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";c.iec104Client=settings;QVERIFY(channels.value()->createInDraft(c,1));
    auto points=MySqlLogicalPointRepository::connect(config,{});QVERIFY(points);project::LogicalPoint point;point.projectId=p.projectId;point.revisionId=r.revisionId;point.pointId="scope-point";point.name="安全点";point.iec104Inputs={{"scope-binding",c.channelId,100,1,true}};QVERIFY(points.value()->createInDraft(point,2));
    equipment::EquipmentDirectory directory;directory.projectId=p.projectId;equipment::Station station;station.stationId="scope-station";station.name="站";directory.stations.append(station);equipment::Equipment device;device.equipmentId="scope-device";device.stationId=station.stationId;device.name="设备";device.category="sensor";directory.equipment.append(device);
    auto equipmentRepository=MySqlEquipmentRepository::connect(config,{});QVERIFY(equipmentRepository);equipment::EquipmentDirectoryRecord record;record.projectId=p.projectId;record.revisionId=r.revisionId;record.directoryJson=equipment::encodeEquipmentDirectory(directory);QVERIFY(equipmentRepository.value()->saveDraft(record,0,3,u"scope-directory",u"scope-engineer",[]{return true;}));
    const auto fixtureName=QStringLiteral("equipment-scope-fixture");
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",fixtureName);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);QVERIFY(db.open(config.username,{}));QSqlQuery sql(db);
        auto exec=[&](const QString &statement){const bool ok=sql.exec(statement);if(!ok)qWarning()<<sql.lastError().nativeErrorCode();return ok;};
        QVERIFY(exec("SET time_zone='+00:00'"));
        QVERIFY(exec("INSERT INTO iam_users VALUES('scope-engineer','scopeengineer','scopeengineer','工程师',1,0,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        sql.prepare("INSERT INTO iam_password_credentials VALUES('scope-engineer',?,?,?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");sql.addBindValue(identity::PasswordHasher::algorithmId());sql.addBindValue(identity::PasswordHasher::formatVersion());sql.addBindValue(600000);sql.addBindValue(QByteArray(16,'s'));sql.addBindValue(QByteArray(32,'h'));sql.addBindValue("identity.password.pepper.v1");QVERIFY(sql.exec());
        QVERIFY(exec("INSERT INTO iam_project_users VALUES('scope-project','scope-engineer')"));
        QVERIFY(exec("INSERT INTO iam_roles VALUES('scope-role','范围管理',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('scope-reader-role','范围读取',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        for(auto permission:{"project.edit","project.structure.edit","point.edit","equipment.edit","workspace.engineering.enter","project.publish","project.activate","iam.role.manage","point.read","equipment.read"}){sql.prepare("INSERT INTO iam_role_permissions VALUES('scope-role',?,UTC_TIMESTAMP(6))");sql.addBindValue(QString::fromLatin1(permission));QVERIFY(sql.exec());}
        QVERIFY(exec("INSERT INTO iam_role_permissions VALUES('scope-reader-role','point.read',UTC_TIMESTAMP(6)),('scope-reader-role','equipment.read',UTC_TIMESTAMP(6))"));QVERIFY(exec("INSERT INTO iam_role_delegable_permissions VALUES('scope-role','point.read',UTC_TIMESTAMP(6)),('scope-role','equipment.read',UTC_TIMESTAMP(6))"));
        QVERIFY(exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at,scope_match_policy) VALUES('scope-manager','human_user','scope-engineer','scope-role','scope-project','project','scope-project',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'exact_v1'),('scope-descendants','human_user','scope-engineer','scope-reader-role','scope-project','station','scope-station',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'descendant_read_v1')"));
        QVERIFY(exec("INSERT INTO iam_sessions(session_id,user_id,token_hash,authz_version_at_issue,created_at,last_activity_at,idle_expires_at,absolute_expires_at,row_version) VALUES('429c795c-1da6-4b14-9fab-74ae6f695b11','scope-engineer',UNHEX(SHA2('scope-test-session',256)),1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 1 HOUR),DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 2 HOUR),1)"));
        equipment::ScopeAuthorization actor{"scope-engineer","429c795c-1da6-4b14-9fab-74ae6f695b11",1,true,true,{"point.read","equipment.read"},true};auto authorizer=[&]{return actor;};
        auto connected=MySqlEquipmentScopeRepository::connect(config,{});QVERIFY(connected);auto scope=connected.takeValue();
        auto denied=actor;denied.sessionId="missing-session";auto failure=scope->saveAssignmentChanges(p.projectId,r.revisionId,{{point.pointId,"equipment",device.equipmentId,0}},4,u"scope-forged",[&]{return denied;});QVERIFY(!failure);QCOMPARE(failure.error().code,DbErrorCode::PermissionDenied);
        QVERIFY(exec("INSERT INTO iam_roles VALUES('scope-entry-role','仅工作区入口',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(exec("INSERT INTO iam_role_permissions VALUES('scope-entry-role','workspace.engineering.enter',UTC_TIMESTAMP(6))"));
        QVERIFY(exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at,scope_match_policy) VALUES('scope-entry-only','human_user','scope-engineer','scope-entry-role','scope-project','project','scope-project',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'exact_v1')"));
        QVERIFY(exec("DELETE FROM iam_role_permissions WHERE role_id='scope-role' AND permission_key='workspace.engineering.enter'"));
        auto splitEntry=scope->saveAssignmentChanges(p.projectId,r.revisionId,{{point.pointId,"equipment",device.equipmentId,0}},4,u"scope-split-entry-save",authorizer);QVERIFY(!splitEntry);QCOMPARE(splitEntry.error().code,DbErrorCode::PermissionDenied);
        auto splitEntryPlan=scope->preparePlan(p.projectId,r.revisionId,u"scope-split-entry-plan",{4},authorizer);QVERIFY(!splitEntryPlan);QCOMPARE(splitEntryPlan.error().code,DbErrorCode::PermissionDenied);
        QVERIFY(exec("INSERT INTO iam_role_permissions VALUES('scope-role','workspace.engineering.enter',UTC_TIMESTAMP(6))"));
        auto saved=scope->saveAssignmentChanges(p.projectId,r.revisionId,{{point.pointId,"equipment",device.equipmentId,0}},4,u"scope-save",authorizer);QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));QCOMPARE(saved.value().revisionRowVersion,quint64(5));
        auto replay=scope->saveAssignmentChanges(p.projectId,r.revisionId,{{point.pointId,"equipment",device.equipmentId,0}},4,u"scope-save",authorizer);QVERIFY(replay&&replay.value().replayed);
        auto conflict=scope->saveAssignmentChanges(p.projectId,r.revisionId,{{point.pointId,"unassigned",{},0}},5,u"scope-cas",authorizer);QVERIFY(!conflict);QCOMPARE(conflict.error().code,DbErrorCode::Conflict);
        auto removedDirectory=directory;removedDirectory.equipment.clear();auto removedRecord=record;removedRecord.directoryJson=equipment::encodeEquipmentDirectory(removedDirectory);auto dangling=equipmentRepository.value()->saveDraft(removedRecord,1,5,u"scope-remove-owned-device",u"scope-engineer",[]{return true;});QVERIFY(!dangling);QCOMPARE(dangling.error().diagnosticCode,QString("EQUIPMENT_PRIMARY_OWNER_REFERENCED"));
        // Expiry never bypasses current authorization even for a plan that
        // does not grant any additional scope. Everything after preparation is
        // rolled back so the independent expansion fixture remains unchanged.
        QVERIFY(exec("UPDATE iam_subject_role_scope_bindings SET enabled=0 WHERE binding_id='scope-descendants'"));
        auto nonExpanding=scope->preparePlan(p.projectId,r.revisionId,u"scope-nonexpanding",{5},authorizer);
        QVERIFY2(nonExpanding,nonExpanding?"":qPrintable(nonExpanding.error().diagnosticCode));QVERIFY(!nonExpanding.value().expansionRequired);
        QVERIFY(db.transaction());
        const QByteArray temporaryModel="{\"schemaVersion\":6}";const auto temporarySha=QCryptographicHash::hash(temporaryModel,QCryptographicHash::Sha256).toHex();
        sql.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('scope-revision','scope-node',5,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");sql.addBindValue(temporaryModel);sql.addBindValue(temporarySha);QVERIFY(sql.exec());
        sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) VALUES('scope-nonexpanding-publication','scope-project','scope-revision','scope-node','scope-engineer','',5,1,?,1,'prepared',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'scope-revision','scope-node')");sql.addBindValue(temporarySha);QVERIFY(sql.exec());
        auto reservedNonExpanding=MySqlEquipmentScopeRepository::reserveInstallInTransaction(db,p.projectId,r.revisionId,u"scope-nonexpanding",u"scope-nonexpanding-publication",authorizer);QVERIFY(reservedNonExpanding);
        QVERIFY(exec("UPDATE project_scope_plans SET plan_json=JSON_SET(CONVERT(plan_json USING utf8mb4),'$.createdAt','2020-01-01T00:00:00.000Z','$.expiresAt','2020-01-01T00:05:00.000Z') WHERE project_id='scope-project' AND plan_id='scope-nonexpanding'"));
        QVERIFY(exec("UPDATE iam_sessions SET revoked_at=UTC_TIMESTAMP(6),revoke_reason='test' WHERE session_id='429c795c-1da6-4b14-9fab-74ae6f695b11'"));
        auto revokedRenewal=MySqlEquipmentScopeRepository::installInTransaction(db,p.projectId,r.revisionId,{},u"scope-nonexpanding-publication",0,authorizer);
        QVERIFY(!revokedRenewal);QCOMPARE(revokedRenewal.error().code,DbErrorCode::PermissionDenied);
        QVERIFY(exec("SELECT COUNT(*) FROM project_scope_operations WHERE project_id='scope-project' AND JSON_UNQUOTE(JSON_EXTRACT(CONVERT(receipt_json USING utf8mb4),'$.kind'))='plan.renewed'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
        QVERIFY(db.rollback());QVERIFY(exec("UPDATE iam_subject_role_scope_bindings SET enabled=1 WHERE binding_id='scope-descendants'"));
        auto prepared=scope->preparePlan(p.projectId,r.revisionId,u"scope-plan",{5},authorizer);QVERIFY2(prepared,prepared?"":qPrintable(prepared.error().diagnosticCode));QVERIFY(prepared.value().expansionRequired);QVERIFY(prepared.value().expansions.size()>=2);QCOMPARE(prepared.value().createdAtUtc.secsTo(prepared.value().expiresAtUtc),qint64(300));
        QVERIFY(exec("DELETE FROM iam_role_permissions WHERE role_id='scope-role' AND permission_key='workspace.engineering.enter'"));
        auto splitEntryConfirm=scope->confirmPlan(p.projectId,u"scope-plan",1,prepared.value().graphSha256,u"scope-split-entry-confirm",authorizer);QVERIFY(!splitEntryConfirm);QCOMPARE(splitEntryConfirm.error().code,DbErrorCode::PermissionDenied);
        QVERIFY(exec("INSERT INTO iam_role_permissions VALUES('scope-role','workspace.engineering.enter',UTC_TIMESTAMP(6))"));
        auto confirmed=scope->confirmPlan(p.projectId,u"scope-plan",1,prepared.value().graphSha256,u"scope-confirm",authorizer);QVERIFY2(confirmed,confirmed?"":qPrintable(confirmed.error().diagnosticCode));
        const QByteArray model="{\"schemaVersion\":6}";const auto sha=QCryptographicHash::hash(model,QCryptographicHash::Sha256).toHex();sql.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('scope-revision','scope-node',5,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");sql.addBindValue(model);sql.addBindValue(sha);QVERIFY(sql.exec());
        sql.prepare("INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id) VALUES('scope-publication','scope-project','scope-revision','scope-node','scope-engineer','',5,1,?,1,'prepared',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'scope-revision','scope-node')");sql.addBindValue(sha);QVERIFY(sql.exec());
        QVERIFY(db.transaction());auto reserved=MySqlEquipmentScopeRepository::reserveInstallInTransaction(db,p.projectId,r.revisionId,u"scope-plan",u"scope-publication",authorizer);QVERIFY2(reserved,reserved?"":qPrintable(reserved.error().diagnosticCode));QVERIFY(db.commit());
        // An expired plan that grants additional scope must still require an
        // explicit new confirmation; automatic renewal is only non-expanding.
        QVERIFY(db.transaction());
        QVERIFY(exec("UPDATE project_scope_plans SET plan_json=JSON_SET(CONVERT(plan_json USING utf8mb4),'$.createdAt','2020-01-01T00:00:00.000Z','$.expiresAt','2020-01-01T00:05:00.000Z') WHERE project_id='scope-project' AND plan_id='scope-plan'"));
        auto expiredExpansion=MySqlEquipmentScopeRepository::installInTransaction(db,p.projectId,r.revisionId,{},u"scope-publication",0,authorizer);
        QVERIFY(!expiredExpansion);QCOMPARE(expiredExpansion.error().code,DbErrorCode::Conflict);QVERIFY(db.rollback());
        QVERIFY(db.transaction());auto epoch=MySqlEquipmentScopeRepository::advanceIamVersionInTransaction(db,p.projectId);QVERIFY(epoch);QCOMPARE(epoch.value().pendingPublicationId,QString("scope-publication"));QVERIFY(db.commit());
        QVERIFY(exec("UPDATE project_publication_tasks SET task_status='actual_unknown' WHERE publication_id='scope-publication'"));
        QVERIFY(db.transaction());auto stale=MySqlEquipmentScopeRepository::installInTransaction(db,p.projectId,r.revisionId,{},u"scope-publication",0,authorizer);QVERIFY(!stale);QVERIFY2(stale.error().code==DbErrorCode::Conflict,qPrintable(stale.error().diagnosticCode));QVERIFY(db.rollback());
        auto refreshed=scope->preparePlan(p.projectId,r.revisionId,u"scope-refreshed",{5},authorizer);QVERIFY2(refreshed,refreshed?"":qPrintable(refreshed.error().diagnosticCode));QVERIFY(refreshed.value().graphSha256!=prepared.value().graphSha256);QCOMPARE(refreshed.value().versions.iamVersion,quint64(2));
        auto superseded=scope->plan(p.projectId,u"scope-plan");QVERIFY(superseded&&superseded.value());QCOMPARE(superseded.value()->state,QString("expired"));auto revive=scope->confirmPlan(p.projectId,u"scope-plan",superseded.value()->rowVersion,superseded.value()->graphSha256,u"scope-revive-old-plan",authorizer);QVERIFY(!revive);QCOMPARE(revive.error().code,DbErrorCode::Conflict);
        confirmed=scope->confirmPlan(p.projectId,u"scope-refreshed",1,refreshed.value().graphSha256,u"scope-confirm-refreshed",authorizer);QVERIFY2(confirmed,confirmed?"":qPrintable(confirmed.error().diagnosticCode));
        QVERIFY(exec("UPDATE iam_subject_role_scope_bindings SET valid_until=DATE_ADD(UTC_TIMESTAMP(6),INTERVAL 1 SECOND) WHERE binding_id='scope-manager'"));QTest::qWait(1100);QVERIFY(db.transaction());auto expired=MySqlEquipmentScopeRepository::installInTransaction(db,p.projectId,r.revisionId,{},u"scope-publication",0,authorizer);QVERIFY(!expired);QCOMPARE(expired.error().code,DbErrorCode::PermissionDenied);QVERIFY(db.rollback());QVERIFY(exec("UPDATE iam_subject_role_scope_bindings SET valid_until=NULL WHERE binding_id='scope-manager'"));
        QVERIFY(db.transaction());auto installed=MySqlEquipmentScopeRepository::installInTransaction(db,p.projectId,r.revisionId,{},u"scope-publication",0,authorizer);QVERIFY2(installed,installed?"":qPrintable(installed.error().diagnosticCode));QVERIFY(exec("UPDATE project_revisions SET revision_status='published',row_version=row_version+1 WHERE revision_id='scope-revision'"));QVERIFY(exec("UPDATE projects SET active_revision_id='scope-revision',project_status='active',row_version=row_version+1 WHERE project_id='scope-project'"));QVERIFY(exec("UPDATE project_publication_tasks SET task_status='completed' WHERE publication_id='scope-publication'"));auto finalAuthorization=MySqlEquipmentScopeRepository::validateInstallationAuthorizationInTransaction(db,p.projectId,r.revisionId,u"scope-publication",authorizer);QVERIFY2(finalAuthorization,finalAuthorization?"":qPrintable(finalAuthorization.error().diagnosticCode));QVERIFY(db.commit());
        auto loaded=scope->loadCurrent(p.projectId);QVERIFY(loaded&&loaded.value());QCOMPARE(loaded.value()->graphVersion,quint64(1));QVERIFY(loaded.value()->pendingPublicationId.isEmpty());
        auto all=scope->loadAllCurrent();QVERIFY2(all,all?"":qPrintable(all.error().diagnosticCode));
        project::ProjectRevision next;next.projectId=p.projectId;next.revisionId="scope-inherited";next.basedOnRevisionId=r.revisionId;auto currentProject=projects.value()->findById(p.projectId);QVERIFY(currentProject&&currentProject.value());QCOMPARE(currentProject.value()->rowVersion,quint64(3));auto inheritedDraft=revisions.value()->createDraft(next,currentProject.value()->rowVersion,6);QVERIFY2(inheritedDraft,inheritedDraft?"":qPrintable(inheritedDraft.error().diagnosticCode));auto inherited=scope->assignments(p.projectId,next.revisionId);QVERIFY(inherited);QCOMPARE(inherited.value().assignments.size(),1);QCOMPARE(inherited.value().assignments[0].ownerId,device.equipmentId);QCOMPARE(inherited.value().assignments[0].rowVersion,quint64(1));
        auto snapshot=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(snapshot);project::PackageParticipantRegistry packageRegistry;QVERIFY(project::registerProductionPackageParticipants(&packageRegistry));project::PackageRecoveryCatalogProjector projector(packageRegistry);QMap<QString,quint64> counts;auto captured=snapshot.value()->captureInstance([&](QStringView participant,QByteArrayView payload,QString *error){++counts[participant.toString()];return projector.appendValidatedRecord(participant,payload,error);});QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));const auto latestMigration=std::max_element(migrations.value().cbegin(),migrations.value().cend(),[](const auto &a,const auto &b){return a.logicalVersion<b.logicalVersion;});QVERIFY(latestMigration!=migrations.value().cend());QCOMPARE(captured.value().sourceSchemaVersion,latestMigration->logicalVersion);QVERIFY(counts.value("equipment.pointAssignments")>=2);QVERIFY(counts.value("equipment.scopeSecurity")>=3);QVERIFY(counts.value("equipment.scopePlans")>=2);QVERIFY(counts.value("equipment.scopeOperations")>=5);project::PackageRecoveryCatalog packageCatalog;QString packageError;QVERIFY2(projector.finish(53,true,&packageCatalog,&packageError),qPrintable(packageError));const auto descriptors=project::productionPackageParticipantDescriptors();QCOMPARE(packageCatalog.participants.size(),qsizetype(std::count_if(descriptors.begin(),descriptors.end(),[](const auto &d){return d.introducedSourceSchemaVersion<=53&&d.coverage.contains(project::PackageCoverage::FullBackup);})));for(const auto &summary:packageCatalog.participants)QVERIFY(!summary.participantId.startsWith(u"statistics."));
        sql.finish();db.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
}

QTEST_GUILESS_MAIN(MySqlEquipmentTest)
#include "test_mysql_equipment.moc"
