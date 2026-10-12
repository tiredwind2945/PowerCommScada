#include "powercommscada/screens/ScreenScene.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTest>

#include <limits>

using namespace powercommscada;
namespace {
QStringList drawiconKinds()
{
    return {"drawiconSwitch", "drawiconDisconnector", "drawiconEarthSwitch",
        "drawiconTruckSwitch", "drawiconBusTieSwitch", "drawiconYY", "drawiconYD",
        "drawiconDD", "drawiconYYD", "drawiconAutotransformer", "drawiconPT1", "drawiconPT5",
        "drawiconCapacitorStar", "drawiconCapacitorDelta", "drawiconSeriesCapacitor",
        "drawiconSeriesReactor", "drawiconArcSuppressionCoil", "drawiconLoad"};
}
QStringList additionalElectricalKinds()
{
    QStringList result{"earthingSwitch", "loadSwitch", "fuse", "currentTransformer", "voltageTransformer",
        "threeWindingTransformer", "capacitor", "reactor", "surgeArrester", "battery",
        "acSource", "dcSource", "relay", "terminal"};
    result.append(drawiconKinds());
    return result;
}
QStringList isometricKinds()
{
    return {"isoPowerTransformer", "isoDryTransformer", "isoStationTransformer",
        "isoCircuitBreaker", "isoDisconnector", "isoEarthingSwitch", "isoCurrentTransformer",
        "isoVoltageTransformer", "isoCvt", "isoSurgeArrester", "isoInsulator", "isoCapacitorBank",
        "isoReactor", "isoArcSuppressionCoil", "isoGisBay", "isoBusDuct", "isoSwitchgear",
        "isoRingMainUnit", "isoLowVoltageCabinet", "isoProtectionPanel", "isoControlPanel",
        "isoDcCharger", "isoBatteryBank", "isoUps", "isoCommunicationCabinet", "isoCoolingFan",
        "isoWaterPump", "isoAirConditioner", "isoDieselGenerator", "isoWaterTank", "isoValve",
        "isoCamera", "isoFireCabinet", "isoLightingPole", "isoDoor", "isoBuilding", "isoFence",
        "isoCableTrench", "isoGantry", "isoOilPit"};
}
QJsonObject element(QString kind = QStringLiteral("breaker"))
{
    QJsonObject value{{"id", "symbol-1"}, {"kind", kind}, {"x", 100}, {"y", 50},
        {"width", 48}, {"height", 80}, {"rotation", 0}, {"layer", 1},
        {"templateVersion", 1}, {"stroke", "#00cc88"}, {"fill", "none"},
        {"strokeWidth", 2}, {"text", "QF-1"}};
    if (kind == "wire") value["points"] = QJsonArray{QJsonObject{{"x", 0}, {"y", 0}}, QJsonObject{{"x", 48}, {"y", 80}}};
    if (kind == "bar" || kind == "gauge") value["range"] = QJsonObject{{"minimum", 0}, {"maximum", 100}};
    return value;
}
QJsonObject binding()
{
    return {{"pointId", "point-1"}, {"nodeId", "node-1"}, {"property", "state"},
        {"unit", ""}, {"decimals", 0}, {"states", QJsonArray{
            QJsonObject{{"value", "on"}, {"color", "#ff4444"}, {"label", "合"}},
            QJsonObject{{"value", "off"}, {"color", "#00cc88"}, {"label", "分"}}}}};
}
QJsonObject scene()
{
    auto symbol = element();
    symbol["binding"] = binding();
    return {{"schemaVersion", 1}, {"projectId", "project-1"}, {"screenId", "main"},
        {"name", "主接线图"}, {"width", 1200}, {"height", 800}, {"background", "#101827"},
        {"gridSize", 10}, {"elements", QJsonArray{symbol}}, {"resources", QJsonArray{}}};
}
QByteArray encode(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QJsonObject imageResource()
{
    const auto bytes = QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jvSQAAAAASUVORK5CYII=");
    return {{"id", "logo"}, {"mediaType", "image/png"},
        {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())},
        {"dataBase64", QString::fromLatin1(bytes.toBase64())}};
}

QJsonObject componentTemplate()
{
    const QJsonObject stateSlot{{"key", "status"}, {"label", "设备状态"}, {"property", "state"},
        {"unit", ""}, {"decimals", 0}};
    const QJsonObject valueSlot{{"key", "load"}, {"label", "负载率"}, {"property", "value"},
        {"unit", "%"}, {"decimals", 1}};
    QJsonArray symbols;
    for (const auto &kind : {"drawiconSwitch", "indicator", "bar", "gauge", "trend", "image"}) {
        auto symbol = element(kind);
        symbol["id"] = kind;
        symbol["groupId"] = "panel-body";
        if (kind == QStringLiteral("image")) symbol["resourceId"] = "logo";
        else symbol["bindingSlot"] = kind == QStringLiteral("drawiconSwitch") || kind == QStringLiteral("indicator")
            ? stateSlot : valueSlot;
        symbols.append(symbol);
    }
    return {{"schemaVersion", 1}, {"id", "equipment-panel"}, {"name", "设备面板"},
        {"width", 180}, {"height", 240}, {"elements", symbols}, {"resources", QJsonArray{imageResource()}}};
}
}

