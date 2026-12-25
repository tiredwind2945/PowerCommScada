#include "powercommscada/persistence/mysql/MySqlScreenSceneRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"

#include "powercommscada/project/ScreenScenePackageCodec.h"

#include <QCryptographicHash>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTest>
#include <utility>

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
    } else {
        elements.append(QJsonObject{{"id", "bus"}, {"kind", "busbar"}, {"x", 40}, {"y", 46},
            {"width", 320}, {"height", 8}, {"rotation", 0}, {"layer", 65}, {"templateVersion", 1},
            {"stroke", "#475569"}, {"fill", "none"}, {"strokeWidth", 4}, {"text", ""}});
        elements.append(QJsonObject{{"id", "feed"}, {"kind", "wire"}, {"x", 120}, {"y", 50},
            {"width", 1}, {"height", 50}, {"rotation", 0}, {"layer", 66}, {"templateVersion", 1},
            {"stroke", "#475569"}, {"fill", "none"}, {"strokeWidth", 2}, {"text", ""},
            {"points", QJsonArray{QJsonObject{{"x", 0}, {"y", 0}}, QJsonObject{{"x", 0}, {"y", 50}}}},
            {"startAnchor", QJsonObject{{"elementId", "bus"}, {"busRatio", 0.25}}},
            {"endAnchor", QJsonObject{{"elementId", "symbol-1"}, {"terminal", 1}}}});
        // Leave the original feed and its z-order intact. A second tap splits at (240, 75).
        const QJsonObject joint{{"elementId", "joint"}, {"terminal", 1}};
        const QJsonObject origin{{"x", 0}, {"y", 0}};
        auto lead = elements.last().toObject();
        lead["id"] = "tap"; lead["layer"] = 67; lead["x"] = 240; lead["height"] = 25;
        lead["points"] = QJsonArray{origin, QJsonObject{{"x", 0}, {"y", 25}}};
        lead["startAnchor"] = QJsonObject{{"elementId", "bus"}, {"busRatio", 0.625}};
        lead["endAnchor"] = joint;
        elements.append(lead);
        for (int side = 0; side < 2; ++side) {
            const auto loadId = QStringLiteral("motor-%1").arg(side);
            auto leg = lead;
            leg["id"] = QStringLiteral("leg-%1").arg(side);
            leg["layer"] = 68 + side; leg["y"] = 75;
            if (side) {
                leg["width"] = 80;
                leg["points"] = QJsonArray{origin, QJsonObject{{"x", 80}, {"y", 0}}, QJsonObject{{"x", 80}, {"y", 25}}};
            }
            leg["startAnchor"] = joint;
            leg["endAnchor"] = QJsonObject{{"elementId", loadId}, {"terminal", 1}};
            elements.append(leg);
            elements.append(QJsonObject{{"id", loadId}, {"kind", "motor"}, {"x", 216 + side * 80}, {"y", 100},
                {"width", 48}, {"height", 48}, {"rotation", 0}, {"layer", 70 + side}, {"templateVersion", 1},
                {"stroke", "#475569"}, {"fill", "none"}, {"strokeWidth", 2}, {"text", ""}});
        }
        elements.append(QJsonObject{{"id", "joint"}, {"kind", "junction"}, {"x", 235}, {"y", 70},
            {"width", 10}, {"height", 10}, {"rotation", 0}, {"layer", 72}, {"templateVersion", 1},
            {"stroke", "#475569"}, {"fill", "#475569"}, {"strokeWidth", 2}, {"text", ""}});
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
    void equipmentModelChangesRequireExplicitReconciliation();
    void jointWiringSaveAndRollback_data();
    void jointWiringSaveAndRollback();
    void graphVersionHistoryAndRollback();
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
    {
        auto drawing = scene();
        auto supply = drawing["elements"].toArray().first().toObject();
        auto value = fixtureBinding(supply);
        value["property"] = "value";
        supply["kind"] = "generator";
        supply.remove("statusBindings");
        supply.remove("bindingSlot");
        supply["binding"] = value;
        supply["electrical"] = QJsonObject{{"role","source"},{"terminal",1},{"threshold",10},{"voltageV",10000}};
        drawing["elements"] = QJsonArray{supply};
        auto invalid = record;
        invalid.sceneJson = encode(drawing);
        const auto rejected = repository->saveDraft(invalid, 0, 3);
        QVERIFY(!rejected);
        QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("SCREEN_POINT_TYPE_INVALID"));
    }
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
    QCOMPARE(storedScene.value("elements").toArray().size(), statusOnlyFixture() ? 64 : 72);
    QCOMPARE(storedScene.value("elements").toArray().first().toObject().value("bindingSlot").toObject().value("key").toString(),
        QStringLiteral("breaker"));
    const auto storedComponents = storedScene.value("componentTemplates").toArray();
    QCOMPARE(storedComponents.size(), 1);
    QCOMPARE(storedComponents.first().toObject().value("resources").toArray().first().toObject().value("id").toString(),
        QStringLiteral("logo"));
    auto conflict = repository->saveDraft(record, 0, 4);
    QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    auto changed = scene();
    changed["name"] = "已修改主接线图";
    const QJsonArray layers{
        QJsonObject{{"id", "base"}, {"name", "默认层"}, {"locked", false}, {"hidden", false}},
        QJsonObject{{"id", "primary"}, {"name", "一次设备"}, {"locked", true}, {"hidden", true}}};
    auto elements = changed["elements"].toArray();
    auto primary = elements.first().toObject();
    primary["drawingLayerId"] = "primary";
    elements[0] = primary;
    changed["elements"] = elements;
    record.sceneJson = encode(changed);
    const auto missingLayer = repository->saveDraft(record, 1, 4);
    QVERIFY(!missingLayer);
    QCOMPARE(missingLayer.error().diagnosticCode, QStringLiteral("SCREEN_SAVE_INVALID"));
    changed["drawingLayers"] = layers;
    auto masterElement = primary;
    masterElement.remove("binding");
    masterElement.remove("statusBindings");
    masterElement.remove("drawingLayerId");
    masterElement["id"] = "breaker";
    const QJsonObject master{{"schemaVersion", 1}, {"id", "switch-v1"}, {"name", "开关"},
        {"master", QJsonObject{{"id", "switch"}, {"version", 1}}},
        {"width", 40}, {"height", 60}, {"elements", QJsonArray{masterElement}}, {"resources", QJsonArray{}}};
    changed["componentTemplates"] = QJsonArray{storedComponents.first(), master};
    primary["groupId"] = "feeder";
    primary["componentRef"] = QJsonObject{{"templateId", "switch-v1"}, {"memberId", "breaker"}};
    elements[0] = primary;
    changed["elements"] = elements;
    record.sceneJson = encode(changed);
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
    record.revisionId = next.revisionId;
    changed["name"] = "新草稿画面";
    auto draftLayers = layers;
    auto visibleLayer = draftLayers.last().toObject();
    visibleLayer["hidden"] = false;
    draftLayers[1] = visibleLayer;
    changed["drawingLayers"] = draftLayers;
    record.sceneJson = encode(changed);
    saved = repository->saveDraft(record, 1, 1); QVERIFY(saved);
    const auto published = repository->find(p.projectId, draft.revisionId, record.screenId);
    QVERIFY(published && published.value());
    QCOMPARE(QJsonDocument::fromJson(published.value()->sceneJson).object()["name"].toString(), QStringLiteral("已修改主接线图"));
    QCOMPARE(QJsonDocument::fromJson(published.value()->sceneJson).object()["drawingLayers"].toArray(), layers);
    repository.reset(); connected = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(connected);
    repository = connected.takeValue();
    const auto restored = repository->find(p.projectId, next.revisionId, u"main");
    QVERIFY(restored && restored.value()); QCOMPARE(restored.value()->sceneJson, record.sceneJson);
    const auto reopened = QJsonDocument::fromJson(restored.value()->sceneJson).object();
    QCOMPARE(reopened["componentTemplates"].toArray().last().toObject(), master);
    QCOMPARE(reopened["elements"].toArray().first().toObject()["componentRef"].toObject(),
             primary["componentRef"].toObject());
    QCOMPARE(reopened["drawingLayers"].toArray(), draftLayers);
    QCOMPARE(reopened["elements"].toArray().first().toObject()["drawingLayerId"].toString(), QStringLiteral("primary"));
    if (!statusOnlyFixture()) {
        QHash<QString, QJsonObject> byId;
        for (const auto &entry : reopened["elements"].toArray()) {
            const auto item = entry.toObject();
            byId.insert(item["id"].toString(), item);
        }
        const QJsonObject joint{{"elementId", "joint"}, {"terminal", 1}};
        QCOMPARE(byId.value("joint")["kind"].toString(), QStringLiteral("junction"));
        QCOMPARE(byId.value("tap")["endAnchor"].toObject(), joint);
        QCOMPARE(byId.value("leg-0")["startAnchor"].toObject(), joint);
        QCOMPARE(byId.value("leg-1")["startAnchor"].toObject(), joint);
        QCOMPARE(byId.value("feed")["layer"].toInt(), 66);
        QCOMPARE(byId.value("feed")["endAnchor"].toObject()["elementId"].toString(), QStringLiteral("symbol-1"));
    }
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

