#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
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
    void atomicDraftCasAuditReplayPublishedInheritanceAndReferences();
    void validatesReferencesAcrossBoundedPointBatches();
    void artifactGenerationRequiresCurrentEquipmentReferences();
};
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
    MySqlMigrationOptions options; options.connection = config;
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
    MySqlMigrationOptions options; options.connection = config;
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
    MySqlMigrationOptions options; options.connection = config;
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
QTEST_GUILESS_MAIN(MySqlEquipmentTest)
#include "test_mysql_equipment.moc"