class ScreenSceneTest final : public QObject
{
    Q_OBJECT
private slots:
    void supportsAllBuiltInSymbolsAndTypedBindings();
    void additionalElectricalSymbolsRoundTrip_data();
    void additionalElectricalSymbolsRoundTrip();
    void drawiconSymbolsRejectLegacyFields_data();
    void drawiconSymbolsRejectLegacyFields();
    void isometricSymbolsRoundTrip_data();
    void isometricSymbolsRoundTrip();
    void isometricSymbolsRejectExecutableAndThreeDimensionalFields_data();
    void isometricSymbolsRejectExecutableAndThreeDimensionalFields();
    void rejectsUnsafeAndAmbiguousInput();
    void resourcesRequireIntegrityAndLocalReferences();
    void packagePreservesEveryResourceByteAndRewritesReferences();
    void participantCoversProjectsTemplatesAndBackups();
    void componentTemplatesKeepSlotsStaticAndResourceReferencesLocal();
    void componentTemplatesRejectUnsafeMetadata_data();
    void componentTemplatesRejectUnsafeMetadata();
    void componentTemplateLimitsAreBounded();
    void componentTemplatesRoundTripEveryImportMode();
    void measurementWidgetsRequireOnlyTheirOwnOrderedRanges();
};

void ScreenSceneTest::supportsAllBuiltInSymbolsAndTypedBindings()
{
    auto input = scene();
    QJsonArray elements;
    QStringList kinds{"rectangle", "ellipse", "text", "value", "breaker", "disconnector",
        "transformer", "busbar", "ground", "generator", "motor", "indicator", "wire", "bar", "gauge", "trend"};
    kinds.append(additionalElectricalKinds());
    kinds.append(isometricKinds());
    for (const auto &kind : kinds) {
        auto symbol = element(kind);
        symbol["id"] = kind;
        symbol["binding"] = binding();
        symbol["groupId"] = "bay-1";
        elements.append(symbol);
    }
    input["elements"] = elements;
    QJsonObject decoded;
    QString error;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
    const auto refs = screens::screenPointReferences(decoded);
    QCOMPARE(refs.size(), 1);
    QCOMPARE(refs.first().pointId, QStringLiteral("point-1"));
    QCOMPARE(refs.first().nodeId, QStringLiteral("node-1"));
    screens::ScreenSceneRecord record{"project-1", "draft-1", "main", 4, encode(input)};
    QVERIFY(screens::validateScreenSceneRecord(record));
    record.projectId = "other-project";
    QVERIFY(!screens::validateScreenSceneRecord(record));
}

void ScreenSceneTest::additionalElectricalSymbolsRoundTrip_data()
{
    QTest::addColumn<QString>("kind");
    for (const auto &kind : additionalElectricalKinds())
        QTest::newRow(qPrintable(kind)) << kind;
}

void ScreenSceneTest::additionalElectricalSymbolsRoundTrip()
{
    QFETCH(QString, kind);
    auto input = scene();
    auto stateSymbol = element(kind);
    stateSymbol["binding"] = binding();
    stateSymbol["groupId"] = "bay-1";
    stateSymbol["linkScreenId"] = "detail";
    auto valueBinding = binding();
    valueBinding["pointId"] = "point-2";
    valueBinding["property"] = "value";
    valueBinding["unit"] = "kV";
    valueBinding["decimals"] = 3;
    valueBinding["states"] = QJsonArray{};
    auto valueSymbol = element(kind);
    valueSymbol["id"] = "symbol-2";
    valueSymbol["x"] = 250;
    valueSymbol["rotation"] = 90;
    valueSymbol["binding"] = valueBinding;
    input["elements"] = QJsonArray{stateSymbol, valueSymbol};

    QString error;
    QJsonObject decoded;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
    QCOMPARE(screens::screenPointReferences(decoded).size(), 2);
    const screens::ScreenSceneRecord source{"project-1", "revision-1", "main", 8, encode(input)};
    QVERIFY2(screens::validateScreenSceneRecord(source, &error), qPrintable(error));

    project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-2"));
    QVERIFY(rewrites.add(u"projectRevision", u"revision-1", u"revision-2"));
    QVERIFY(rewrites.add(u"screen", u"main", u"main-copy"));
    QVERIFY(rewrites.add(u"screen", u"detail", u"detail-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-1", u"point-1-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-2", u"point-2-copy"));
    for (const auto coverage : {project::PackageCoverage::FullProject,
             project::PackageCoverage::FullBackup, project::PackageCoverage::SanitizedTemplate}) {
        const auto bytes = project::ScreenScenePackageCodec::encode(source, coverage);
        QVERIFY(!bytes.isEmpty());
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QVERIFY2(project::ScreenScenePackageCodec::decode(bytes, mode, rewrites, &restored, &error),
                qPrintable(error));
            QVERIFY2(screens::validateScreenSceneRecord(restored, &error), qPrintable(error));
            auto expected = input;
            auto expectedSymbols = expected["elements"].toArray();
            for (qsizetype index = 0; index < expectedSymbols.size(); ++index) {
                auto symbol = expectedSymbols[index].toObject();
                auto expectedBinding = symbol["binding"].toObject();
                if (coverage == project::PackageCoverage::SanitizedTemplate
                    || mode != project::ProjectPackageImportMode::BackupRestore)
                    expectedBinding["nodeId"] = "unassigned";
                if (mode == project::ProjectPackageImportMode::Clone) {
                    expectedBinding["pointId"] = expectedBinding["pointId"].toString() + "-copy";
                    if (symbol.contains("linkScreenId")) symbol["linkScreenId"] = "detail-copy";
                }
                symbol["binding"] = expectedBinding;
                expectedSymbols[index] = symbol;
            }
            expected["elements"] = expectedSymbols;
            if (mode == project::ProjectPackageImportMode::Clone) {
                expected["projectId"] = "project-2";
                expected["screenId"] = "main-copy";
            }
            QCOMPARE(QJsonDocument::fromJson(restored.sceneJson).object(), expected);
            QCOMPARE(restored.projectId, expected["projectId"].toString());
            QCOMPARE(restored.screenId, expected["screenId"].toString());
            QCOMPARE(restored.revisionId, mode == project::ProjectPackageImportMode::Clone
                ? QStringLiteral("revision-2") : source.revisionId);
            QCOMPARE(restored.rowVersion, coverage == project::PackageCoverage::SanitizedTemplate
                || mode != project::ProjectPackageImportMode::BackupRestore ? quint64(1) : source.rowVersion);
        }
    }
}