void MySqlScreenSceneTest::equipmentModelChangesRequireExplicitReconciliation()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_screen_scene_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database;
    config.username = "root";
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "model-project"; p.name = "模型成图";
    p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "model-draft";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = draft.revisionId;
    c.channelId = "input-1"; c.nodeId = "node-1"; c.protocolId = "iec104";
    QVERIFY(channels.value()->createInDraft(c, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
    point.pointId = "point-1"; point.name = "断路器状态";
    point.iec104Inputs = {{"binding-1", c.channelId, 100, 1, false}};
    const auto first = points.value()->createInDraft(point, 2);
    QVERIFY2(first, first ? "" : qPrintable(first.error().diagnosticCode));
    point.pointId = "point-2"; point.name = "复核位置";
    point.iec104Inputs = {{"binding-2", c.channelId, 102, 1, false}};
    const auto second = points.value()->createInDraft(point, 3);
    QVERIFY2(second, second ? "" : qPrintable(second.error().diagnosticCode));

    auto catalog = MySqlEquipmentRepository::connect(config, {}); QVERIFY(catalog);
    equipment::EquipmentDirectory directory; directory.projectId = p.projectId;
    directory.stations.append({"station-1","回归站",{},{}});
    equipment::Equipment device;
    device.equipmentId = "device-1"; device.stationId = "station-1";
    device.category = "breaker"; device.name = "101断路器";
    device.pointSlots.append({"position","位置",{equipment::PointSemantic::SinglePoint}});
    device.pointSlots.append({"review","复核",{equipment::PointSemantic::SinglePoint}});
    device.pointBindings.append({"position-ref", "position", "point-1"});
    device.pointBindings.append({"review-ref", "review", "point-2"});
    directory.equipment.append(device);
    equipment::EquipmentDirectoryRecord record;
    record.projectId = p.projectId;
    record.revisionId = draft.revisionId;
    record.auditContext.requestId = "model-save";
    record.auditContext.sessionId = "83111e8b-98f2-4a0f-a3b4-453cb72ab7b2";
    record.auditContext.sourceId = "http.test";
    record.auditContext.authzVersion = 7;
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    const auto created = catalog.value()->saveDraft(record, 0, 4, u"model-create", u"engineer", []{return true;});
    QVERIFY2(created, created ? "" : qPrintable(created.error().diagnosticCode));
    auto drawings = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(drawings);
    auto drawing = scene();
    drawing["projectId"] = p.projectId;
    auto item = drawing["elements"].toArray().first().toObject();
    item["kind"] = "value";
    item.remove("bindingSlot");
    item["equipmentId"] = device.equipmentId;
    item["modelRef"] = QJsonObject{{"schemaVersion",1},{"role","slotValue"},
                                   {"slotId","position"},{"baseline","0123456789abcdef"}};
    drawing["elements"] = QJsonArray{item};
    screens::ScreenSceneRecord initial{p.projectId, draft.revisionId, "main", 1, encode(drawing)};
    const auto saved = drawings.value()->saveDraft(initial, 0, 5);
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));

    // Change ownership within the same device. Membership alone cannot detect the stale slot.
    directory.equipment[0].pointBindings[0].pointId = "point-2";
    directory.equipment[0].pointBindings[1].pointId = "point-1";
    record.directoryJson = equipment::encodeEquipmentDirectory(directory);
    const auto changed = catalog.value()->saveDraft(record, 1, 6, u"model-swap", u"engineer", []{return true;});
    QVERIFY2(changed, changed ? "" : qPrintable(changed.error().diagnosticCode));
    const auto stale = drawings.value()->saveDraft(initial, 1, 7);
    QVERIFY(!stale);
    QCOMPARE(stale.error().diagnosticCode, QStringLiteral("SCREEN_EQUIPMENT_REFERENCE_INVALID"));
    const auto blocked = revisions.value()->saveDraftForwardRuntimeModel(
        draft.revisionId, 7, QByteArrayLiteral("{\"schemaVersion\":6}"));
    QVERIFY(!blocked);
    QCOMPARE(blocked.error().diagnosticCode, QStringLiteral("SCREEN_PUBLICATION_MODEL_MISMATCH"));
    const auto unchanged = drawings.value()->find(p.projectId, draft.revisionId, u"main");
    QVERIFY(unchanged && unchanged.value());
    QCOMPARE(unchanged.value()->sceneJson, initial.sceneJson);
    auto ref = fixtureBinding(item);
    ref["pointId"] = "point-2";
    setFixtureBinding(item, ref);
    drawing["elements"] = QJsonArray{item};
    initial.sceneJson = encode(drawing);
    const auto updated = drawings.value()->saveDraft(initial, 1, 7);
    QVERIFY2(updated, updated ? "" : qPrintable(updated.error().diagnosticCode));
    QCOMPARE(updated.value().screen.rowVersion, quint64(2));
    QCOMPARE(updated.value().revisionRowVersion, quint64(8));

    // A model-only edit must be visible during publication checks even when
    // both electrical nodes and the physical device still exist unchanged.
    auto &wiring = directory.primaryWiring.emplace();
    wiring.nodes = {{"a","station-1","甲母线","busbar",10000},{"b","station-1","乙母线","busbar",10000}};
    wiring.devices.append({"device-1","breaker",{{"p1",1,"进线","a"},{"p2",2,"出线",""}}});
    const auto model = [&](quint64 version, quint64 revision, QStringView op) {
        auto candidate = record;
        candidate.directoryJson = equipment::encodeEquipmentDirectory(directory);
        return catalog.value()->saveDraft(candidate, version, revision, op, u"engineer", []{return true;});
    };
    QVERIFY(model(2, 8, u"wire-model"));
    const auto omission = catalog.value()->saveDraft(record, 3, 9, u"wire-legacy", u"engineer", []{return true;});
    QVERIFY(!omission);
    QCOMPARE(omission.error().diagnosticCode, QStringLiteral("EQUIPMENT_WIRING_OMITTED"));
    auto primary = item;
    primary.remove("modelRef");
    primary["kind"] = "breaker";
    primary["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","device"}};
    auto bus = primary;
    for (const auto *key : {"equipmentId","binding","statusBindings"}) bus.remove(key);
    bus["id"] = "bus"; bus["kind"] = "busbar"; bus["y"] = 10; bus["height"] = 10;
    bus["electrical"] = QJsonObject{{"role","node"},{"terminal",0},{"voltageV",10000}};
    auto lead = bus;
    lead.remove("electrical");
    lead["id"] = "lead"; lead["kind"] = "wire"; lead["equipmentId"] = "device-1";
    lead["width"] = 1; lead["height"] = 85; lead["x"] = 120; lead["y"] = 100;
    lead["points"] = QJsonArray{QJsonObject{{"x",0},{"y",0}},QJsonObject{{"x",0},{"y",-85}}};
    lead["startAnchor"] = QJsonObject{{"elementId","symbol-1"},{"terminal",1}};
    lead["endAnchor"] = QJsonObject{{"elementId","bus"},{"busRatio",0.5}};
    const auto diagram = [&](const QString &node, bool busOnly = false) {
        bus["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","node"},{"nodeId",node}};
        lead["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","lead"},{"terminalId","p1"},{"nodeId",node}};
        drawing["elements"] = busOnly ? QJsonArray{bus} : QJsonArray{primary,bus,lead};
        auto result = initial;
        result.sceneJson = encode(drawing);
        return result;
    };
    const auto unknown = drawings.value()->saveDraft(diagram("missing", true), 2, 9);
    QVERIFY(!unknown);
    QCOMPARE(unknown.error().diagnosticCode, QStringLiteral("SCREEN_EQUIPMENT_REFERENCE_INVALID"));
    const auto wired = drawings.value()->saveDraft(diagram("a"), 2, 9);
    QVERIFY2(wired, wired ? "" : qPrintable(wired.error().diagnosticCode));
    wiring.devices[0].terminals[0].nodeId = "b";
    QVERIFY(model(3, 10, u"wire-move"));
    const auto old = drawings.value()->saveDraft(diagram("a"), 3, 11);
    QVERIFY(!old);
    QCOMPARE(old.error().diagnosticCode, QStringLiteral("SCREEN_EQUIPMENT_REFERENCE_INVALID"));
    const auto publish = revisions.value()->saveDraftForwardRuntimeModel(
        draft.revisionId, 11, QByteArrayLiteral("{\"schemaVersion\":6}"));
    QVERIFY(!publish);
    QCOMPARE(publish.error().diagnosticCode, QStringLiteral("SCREEN_PUBLICATION_MODEL_MISMATCH"));
    const auto repaired = drawings.value()->saveDraft(diagram("b"), 3, 11);
    QVERIFY2(repaired, repaired ? "" : qPrintable(repaired.error().diagnosticCode));
    QCOMPARE(repaired.value().revisionRowVersion, quint64(12));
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
    const auto entry = [&](const QString &id, const QString &target, int version = 1) {
        auto value = scene(id);
        value["projectId"] = p.projectId;
        auto symbol = value["elements"].toArray().first().toObject();
        symbol.remove("binding");
        symbol.remove("statusBindings");
        const auto templateId = QStringLiteral("breaker-v%1").arg(version);
        symbol["strokeWidth"] = version;
        value["componentTemplates"] = QJsonArray{QJsonObject{{"schemaVersion", 1}, {"id", templateId},
            {"master", QJsonObject{{"id", "breaker"}, {"version", version}}},
            {"name", "开关"}, {"width", 40}, {"height", 60}, {"elements", QJsonArray{symbol}},
            {"resources", QJsonArray{}}}};
        symbol["componentRef"] = QJsonObject{{"templateId", templateId}, {"memberId", symbol.value("id")}};
        symbol["groupId"] = "local-group";
        symbol["text"] = id;
        symbol["linkScreenId"] = target;
        value["elements"] = QJsonArray{symbol};
        return screens::ScreenBatchEntry{{p.projectId, revision.revisionId, id, quint64(version), encode(value)},
                                         quint64(version - 1)};
    };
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

    // A stale second screen must also roll back the first screen's upgrade.
    auto upgrade = batch;
    upgrade.operationId = "upgrade";
    upgrade.expectedRevisionRowVersion = 3;
    upgrade.screens = {entry("a", "b", 2), entry("b", "a", 2)};
    auto stale = upgrade;
    stale.operationId = "stale-upgrade";
    stale.screens[1].expectedRowVersion = 7;
    const auto conflict = repository->saveBatch(stale, [] { return true; });
    QVERIFY(!conflict);
    QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    QVERIFY(!repository->batchOperation(p.projectId, stale.operationId).value());
    for (const auto &original : batch.screens) {
        const auto before = repository->find(p.projectId, revision.revisionId, original.screen.screenId);
        QVERIFY(before && before.value());
        QCOMPARE(before.value()->rowVersion, quint64(1));
        QCOMPARE(before.value()->sceneJson, original.screen.sceneJson);
    }
    const auto applied = repository->saveBatch(upgrade, [] { return true; });
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    QCOMPARE(applied.value().result["revisionRowVersion"].toString(), QStringLiteral("5"));
    repository.reset();
    connected = MySqlScreenSceneRepository::connect(config, {});
    QVERIFY(connected);
    repository = connected.takeValue();
    for (const auto &updated : upgrade.screens) {
        const auto after = repository->find(p.projectId, revision.revisionId, updated.screen.screenId);
        QVERIFY(after && after.value());
        QCOMPARE(after.value()->rowVersion, quint64(2));
        QCOMPARE(after.value()->sceneJson, updated.screen.sceneJson);
    }
    const auto replayUpgrade = repository->saveBatch(upgrade, [] { return true; });
    QVERIFY(replayUpgrade);
    QCOMPARE(replayUpgrade.value().result, applied.value().result);

    const auto panelEntry = [&](const QString &id, const QString &child, int version, int histories) {
        auto value = scene(id);
        value["projectId"] = p.projectId;
        auto panel = value["elements"].toArray().first().toObject();
        for (const auto &key : {"binding", "statusBindings", "bindingSlot"}) panel.remove(key);
        panel["kind"] = "rectangle";
        QJsonArray elements;
        for (int i = 0; i < histories; ++i) {
            panel["id"] = QStringLiteral("history-%1").arg(i);
            panel["panel"] = QJsonObject{{"type", "history"}, {"minutes", 60}};
            elements.append(panel);
        }
        if (!child.isEmpty()) {
            panel["id"] = "embedded";
            panel["panel"] = QJsonObject{{"type", "embed"}};
            panel["linkScreenId"] = child;
            elements.append(panel);
        }
        value["elements"] = elements;
        return screens::ScreenBatchEntry{{p.projectId, revision.revisionId, id, quint64(version), encode(value)},
                                         quint64(version - 1)};
    };
    // A two-way navigation link is legal, a two-way embedding is not.
    auto embed = upgrade;
    embed.operationId = "embed-cycle";
    embed.expectedRevisionRowVersion = 5;
    embed.screens = {panelEntry("a", "b", 3, 1), panelEntry("b", "a", 3, 0)};
    const auto cycle = repository->saveBatch(embed, [] { return true; });
    QVERIFY(!cycle);
    QCOMPARE(cycle.error().diagnosticCode, QStringLiteral("SCREEN_EMBED_INVALID"));
    QVERIFY(!repository->batchOperation(p.projectId, embed.operationId).value());
    embed.operationId = "embed-valid";
    embed.screens[1] = panelEntry("b", {}, 3, 3);
    const auto embedded = repository->saveBatch(embed, [] { return true; });
    QVERIFY2(embedded, embedded ? "" : qPrintable(embedded.error().diagnosticCode));
    QCOMPARE(embedded.value().result["revisionRowVersion"].toString(), QStringLiteral("7"));
    // A child-only edit must respect every existing parent's budgets and dependencies.
    for (const auto &invalid : {panelEntry("b", {}, 4, 4), panelEntry("b", "a", 4, 1)}) {
        const auto rejected = repository->saveDraft(invalid.screen, 3, 7);
        QVERIFY(!rejected);
        QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("SCREEN_EMBED_INVALID"));
        const auto unchanged = repository->find(p.projectId, revision.revisionId, u"b");
        QVERIFY(unchanged && unchanged.value());
        QCOMPARE(unchanged.value()->sceneJson, embed.screens[1].screen.sceneJson);
    }
    // Reversing an edge introduces a temporary cycle. Only the final graph matters.
    embed.operationId = "embed-reverse";
    embed.expectedRevisionRowVersion = 7;
    embed.screens = {panelEntry("b", "a", 4, 1), panelEntry("a", {}, 4, 3)};
    const auto reversed = repository->saveBatch(embed, [] { return true; });
    QVERIFY2(reversed, reversed ? "" : qPrintable(reversed.error().diagnosticCode));
    QCOMPARE(reversed.value().result["revisionRowVersion"].toString(), QStringLiteral("9"));

    const auto portEntry = [&](QString id, QString peer, int version, int voltage = 10000) {
        auto entry = panelEntry(id, {}, version, 1);
        auto drawing = QJsonDocument::fromJson(entry.screen.sceneJson).object();
        auto port = drawing["elements"].toArray().first().toObject();
        port.remove("panel");
        port["kind"] = "terminal";
        port["id"] = id + "-tie";
        port["linkScreenId"] = peer;
        port["electrical"] = QJsonObject{{"role","port"}, {"terminal",1}, {"voltageV",voltage}, {"peerId",peer + "-tie"}};
        drawing["elements"] = QJsonArray{port};
        entry.screen.sceneJson = encode(drawing);
        return entry;
    };
    // A newly inserted one-sided port must not bypass graph validation.
    const auto orphan = repository->saveDraft(portEntry("new", "a", 1).screen, 0, 9);
    QVERIFY(!orphan);
    QCOMPARE(orphan.error().diagnosticCode, QStringLiteral("SCREEN_EMBED_INVALID"));
    QVERIFY(!repository->find(p.projectId,revision.revisionId,u"new").value());
    auto tie = embed;
    tie.operationId = "tie-mismatch";
    tie.expectedRevisionRowVersion = 9;
    tie.screens = {portEntry("a", "b", 5), portEntry("b", "a", 5, 35000)};
    const auto mismatch = repository->saveBatch(tie, [] { return true; });
    QVERIFY(!mismatch);
    QCOMPARE(mismatch.error().diagnosticCode, QStringLiteral("SCREEN_EMBED_INVALID"));
    QVERIFY(!repository->batchOperation(p.projectId,tie.operationId).value());
    tie.operationId = "tie-match";
    tie.screens[1] = portEntry("b", "a", 5);
    const auto linked = repository->saveBatch(tie, [] { return true; });
    QVERIFY2(linked, linked ? "" : qPrintable(linked.error().diagnosticCode));
    QCOMPARE(linked.value().result["revisionRowVersion"].toString(), QStringLiteral("11"));
    const auto replayTie = repository->saveBatch(tie, [] { return true; });
    QVERIFY(replayTie);
    QCOMPARE(replayTie.value().result, linked.value().result);
    const auto oneSide = repository->saveDraft(panelEntry("a", {}, 6, 1).screen, 5, 11);
    QVERIFY(!oneSide);
    QCOMPARE(oneSide.error().diagnosticCode, QStringLiteral("SCREEN_EMBED_INVALID"));
    repository.reset();
    connected = MySqlScreenSceneRepository::connect(config, {});
    QVERIFY(connected);
    repository = connected.takeValue();
    for (const auto &port : tie.screens) {
        const auto after = repository->find(p.projectId,revision.revisionId,port.screen.screenId);
        QVERIFY(after && after.value());
        QCOMPARE(after.value()->sceneJson,port.screen.sceneJson);
        QCOMPARE(after.value()->rowVersion,quint64(5));
    }
    tie.operationId = "tie-remove";
    tie.expectedRevisionRowVersion = 11;
    tie.screens = {panelEntry("a", {}, 6, 1), panelEntry("b", {}, 6, 1)};
    const auto removed = repository->saveBatch(tie, [] { return true; });
    QVERIFY(removed);
    QCOMPARE(removed.value().result["revisionRowVersion"].toString(), QStringLiteral("13"));
}
void MySqlScreenSceneTest::jointWiringSaveAndRollback_data()
{
    QTest::addColumn<QString>("schemeFile");
    QTest::addColumn<bool>("measured");
    QTest::addColumn<QString>("templateId");
    QTest::newRow("manual") << QString{} << false << QString{};
    QTest::newRow("split-create") << QString{} << false << QStringLiteral("ports");
    const auto split = qEnvironmentVariable("POWERCOMMSCADA_TEST_STATION_SPLIT");
    if (!split.isEmpty()) QTest::newRow("split-template") << split << false << QStringLiteral("split");
    const auto path = qEnvironmentVariable("POWERCOMMSCADA_TEST_STANDARD_SCHEMES");
    if (!path.isEmpty()) QTest::newRow("standard-12-13") << path << false << QString{};
    const auto measuredPath = qEnvironmentVariable("POWERCOMMSCADA_TEST_STANDARD_MEASUREMENTS");
    if (!measuredPath.isEmpty()) QTest::newRow("measurements-36-39") << measuredPath << true << QString{};
    for (const auto &id : QStringList{"double","innerBridge","outerBridge"}) {
        const auto key = "POWERCOMMSCADA_TEST_STANDARD_" + id.toUpper().toLatin1();
        const auto versionPath = qEnvironmentVariable(key.constData());
        if (!versionPath.isEmpty())
            QTest::newRow(qPrintable(id + "-v1-v2")) << versionPath << false << id;
    }
}
void MySqlScreenSceneTest::jointWiringSaveAndRollback()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_screen_scene_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database;
    config.username = "root";
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    QFETCH(QString, schemeFile);
    QFETCH(bool, measured);
    QFETCH(QString, templateId);
    const bool split = templateId == "split";
    const bool standard = !schemeFile.isEmpty() && !split;
    const bool versioned = !templateId.isEmpty();
    const auto prefix = versioned ? templateId + "-" : measured ? QStringLiteral("measured-")
                                                              : standard ? QStringLiteral("standard-") : QString{};
    project::Project p;
    p.projectId = prefix + "wiring-project";
    p.name = versioned ? templateId + " 版本升级" : measured ? "标准量测联合事务" : standard ? "标准成图联合事务" : "图模联合事务";
    p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = prefix + "wiring-draft";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto catalog = MySqlEquipmentRepository::connect(config, {}); QVERIFY(catalog);
    auto connected = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(connected);
    auto drawings = connected.takeValue();
    const auto allow = []{ return true; };
    QJsonObject schemes;
    equipment::EquipmentDirectory original, firstModel, secondModel;
    quint64 baseVersion = 1;
    if (split) {
        QFile file(schemeFile);
        QVERIFY(file.open(QIODevice::ReadOnly));
        schemes = QJsonDocument::fromJson(file.readAll()).object();
        QString diagnostic;
        QVERIFY2(equipment::decodeEquipmentDirectory(encode(schemes["original"].toObject()), &original, &diagnostic),
                 qPrintable(diagnostic));
        QVERIFY2(equipment::decodeEquipmentDirectory(encode(schemes["directory"].toObject()), &firstModel, &diagnostic),
                 qPrintable(diagnostic));
        QVERIFY(firstModel.primaryWiring && firstModel.primaryWiring->schemes);
        QCOMPARE(firstModel.projectId, p.projectId);
        QCOMPARE(original.projectId, p.projectId);
    } else if (standard) {
        QFile file(schemeFile);
        QVERIFY(file.open(QIODevice::ReadOnly));
        schemes = QJsonDocument::fromJson(file.readAll()).object();
        QString diagnostic;
        const int totalDevices = !versioned ? 29 : templateId == "double" ? 15 : 14;
        const auto readDirectory = [&](const char *name, equipment::EquipmentDirectory &model) {
            QVERIFY2(equipment::decodeEquipmentDirectory(encode(schemes[name].toObject()), &model, &diagnostic),
                     qPrintable(diagnostic));
            QVERIFY2(equipment::validateEquipmentDirectory(model, &diagnostic), qPrintable(diagnostic));
            QCOMPARE(model.projectId, p.projectId);
            QCOMPARE(model.equipment.size(), totalDevices);
            QCOMPARE(equipment::equipmentDirectoryToJson(model), schemes[name].toObject());
        };
        readDirectory("original", original);
        readDirectory("first", firstModel);
        readDirectory("second", secondModel);
        QVERIFY(!original.primaryWiring);
        QVERIFY(firstModel.primaryWiring && secondModel.primaryWiring);
        const auto &first = *firstModel.primaryWiring;
        const auto &second = *secondModel.primaryWiring;
        QCOMPARE(first.devices.size(), totalDevices - (versioned ? 1 : 2));
        QCOMPARE(first.nodes.size(), versioned ? 12 : 28);
        QCOMPARE(second.devices.size(), totalDevices);
        QCOMPARE(second.nodes.size(), versioned ? 13 : 30);
        if (versioned) {
            QVERIFY(first.schemes && first.schemes->size() == 1);
            QVERIFY(second.schemes && second.schemes->size() == 1);
            const auto &v1 = first.schemes->first();
            const auto &v2 = second.schemes->first();
            QCOMPARE(v1.templateId, templateId);
            QCOMPARE(v2.templateId, templateId);
            QCOMPARE(v1.instanceId, v2.instanceId);
            QCOMPARE(v1.version, 1);
            QCOMPARE(v2.version, 2);
            QCOMPARE(v1.bays.size(), v2.bays.size());
            for (int i = 0; i < v1.bays.size(); ++i) {
                QCOMPARE(v1.bays[i].bayId, v2.bays[i].bayId);
                QCOMPARE(v2.bays[i].version, v1.bays[i].kind == "feeder" ? 2 : 1);
            }
        }
        if (measured) {
            QVERIFY(!first.schemes);
            QVERIFY(second.schemes && second.schemes->size() == 1);
            qsizetype slotCount = 0;
            for (const auto &bay : second.schemes->first().bays)
                for (const auto &device : bay.devices)
                    if (device.slotRoles) slotCount += device.slotRoles->size();
            QCOMPARE(slotCount, 39);
        }
    } else {
        original.projectId = p.projectId;
        original.stations.append({"east","东站",{},{}});
    }
    if (measured || (split && !schemes["points"].toArray().isEmpty())) {
        // Persist the same source and point directory used for Web matching.
        // The simulated channel is disabled and only exists in this draft.
        auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
        project::Channel channel;
        channel.projectId = p.projectId; channel.revisionId = draft.revisionId;
        channel.channelId = "standard-input"; channel.nodeId = "standard-node";
        channel.protocolId = "iec104"; channel.enabled = false;
        QVERIFY(channels.value()->createInDraft(channel, baseVersion));
        ++baseVersion;
        QVector<project::LogicalPoint> inputs;
        const auto rows = schemes["points"].toArray();
        if (measured) QCOMPARE(rows.size(), 39);
        for (const auto &value : rows) {
            const auto row = value.toObject();
            QCOMPARE(row["nodes"].toArray(), QJsonArray{channel.nodeId});
            project::LogicalPoint point;
            point.projectId = p.projectId; point.revisionId = draft.revisionId;
            point.pointId = row["pointId"].toString();
            point.name = row["name"].toString();
            point.unit = row["unit"].toString();
            QVERIFY(project::parseLogicalPointType(row["type"].toString(), &point.type));
            const quint8 typeId = point.type == project::LogicalPointType::Analog ? 13 : 1;
            point.iec104Inputs = {{"input-" + point.pointId, channel.channelId,
                                  quint32(1000 + inputs.size()), typeId, false}};
            inputs.append(point);
        }
        auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
        const auto saved = points.value()->createBatchInDraft(inputs, baseVersion);
        QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
        baseVersion = saved.value();
        QCOMPARE(baseVersion, quint64(3));
    }
    equipment::EquipmentDirectoryRecord record;
    record.projectId = p.projectId;
    record.revisionId = draft.revisionId;
    record.directoryJson = equipment::encodeEquipmentDirectory(original);
    record.auditContext.requestId = "joint-request";
    record.auditContext.sessionId = "83111e8b-98f2-4a0f-a3b4-453cb72ab7b2";
    record.auditContext.sourceId = "http.test";
    record.auditContext.authzVersion = 7;
    const auto initial = catalog.value()->saveDraft(record, 0, baseVersion, u"joint-directory", u"engineer", allow);
    QVERIFY2(initial, initial ? "" : qPrintable(initial.error().diagnosticCode));

    const auto directoryJson = [](const equipment::EquipmentDirectory &d) {
        return QJsonDocument::fromJson(equipment::encodeEquipmentDirectory(d)).object();
    };
    const auto verify = [&](const screens::ScreenBatchRequest &content, const QByteArray &directory,
                            quint64 row, quint64 revision) {
        const auto stored = catalog.value()->find(p.projectId,draft.revisionId);
        QVERIFY(stored && stored.value());
        QCOMPARE(stored.value()->rowVersion, row);
        QCOMPARE(stored.value()->directoryJson, directory);
        const auto current = revisions.value()->findById(draft.revisionId);
        QVERIFY(current && current.value());
        QCOMPARE(current.value()->rowVersion, revision);
        for (const auto &item : content.screens) {
            const auto prior = drawings->find(p.projectId,draft.revisionId,item.screen.screenId);
            QVERIFY(prior && prior.value());
            QCOMPARE(prior.value()->rowVersion,row);
            QCOMPARE(prior.value()->sceneJson,item.screen.sceneJson);
        }
    };

    if (standard) {
        const auto entry = [&](const char *name, quint64 expected) {
            return screens::ScreenBatchEntry{{p.projectId,draft.revisionId,"main",expected + 1,
                                               encode(schemes[name].toObject())},expected};
        };
        screens::ScreenBatchRequest seed{p.projectId,draft.revisionId,"std-seed","engineer",baseVersion+1,{entry("base",0)}};
        const auto seeded = drawings->saveBatch(seed, allow);
        QVERIFY2(seeded, seeded ? "" : qPrintable(seeded.error().diagnosticCode));
        verify(seed,record.directoryJson,1,baseVersion+2);

        screens::ScreenBatchRequest build{p.projectId,draft.revisionId,"std-build","engineer",baseVersion+2,{entry("generated",1)},
            QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","1"},{"directory",directoryJson(firstModel)}},
            record.auditContext};
        const auto built = drawings->saveBatch(build, allow);
        QVERIFY2(built, built ? "" : qPrintable(built.error().diagnosticCode));
        const auto before = equipment::encodeEquipmentDirectory(firstModel);
        verify(build,before,2,baseVersion+4);

        screens::ScreenBatchRequest expand{p.projectId,draft.revisionId,"std-expand","engineer",baseVersion+4,{entry("expanded",2)},
            QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","2"},{"directory",directoryJson(secondModel)}},
            record.auditContext};
        auto stale = expand;
        stale.operationId = "std-stale";
        stale.screens.first().expectedRowVersion = 1;
        QVERIFY(!drawings->saveBatch(stale, allow));
        verify(build,before,2,baseVersion+4);
        if (versioned) {
            auto omitted = secondModel;
            omitted.primaryWiring->schemes.reset();
            auto invalid = expand;
            invalid.operationId = "std-omitted";
            invalid.wiringUpdate["directory"] = directoryJson(omitted);
            const auto rejected = drawings->saveBatch(invalid, allow);
            QVERIFY(!rejected);
            QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("EQUIPMENT_SCHEMES_OMITTED"));
            verify(build,before,2,baseVersion+4);
        }
        if (measured) for (const bool wrongSlot : {false, true}) {
            // A mismatched source or another point on the same breaker must
            // roll back the entire thirteenth feeder and its directory edit.
            auto invalid = expand;
            invalid.operationId = wrongSlot ? "std-slot-mismatch" : "std-source-mismatch";
            auto drawing = schemes["expanded"].toObject();
            auto elements = drawing["elements"].toArray();
            int changed = 0;
            for (qsizetype i = 0; i < elements.size(); ++i) {
                auto item = elements[i].toObject();
                auto binding = item["binding"].toObject();
                if (binding["pointId"].toString() != "QF113-current") continue;
                if (wrongSlot) binding["pointId"] = "QF113-power";
                else binding["nodeId"] = "unknown-source";
                item["binding"] = binding;
                elements.replace(i, item);
                ++changed;
            }
            QCOMPARE(changed, 1);
            drawing["elements"] = elements;
            invalid.screens.first().screen.sceneJson = encode(drawing);
            const auto rejected = drawings->saveBatch(invalid, allow);
            QVERIFY(!rejected);
            QCOMPARE(rejected.error().diagnosticCode, wrongSlot
                     ? QStringLiteral("SCREEN_EQUIPMENT_REFERENCE_INVALID")
                     : QStringLiteral("SCREEN_POINT_REFERENCE_INVALID"));
            const auto operation = drawings->batchOperation(p.projectId, invalid.operationId);
            QVERIFY(operation && !operation.value());
            verify(build,before,2,baseVersion+4);
        }
        const auto added = drawings->saveBatch(expand, allow);
        QVERIFY2(added, added ? "" : qPrintable(added.error().diagnosticCode));
        const auto after = equipment::encodeEquipmentDirectory(secondModel);
        verify(expand,after,3,baseVersion+6);
        const auto checked = revisions.value()->checkGraphPublication(p.projectId, draft.revisionId, baseVersion+6);
        QVERIFY2(checked, checked ? "" : qPrintable(checked.error().diagnosticCode));
        const auto result = added.value().result;
        QCOMPARE(result["wiringBefore"].toObject()["directory"].toObject(), directoryJson(firstModel));
        const auto encoded = project::ScreenOperationPackageCodec::encode(added.value());
        QVERIFY(!encoded.isEmpty());
        std::optional<screens::ScreenBatchOperation> decoded;
        using Mode = project::ProjectPackageImportMode;
        QVERIFY(project::ScreenOperationPackageCodec::decode(encoded, Mode::BackupRestore, &decoded));
        QVERIFY(decoded);
        QCOMPARE(decoded->result, result);
        QVERIFY(project::ScreenOperationPackageCodec::decode(encoded, Mode::Clone, &decoded));
        QVERIFY(!decoded);

        drawings.reset();
        connected = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(connected);
        drawings = connected.takeValue();
        const auto receipt = drawings->batchOperation(p.projectId,expand.operationId);
        QVERIFY(receipt && receipt.value());
        QCOMPARE(receipt.value()->result, result);
        const auto replay = drawings->saveBatch(expand, allow);
        QVERIFY(replay);
        QCOMPARE(replay.value().result, result);
        verify(expand,after,3,baseVersion+6);

        screens::ScreenBatchRequest rollback{p.projectId,draft.revisionId,"std-restore","engineer",baseVersion+6,{},
            QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","3"},{"rollbackOf",expand.operationId}},
            record.auditContext};
        const auto restored = drawings->saveBatch(rollback, allow);
        QVERIFY2(restored, restored ? "" : qPrintable(restored.error().diagnosticCode));
        QCOMPARE(restored.value().result["rollbackOf"].toString(), expand.operationId);
        verify(build,before,4,baseVersion+8);
        QVERIFY(revisions.value()->checkGraphPublication(p.projectId, draft.revisionId, baseVersion+8));
        const auto repeated = drawings->saveBatch(rollback, allow);
        QVERIFY(repeated);
        QCOMPARE(repeated.value().result, restored.value().result);
        verify(build,before,4,baseVersion+8);
        // The runner must also detect an older binary that ignores this optional row.
        QFile completed(schemeFile + ".ok");
        QVERIFY(completed.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        return;
    }

    auto proposed = original;
    equipment::Equipment pending;
    pending.equipmentId = "Q101"; pending.stationId = "east";
    pending.category = "breaker"; pending.name = "东站开关";
    proposed.equipment.append(pending);
    auto &wiring = proposed.primaryWiring.emplace();
    wiring.nodes = {{"A","east","Ⅰ段","busbar",10000},{"B","east","Ⅱ段","busbar",10000}};
    wiring.devices.append({"Q101","breaker",{{"in",1,"进线","A"},{"out",2,"出线",""}}});
    const auto entry = [&](QString id, int expected, const QString &node, int voltage = 10000) {
        auto drawing = scene(id);
        drawing["projectId"] = p.projectId;
        auto symbol = drawing["elements"].toArray().first().toObject();
        for (const auto *key : {"binding","statusBindings","bindingSlot"}) symbol.remove(key);
        symbol["kind"] = "breaker";
        auto port = symbol;
        port["id"] = "tie"; port["kind"] = "terminal"; port["x"] = 280;
        port["electrical"] = QJsonObject{{"role","port"},{"terminal",1},{"voltageV",voltage},{"peerId","tie"}};
        port["linkScreenId"] = id=="west" ? "east" : "west";
        auto bus = symbol;
        bus["id"] = "bus"; bus["kind"] = "busbar"; bus["y"] = 10; bus["height"] = 10;
        bus["electrical"] = QJsonObject{{"role","node"},{"terminal",0},{"voltageV",10000}};
        auto lead = symbol;
        lead["id"] = "lead"; lead["kind"] = "wire";
        lead["width"] = 1; lead["height"] = 85; lead["x"] = 120; lead["y"] = 100;
        lead["points"] = QJsonArray{QJsonObject{{"x",0},{"y",0}},QJsonObject{{"x",0},{"y",-85}}};
        lead["startAnchor"] = QJsonObject{{"elementId","symbol-1"},{"terminal",1}};
        lead["endAnchor"] = QJsonObject{{"elementId","bus"},{"busRatio",0.5}};
        if (!node.isEmpty()) {
            symbol["equipmentId"] = lead["equipmentId"] = "Q101";
            symbol["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","device"}};
            bus["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","node"},{"nodeId",node}};
            lead["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","lead"},{"terminalId","in"},{"nodeId",node}};
        }
        drawing["elements"] = QJsonArray{symbol,bus,lead,port};
        return screens::ScreenBatchEntry{{p.projectId,draft.revisionId,id,quint64(expected + 1),encode(drawing)},quint64(expected)};
    };
    screens::ScreenBatchRequest seed{p.projectId,draft.revisionId,"seed","engineer",2,
        {entry("east",0,{}),entry("west",0,{})}};
    if (templateId == "ports" || split) {
        // An unrelated pre-existing sheet must survive the entire round trip.
        auto old = scene("unrelated");
        old["elements"] = QJsonArray{};
        old["projectId"] = p.projectId;
        const screens::ScreenSceneRecord existing{p.projectId,draft.revisionId,"unrelated",1,encode(old)};
        QVERIFY(drawings->saveDraft(existing,0,baseVersion+1,allow));
        auto create = seed;
        create.expectedRevisionRowVersion = baseVersion+2;
        create.operationId = "split-create";
        create.auditContext = record.auditContext;
        create.wiringUpdate = QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","1"},
            {"directory",directoryJson(split ? firstModel : proposed)},{"createScreens",true}};
        if (split) {
            create.screens.clear();
            for (const auto &item : schemes["screens"].toArray()) {
                const auto drawing = item.toObject();
                create.screens.append({{p.projectId,draft.revisionId,drawing["screenId"].toString(),1,encode(drawing)},0});
            }
            QVERIFY(create.screens.size() > 1);
        } else {
            create.screens = {entry("east",0,"A"),entry("west",0,"A")};
            auto broken = create;
            broken.screens[1] = entry("west",0,"A",35000);
            const auto stale = drawings->saveBatch(broken,allow);
            QVERIFY(!stale);
            QCOMPARE(stale.error().diagnosticCode,QStringLiteral("SCREEN_EMBED_INVALID"));
        }
        auto bad = create;
        bad.screens[0].expectedRowVersion = 1;
        QVERIFY(!drawings->saveBatch(bad,allow));
        bad = create; bad.wiringUpdate.remove("createScreens");
        QVERIFY(!drawings->saveBatch(bad,allow));
        bad = create; bad.wiringUpdate["createScreens"] = false;
        QVERIFY(!drawings->saveBatch(bad,allow));
        bad = create; bad.screens[0] = {existing,0};
        const auto collision = drawings->saveBatch(bad,allow);
        QVERIFY(!collision);
        QCOMPARE(collision.error().diagnosticCode,QStringLiteral("SCREEN_ROW_VERSION_CONFLICT"));
        QCOMPARE(drawings->list(p.projectId,draft.revisionId).value().size(),1);
        QCOMPARE(catalog.value()->find(p.projectId,draft.revisionId).value()->rowVersion,quint64(1));
        QVERIFY(!drawings->batchOperation(p.projectId,create.operationId).value());
        const auto n = create.screens.size();
        const auto afterCreate = create.expectedRevisionRowVersion + 1 + quint64(n);
        const auto afterUndo = afterCreate + 1 + quint64(n);
        const auto written = drawings->saveBatch(create,allow);
        QVERIFY2(written,written ? "" : qPrintable(written.error().diagnosticCode));
        const auto result = written.value().result;
        QVERIFY(result["createdScreens"].toBool());
        QCOMPARE(result["revisionRowVersion"].toString(),QString::number(afterCreate));
        QCOMPARE(result["directoryRowVersion"].toString(),QStringLiteral("2"));
        QCOMPARE(result["screens"].toArray().size(),n);
        const auto before = result["wiringBefore"].toObject();
        QCOMPARE(before["screens"].toArray().size(),n);
        QCOMPARE(before["directory"].toObject(),directoryJson(original));
        for (const auto &item : before["screens"].toArray()) QVERIFY(item.isNull());
        QVERIFY(!project::ScreenOperationPackageCodec::encode(written.value()).isEmpty());
        drawings.reset();
        connected = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(connected);
        drawings = connected.takeValue();
        QCOMPARE(drawings->saveBatch(create,allow).value().result,result);
        for (const auto &e : std::as_const(create.screens)) {
            const auto saved = drawings->find(p.projectId,draft.revisionId,e.screen.screenId);
            QVERIFY(saved && saved.value());
            QCOMPARE(saved.value()->rowVersion,quint64(1));
            QCOMPARE(saved.value()->sceneJson,e.screen.sceneJson);
        }
        const auto savedDirectory = catalog.value()->find(p.projectId,draft.revisionId);
        QVERIFY(savedDirectory && savedDirectory.value());
        QCOMPARE(savedDirectory.value()->directoryJson,equipment::encodeEquipmentDirectory(split ? firstModel : proposed));
        const auto all = drawings->list(p.projectId,draft.revisionId);
        QVERIFY(all);
        QCOMPARE(all.value().size(),n+1);
        if (split) {
            const auto checked = revisions.value()->checkGraphPublication(p.projectId, draft.revisionId, afterCreate);
            QVERIFY2(checked, checked ? "" : qPrintable(checked.error().diagnosticCode));
        }
        screens::ScreenBatchRequest undo{p.projectId,draft.revisionId,"split-undo","engineer",afterCreate,{},
            QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","2"},{"rollbackOf",create.operationId}},
            record.auditContext};
        bad = undo; bad.actorUserId = "other";
        QVERIFY(!drawings->saveBatch(bad,allow));
        bad = undo; bad.screens = {{existing,1}};
        QVERIFY(!drawings->saveBatch(bad,allow));
        bad = undo; bad.wiringUpdate["createScreens"] = true;
        QVERIFY(!drawings->saveBatch(bad,allow));
        bad = undo; ++bad.expectedRevisionRowVersion;
        QVERIFY(!drawings->saveBatch(bad,allow));
        int checks = 0;
        const auto revoked = drawings->saveBatch(undo,[&]{return ++checks < 5;});
        QVERIFY(!revoked);
        QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);
        QCOMPARE(drawings->list(p.projectId,draft.revisionId).value().size(),n+1);
        QVERIFY(!drawings->batchOperation(p.projectId,undo.operationId).value());
        QVERIFY(!catalog.value()->findOperation(p.projectId,undo.operationId).value());
        const auto restored = drawings->saveBatch(undo,allow);
        QVERIFY2(restored,restored ? "" : qPrintable(restored.error().diagnosticCode));
        const auto receipt = restored.value().result;
        QCOMPARE(receipt["rollbackOf"].toString(),create.operationId);
        QVERIFY(receipt["createdScreens"].toBool());
        QCOMPARE(receipt["revisionRowVersion"].toString(),QString::number(afterUndo));
        QCOMPARE(receipt["directoryRowVersion"].toString(),QStringLiteral("3"));
        QCOMPARE(receipt["screens"].toArray().size(),n);
        for (qsizetype i = 0; i < n; ++i) {
            const auto row = receipt["screens"].toArray().at(i).toObject();
            QCOMPARE(row["screenId"].toString(),create.screens[i].screen.screenId);
            QCOMPARE(row["rowVersion"].toString(),QStringLiteral("0"));
        }
        QVERIFY(!project::ScreenOperationPackageCodec::encode(restored.value()).isEmpty());
        QCOMPARE(drawings->saveBatch(undo,allow).value().result,receipt);
        const auto retained = drawings->list(p.projectId,draft.revisionId);
        QVERIFY(retained);
        QCOMPARE(retained.value().size(),1);
        QCOMPARE(retained.value().first().sceneJson,existing.sceneJson);
        QCOMPARE(retained.value().first().rowVersion,quint64(1));
        QCOMPARE(catalog.value()->find(p.projectId,draft.revisionId).value()->directoryJson,record.directoryJson);
        QCOMPARE(catalog.value()->findOperation(p.projectId,undo.operationId).value()->revisionRowVersion,afterUndo);
        if (split) {
            QFile completed(schemeFile + ".ok");
            QVERIFY(completed.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        }
        return;
    }
    const auto seeded = drawings->saveBatch(seed, allow);
    QVERIFY2(seeded, seeded ? "" : qPrintable(seeded.error().diagnosticCode));
    screens::ScreenBatchRequest joint{p.projectId,draft.revisionId,"joint","engineer",4,
        {entry("east",1,"A"),entry("west",1,"A")},
        QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","1"},{"directory",directoryJson(proposed)}},
        record.auditContext};
    auto bad = joint;
    bad.wiringUpdate["expectedDirectoryRowVersion"] = "2";
    QVERIFY(!drawings->saveBatch(bad, allow));
    bad = joint; bad.screens[1].expectedRowVersion = 4;
    QVERIFY(!drawings->saveBatch(bad, allow));
    bad = joint; bad.screens[1] = entry("west",1,"B");
    const auto wrongPin = drawings->saveBatch(bad, allow);
    QVERIFY(!wrongPin);
    QCOMPARE(wrongPin.error().diagnosticCode,QStringLiteral("SCREEN_EQUIPMENT_REFERENCE_INVALID"));
    bad = joint; bad.screens[1] = entry("west",1,"A",35000);
    const auto brokenPair = drawings->saveBatch(bad, allow);
    QVERIFY(!brokenPair);
    QCOMPARE(brokenPair.error().diagnosticCode,QStringLiteral("SCREEN_EMBED_INVALID"));
    auto other = proposed;
    other.stations[0].name = "越权修改";
    bad = joint; bad.wiringUpdate["directory"] = directoryJson(other);
    const auto denied = drawings->saveBatch(bad, allow);
    QVERIFY(!denied);
    QCOMPARE(denied.error().diagnosticCode,QStringLiteral("SCREEN_WIRING_SCOPE_INVALID"));
    other = proposed; other.equipment[0].configurationStatus = equipment::ConfigurationStatus::Ready;
    bad.wiringUpdate["directory"] = directoryJson(other);
    QVERIFY(!drawings->saveBatch(bad, allow));
    int checks = 0;
    const auto revoked = drawings->saveBatch(joint, [&]{ return ++checks < 6; });
    QVERIFY(!revoked);
    QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);
    verify(seed,record.directoryJson,1,4);
    QVERIFY(!drawings->batchOperation(p.projectId,joint.operationId).value());
    QVERIFY(!catalog.value()->findOperation(p.projectId,joint.operationId).value());

    const auto applied = drawings->saveBatch(joint, allow);
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    const auto result = applied.value().result;
    QCOMPARE(result["directoryRowVersion"].toString(),QStringLiteral("2"));
    QCOMPARE(result["revisionRowVersion"].toString(),QStringLiteral("7"));
    const auto before = result["wiringBefore"].toObject();
    QCOMPARE(before["directory"].toObject(),directoryJson(original));
    QCOMPARE(before["screens"].toArray().size(),2);
    QVERIFY(!project::ScreenOperationPackageCodec::encode(applied.value()).isEmpty());
    const auto receipt = catalog.value()->findOperation(p.projectId,joint.operationId);
    QVERIFY(receipt && receipt.value());
    QCOMPARE(receipt.value()->revisionRowVersion,quint64(7));
    QCOMPARE(receipt.value()->directoryRowVersion,quint64(2));
    QCOMPARE(receipt.value()->requestSha256.toHex(),applied.value().requestSha256.toLatin1());
    const auto proposedBytes = equipment::encodeEquipmentDirectory(proposed);
    verify(joint,proposedBytes,2,7);
    drawings.reset();
    connected = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(connected);
    drawings = connected.takeValue();
    QCOMPARE(drawings->batchOperation(p.projectId,joint.operationId).value()->result,result);
    QCOMPARE(drawings->saveBatch(joint,allow).value().result,result);
    QVERIFY(!drawings->saveBatch(joint,[]{ return false; }));
    bad = joint;
    other = proposed;
    other.primaryWiring->nodes[0].name = "改名";
    bad.wiringUpdate["directory"] = directoryJson(other);
    const auto collision = drawings->saveBatch(bad,allow);
    QVERIFY(!collision);
    QCOMPARE(collision.error().diagnosticCode,QStringLiteral("SCREEN_BATCH_OPERATION_CONFLICT"));

    // Both screens reference the same pin. Omitting the second leaves an
    // electrically stale drawing, even though the saved first one is valid.
    other = proposed;
    other.primaryWiring->devices[0].terminals[0].nodeId = "B";
    auto partial = joint;
    partial.operationId = "partial";
    partial.expectedRevisionRowVersion = 7;
    partial.screens = {entry("east",2,"B")};
    partial.wiringUpdate["expectedDirectoryRowVersion"] = "2";
    partial.wiringUpdate["directory"] = directoryJson(other);
    const auto omitted = drawings->saveBatch(partial,allow);
    QVERIFY(!omitted);
    QCOMPARE(omitted.error().diagnosticCode,QStringLiteral("SCREEN_WIRING_REFERENCE_INVALID"));
    QVERIFY(!drawings->batchOperation(p.projectId,partial.operationId).value());
    QVERIFY(!catalog.value()->findOperation(p.projectId,partial.operationId).value());
    verify(joint,proposedBytes,2,7);

    screens::ScreenBatchRequest rollback{p.projectId,draft.revisionId,"restore","engineer",7,{},
        QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","2"},{"rollbackOf","joint"}},
        record.auditContext};
    bad = rollback; bad.actorUserId = "other";
    const auto foreign = drawings->saveBatch(bad,allow);
    QVERIFY(!foreign);
    QCOMPARE(foreign.error().code,DbErrorCode::PermissionDenied);
    bad = rollback; bad.expectedRevisionRowVersion = 8;
    QVERIFY(!drawings->saveBatch(bad,allow));
    bad = rollback; bad.wiringUpdate["expectedDirectoryRowVersion"] = "3";
    QVERIFY(!drawings->saveBatch(bad,allow));
    bad = rollback; bad.screens = seed.screens;
    QVERIFY(!drawings->saveBatch(bad,allow));

    const QString fixture = QStringLiteral("joint-wiring-verification");
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"),fixture);
        db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(database);
        QVERIFY(db.open(config.username,{}));
        QSqlQuery q(db);
        QVERIFY(q.exec("SELECT request_id,session_id,source_id,authz_version FROM iam_administration_audit "
                       "WHERE action='equipment.directory.save' AND project_id='wiring-project' AND task_id='joint'"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(),record.auditContext.requestId);
        QCOMPARE(q.value(1).toString(),record.auditContext.sessionId);
        QCOMPARE(q.value(2).toString(),record.auditContext.sourceId);
        QCOMPARE(q.value(3).toULongLong(),record.auditContext.authzVersion);
        QVERIFY(!q.next()); q.finish();
        QVERIFY(q.exec("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) "
                       "VALUES('joint-role','图模范围',0,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,"
                       "project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES("
                       "'joint-binding','human_user','former','joint-role','wiring-project','equipment','Q101',"
                       "0,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        const auto scoped = drawings->saveBatch(rollback,allow);
        QVERIFY(!scoped);
        QCOMPARE(scoped.error().diagnosticCode,QStringLiteral("EQUIPMENT_SCOPE_REFERENCED"));
        QVERIFY(q.exec("DELETE FROM iam_subject_role_scope_bindings WHERE binding_id='joint-binding'"));
        QVERIFY(q.exec("CREATE TRIGGER reject_joint BEFORE INSERT ON project_screen_operations "
                       "FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='receipt failure'"));
        const auto interrupted = drawings->saveBatch(rollback,allow);
        QVERIFY(!interrupted);
        QCOMPARE(interrupted.error().diagnosticCode,QStringLiteral("SCREEN_BATCH_RECEIPT_FAILED"));
        QVERIFY(q.exec("DROP TRIGGER reject_joint"));
        QVERIFY(q.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE project_id='wiring-project' "
                       "AND task_id IN ('partial','restore')"));
        QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
        q.finish(); db.close();
    }
    QSqlDatabase::removeDatabase(fixture);
    verify(joint,proposedBytes,2,7);
    QVERIFY(!catalog.value()->findOperation(p.projectId,rollback.operationId).value());
    QVERIFY(!drawings->batchOperation(p.projectId,rollback.operationId).value());
    const auto restored = drawings->saveBatch(rollback,allow);
    QVERIFY2(restored,restored ? "" : qPrintable(restored.error().diagnosticCode));
    QCOMPARE(restored.value().result["rollbackOf"].toString(),joint.operationId);
    QVERIFY(!restored.value().result.contains("wiringBefore"));
    QVERIFY(!project::ScreenOperationPackageCodec::encode(restored.value()).isEmpty());
    verify(seed,record.directoryJson,3,10);
    QCOMPARE(drawings->saveBatch(rollback,allow).value().result,restored.value().result);
    bad = rollback;
    bad.operationId = "restore-twice";
    QVERIFY(!drawings->saveBatch(bad,allow));
    bad.wiringUpdate["rollbackOf"] = "restore";
    bad.wiringUpdate["expectedDirectoryRowVersion"] = "3";
    bad.expectedRevisionRowVersion = 10;
    QVERIFY(!drawings->saveBatch(bad,allow));
    verify(seed,record.directoryJson,3,10);
}

