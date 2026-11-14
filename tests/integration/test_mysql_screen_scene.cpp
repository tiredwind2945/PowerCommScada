#include "powercommscada/persistence/mysql/MySqlScreenSceneRepository.h"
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
#include <QSqlQuery>
#include <QTest>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
namespace {
bool statusOnlyFixture()
{
    return qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_SCREEN_STATUS_ONLY") == 1;
}
QJsonObject fixtureBinding(const QJsonObject &element)
{
    return statusOnlyFixture() ? element.value("statusBindings").toObject().value("trip").toObject()
                               : element.value("binding").toObject();
}
void setFixtureBinding(QJsonObject &element, const QJsonObject &binding)
{
    if (statusOnlyFixture()) element["statusBindings"] = QJsonObject{{"trip", binding}};
    else element["binding"] = binding;
}
QJsonObject scene(QString screenId = QStringLiteral("main"))
{
    const auto bytes = QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jvSQAAAAASUVORK5CYII=");
    const QJsonObject resource{{"id", "logo"}, {"mediaType", "image/png"},
        {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())},
        {"dataBase64", QString::fromLatin1(bytes.toBase64())}};
    const QJsonObject stateSlot{{"key", "breaker"}, {"label", "断路器状态"},
        {"property", "state"}, {"unit", ""}, {"decimals", 0}};
    const QJsonObject valueSlot{{"key", "current"}, {"label", "回路电流"},
        {"property", "value"}, {"unit", "A"}, {"decimals", 1}};
    const auto measurement = [&valueSlot](const QString &id, const QString &kind, int x, int layer) {
        QJsonObject element{{"id", id}, {"kind", kind}, {"x", x}, {"y", 200},
            {"width", 120}, {"height", 80}, {"rotation", 0}, {"layer", layer},
            {"templateVersion", 1}, {"stroke", "#475569"}, {"fill", "none"},
            {"strokeWidth", 2}, {"text", ""}, {"bindingSlot", valueSlot}};
        if (kind != QStringLiteral("trend"))
            element["range"] = QJsonObject{{"minimum", 0}, {"maximum", 1000}};
        return element;
    };
    const QJsonObject component{{"schemaVersion", 1}, {"id", "measurement-unit"},
        {"name", "量测组件"}, {"width", 180}, {"height", 80},
        {"elements", QJsonArray{
            QJsonObject{{"id", "local-image"}, {"kind", "image"}, {"x", 10}, {"y", 10},
                {"width", 40}, {"height", 40}, {"rotation", 0}, {"layer", 0},
                {"templateVersion", 1}, {"stroke", "#475569"}, {"fill", "none"},
                {"strokeWidth", 2}, {"text", ""}, {"resourceId", "logo"}},
            QJsonObject{{"id", "local-value"}, {"kind", "isoPowerTransformer"}, {"x", 60}, {"y", 10},
                {"width", 100}, {"height", 40}, {"rotation", 0}, {"layer", 1},
                {"templateVersion", 1}, {"stroke", "#475569"}, {"fill", "none"},
                {"strokeWidth", 2}, {"text", "— A"}, {"bindingSlot", valueSlot}}}},
        // Equal image IDs in the outer scene and template must remain separate
        // local namespaces, with the template carrying its own raw resource.
        {"resources", QJsonArray{resource}}};
    QJsonObject result{{"schemaVersion", 1}, {"projectId", "screen-project"}, {"screenId", screenId},
        {"name", "主接线图"}, {"width", 1200}, {"height", 800}, {"background", "#101827"}, {"gridSize", 10},
        {"elements", QJsonArray{QJsonObject{{"id", "symbol-1"}, {"kind", "breaker"},
            {"x", 100}, {"y", 100}, {"width", 40}, {"height", 60}, {"rotation", 0}, {"layer", 1},
            {"templateVersion", 1}, {"stroke", "#ff4444"}, {"fill", "none"}, {"strokeWidth", 2}, {"text", "QF-1"},
            {"bindingSlot", stateSlot},
            {"binding", QJsonObject{{"pointId", "point-1"}, {"nodeId", "node-1"}, {"property", "state"},
                {"unit", ""}, {"decimals", 0}, {"states", QJsonArray{}}}}},
            measurement(QStringLiteral("bar-1"), QStringLiteral("bar"), 200, 2),
            measurement(QStringLiteral("gauge-1"), QStringLiteral("gauge"), 360, 3),
            measurement(QStringLiteral("trend-1"), QStringLiteral("trend"), 520, 4)}},
        {"resources", QJsonArray{resource}}, {"componentTemplates", QJsonArray{component}}};
    const QStringList isometricKinds{"isoPowerTransformer", "isoDryTransformer", "isoStationTransformer",
        "isoCircuitBreaker", "isoDisconnector", "isoEarthingSwitch", "isoCurrentTransformer",
        "isoVoltageTransformer", "isoCvt", "isoSurgeArrester", "isoInsulator", "isoCapacitorBank",
        "isoReactor", "isoArcSuppressionCoil", "isoGisBay", "isoBusDuct", "isoSwitchgear",
        "isoRingMainUnit", "isoLowVoltageCabinet", "isoProtectionPanel", "isoControlPanel",
        "isoDcCharger", "isoBatteryBank", "isoUps", "isoCommunicationCabinet", "isoCoolingFan",
        "isoWaterPump", "isoAirConditioner", "isoDieselGenerator", "isoWaterTank", "isoValve",
        "isoCamera", "isoFireCabinet", "isoLightingPole", "isoDoor", "isoBuilding", "isoFence",
        "isoCableTrench", "isoGantry", "isoOilPit"};
    auto elements = result["elements"].toArray();
    for (qsizetype index = 0; index < isometricKinds.size(); ++index) {
        const auto &kind = isometricKinds[index];
        elements.append(QJsonObject{{"id", kind}, {"kind", kind}, {"x", int(index % 8) * 140},
            {"y", 300 + int(index / 8) * 100}, {"width", 120}, {"height", 80}, {"rotation", 0},
            {"layer", 5 + int(index)}, {"templateVersion", 1}, {"stroke", "#475569"},
            {"fill", "#dbe5f1"}, {"strokeWidth", 2}, {"text", ""}, {"bindingSlot", valueSlot}});
    }
    const QStringList monitoringKinds{"arrowLine", "flowLine", "tagMaintenance", "tagGrounded",
        "tagBlocked", "tagLocal", "tagRemote", "tagWarning", "thermometer", "liquidLevel",
        "dialGauge", "comparisonColumn", "feederLine", "tieLine", "stationNode", "deviceNode",
        "bayNode", "polygon", "arc", "roundRectangle"};
    for (qsizetype index = 0; index < monitoringKinds.size(); ++index) {
        const auto &kind = monitoringKinds[index];
        QJsonObject element{{"id", kind}, {"kind", kind}, {"x", int(index % 8) * 140},
            {"y", 800 + int(index / 8) * 100}, {"width", 120}, {"height", 80}, {"rotation", 25},
            {"layer", 45 + int(index)}, {"templateVersion", 1}, {"stroke", "#475569"},
            {"fill", "#f8fafc"}, {"strokeWidth", 2}, {"text", "监控图元"}, {"bindingSlot", valueSlot}};
        if (kind == "thermometer" || kind == "liquidLevel" || kind == "dialGauge" || kind == "comparisonColumn")
            element["range"] = QJsonObject{{"minimum", 0}, {"maximum", 100}};
        if (kind == "thermometer" || kind == "liquidLevel" || kind == "dialGauge")
            element["zones"] = QJsonObject{{"warning", 70}, {"danger", 90}};
        if (kind == "flowLine") element["flow"] = QJsonObject{{"mode", "value"}, {"animated", true}};
        if (kind == "arc") element["arc"] = QJsonObject{{"startAngle", 30}, {"spanAngle", 270}};
        if (kind == "roundRectangle") element["cornerRadius"] = 18;
        if (kind == "polygon") element["points"] = QJsonArray{QJsonObject{{"x", 0}, {"y", 0}},
            QJsonObject{{"x", 120}, {"y", 0}}, QJsonObject{{"x", 60}, {"y", 80}}};
        elements.append(element);
    }
    if (statusOnlyFixture()) {
        auto symbol = elements.first().toObject();
        auto binding = symbol.take("binding").toObject();
        binding["states"] = QJsonArray{
            QJsonObject{{"value", "false"}, {"color", "#64748b"}, {"label", "未跳闸"}, {"meaning", "inactive"}},
            QJsonObject{{"value", "true"}, {"color", "#b91c1c"}, {"label", "跳闸"}, {"meaning", "active"}}};
        symbol["kind"] = "scWithdrawableBreaker";
        setFixtureBinding(symbol, binding);
        elements.replace(0, symbol);
    }
    result["elements"] = elements;
    return result;
}
QByteArray encode(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
}