void ScreenSceneTest::drawiconSymbolsRejectLegacyFields_data()
{
    QTest::addColumn<QString>("kind");
    for (const auto &kind : drawiconKinds())
        QTest::newRow(qPrintable(kind)) << kind;
}

void ScreenSceneTest::drawiconSymbolsRejectLegacyFields()
{
    QFETCH(QString, kind);
    auto input = scene();
    QJsonObject decoded;
    // A fixed builtin identifier does not authorize loading old deployment paths,
    // geometry, decisions, scripts, terminal topology or device-control actions.
    for (const auto &field : {"decision", "script", "path", "sourcePath", "geometry",
             "terminals", "action", "m_strSymbolDecision", "m_strColorDecision"}) {
        auto symbol = element(kind);
        symbol[field] = "legacy-payload";
        input["elements"] = QJsonArray{symbol};
        QVERIFY2(!screens::decodeScreenScene(encode(input), &decoded), field);
        const screens::ScreenSceneRecord unsafe{"project-1", "revision-1", "main", 1, encode(input)};
        QVERIFY(project::ScreenScenePackageCodec::encode(unsafe,
            project::PackageCoverage::FullProject).isEmpty());
        QJsonObject package{{"recordType", "screenScene"}, {"schemaVersion", 1},
            {"projectId", "project-1"}, {"revisionId", "revision-1"}, {"screenId", "main"},
            {"rowVersion", "1"}, {"scene", input}};
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QVERIFY(!project::ScreenScenePackageCodec::decode(encode(package), mode, {}, &restored));
        }
    }
    auto symbol = element(kind);
    symbol["templateVersion"] = 2;
    input["elements"] = QJsonArray{symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
}

void ScreenSceneTest::isometricSymbolsRoundTrip_data()
{
    QTest::addColumn<QString>("kind");
    for (const auto &kind : isometricKinds())
        QTest::newRow(qPrintable(kind)) << kind;
}

void ScreenSceneTest::isometricSymbolsRoundTrip()
{
    QFETCH(QString, kind);
    auto input = scene();
    const QJsonObject stateSlot{{"key", "status"}, {"label", "设备状态"}, {"property", "state"},
        {"unit", ""}, {"decimals", 0}};
    const QJsonObject valueSlot{{"key", "measurement"}, {"label", "设备量测"}, {"property", "value"},
        {"unit", "kV"}, {"decimals", 3}};
    auto stateSymbol = element(kind);
    stateSymbol["binding"] = binding();
    stateSymbol["bindingSlot"] = stateSlot;
    stateSymbol["groupId"] = "bay-1";
    stateSymbol["linkScreenId"] = "detail";
    auto valueBinding = binding();
    valueBinding["pointId"] = "point-2";
    valueBinding["property"] = "value";
    valueBinding["unit"] = "kV";
    valueBinding["decimals"] = 3;
    valueBinding["states"] = QJsonArray{};
    auto valueSymbol = element(kind);
    valueSymbol["id"] = "symbol-2";
    valueSymbol["x"] = 250;
    valueSymbol["rotation"] = 90;
    valueSymbol["binding"] = valueBinding;
    valueSymbol["bindingSlot"] = valueSlot;
    input["elements"] = QJsonArray{stateSymbol, valueSymbol};
    auto templateState = stateSymbol;
    templateState.remove("binding"); templateState.remove("linkScreenId");
    auto templateValue = valueSymbol; templateValue.remove("binding");
    auto image = element("image"); image["id"] = "template-image"; image["resourceId"] = "logo";
    auto component = componentTemplate();
    component["elements"] = QJsonArray{templateState, templateValue, image};
    input["componentTemplates"] = QJsonArray{component};

    QString error;
    QJsonObject decoded;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
    QCOMPARE(screens::screenPointReferences(decoded).size(), 2);
    const screens::ScreenSceneRecord source{"project-1", "revision-1", "main", 8, encode(input)};
    QVERIFY2(screens::validateScreenSceneRecord(source, &error), qPrintable(error));
    project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-2"));
    QVERIFY(rewrites.add(u"projectRevision", u"revision-1", u"revision-2"));
    QVERIFY(rewrites.add(u"screen", u"main", u"main-copy"));
    QVERIFY(rewrites.add(u"screen", u"detail", u"detail-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-1", u"point-1-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-2", u"point-2-copy"));
    for (const auto coverage : {project::PackageCoverage::FullProject,
             project::PackageCoverage::FullBackup, project::PackageCoverage::SanitizedTemplate}) {
        const auto bytes = project::ScreenScenePackageCodec::encode(source, coverage);
        QVERIFY(!bytes.isEmpty());
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QVERIFY2(project::ScreenScenePackageCodec::decode(bytes, mode, rewrites, &restored, &error), qPrintable(error));
            QVERIFY2(screens::validateScreenSceneRecord(restored, &error), qPrintable(error));
            const auto restoredScene = QJsonDocument::fromJson(restored.sceneJson).object();
            const auto symbols = restoredScene["elements"].toArray();
            QCOMPARE(symbols.size(), 2);
            for (qsizetype index = 0; index < symbols.size(); ++index) {
                auto symbol = symbols[index].toObject();
                auto expected = input["elements"].toArray()[index].toObject();
                auto expectedBinding = expected["binding"].toObject();
                if (coverage == project::PackageCoverage::SanitizedTemplate
                    || mode != project::ProjectPackageImportMode::BackupRestore)
                    expectedBinding["nodeId"] = "unassigned";
                if (mode == project::ProjectPackageImportMode::Clone) {
                    expectedBinding["pointId"] = expectedBinding["pointId"].toString() + "-copy";
                    if (expected.contains("linkScreenId")) expected["linkScreenId"] = "detail-copy";
                }
                expected["binding"] = expectedBinding;
                QCOMPARE(symbol, expected);
            }
            const auto restoredTemplates = restoredScene["componentTemplates"].toArray();
            QCOMPARE(restoredTemplates.size(), 1);
            auto restoredTemplate = restoredTemplates.first().toObject();
            if (mode != project::ProjectPackageImportMode::Clone) QCOMPARE(restoredTemplate, component);
            else {
                QVERIFY(restoredTemplate["id"] != component["id"]);
                const auto templateSymbols = restoredTemplate["elements"].toArray();
                QCOMPARE(templateSymbols.size(), 3);
                const auto resource = restoredTemplate["resources"].toArray().first().toObject();
                QCOMPARE(resource["sha256"], imageResource()["sha256"]);
                QCOMPARE(resource["dataBase64"], imageResource()["dataBase64"]);
                QVERIFY(resource["id"] != imageResource()["id"]);
                for (qsizetype index = 0; index < templateSymbols.size(); ++index) {
                    auto symbol = templateSymbols[index].toObject();
                    const auto original = component["elements"].toArray()[index].toObject();
                    QVERIFY(symbol["id"] != original["id"]);
                    if (original.contains("groupId")) QVERIFY(symbol["groupId"] != original["groupId"]);
                    if (original.contains("resourceId")) QCOMPARE(symbol["resourceId"], resource["id"]);
                    symbol["id"] = original["id"];
                    if (original.contains("groupId")) symbol["groupId"] = original["groupId"];
                    if (original.contains("resourceId")) symbol["resourceId"] = original["resourceId"];
                    QCOMPARE(symbol, original);
                }
                screens::ScreenSceneRecord repeated;
                QVERIFY(project::ScreenScenePackageCodec::decode(bytes, mode, rewrites, &repeated));
                QCOMPARE(repeated.sceneJson, restored.sceneJson);
            }
            QCOMPARE(restored.projectId, mode == project::ProjectPackageImportMode::Clone
                ? QStringLiteral("project-2") : source.projectId);
            QCOMPARE(restored.screenId, mode == project::ProjectPackageImportMode::Clone
                ? QStringLiteral("main-copy") : source.screenId);
            QCOMPARE(restored.rowVersion, coverage == project::PackageCoverage::SanitizedTemplate
                || mode != project::ProjectPackageImportMode::BackupRestore ? quint64(1) : source.rowVersion);
        }
    }
}