void MySqlScreenSceneTest::graphVersionHistoryAndRollback()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_screen_scene_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable screen-scene MySQL database is required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database;
    config.username = "root";
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "graph"; p.name = "图模版本回归";
    p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto connected = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(connected);
    auto revisions = connected.takeValue();
    auto drawings = MySqlScreenSceneRepository::connect(config, {}); QVERIFY(drawings);
    auto catalogue = MySqlEquipmentRepository::connect(config, {}); QVERIFY(catalogue);
    project::ProjectRevision first;
    first.projectId = p.projectId; first.revisionId = "historical";
    QVERIFY(revisions->createDraft(first, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = first.revisionId;
    c.channelId = "input-1"; c.nodeId = "node-1"; c.protocolId = "iec104";
    QVERIFY(channels.value()->createInDraft(c, 1));
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = first.revisionId;
    point.pointId = "point-1"; point.name = "历史点名";
    point.iec104Inputs = {{"binding-1", c.channelId, 100, 1, false}};
    QVERIFY(points.value()->createInDraft(point, 2));
    auto drawing = scene();
    drawing["projectId"] = p.projectId;
    const auto bytes = encode(drawing);
    QVERIFY(drawings.value()->saveDraft({p.projectId,first.revisionId,"main",1,bytes},0,3));
    equipment::EquipmentDirectory directory;
    directory.projectId = p.projectId;
    directory.stations.append({"east","东站",{},{}});
    directory.primaryWiring.emplace().nodes.append({"bus","east","东母线","busbar",10000});
    directory.primaryWiring->schemes.emplace().append({"historic-plan", "east", "single", 1, "原方案", {
        {"bus-bay", "bus", 1, "东母线", 0, 0, {{"bus","bus"}}, {}}}});
    const auto history = equipment::encodeEquipmentDirectory(directory);
    QVERIFY(!history.isEmpty());
    // A first publication has no active baseline. Checking it must not
    // advance the row version or require creating a runtime artifact.
    QVERIFY(revisions->checkGraphPublication(p.projectId,first.revisionId,4));
    QVERIFY(!revisions->checkGraphPublication(p.projectId,first.revisionId,0));
    const auto before = revisions->graphVersions(p.projectId);
    QVERIFY(before); QCOMPARE(before.value().versions.size(),1);
    QVERIFY(before.value().activeRevisionId.isEmpty());

    // Seed publication metadata in this disposable repository fixture only.
    const auto label = QStringLiteral("graph-history-fixture");
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), label);
        db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(database);
        QVERIFY(db.open(config.username,{}));
        QSqlQuery q(db);
        q.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) "
                  "VALUES ('historical',1,?)");
        q.addBindValue(history);
        QVERIFY(q.exec());
        QVERIFY(q.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='historical'"));
        QVERIFY(q.exec("UPDATE projects SET active_revision_id='historical',project_status='active' WHERE project_id='graph'"));
        project::ProjectRevision active=first;
        active.basedOnRevisionId=first.revisionId; active.revisionId="current";
        QVERIFY(revisions->createDraft(active,2,4));
        active.revisionId="abandoned";
        QVERIFY(revisions->createDraft(active,3,4));
        directory.stations.append({"west","西站",{},{}});
        directory.primaryWiring->nodes[0].voltageV=35000;
        directory.primaryWiring->schemes->clear();
        q.prepare("UPDATE project_equipment_directories SET directory_json=? WHERE revision_id='current'");
        q.addBindValue(equipment::encodeEquipmentDirectory(directory));
        QVERIFY(q.exec());
        QVERIFY(q.exec("UPDATE logical_points SET point_name='现行点名' WHERE revision_id='current'"));
        QVERIFY(q.exec("DELETE FROM project_screen_scenes WHERE revision_id='current'"));
        QVERIFY(q.exec("INSERT INTO project_point_assignment_sets VALUES ('current',1)"));
        QVERIFY(q.exec("INSERT INTO project_point_assignments VALUES ('current','point-1','station','west',1)"));
        QVERIFY(q.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='current'"));
        QVERIFY(q.exec("UPDATE projects SET active_revision_id='current' WHERE project_id='graph'"));
        const auto versions=revisions->graphVersions(p.projectId);
        QVERIFY(versions);
        QCOMPARE(versions.value().projectRowVersion,4ULL);
        QCOMPARE(versions.value().activeRevisionId,QStringLiteral("current"));
        QCOMPARE(versions.value().versions.size(),2);
        QCOMPARE(versions.value().versions.first().revisionId,QStringLiteral("current"));
        QCOMPARE(versions.value().versions.last().revisionId,QStringLiteral("historical"));
        QVERIFY(revisions->listCurrentDrafts(p.projectId).value().drafts.isEmpty());
        QVERIFY(!revisions->graphVersion(u"screen-project",u"historical").value());

        project::GraphRestoreRequest request{p.projectId,"restored","historical","current","  退回东母线  ",4,4};
        const auto allow=[] {return true;};
        QVERIFY(!revisions->restoreGraphVersion(request,{}));
        auto bad=request; bad.sourceRevisionId="abandoned"; bad.expectedSourceRowVersion=1;
        QVERIFY(!revisions->restoreGraphVersion(bad,allow));
        bad=request; bad.expectedActiveRevisionId="historical";
        QVERIFY(!revisions->restoreGraphVersion(bad,allow));
        bad=request; bad.expectedSourceRowVersion++;
        QVERIFY(!revisions->restoreGraphVersion(bad,allow));
        bad=request; bad.expectedProjectRowVersion++;
        QVERIFY(!revisions->restoreGraphVersion(bad,allow));
        bad=request; bad.sourceRevisionId="draft-1"; bad.expectedSourceRowVersion=6;
        QVERIFY(!revisions->restoreGraphVersion(bad,allow));
        const auto missingOwner=revisions->restoreGraphVersion(request,allow);
        QVERIFY(!missingOwner);
        QCOMPARE(missingOwner.error().diagnosticCode,QStringLiteral("EQUIPMENT_PRIMARY_OWNER_REFERENCED"));
        QVERIFY(q.exec("UPDATE project_point_assignments SET owner_id='east' WHERE revision_id='current'"));
        QVERIFY(q.exec("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) "
                       "VALUES('graph-role','图模站点范围',0,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,"
                       "project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES("
                       "'graph-binding','human_user','engineer','graph-role','graph','station','west',"
                       "0,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        const auto missingScope=revisions->restoreGraphVersion(request,allow);
        QVERIFY(!missingScope);
        QCOMPARE(missingScope.error().diagnosticCode,QStringLiteral("EQUIPMENT_SCOPE_REFERENCED"));
        QVERIFY(q.exec("DELETE FROM iam_subject_role_scope_bindings WHERE binding_id='graph-binding'"));
        QVERIFY(q.exec("UPDATE project_channels SET node_id='node-2' WHERE revision_id='current'"));
        const auto wrongNode=revisions->restoreGraphVersion(request,allow);
        QVERIFY(!wrongNode);
        QCOMPARE(wrongNode.error().diagnosticCode,QStringLiteral("SCREEN_PUBLICATION_POINT_REFERENCE_INVALID"));
        QVERIFY(q.exec("UPDATE project_channels SET node_id='node-1' WHERE revision_id='current'"));
        int checks=0;
        const auto revoked=revisions->restoreGraphVersion(request,[&]{return ++checks<2;});
        QVERIFY(!revoked); QCOMPARE(revoked.error().code,DbErrorCode::PermissionDenied);
        QVERIFY(!revisions->graphVersion(p.projectId,request.revisionId).value());
        QCOMPARE(projects.value()->findById(p.projectId).value()->rowVersion,4ULL);
        const auto saved=revisions->restoreGraphVersion(request,allow);
        QVERIFY2(saved,saved ? "" : qPrintable(saved.error().diagnosticCode));
        QCOMPARE(saved.value().basedOnRevisionId,QStringLiteral("current"));
        QCOMPARE(saved.value().changeNote,QStringLiteral("退回东母线"));
        const auto validate = [&] { return revisions->checkGraphPublication(p.projectId,request.revisionId,1); };
        QVERIFY(validate());
        for (const auto &failure : {
                revisions->checkGraphPublication(p.projectId,request.revisionId,2),
                revisions->checkGraphPublication(p.projectId,u"abandoned",1),
                revisions->checkGraphPublication(p.projectId,u"current",1),
                revisions->checkGraphPublication(u"screen-project",request.revisionId,1)}) {
            QVERIFY(!failure);
            QCOMPARE(failure.error().code,DbErrorCode::Conflict);
        }
        QVERIFY(q.exec("UPDATE projects SET project_status='disabled' WHERE project_id='graph'"));
        QVERIFY(!validate());
        QVERIFY(q.exec("UPDATE projects SET project_status='active' WHERE project_id='graph'"));
        QVERIFY(q.exec("UPDATE project_channels SET node_id='node-2' WHERE revision_id='restored'"));
        const auto badBinding=validate();
        QVERIFY(!badBinding);
        QCOMPARE(badBinding.error().code,DbErrorCode::InvalidData);
        QCOMPARE(badBinding.error().diagnosticCode,QStringLiteral("SCREEN_PUBLICATION_POINT_REFERENCE_INVALID"));
        QVERIFY(q.exec("UPDATE project_channels SET node_id='node-1' WHERE revision_id='restored'"));
        QVERIFY(q.exec("UPDATE project_equipment_directories SET directory_json='{}' WHERE revision_id='restored'"));
        const auto badDirectory=validate();
        QVERIFY(!badDirectory);
        QCOMPARE(badDirectory.error().code,DbErrorCode::InvalidData);
        QCOMPARE(badDirectory.error().diagnosticCode,QStringLiteral("EQUIPMENT_DIRECTORY_INVALID"));
        q.prepare("UPDATE project_equipment_directories SET directory_json=? WHERE revision_id='restored'");
        q.addBindValue(history);
        QVERIFY(q.exec());
        QVERIFY(validate());
        QCOMPARE(*revisions->findById(request.revisionId).value(),saved.value());
        QCOMPARE(projects.value()->findById(p.projectId).value()->rowVersion,5ULL);
        QCOMPARE(saved.value().status,project::ProjectRevisionStatus::Draft);
        QCOMPARE(saved.value().rowVersion,1ULL);
        QCOMPARE(drawings.value()->find(p.projectId,request.revisionId,u"main").value()->sceneJson,bytes);
        QCOMPARE(catalogue.value()->find(p.projectId,request.revisionId).value()->directoryJson,history);
        QCOMPARE(points.value()->find(request.revisionId,u"point-1").value()->name,QStringLiteral("现行点名"));
        QCOMPARE(projects.value()->findById(p.projectId).value()->activeRevisionId,QStringLiteral("current"));
        QVERIFY(q.exec("SELECT owner_id FROM project_point_assignments WHERE revision_id='restored'"));
        QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QStringLiteral("east")); q.finish();
        request.expectedProjectRowVersion++;
        QVERIFY(!revisions->restoreGraphVersion(request,allow));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,"
                       "revision_status,change_note,row_version,created_at,updated_at) WITH RECURSIVE pages(n) AS "
                       "(SELECT 5 UNION ALL SELECT n+1 FROM pages WHERE n<55) "
                       "SELECT CONCAT('graph-page-',n),'graph','current',n,'draft','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6) FROM pages"));
        const auto head=revisions->graphVersions(p.projectId);
        QVERIFY(head); QCOMPARE(head.value().versions.size(),50);
        QCOMPARE(head.value().nextBeforeRevisionNumber,6ULL);
        const auto tail=revisions->graphVersions(p.projectId,head.value().nextBeforeRevisionNumber);
        QVERIFY(tail); QCOMPARE(tail.value().versions.size(),4);
        QCOMPARE(tail.value().versions.first().revisionNumber,5ULL);
        QCOMPARE(tail.value().nextBeforeRevisionNumber,0ULL);
        db.close();
    }
    QSqlDatabase::removeDatabase(label);
}

QTEST_GUILESS_MAIN(MySqlScreenSceneTest)
#include "test_mysql_screen_scene.moc"