class MySqlScreenSceneTest final : public QObject
{
    Q_OBJECT
private slots:
    void draftCasReferencesPublishedReadOnlyCloneAndRestart();
    void atomicBatchRollbackReplayAndRestart();
    void deletePointKeepsBaselineAndChecksVersions();
};

void MySqlScreenSceneTest::draftCasReferencesPublishedReadOnlyCloneAndRestart()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_screen_scene_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable screen-scene MySQL database is required");
    MySqlProbeConfig config;
    config.host = QStringLiteral("127.0.0.1");
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database;
    config.username = QStringLiteral("root");
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options;
    options.connection = config; options.actor = QStringLiteral("screen-scene-test"); options.backupConfirmed = true;
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    QCOMPARE(applied.value().versionAfter, migrations.value().constLast().logicalVersion);
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "screen-project"; p.name = "屏幕回归";
    p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "draft-1";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = draft.revisionId;
    c.channelId = "input-1"; c.nodeId = "node-1"; c.protocolId = "iec104";
    QVERIFY(channels.value()->createInDraft(c, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
    point.pointId = "point-1"; point.name = "断路器状态";
    point.iec104Inputs = {{"binding-1", c.channelId, 100, 1, false}};
    const auto pointCreated = points.value()->createInDraft(point, 2); QVERIFY(pointCreated);
    auto connected = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(connected);
    auto repository = connected.takeValue();
    screens::ScreenSceneRecord record{p.projectId, draft.revisionId, "main", 1, encode(scene())};
    auto saved = repository->saveDraft(record, 0, 3);
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
    QCOMPARE(saved.value().screen.rowVersion, quint64(1)); QCOMPARE(saved.value().revisionRowVersion, quint64(4));
    QCOMPARE(saved.value().screen.sceneJson, record.sceneJson);
    const auto storedScene = QJsonDocument::fromJson(saved.value().screen.sceneJson).object();
    const auto expectedBinding = fixtureBinding(scene().value("elements").toArray().first().toObject());
    const auto storedSymbol = storedScene.value("elements").toArray().first().toObject();
    QCOMPARE(fixtureBinding(storedSymbol), expectedBinding);
    if (statusOnlyFixture()) {
        QVERIFY(!storedSymbol.contains("binding"));
        QCOMPARE(storedSymbol.value("kind").toString(), QStringLiteral("scWithdrawableBreaker"));
        QCOMPARE(expectedBinding.value("property").toString(), QStringLiteral("state"));
        QCOMPARE(expectedBinding.value("states").toArray().last().toObject().value("meaning").toString(), QStringLiteral("active"));
    }
    QCOMPARE(storedScene.value("elements").toArray().size(), 64);
    QCOMPARE(storedScene.value("elements").toArray().first().toObject().value("bindingSlot").toObject().value("key").toString(),
        QStringLiteral("breaker"));
    const auto storedComponents = storedScene.value("componentTemplates").toArray();
    QCOMPARE(storedComponents.size(), 1);
    QCOMPARE(storedComponents.first().toObject().value("resources").toArray().first().toObject().value("id").toString(),
        QStringLiteral("logo"));
    auto conflict = repository->saveDraft(record, 0, 4);
    QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    auto changed = scene(); changed["name"] = "已修改主接线图"; record.sceneJson = encode(changed);
    saved = repository->saveDraft(record, 1, 4); QVERIFY(saved);
    QCOMPARE(saved.value().screen.rowVersion, quint64(2)); QCOMPARE(saved.value().revisionRowVersion, quint64(5));
    conflict = repository->saveDraft(record, 1, 5);
    QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    conflict = repository->saveDraft(record, 2, 4);
    QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    auto bad = changed; auto badSymbol = bad["elements"].toArray().first().toObject();
    auto badBinding = fixtureBinding(badSymbol); badBinding["nodeId"] = "other-node";
    setFixtureBinding(badSymbol, badBinding); bad["elements"] = QJsonArray{badSymbol};
    auto invalid = record; invalid.sceneJson = encode(bad);
    auto rejected = repository->saveDraft(invalid, 2, 5);
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("SCREEN_POINT_REFERENCE_INVALID"));
    bad = changed; badSymbol = bad["elements"].toArray().first().toObject(); badSymbol["linkScreenId"] = "missing-screen";
    bad["elements"] = QJsonArray{badSymbol}; invalid.sceneJson = encode(bad);
    rejected = repository->saveDraft(invalid, 2, 5);
    QVERIFY(!rejected); QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("SCREEN_LINK_REFERENCE_INVALID"));
    const auto hidden = repository->find(u"another-project", draft.revisionId, u"main");
    QVERIFY(hidden); QVERIFY(!hidden.value());
    auto detached = pointCreated.value(); detached.iec104Inputs.clear();
    auto pointRejected = points.value()->updateInDraft(detached, 5, 1);
    QVERIFY(!pointRejected); QCOMPARE(pointRejected.error().diagnosticCode, QStringLiteral("DRAFT_POINT_REFERENCED"));
    const auto deletionRejected=points.value()->deleteInDraft(p.projectId,draft.revisionId,point.pointId,5,1);
    QVERIFY(!deletionRejected); QCOMPARE(deletionRejected.error().diagnosticCode,QStringLiteral("POINT_REFERENCED"));
    QVERIFY(points.value()->find(draft.revisionId,point.pointId).value());
    auto moved = c; moved.nodeId = "node-2";
    const auto channelRejected = channels.value()->updateInDraft(moved, 5, 1);
    QVERIFY(!channelRejected); QCOMPARE(channelRejected.error().diagnosticCode, QStringLiteral("DRAFT_CHANNEL_REFERENCED"));
    point = pointCreated.value(); point.name = "仍保持 A%_!\\B 绑定";
    QVERIFY(points.value()->updateInDraft(point, 5, 1));
    // Real adapter checks: parameters remain literal even for LIKE metacharacters,
    // backslashes and SQL-looking text. These queries do not change the draft.
    for (const QString text : {QStringLiteral("  a%_!\\b  "), QStringLiteral("仍保持"), QStringLiteral("POINT-1")}) {
        const auto searched = points.value()->search(draft.revisionId, {}, text, 1);
        QVERIFY2(searched, searched ? "" : qPrintable(searched.error().diagnosticCode));
        QCOMPARE(searched.value().size(), 1);
        QCOMPARE(searched.value().first().pointId, QStringLiteral("point-1"));
    }
    for (const QString text : {QStringLiteral("A_%"), QStringLiteral("' OR 1=1 --"), QStringLiteral("unmatched")}) {
        const auto searched = points.value()->search(draft.revisionId, {}, text, 1);
        QVERIFY(searched); QVERIFY(searched.value().isEmpty());
    }
    const auto afterPoint = points.value()->search(draft.revisionId, u"point-1", u"保持", 1);
    QVERIFY(afterPoint); QVERIFY(afterPoint.value().isEmpty());
    const auto anotherRevision = points.value()->search(u"another-revision", {}, u"保持", 1);
    QVERIFY(anotherRevision); QVERIFY(anotherRevision.value().isEmpty());
    const auto invalidSearch = points.value()->search(draft.revisionId, {}, QString(129, QLatin1Char('a')), 1);
    QVERIFY(!invalidSearch); QCOMPARE(invalidSearch.error().code, DbErrorCode::InvalidData);
    auto actualDraft = revisions.value()->findById(draft.revisionId);
    QVERIFY(actualDraft && actualDraft.value()); QCOMPARE(actualDraft.value()->rowVersion, quint64(6));
    const auto listed = repository->list(p.projectId, draft.revisionId);
    QVERIFY(listed); QCOMPARE(listed.value().size(), 1);
    QCOMPARE(listed.value().first().sceneJson, record.sceneJson);

    // Seed published status only for repository invariants; this is not an
    // end-to-end publication acceptance test or a device activation.
    const auto fixtureName = QStringLiteral("screen-scene-published-fixture");
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {}));
        QSqlQuery query(fixture);
        QVERIFY(query.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='draft-1'"));
        QVERIFY(query.exec("UPDATE projects SET active_revision_id='draft-1',project_status='active' WHERE project_id='screen-project'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    conflict = repository->saveDraft(record, 2, 6);
    QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    project::ProjectRevision next; next.projectId = p.projectId; next.revisionId = "draft-2"; next.basedOnRevisionId = draft.revisionId;
    const auto cloned = revisions.value()->createDraft(next, 2, 6); QVERIFY(cloned);
    const auto inherited = repository->find(p.projectId, next.revisionId, record.screenId);
    QVERIFY(inherited && inherited.value()); QCOMPARE(inherited.value()->rowVersion, quint64(1));
    QCOMPARE(inherited.value()->sceneJson, record.sceneJson);
    QCOMPARE(fixtureBinding(QJsonDocument::fromJson(inherited.value()->sceneJson).object()
        .value("elements").toArray().first().toObject()), expectedBinding);
    record.revisionId = next.revisionId; changed["name"] = "新草稿画面"; record.sceneJson = encode(changed);
    saved = repository->saveDraft(record, 1, 1); QVERIFY(saved);
    const auto published = repository->find(p.projectId, draft.revisionId, record.screenId);
    QVERIFY(published && published.value());
    QCOMPARE(QJsonDocument::fromJson(published.value()->sceneJson).object()["name"].toString(), QStringLiteral("已修改主接线图"));
    repository.reset(); connected = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(connected);
    repository = connected.takeValue();
    const auto restored = repository->find(p.projectId, next.revisionId, u"main");
    QVERIFY(restored && restored.value()); QCOMPARE(restored.value()->sceneJson, record.sceneJson);
    QCOMPARE(restored.value()->rowVersion, quint64(2));
    QCOMPARE(fixtureBinding(QJsonDocument::fromJson(restored.value()->sceneJson).object()
        .value("elements").toArray().first().toObject()), expectedBinding);
    quint64 revisionVersion = 2;
    for (int index = 1; index < 100; ++index) {
        const auto screenId = QStringLiteral("screen-%1").arg(index);
        auto blank = scene(screenId); blank["elements"] = QJsonArray{}; blank["resources"] = QJsonArray{};
        screens::ScreenSceneRecord added{p.projectId, next.revisionId, screenId, 1, encode(blank)};
        saved = repository->saveDraft(added, 0, revisionVersion); QVERIFY(saved);
        revisionVersion = saved.value().revisionRowVersion;
    }
    auto over = scene("over-limit"); over["elements"] = QJsonArray{};
    screens::ScreenSceneRecord overflow{p.projectId, next.revisionId, "over-limit", 1, encode(over)};
    rejected = repository->saveDraft(overflow, 0, revisionVersion);
    QVERIFY(!rejected); QCOMPARE(rejected.error().code, DbErrorCode::CapacityExceeded);
    const auto full = repository->list(p.projectId, next.revisionId); QVERIFY(full);
    QCOMPARE(full.value().size(), 100);
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {}));
        QSqlQuery query(fixture);
        QVERIFY(query.exec("UPDATE projects SET project_status='disabled' WHERE project_id='screen-project'"));
        conflict = repository->saveDraft(record, 2, revisionVersion);
        QVERIFY(!conflict); QCOMPARE(conflict.error().diagnosticCode, QStringLiteral("SCREEN_PROJECT_UNAVAILABLE"));
        QVERIFY(query.exec("UPDATE projects SET project_status='active' WHERE project_id='screen-project'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    project::ProjectRevision replacement; replacement.projectId = p.projectId;
    replacement.revisionId = "replacement"; replacement.basedOnRevisionId = draft.revisionId;
    QVERIFY(revisions.value()->createDraft(replacement, 3, 6));
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {}));
        QSqlQuery query(fixture);
        QVERIFY(query.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='replacement'"));
        QVERIFY(query.exec("UPDATE projects SET active_revision_id='replacement' WHERE project_id='screen-project'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    conflict = repository->saveDraft(record, 2, revisionVersion);
    QVERIFY(!conflict); QCOMPARE(conflict.error().diagnosticCode, QStringLiteral("SCREEN_REVISION_CONFLICT"));
}

void MySqlScreenSceneTest::deletePointKeepsBaselineAndChecksVersions()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_screen_scene_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1) QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);
    project::Project project;project.projectId="delete-project";project.name="删除测试";project.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(project));
    auto revisions=MySqlProjectRevisionRepository::connect(config,{});QVERIFY(revisions);
    project::ProjectRevision draft;draft.projectId=project.projectId;draft.revisionId="delete-draft";QVERIFY(revisions.value()->createDraft(draft,1,0));
    auto channels=MySqlChannelRepository::connect(config,{});QVERIFY(channels);
    project::Channel channel;channel.projectId=project.projectId;channel.revisionId=draft.revisionId;channel.channelId="input-delete";channel.nodeId="node-1";channel.protocolId="iec104";QVERIFY(channels.value()->createInDraft(channel,1));
    auto points=MySqlLogicalPointRepository::connect(config,{});QVERIFY(points);
    project::LogicalPoint point;point.projectId=project.projectId;point.revisionId=draft.revisionId;point.pointId="point-delete";point.name="待删除点";point.iec104Inputs={{"binding-delete",channel.channelId,200,1,false}};QVERIFY(points.value()->createInDraft(point,2));
    const QString connection="point-delete-fixture";
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",connection);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);QVERIFY(db.open("root",{}));QSqlQuery q(db);
        QVERIFY(q.exec("INSERT INTO project_point_assignment_sets(revision_id,row_version) VALUES('delete-draft',7)"));
        QVERIFY(q.exec("INSERT INTO project_point_assignments(revision_id,point_id,owner_type,owner_id,row_version) VALUES('delete-draft','point-delete','unassigned','',1)"));
        QVERIFY(q.exec("INSERT INTO project_engineering_point_baselines(revision_id,point_id,source_sha256,row_version,point_json,origin_json) VALUES('delete-draft','point-delete',REPEAT('a',64),1,JSON_OBJECT(),JSON_OBJECT())"));
        auto stale=points.value()->deleteInDraft(project.projectId,draft.revisionId,point.pointId,2,1);QVERIFY(!stale);QCOMPARE(stale.error().code,DbErrorCode::Conflict);
        stale=points.value()->deleteInDraft(project.projectId,draft.revisionId,point.pointId,3,2);QVERIFY(!stale);QCOMPARE(stale.error().code,DbErrorCode::Conflict);
        int checks=0;auto revoked=points.value()->deleteInDraft(project.projectId,draft.revisionId,point.pointId,3,1,[&]{return ++checks<3;});QVERIFY(!revoked);QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);QVERIFY(points.value()->find(draft.revisionId,point.pointId).value());QVERIFY(q.exec("SELECT row_version FROM project_point_assignment_sets WHERE revision_id='delete-draft'"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),7);q.finish();
        auto removed=points.value()->deleteInDraft(project.projectId,draft.revisionId,point.pointId,3,1);QVERIFY2(removed,removed?"":qPrintable(removed.error().diagnosticCode));QCOMPARE(removed.value(),quint64(4));
        auto absent=points.value()->find(draft.revisionId,point.pointId);QVERIFY(absent);QVERIFY(!absent.value());
        QVERIFY(q.exec("SELECT (SELECT COUNT(*) FROM project_point_assignments WHERE revision_id='delete-draft'), (SELECT row_version FROM project_point_assignment_sets WHERE revision_id='delete-draft'), (SELECT COUNT(*) FROM project_engineering_point_baselines WHERE revision_id='delete-draft')"));QVERIFY(q.next());QCOMPARE(q.value(0).toInt(),0);QCOMPARE(q.value(1).toInt(),8);QCOMPARE(q.value(2).toInt(),1);
        auto missing=points.value()->deleteInDraft(project.projectId,draft.revisionId,point.pointId,4,1);QVERIFY(!missing);QCOMPARE(missing.error().code,DbErrorCode::NotFound);
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
}
void MySqlScreenSceneTest::atomicBatchRollbackReplayAndRestart()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_screen_scene_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);
    project::Project p;p.projectId="batch-project";p.name="原子批次";p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
    auto revisions=MySqlProjectRevisionRepository::connect(config,{});QVERIFY(revisions);
    project::ProjectRevision revision;revision.projectId=p.projectId;revision.revisionId="batch-draft";QVERIFY(revisions.value()->createDraft(revision,1,0));
    auto connected=MySqlScreenSceneRepository::connect(config,{});QVERIFY(connected);auto repository=connected.takeValue();
    const auto entry=[&](const QString &id,const QString &target){auto value=scene(id);value["projectId"]=p.projectId;auto e=value["elements"].toArray().first().toObject();e.remove("binding");e.remove("statusBindings");e["linkScreenId"]=target;value["elements"]=QJsonArray{e};return screens::ScreenBatchEntry{{p.projectId,revision.revisionId,id,1,encode(value)},0};};
    screens::ScreenBatchRequest batch{p.projectId,revision.revisionId,"batch-operation","batch-actor",1,{entry("a","b"),entry("b","a")}};
    auto bad=batch;bad.screens[1]=entry("b","missing");
    auto failed=repository->saveBatch(bad,[]{return true;});QVERIFY(!failed);
    QVERIFY(!repository->find(p.projectId,revision.revisionId,u"a").value());QVERIFY(!repository->batchOperation(p.projectId,batch.operationId).value());
    int checks=0;failed=repository->saveBatch(batch,[&]{return ++checks<3;});QVERIFY(!failed);QVERIFY(!repository->find(p.projectId,revision.revisionId,u"a").value());
    const auto saved=repository->saveBatch(batch,[]{return true;});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));QCOMPARE(saved.value().result["screens"].toArray().size(),2);QCOMPARE(saved.value().result["revisionRowVersion"].toString(),QString("3"));
    // The caller deliberately discards the success response, then reconnects and queries the original ID.
    repository.reset();connected=MySqlScreenSceneRepository::connect(config,{});QVERIFY(connected);repository=connected.takeValue();
    const auto original=repository->batchOperation(p.projectId,batch.operationId);QVERIFY(original&&original.value());QCOMPARE(original.value()->result,saved.value().result);
    const auto replay=repository->saveBatch(batch,[]{return true;});QVERIFY(replay);QCOMPARE(replay.value().result,saved.value().result);
    bad=batch;bad.actorUserId="other-actor";QVERIFY(!repository->saveBatch(bad,[]{return true;}));
    bad=batch;bad.screens[1]=entry("b","b");QVERIFY(!repository->saveBatch(bad,[]{return true;}));
    // A new stale editor operation cannot append half a pack or change the receipt.
    bad=batch;bad.operationId="stale-operation";bad.screens={entry("c","a"),entry("d","c")};QVERIFY(!repository->saveBatch(bad,[]{return true;}));
    QVERIFY(!repository->find(p.projectId,revision.revisionId,u"c").value());
    QVERIFY(!repository->batchOperation(p.projectId,bad.operationId).value());
}
QTEST_GUILESS_MAIN(MySqlScreenSceneTest)
#include "test_mysql_screen_scene.moc"