void ScreenSceneTest::isometricSymbolsRejectExecutableAndThreeDimensionalFields_data()
{
    QTest::addColumn<QString>("kind");
    for (const auto &kind : isometricKinds())
        QTest::newRow(qPrintable(kind)) << kind;
}

void ScreenSceneTest::isometricSymbolsRejectExecutableAndThreeDimensionalFields()
{
    QFETCH(QString, kind);
    auto input = scene();
    QJsonObject decoded;
    // Fixed-view illustrations do not authorize user SVG, 3D models or executable data.
    for (const auto &field : {"svg", "markup", "html", "geometry", "script", "onclick", "url",
             "href", "src", "model", "modelUrl", "gltf", "glb", "z", "depth", "camera",
             "rotationX", "rotationY", "position3d", "action", "control", "path", "terminals"}) {
        auto symbol = element(kind); symbol[field] = "user-input";
        input["elements"] = QJsonArray{symbol};
        QVERIFY2(!screens::decodeScreenScene(encode(input), &decoded), field);
        const screens::ScreenSceneRecord unsafe{"project-1", "revision-1", "main", 1, encode(input)};
        QVERIFY(project::ScreenScenePackageCodec::encode(unsafe, project::PackageCoverage::FullProject).isEmpty());
        const QJsonObject package{{"recordType", "screenScene"}, {"schemaVersion", 1},
            {"projectId", "project-1"}, {"revisionId", "revision-1"}, {"screenId", "main"},
            {"rowVersion", "1"}, {"scene", input}};
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QVERIFY(!project::ScreenScenePackageCodec::decode(encode(package), mode, {}, &restored));
        }
        input = scene();
        auto component = componentTemplate(); component["elements"] = QJsonArray{symbol};
        input["componentTemplates"] = QJsonArray{component};
        QVERIFY2(!screens::decodeScreenScene(encode(input), &decoded), field);
    }
    for (const auto &field : {"binding", "linkScreenId"}) {
        auto symbol = element(kind);
        if (field == QStringLiteral("binding")) symbol[field] = binding();
        else symbol[field] = "other-screen";
        auto component = componentTemplate(); component["elements"] = QJsonArray{symbol};
        input = scene(); input["componentTemplates"] = QJsonArray{component};
        QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
    }
    auto symbol = element(kind); symbol["templateVersion"] = 2;
    input = scene(); input["elements"] = QJsonArray{symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
    auto svg = imageResource(); svg["mediaType"] = "image/svg+xml";
    input = scene(); input["elements"] = QJsonArray{element(kind)}; input["resources"] = QJsonArray{svg};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
}

void ScreenSceneTest::rejectsUnsafeAndAmbiguousInput()
{
    QJsonObject out;
    auto input = scene();
    input["script"] = "alert(1)";
    QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    input = scene(); auto symbol = input["elements"].toArray().first().toObject();
    symbol["onclick"] = "control()"; input["elements"] = QJsonArray{symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    symbol = element("arbitraryPlugin"); input["elements"] = QJsonArray{symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    screens::ScreenSceneRecord invalidRecord{"project-1", "revision-1", "main", 1, encode(input)};
    QVERIFY(!screens::validateScreenSceneRecord(invalidRecord));
    QVERIFY(project::ScreenScenePackageCodec::encode(invalidRecord, project::PackageCoverage::FullProject).isEmpty());
    QJsonObject package{{"recordType", "screenScene"}, {"schemaVersion", 1},
        {"projectId", "project-1"}, {"revisionId", "revision-1"}, {"screenId", "main"},
        {"rowVersion", "1"}, {"scene", input}};
    screens::ScreenSceneRecord restored;
    QVERIFY(!project::ScreenScenePackageCodec::decode(encode(package),
        project::ProjectPackageImportMode::BackupRestore, {}, &restored));
    for (const auto &kind : additionalElectricalKinds()) {
        symbol = element(kind); symbol["onclick"] = "control()";
        input["elements"] = QJsonArray{symbol};
        QVERIFY(!screens::decodeScreenScene(encode(input), &out));
        package["scene"] = input;
        QVERIFY(!project::ScreenScenePackageCodec::decode(encode(package),
            project::ProjectPackageImportMode::BackupRestore, {}, &restored));
        symbol = element(kind); symbol["resourceId"] = "external-resource";
        input["elements"] = QJsonArray{symbol};
        QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    }
    symbol = element(); symbol["stroke"] = "url(https://example.invalid/a.svg)";
    input["elements"] = QJsonArray{symbol}; QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    symbol = element(); symbol["templateVersion"] = 1.5;
    input["elements"] = QJsonArray{symbol}; QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    symbol = element(); input["elements"] = QJsonArray{symbol, symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    symbol = element(); symbol["binding"] = binding(); auto states = binding()["states"].toArray();
    states.append(states.first()); auto bind = binding(); bind["states"] = states;
    symbol["binding"] = bind; input["elements"] = QJsonArray{symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    symbol = element("wire"); symbol["points"] = QJsonArray{QJsonObject{{"x", 0}, {"y", 0}}};
    input["elements"] = QJsonArray{symbol}; QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    input = scene(); input["gridSize"] = 1.5;
    QVERIFY(!screens::decodeScreenScene(encode(input), &out));
    QVERIFY(!screens::decodeScreenScene(QByteArray(screens::MaximumScreenSceneBytes + 1, ' '), &out));
    QJsonArray excess;
    for (int i = 0; i < 2001; ++i) { auto e = element(); e["id"] = QStringLiteral("e%1").arg(i); excess.append(e); }
    input = scene(); input["elements"] = excess;
    QVERIFY(!screens::decodeScreenScene(encode(input), &out));
}

void ScreenSceneTest::resourcesRequireIntegrityAndLocalReferences()
{
    auto input = scene(); auto symbol = element("image"); symbol["resourceId"] = "logo";
    input["elements"] = QJsonArray{symbol}; input["resources"] = QJsonArray{imageResource()};
    QJsonObject output;
    QVERIFY(screens::decodeScreenScene(encode(input), &output));
    auto resource = imageResource(); resource["sha256"] = QString(64, QChar('0'));
    input["resources"] = QJsonArray{resource}; QVERIFY(!screens::decodeScreenScene(encode(input), &output));
    resource = imageResource(); resource["dataBase64"] = "PHN2ZyBvbmxvYWQ9YWxlcnQoMSk+PC9zdmc+";
    input["resources"] = QJsonArray{resource}; QVERIFY(!screens::decodeScreenScene(encode(input), &output));
    resource = imageResource(); resource["url"] = "https://example.invalid/logo.png";
    input["resources"] = QJsonArray{resource}; QVERIFY(!screens::decodeScreenScene(encode(input), &output));
    input["resources"] = QJsonArray{imageResource(), imageResource()};
    QVERIFY(!screens::decodeScreenScene(encode(input), &output));
    input["resources"] = QJsonArray{}; QVERIFY(!screens::decodeScreenScene(encode(input), &output));
    resource = imageResource(); auto huge = QByteArray::fromBase64(resource["dataBase64"].toString().toLatin1());
    huge[16] = char(0x7f); huge[17] = char(0xff); huge[18] = char(0xff); huge[19] = char(0xff);
    resource["dataBase64"] = QString::fromLatin1(huge.toBase64());
    resource["sha256"] = QString::fromLatin1(QCryptographicHash::hash(huge, QCryptographicHash::Sha256).toHex());
    input["resources"] = QJsonArray{resource}; QVERIFY(!screens::decodeScreenScene(encode(input), &output));
    input = scene(); auto bad = element(); bad["points"] = QJsonArray{};
    input["elements"] = QJsonArray{bad}; QVERIFY(!screens::decodeScreenScene(encode(input), &output));
}

void ScreenSceneTest::packagePreservesEveryResourceByteAndRewritesReferences()
{
    auto input = scene(); auto image = element("image"); image["id"] = "image-1";
    image["resourceId"] = "logo"; image["linkScreenId"] = "detail";
    auto symbols = input["elements"].toArray(); symbols.append(image);
    input["elements"] = symbols; input["resources"] = QJsonArray{imageResource()};
    screens::ScreenSceneRecord source{"project-1", "revision-1", "main", 8, encode(input)};
    const auto bytes = project::ScreenScenePackageCodec::encode(source, project::PackageCoverage::FullBackup);
    QVERIFY(!bytes.isEmpty());
    screens::ScreenSceneRecord restored;
    project::ReferenceRewriteMap rewrites;
    QVERIFY(project::ScreenScenePackageCodec::decode(bytes, project::ProjectPackageImportMode::BackupRestore, rewrites, &restored));
    QCOMPARE(restored.sceneJson, source.sceneJson); QCOMPARE(restored.rowVersion, source.rowVersion);
    QVERIFY(!project::ScreenScenePackageCodec::decode(bytes, project::ProjectPackageImportMode::Clone, rewrites, &restored));
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-2"));
    QVERIFY(rewrites.add(u"projectRevision", u"revision-1", u"revision-2"));
    QVERIFY(rewrites.add(u"screen", u"main", u"main-copy"));
    QVERIFY(rewrites.add(u"screen", u"detail", u"detail-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-1", u"point-2"));
    QVERIFY(rewrites.add(u"screenResource", u"logo", u"logo-copy"));
    QVERIFY(project::ScreenScenePackageCodec::decode(bytes, project::ProjectPackageImportMode::Clone, rewrites, &restored));
    QCOMPARE(restored.projectId, QStringLiteral("project-2")); QCOMPARE(restored.revisionId, QStringLiteral("revision-2"));
    QCOMPARE(restored.screenId, QStringLiteral("main-copy")); QCOMPARE(restored.rowVersion, quint64(1));
    const auto clone = QJsonDocument::fromJson(restored.sceneJson).object();
    QCOMPARE(screens::screenPointReferences(clone).first().pointId, QStringLiteral("point-2"));
    QCOMPARE(screens::screenPointReferences(clone).first().nodeId, QStringLiteral("unassigned"));
    const auto clonedImage = clone["elements"].toArray().last().toObject();
    QCOMPARE(clonedImage["linkScreenId"].toString(), QStringLiteral("detail-copy"));
    QCOMPARE(clonedImage["resourceId"].toString(), QStringLiteral("logo-copy"));
    const auto clonedResource = clone["resources"].toArray().first().toObject();
    QCOMPARE(clonedResource["dataBase64"], imageResource()["dataBase64"]);
    QCOMPARE(clonedResource["sha256"], imageResource()["sha256"]);
    QVERIFY(project::ScreenScenePackageCodec::decode(bytes, project::ProjectPackageImportMode::ProjectImport, {}, &restored));
    QCOMPARE(restored.rowVersion, quint64(1));
    QCOMPARE(screens::screenPointReferences(QJsonDocument::fromJson(restored.sceneJson).object()).first().nodeId, QStringLiteral("unassigned"));
    auto invalid = QJsonDocument::fromJson(bytes).object(); invalid["schemaVersion"] = 2;
    QVERIFY(!project::ScreenScenePackageCodec::decode(encode(invalid), project::ProjectPackageImportMode::BackupRestore, {}, &restored));
}

void ScreenSceneTest::participantCoversProjectsTemplatesAndBackups()
{
    project::PackageParticipantRegistry registry;
    QVERIFY(registry.add(project::ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(project::ProjectRevisionPackageCodec::descriptor()));
    QVERIFY(registry.add(project::ChannelPackageCodec::descriptor()));
    QVERIFY(registry.add(project::LogicalPointPackageCodec::descriptor()));
    QVERIFY(registry.add(project::ScreenScenePackageCodec::descriptor()));
    for (const auto coverage : {project::PackageCoverage::FullProject, project::PackageCoverage::FullBackup, project::PackageCoverage::SanitizedTemplate}) {
        QVector<project::PackageParticipantDescriptor> ordered;
        QVERIFY(registry.resolveOrder(coverage, &ordered));
        QCOMPARE(ordered.last().participantId, QStringLiteral("screens.scenes"));
    }
}
void ScreenSceneTest::componentTemplatesKeepSlotsStaticAndResourceReferencesLocal()
{
    auto input = scene();
    input["componentTemplates"] = QJsonArray{componentTemplate()};
    auto instance = input["elements"].toArray().first().toObject();
    instance["bindingSlot"] = componentTemplate()["elements"].toArray().first().toObject()["bindingSlot"];
    input["elements"] = QJsonArray{instance};
    QJsonObject decoded;
    QString error;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
    QCOMPARE(screens::screenPointReferences(decoded).size(), 1);
    auto component = componentTemplate();
    component["width"] = 1;
    component["height"] = 1;
    input["componentTemplates"] = QJsonArray{component};
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    // A template cannot borrow a resource from the surrounding scene.
    component["resources"] = QJsonArray{};
    input["resources"] = QJsonArray{imageResource()};
    input["componentTemplates"] = QJsonArray{component};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
    input["componentTemplates"] = QJsonArray{};
    QVERIFY(screens::decodeScreenScene(encode(input), &decoded));
}

void ScreenSceneTest::componentTemplatesRejectUnsafeMetadata_data()
{
    QTest::addColumn<QString>("scenario");
    for (const auto &scenario : {"real-binding", "screen-link", "script", "path", "nested-template",
             "slot-point", "slot-empty-label", "slot-invalid-key", "slot-invalid-property", "slot-decimals",
             "slot-mismatch", "duplicate-element", "duplicate-template", "unknown-version",
             "wrong-array", "empty-elements", "wrong-resource", "resource-corrupt"})
        QTest::newRow(scenario) << QString::fromLatin1(scenario);
}

void ScreenSceneTest::componentTemplatesRejectUnsafeMetadata()
{
    QFETCH(QString, scenario);
    auto input = scene();
    auto component = componentTemplate();
    auto elements = component["elements"].toArray();
    auto first = elements.first().toObject();
    auto slot = first["bindingSlot"].toObject();
    if (scenario == "real-binding") first["binding"] = binding();
    else if (scenario == "screen-link") first["linkScreenId"] = "other-screen";
    else if (scenario == "script") component["script"] = "execute()";
    else if (scenario == "path") component["path"] = "/legacy/panel.icoxml";
    else if (scenario == "nested-template") component["componentTemplates"] = QJsonArray{};
    else if (scenario == "slot-point") slot["pointId"] = "point-1";
    else if (scenario == "slot-empty-label") slot["label"] = "  ";
    else if (scenario == "slot-invalid-key") slot["key"] = "key with spaces";
    else if (scenario == "slot-invalid-property") slot["property"] = "control";
    else if (scenario == "slot-decimals") slot["decimals"] = 1.5;
    else if (scenario == "slot-mismatch") slot["unit"] = "A";
    else if (scenario == "unknown-version") component["schemaVersion"] = 2;
    else if (scenario == "wrong-resource") component["resources"] = QJsonArray{};
    else if (scenario == "resource-corrupt") {
        auto resource = imageResource(); resource["sha256"] = QString(64, QChar('0'));
        component["resources"] = QJsonArray{resource};
    }
    first["bindingSlot"] = slot;
    elements[0] = first;
    if (scenario == "duplicate-element") elements.append(first);
    if (scenario == "empty-elements") elements = QJsonArray{};
    component["elements"] = elements;
    input["componentTemplates"] = scenario == "duplicate-template" ? QJsonArray{component, component} : QJsonArray{component};
    if (scenario == "wrong-array") input["componentTemplates"] = QJsonObject{};
    QJsonObject decoded;
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
    const screens::ScreenSceneRecord invalid{"project-1", "revision-1", "main", 1, encode(input)};
    QVERIFY(project::ScreenScenePackageCodec::encode(invalid, project::PackageCoverage::FullProject).isEmpty());
    const QJsonObject package{{"recordType", "screenScene"}, {"schemaVersion", 1},
        {"projectId", "project-1"}, {"revisionId", "revision-1"}, {"screenId", "main"},
        {"rowVersion", "1"}, {"scene", input}};
    for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
             project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
        screens::ScreenSceneRecord restored;
        QVERIFY(!project::ScreenScenePackageCodec::decode(encode(package), mode, {}, &restored));
    }
}

void ScreenSceneTest::componentTemplateLimitsAreBounded()
{
    auto input = scene();
    QJsonObject decoded;
    QString error;
    auto simple = componentTemplate();
    simple["elements"] = QJsonArray{element()};
    simple["resources"] = QJsonArray{};
    QJsonArray templates;
    for (int index = 0; index < 32; ++index) {
        auto component = simple; component["id"] = QStringLiteral("component-%1").arg(index);
        templates.append(component);
    }
    input["componentTemplates"] = templates;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    auto excess = simple; excess["id"] = "component-excess"; templates.append(excess);
    input["componentTemplates"] = templates;
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));

    QJsonArray elements;
    for (int index = 0; index < 200; ++index) {
        auto symbol = element(); symbol["id"] = QStringLiteral("element-%1").arg(index); elements.append(symbol);
    }
    simple["elements"] = elements;
    templates = QJsonArray{};
    for (int index = 0; index < 10; ++index) {
        auto component = simple; component["id"] = QStringLiteral("component-%1").arg(index); templates.append(component);
    }
    input["componentTemplates"] = templates;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    excess = simple; excess["id"] = "component-total-excess"; templates.append(excess);
    input["componentTemplates"] = templates;
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
    auto extraSymbol = element(); extraSymbol["id"] = "element-excess"; elements.append(extraSymbol);
    simple["elements"] = elements;
    input["componentTemplates"] = QJsonArray{simple};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));

    QJsonArray resources;
    for (int index = 0; index < 17; ++index) {
        auto resource = imageResource(); resource["id"] = QStringLiteral("resource-%1").arg(index); resources.append(resource);
    }
    simple["elements"] = QJsonArray{element()};
    simple["resources"] = resources;
    input["componentTemplates"] = QJsonArray{simple};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
}

void ScreenSceneTest::componentTemplatesRoundTripEveryImportMode()
{
    auto input = scene();
    auto second = componentTemplate(); second["id"] = "second-panel";
    // Repeated local element/group/resource IDs in distinct templates are legal.
    input["componentTemplates"] = QJsonArray{componentTemplate(), second};
    const screens::ScreenSceneRecord source{"project-1", "revision-1", "main", 8, encode(input)};
    project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-2"));
    QVERIFY(rewrites.add(u"projectRevision", u"revision-1", u"revision-2"));
    QVERIFY(rewrites.add(u"screen", u"main", u"main-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-1", u"point-copy"));
    QString error;
    for (const auto coverage : {project::PackageCoverage::FullProject,
             project::PackageCoverage::FullBackup, project::PackageCoverage::SanitizedTemplate}) {
        const auto bytes = project::ScreenScenePackageCodec::encode(source, coverage);
        QVERIFY(!bytes.isEmpty());
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QVERIFY2(project::ScreenScenePackageCodec::decode(bytes, mode, rewrites, &restored, &error), qPrintable(error));
            QVERIFY2(screens::validateScreenSceneRecord(restored, &error), qPrintable(error));
            const auto restoredScene = QJsonDocument::fromJson(restored.sceneJson).object();
            const auto templates = restoredScene["componentTemplates"].toArray();
            QCOMPARE(templates.size(), 2);
            if (mode != project::ProjectPackageImportMode::Clone) {
                QCOMPARE(templates, input["componentTemplates"].toArray());
            } else {
                const auto originals = input["componentTemplates"].toArray();
                QSet<QString> templateIds, resourceIds, groupIds;
                for (qsizetype index = 0; index < templates.size(); ++index) {
                    const auto old = originals[index].toObject();
                    auto component = templates[index].toObject();
                    QVERIFY(component["id"] != old["id"]);
                    QVERIFY(screens::isScreenIdentifier(component["id"].toString()));
                    QVERIFY(!templateIds.contains(component["id"].toString()));
                    templateIds.insert(component["id"].toString());
                    auto resource = component["resources"].toArray().first().toObject();
                    const auto oldResource = old["resources"].toArray().first().toObject();
                    const auto resourceId = resource["id"].toString();
                    QVERIFY(resource["id"] != oldResource["id"]);
                    QVERIFY(!resourceIds.contains(resourceId)); resourceIds.insert(resourceId);
                    resource["id"] = oldResource["id"];
                    QCOMPARE(resource, oldResource);
                    auto symbols = component["elements"].toArray();
                    const auto oldSymbols = old["elements"].toArray();
                    const auto group = symbols.first().toObject()["groupId"].toString();
                    QVERIFY(!groupIds.contains(group)); groupIds.insert(group);
                    for (qsizetype elementIndex = 0; elementIndex < symbols.size(); ++elementIndex) {
                        auto symbol = symbols[elementIndex].toObject();
                        const auto oldSymbol = oldSymbols[elementIndex].toObject();
                        QVERIFY(symbol["id"] != oldSymbol["id"]);
                        QCOMPARE(symbol["groupId"].toString(), group);
                        if (symbol.contains("resourceId")) QCOMPARE(symbol["resourceId"].toString(), resourceId);
                        symbol["id"] = oldSymbol["id"]; symbol["groupId"] = oldSymbol["groupId"];
                        if (symbol.contains("resourceId")) symbol["resourceId"] = oldSymbol["resourceId"];
                        QCOMPARE(symbol, oldSymbol);
                    }
                    component["id"] = old["id"]; component["elements"] = oldSymbols;
                    component["resources"] = old["resources"];
                    QCOMPARE(component, old);
                }
                screens::ScreenSceneRecord repeated;
                QVERIFY(project::ScreenScenePackageCodec::decode(bytes, mode, rewrites, &repeated));
                QCOMPARE(repeated.sceneJson, restored.sceneJson);
            }
            const auto stateBinding = restoredScene["elements"].toArray().first().toObject()["binding"].toObject();
            QCOMPARE(stateBinding["nodeId"].toString(), coverage == project::PackageCoverage::SanitizedTemplate
                || mode != project::ProjectPackageImportMode::BackupRestore ? QStringLiteral("unassigned") : QStringLiteral("node-1"));
            QCOMPARE(stateBinding["pointId"].toString(), mode == project::ProjectPackageImportMode::Clone
                ? QStringLiteral("point-copy") : QStringLiteral("point-1"));
        }
    }
}

void ScreenSceneTest::measurementWidgetsRequireOnlyTheirOwnOrderedRanges()
{
    auto input = scene();
    QJsonObject decoded;
    for (const auto &kind : {"bar", "gauge", "trend"}) {
        auto symbol = element(kind); symbol["binding"] = binding();
        input["elements"] = QJsonArray{symbol};
        QVERIFY(screens::decodeScreenScene(encode(input), &decoded));
        if (kind == QStringLiteral("trend")) {
            symbol["range"] = QJsonObject{{"minimum", 0}, {"maximum", 100}};
            input["elements"] = QJsonArray{symbol};
            QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
            continue;
        }
        symbol.remove("range"); input["elements"] = QJsonArray{symbol};
        QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
        for (const auto &range : {QJsonObject{{"minimum", 10}, {"maximum", 10}},
                 QJsonObject{{"minimum", 100}, {"maximum", 0}},
                 QJsonObject{{"minimum", -1e12 - 1}, {"maximum", 100}},
                 QJsonObject{{"minimum", 0}, {"maximum", 1e12 + 1}},
                 QJsonObject{{"minimum", std::numeric_limits<double>::quiet_NaN()}, {"maximum", 100}},
                 QJsonObject{{"minimum", 0}, {"maximum", std::numeric_limits<double>::infinity()}},
                 QJsonObject{{"minimum", "0"}, {"maximum", 100}},
                 QJsonObject{{"minimum", 0}, {"maximum", 100}, {"expression", "script()"}}}) {
            symbol["range"] = range; input["elements"] = QJsonArray{symbol};
            QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
        }
        symbol["range"] = QJsonObject{{"minimum", -1e12}, {"maximum", 1e12}};
        input["elements"] = QJsonArray{symbol};
        QVERIFY(screens::decodeScreenScene(encode(input), &decoded));
        symbol.remove("binding");
        auto component = componentTemplate(); component["elements"] = QJsonArray{symbol};
        input["componentTemplates"] = QJsonArray{component};
        QVERIFY(screens::decodeScreenScene(encode(input), &decoded));
        symbol.remove("range"); component["elements"] = QJsonArray{symbol};
        input["componentTemplates"] = QJsonArray{component};
        QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
        input.remove("componentTemplates");
    }
    auto symbol = element("breaker"); symbol["range"] = QJsonObject{{"minimum", 0}, {"maximum", 100}};
    input["elements"] = QJsonArray{symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
}

QTEST_GUILESS_MAIN(ScreenSceneTest)
#include "test_screen_scene.moc"
