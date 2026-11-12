#include "powercommscada/screens/ScreenScene.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/HistorySelection.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include <QFile>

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
QStringList monitoringKinds()
{
    return {"arrowLine", "flowLine", "tagMaintenance", "tagGrounded", "tagBlocked",
        "tagLocal", "tagRemote", "tagWarning", "thermometer", "liquidLevel", "dialGauge",
        "comparisonColumn", "feederLine", "tieLine", "stationNode", "deviceNode", "bayNode",
        "polygon", "arc", "roundRectangle"};
}
QStringList stationKinds()
{
    return {"scClimateSensor", "scWaterLeak", "scSf6Sensor",
        "scOxygenSensor", "scHydrogenSensor", "scWindSensor",
        "scRainSensor", "scOilLeak", "scPressureSensor",
        "scSmokeDetector", "scHeatDetector", "scFlameDetector",
        "scAspiratingDetector", "scManualCallPoint", "scSounderBeacon",
        "scFirePanel", "scFireZone", "scDoorContact",
        "scCardReader", "scInfraredBeam", "scMotionDetector",
        "scFenceDetector", "scPanicButton", "scCamera",
        "scWithdrawableBreaker", "scThreePositionSwitch", "scTapChanger",
        "scBatteryCell", "scRectifier", "scInverter",
        "scStaticBypass", "scAts", "scSts",
        "scInsulationMonitor", "scDcBranchMonitor", "scGasRelay",
        "scPressureRelief", "scCoolingGroup", "scDgaMonitor",
        "scPartialDischarge", "scBushingMonitor", "scCoreGroundMonitor",
        "scSurgeCounter", "scProtectionIed", "scMergingUnit",
        "scSmartTerminal", "scProcessSwitch", "scTimeClock",
        "scGateway", "scServer", "scPmu",
        "scSoftPlate", "scFiberPort", "scPump",
        "scFan", "scValve", "scDamper",
        "scAirFilter", "scDehumidifier", "scHeater",
        "scHeatExchanger"};
}
QStringList secondaryStatusKeys()
{
    return {"racking", "earthing", "trip", "storedEnergy", "local", "blocked", "maintenance", "alarm"};
}
QJsonObject element(QString kind = QStringLiteral("breaker"))
{
    QJsonObject value{{"id", "symbol-1"}, {"kind", kind}, {"x", 100}, {"y", 50},
        {"width", 48}, {"height", 80}, {"rotation", 0}, {"layer", 1},
        {"templateVersion", 1}, {"stroke", "#00cc88"}, {"fill", "none"},
        {"strokeWidth", 2}, {"text", "QF-1"}};
    if (kind == "wire") value["points"] = QJsonArray{QJsonObject{{"x", 0}, {"y", 0}}, QJsonObject{{"x", 48}, {"y", 80}}};
    if (kind == "bar" || kind == "gauge" || kind == "thermometer" || kind == "liquidLevel"
        || kind == "dialGauge" || kind == "comparisonColumn")
        value["range"] = QJsonObject{{"minimum", 0}, {"maximum", 100}};
    if (kind == "thermometer" || kind == "liquidLevel" || kind == "dialGauge")
        value["zones"] = QJsonObject{{"warning", 70}, {"danger", 90}};
    if (kind == "flowLine") value["flow"] = QJsonObject{{"mode", "value"}, {"animated", true}};
    if (kind == "arc") value["arc"] = QJsonObject{{"startAngle", 0}, {"spanAngle", 180}};
    if (kind == "roundRectangle") value["cornerRadius"] = 12;
    if (kind == "polygon") value["points"] = QJsonArray{QJsonObject{{"x", 0}, {"y", 0}},
        QJsonObject{{"x", 48}, {"y", 0}}, QJsonObject{{"x", 48}, {"y", 80}}};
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
QJsonObject navigationScene(int targets = 2)
{
    auto input = scene();
    auto elements = input["elements"].toArray();
    for (int index = 0; index < targets; ++index) {
        const auto target = index ? QStringLiteral("detail-%1").arg(index) : QStringLiteral("main");
        auto background = element("rectangle");
        background["id"] = QStringLiteral("nav-background-%1").arg(index);
        background["groupId"] = "bottom-controls";
        background["linkScreenId"] = target;
        background["text"] = "";
        auto label = background;
        label["id"] = QStringLiteral("nav-label-%1").arg(index);
        label["kind"] = "text";
        label["text"] = QStringLiteral("页面 %1").arg(index);
        elements.append(background);
        elements.append(label);
    }
    input["elements"] = elements;
    input["navigation"] = QJsonObject{{"placement", "bottom"}, {"groupId", "bottom-controls"}};
    return input;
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
    void historySelectionDeduplicatesAndChecksCapacity() {
        QVector<project::LogicalPoint> points;
        points.reserve(60000);
        for (int i = 0; i < 60000; ++i) {
            project::LogicalPoint point;
            point.projectId = "project-1"; point.revisionId = "revision-1";
            point.pointId = QStringLiteral("p-%1").arg(i, 5, 10, QChar('0'));
            point.type = i == 0 ? project::LogicalPointType::Analog : project::LogicalPointType::SinglePoint;
            points.append(std::move(point));
        }
        auto input = scene();
        auto symbol = input["elements"].toArray()[0].toObject();
        auto ref = binding(); ref["pointId"] = points[0].pointId;
        symbol["binding"] = ref; input["elements"] = QJsonArray{symbol};
        QVector<screens::ScreenSceneRecord> scenes{{"project-1", "revision-1", "main", 1, encode(input)}};
        QMap<QString, history::HistoryRecordPolicy> manual;
        for (int i = 0; i < 3000; ++i) manual.insert(points[i].pointId, {});
        manual[points[0].pointId].periodicMillis = 30000;
        QMap<QString, project::SelectedHistoryPoint> selected;
        QString error;
        QVERIFY2(project::resolveHistorySelection(u"project-1", u"revision-1", points, scenes, manual, &selected, &error), qPrintable(error));
        QCOMPARE(selected.size(), 3000);
        QVERIFY(selected[points[0].pointId].manuallySelected);
        QCOMPARE(selected[points[0].pointId].screenIds, (QStringList{"main"}));
        QCOMPARE(selected[points[0].pointId].policy.periodicMillis, std::optional<quint64>(30000));
        manual.remove(points[0].pointId);
        QVERIFY(project::resolveHistorySelection(u"project-1", u"revision-1", points, scenes, manual, &selected));
        QCOMPARE(selected.size(), 2999);
        QVERIFY(!selected.contains(points[0].pointId));
        QMap<QString, history::HistoryRecordPolicy> expanded;
        QVERIFY(project::addScreenHistoryPoints(u"project-1", u"revision-1", points, scenes, {"main"}, manual, &expanded));
        QCOMPARE(expanded.size(), 3000);
        QVERIFY(!expanded[points[0].pointId].onValueChange);
        QCOMPARE(expanded[points[0].pointId].periodicMillis, std::optional<quint64>(60000));
        QVERIFY(!project::addScreenHistoryPoints(u"project-1", u"revision-1", points, scenes, {"missing"}, manual, &expanded));
        QCOMPARE(expanded.size(), 3000);
        QVERIFY(project::resolveHistorySelection(u"project-1", u"revision-1", points, {}, expanded, &selected));
        QCOMPARE(selected.size(), 3000);
        QVERIFY(selected.contains(points[0].pointId));
        expanded[points[0].pointId].periodicMillis = 120000;
        QMap<QString, history::HistoryRecordPolicy> repeated;
        QVERIFY(project::addScreenHistoryPoints(u"project-1", u"revision-1", points, scenes, {"main", "main"}, expanded, &repeated));
        QCOMPARE(repeated[points[0].pointId].periodicMillis, std::optional<quint64>(120000));
        manual.insert(points[0].pointId, {});
        for (int i = 3000; i < 10000; ++i) manual.insert(points[i].pointId, {});
        QVERIFY(project::resolveHistorySelection(u"project-1", u"revision-1", points, scenes, manual, &selected));
        QCOMPARE(selected.size(), 10000);
        auto fullWithoutScreen = manual;
        fullWithoutScreen.remove(points[0].pointId);
        fullWithoutScreen.insert(points[10000].pointId, {});
        auto untouched = fullWithoutScreen;
        QVERIFY(!project::addScreenHistoryPoints(u"project-1", u"revision-1", points, scenes, {"main"}, fullWithoutScreen, &untouched));
        QCOMPARE(untouched.size(), 10000);
        QVERIFY(!untouched.contains(points[0].pointId));
        manual.insert(points[10000].pointId, {});
        QVERIFY(!project::resolveHistorySelection(u"project-1", u"revision-1", points, scenes, manual, &selected));
        QCOMPARE(selected.size(), 10000);
        manual.remove(points[10000].pointId);
        manual[points[1].pointId].floatDeadband = 1.0;
        QVERIFY(!project::resolveHistorySelection(u"project-1", u"revision-1", points, scenes, manual, &selected));
        QCOMPARE(selected.size(), 10000);
    }
    void screenPointUsageCollectsAllScreensAtomically() {
        auto first = scene();
        auto symbol = element("scWithdrawableBreaker");
        symbol["binding"] = binding();
        auto secondary = binding(); secondary["pointId"] = "point-2";
        symbol["statusBindings"] = QJsonObject{{"alarm", secondary}};
        first["elements"] = QJsonArray{symbol};
        auto second = scene(); second["screenId"] = "detail";
        QVector<screens::ScreenSceneRecord> records{
            {"project-1", "revision-1", "main", 1, encode(first)},
            {"project-1", "revision-1", "detail", 1, encode(second)}};
        QMap<QString, QStringList> usage;
        QString error;
        QVERIFY2(screens::screenPointUsage(records, u"project-1", u"revision-1", &usage, &error), qPrintable(error));
        QCOMPARE(usage.value("point-1"), (QStringList{"detail", "main"}));
        QCOMPARE(usage.value("point-2"), (QStringList{"main"}));
        QCOMPARE(usage.size(), 2);

        const auto prior = usage;
        records[1].revisionId = "revision-2";
        QVERIFY(!screens::screenPointUsage(records, u"project-1", u"revision-1", &usage));
        QCOMPARE(usage, prior);
        records[1] = records[0];
        QVERIFY(!screens::screenPointUsage(records, u"project-1", u"revision-1", &usage));
        QCOMPARE(usage, prior);
        records[1].screenId = "broken"; records[1].sceneJson = "{}";
        QVERIFY(!screens::screenPointUsage(records, u"project-1", u"revision-1", &usage));
        QCOMPARE(usage, prior);
    }
    void collectorSampleAndOperationBackup();
    void collectorUsesOnlyConfirmedCentralStates() {
        QJsonObject input{{"collector",QJsonObject{}},{"elements",QJsonArray{
            QJsonObject{{"id","a"},{"binding",QJsonObject{{"pointId","p1"},{"property","state"},{"states",QJsonArray{}}}}},
            QJsonObject{{"id","b"},{"binding",QJsonObject{{"pointId","p2"},{"property","state"},{"states",QJsonArray{}}}}}}}};
        const QJsonObject manual{{"origin","manual"},{"falseText",QStringLiteral("合")},{"trueText",QStringLiteral("分")}};
        const auto output=screens::resolveCollectorPointSemantics(input,u"p1",manual);
        const auto entries=output["elements"].toArray();
        const auto states=entries[0].toObject()["binding"].toObject()["states"].toArray();
        QCOMPARE(states.size(),2);QCOMPARE(states[0].toObject()["meaning"].toString(),QStringLiteral("closed"));
        QCOMPARE(states[1].toObject()["meaning"].toString(),QStringLiteral("open"));
        QVERIFY(entries[1].toObject()["binding"].toObject()["states"].toArray().isEmpty());
        auto defaults=manual;defaults["origin"]="default";QCOMPARE(screens::resolveCollectorPointSemantics(input,u"p1",defaults),input);
        auto ambiguous=manual;ambiguous["falseText"]=QStringLiteral("正常");QCOMPARE(screens::resolveCollectorPointSemantics(input,u"p1",ambiguous),input);
        auto oldScene=output;const auto cleared=screens::resolveCollectorPointSemantics(oldScene,u"p1",{});
        QVERIFY(cleared["elements"].toArray()[0].toObject()["binding"].toObject()["states"].toArray().isEmpty());
        project::SinglePointStateSemantics codes;codes.openValue="on";codes.closedValue="off";
        const auto encoded=project::encodeSinglePointStateSemantics(codes);QVERIFY(!encoded.isEmpty());
        project::SinglePointStateSemantics decoded;QVERIFY(project::decodeSinglePointStateSemantics(encoded,&decoded));QCOMPARE(decoded.openValue,QString("on"));
        project::LogicalPoint point;point.projectId="project-1";point.revisionId="revision-1";point.pointId="p1";point.name="开关";point.type=project::LogicalPointType::DoublePoint;point.stateSemantics=decoded;
        QVERIFY(project::validateLogicalPoint(point));
        const auto projected=screens::resolveCollectorPointSemantics(input,u"p1",QJsonDocument::fromJson(encoded).object());
        const auto entries2=projected["elements"].toArray()[0].toObject()["binding"].toObject()["states"].toArray();
        QCOMPARE(entries2[0].toObject()["value"].toString(),QString("on"));QCOMPARE(entries2[0].toObject()["meaning"].toString(),QString("open"));
        point.stateSemantics->openValue="intermediate";QVERIFY(!project::validateLogicalPoint(point));
        point.type=project::LogicalPointType::Enumeration;QVERIFY(project::validateLogicalPoint(point));
    }
    void supportsAllBuiltInSymbolsAndTypedBindings();
    void additionalElectricalSymbolsRoundTrip_data();
    void additionalElectricalSymbolsRoundTrip();
    void drawiconSymbolsRejectLegacyFields_data();
    void drawiconSymbolsRejectLegacyFields();
    void isometricSymbolsRoundTrip_data();
    void isometricSymbolsRoundTrip();
    void isometricSymbolsRejectExecutableAndThreeDimensionalFields_data();
    void isometricSymbolsRejectExecutableAndThreeDimensionalFields();
    void monitoringSymbolsRoundTrip_data();
    void monitoringSymbolsRoundTrip();
    void monitoringSymbolsRejectUnsafeFields_data();
    void monitoringSymbolsRejectUnsafeFields();
    void monitoringConfigurationsAreBounded_data();
    void monitoringConfigurationsAreBounded();
    void monitoringConfigurationBoundaryValuesRemainValid();
    void stationSymbolsRoundTrip_data();
    void stationSymbolsRoundTrip();
    void secondaryStatesIncludeEveryAuthorizedReferenceAndPreserveMeaning();
    void secondaryStatesRejectUnknownUnsafeAndNonStateBindings();
    void secondaryBindingsShareTheSceneSourceCapacity();
    void secondaryBindingsRoundTripAllPackageModes();
    void navigationAcceptsOnlyExplicitStaticGroups();
    void navigationRejectsUnsafeOrAmbiguousGroups_data();
    void navigationRejectsUnsafeOrAmbiguousGroups();
    void navigationRoundTripsEveryPackageMode();
    void fillGradientsRemainDisplayOnlyAndRoundTripEveryPackageMode();
    void fillGradientsRejectUnsafeShapesAndPayloads_data();
    void fillGradientsRejectUnsafeShapesAndPayloads();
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
    void cadBackgroundAndEquipmentReferencesRoundTrip();
    void cadBackgroundRejectsUncheckedUnsafeAndOversizedInput();
private:
    void symbolRoundTrip(const QString &kind);
};

void ScreenSceneTest::collectorSampleAndOperationBackup() {
    QFile file(QFINDTESTDATA("../../contracts/screens/v1/examples/collector-32.scene.json"));QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonObject scene;QString error;QVERIFY2(screens::decodeScreenScene(file.readAll(),&scene,&error),qPrintable(error));
    QCOMPARE(scene["collector"].toObject()["devices"].toArray().size(),32);QVERIFY(!screens::collectorPublishReady(scene));
    // Unassociated slots remain visible but do not block publication. A selected
    // state point still requires its centrally resolved open/closed meanings.
    auto optionalScene=scene;auto optionalMeta=scene["collector"].toObject();optionalMeta["source"]="configured";optionalScene["collector"]=optionalMeta;
    QSet<QString> anchorIds;for(const auto &device:optionalMeta["devices"].toArray())anchorIds.insert(device.toObject()["anchorId"].toString());
    auto optionalElements=scene["elements"].toArray();const auto optionalSlot=optionalMeta["requiredElementIds"].toArray()[0].toString();
    for(qsizetype i=0;i<optionalElements.size();++i){auto element=optionalElements[i].toObject();if(anchorIds.contains(element["id"].toString()))element["equipmentId"]="equipment-1";optionalElements[i]=element;}
    optionalScene["elements"]=optionalElements;QVERIFY2(screens::collectorPublishReady(optionalScene,&error),qPrintable(error));
    for(qsizetype i=0;i<optionalElements.size();++i){auto element=optionalElements[i].toObject();if(element["id"]==optionalSlot){element["binding"]=QJsonObject{{"nodeId","node-1"},{"pointId","point-1"},{"property","state"},{"unit",""},{"decimals",0},{"states",QJsonArray{}}};optionalElements[i]=element;break;}}
    optionalScene["elements"]=optionalElements;QVERIFY(!screens::collectorPublishReady(optionalScene,&error));
    auto malformed=scene;auto metadata=scene["collector"].toObject();metadata["requiredElementIds"]=QJsonArray{"missing"};malformed["collector"]=metadata;QVERIFY(!screens::decodeScreenScene(QJsonDocument(malformed).toJson(),&malformed,&error));
    auto typed=scene;auto typedElements=scene["elements"].toArray();auto bound=typedElements[0].toObject();
    const QJsonObject binding{{"nodeId","node-1"},{"pointId","point-1"},{"property","state"},{"states",QJsonArray{QJsonObject{{"value","0"},{"meaning","open"}},QJsonObject{{"value","1"},{"meaning","closed"}}}}};
    bound["binding"]=binding;typedElements[0]=bound;typed["elements"]=typedElements;
    QVERIFY(screens::validateCollectorPointType(typed,u"point-1",u"node-1",u"single_point"));
    QVERIFY(!screens::validateCollectorPointType(typed,u"point-1",u"node-1",u"analog"));
    QVERIFY(!screens::validateCollectorPointType(typed,u"point-1",u"node-1",u"double_point"));
    auto aliases=binding;auto mappings=aliases["states"].toArray();mappings.append(QJsonObject{{"value","false"},{"meaning","closed"}});aliases["states"]=mappings;
    bound["binding"]=aliases;typedElements[0]=bound;typed["elements"]=typedElements;
    QVERIFY(!screens::validateCollectorPointType(typed,u"point-1",u"node-1",u"single_point"));
    screens::ScreenSceneRecord record{"collector-sample","draft-1",scene["screenId"].toString(),1,QJsonDocument(scene).toJson(QJsonDocument::Compact)};
    const auto encoded=project::ScreenScenePackageCodec::encode(record);QVERIFY(!encoded.isEmpty());project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project",u"collector-sample",u"cloned-project"));QVERIFY(rewrites.add(u"projectRevision",u"draft-1",u"cloned-draft"));QVERIFY(rewrites.add(u"screen",record.screenId,u"cloned-screen"));
    screens::ScreenSceneRecord cloned;QVERIFY2(project::ScreenScenePackageCodec::decode(encoded,project::ProjectPackageImportMode::Clone,rewrites,&cloned,&error),qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(cloned.sceneJson).object()["collector"],scene["collector"]);
    auto boundElements=scene["elements"].toArray();
    const auto firstDevice=scene["collector"].toObject()["devices"].toArray()[0].toObject();
    const auto slotId=scene["collector"].toObject()["requiredElementIds"].toArray()[0].toString();
    for(qsizetype i=0;i<boundElements.size();++i){
        auto element=boundElements[i].toObject();
        if(element["id"]==firstDevice["anchorId"])element["equipmentId"]="equipment-1";
        if(element["id"]==slotId)element["binding"]=QJsonObject{{"nodeId","node-1"},{"pointId","point-1"},{"property","state"},{"unit",""},{"decimals",0},{"states",QJsonArray{}}};
        boundElements[i]=element;
    }
    auto boundScene=scene;boundScene["elements"]=boundElements;auto boundRecord=record;
    boundRecord.sceneJson=QJsonDocument(boundScene).toJson(QJsonDocument::Compact);
    const auto boundPayload=project::ScreenScenePackageCodec::encode(boundRecord);QVERIFY(!boundPayload.isEmpty());
    QVERIFY(rewrites.add(u"equipment",u"equipment-1",u"cloned-equipment"));
    QVERIFY(rewrites.add(u"logicalPoint",u"point-1",u"cloned-point"));
    QVERIFY2(project::ScreenScenePackageCodec::decode(boundPayload,project::ProjectPackageImportMode::Clone,rewrites,&cloned,&error),qPrintable(error));
    const auto rewritten=QJsonDocument::fromJson(cloned.sceneJson).object();
    QCOMPARE(rewritten["collector"],scene["collector"]);
    for(const auto &value:rewritten["elements"].toArray()){
        const auto element=value.toObject();
        if(element["id"]==firstDevice["anchorId"])QCOMPARE(element["equipmentId"].toString(),QString("cloned-equipment"));
        if(element["id"]==slotId){QCOMPARE(element["binding"].toObject()["pointId"].toString(),QString("cloned-point"));QCOMPARE(element["binding"].toObject()["nodeId"].toString(),QString("unassigned"));}
    }
    screens::ScreenBatchOperation operation{"actor",QString(64,'a'),QJsonObject{{"schemaVersion",1},{"projectId","collector-sample"},{"revisionId","draft-1"},{"operationId","operation-1"},{"revisionRowVersion","2"},{"screens",QJsonArray{QJsonObject{{"screenId",record.screenId},{"rowVersion","1"}}}}}};
    const auto backup=project::ScreenOperationPackageCodec::encode(operation);QVERIFY(!backup.isEmpty());std::optional<screens::ScreenBatchOperation> restored;
    QVERIFY(project::ScreenOperationPackageCodec::decode(backup,project::ProjectPackageImportMode::BackupRestore,&restored,&error));QVERIFY(restored);QCOMPARE(restored->result,operation.result);
    QVERIFY(project::ScreenOperationPackageCodec::decode(backup,project::ProjectPackageImportMode::Clone,&restored,&error));QVERIFY(!restored);
}
void ScreenSceneTest::cadBackgroundAndEquipmentReferencesRoundTrip() {
    QFile file(QFINDTESTDATA("../../contracts/screens/v1/examples/cad-floor.scene.json"));QVERIFY(file.open(QIODevice::ReadOnly));
    auto raw=file.readAll();QJsonObject scene;QString error;QVERIFY2(screens::decodeScreenScene(raw,&scene,&error),qPrintable(error));
    auto positioned=scene["elements"].toArray();auto anchor=positioned[0].toObject();anchor["placementStatus"]="provisional";positioned[0]=anchor;scene["elements"]=positioned;raw=QJsonDocument(scene).toJson(QJsonDocument::Compact);QVERIFY(screens::decodeScreenScene(raw,&scene,&error));
    equipment::EquipmentDirectory directory;directory.projectId="project-1";directory.stations.append({"station-1","Station",{}, {}});
    equipment::Area area;area.areaId="area-1";area.stationId="station-1";directory.areas.append(area);
    equipment::Equipment device;device.equipmentId="device-1";device.stationId="station-1";device.pointBindings.append({"b","slot-1","point-1"});directory.equipment.append(device);
    QVERIFY(screens::validateScreenEquipmentReferences(scene,directory));
    directory.equipment[0].pointBindings[0].pointId="other-point";QVERIFY(!screens::validateScreenEquipmentReferences(scene,directory));directory.equipment[0].pointBindings[0].pointId="point-1";
    directory.areas.clear();QVERIFY(!screens::validateScreenEquipmentReferences(scene,directory));
    const screens::ScreenSceneRecord record{"project-1","revision-1",scene["screenId"].toString(),1,raw};
    const auto encoded=project::ScreenScenePackageCodec::encode(record);QVERIFY(!encoded.isEmpty());project::ReferenceRewriteMap rewrites;
    for(const auto &entry:QList<QPair<QString,QString>>{{"project","project-1"},{"projectRevision","revision-1"},{"screen",record.screenId},{"station","station-1"},{"area","area-1"},{"equipment","device-1"},{"logicalPoint","point-1"}})
        QVERIFY(rewrites.add(entry.first,entry.second,entry.second+"-copy"));
    for(const auto mode:{project::ProjectPackageImportMode::BackupRestore,project::ProjectPackageImportMode::ProjectImport,project::ProjectPackageImportMode::Clone}){
        screens::ScreenSceneRecord restored;QVERIFY2(project::ScreenScenePackageCodec::decode(encoded,mode,rewrites,&restored,&error),qPrintable(error));
        const auto result=QJsonDocument::fromJson(restored.sceneJson).object();QCOMPARE(result["cadBackground"].toObject()["plan"],scene["cadBackground"].toObject()["plan"]);
        const auto suffix=mode==project::ProjectPackageImportMode::Clone?QString("-copy"):QString{};
        QCOMPARE(result["cadBackground"].toObject()["stationId"].toString(),"station-1"+suffix);QCOMPARE(result["cadBackground"].toObject()["areaId"].toString(),"area-1"+suffix);
        QCOMPARE(result["elements"].toArray()[0].toObject()["equipmentId"].toString(),"device-1"+suffix);
        QCOMPARE(result["elements"].toArray()[0].toObject()["placementStatus"].toString(),QString("provisional"));
        QCOMPARE(result["cadBackground"].toObject()["sourceFileId"].toString(),QString("file-floor1"));
    }
    const auto sanitized=project::ScreenScenePackageCodec::encode(record,project::PackageCoverage::SanitizedTemplate);QVERIFY(!sanitized.isEmpty());
    const auto templateScene=QJsonDocument::fromJson(sanitized).object()["scene"].toObject();QVERIFY(!templateScene.contains("cadBackground"));QVERIFY(!templateScene["elements"].toArray()[0].toObject().contains("equipmentId"));
}
void ScreenSceneTest::cadBackgroundRejectsUncheckedUnsafeAndOversizedInput() {
    QFile file(QFINDTESTDATA("../../contracts/screens/v1/examples/cad-floor.scene.json"));QVERIFY(file.open(QIODevice::ReadOnly));const auto scene=QJsonDocument::fromJson(file.readAll()).object();
    const auto original=scene["cadBackground"].toObject();QVERIFY(screens::validateCadBackground(original));
    for(const auto &field:QStringList{"script","url","svg"}){auto bad=original;bad[field]="untrusted";QVERIFY(!screens::validateCadBackground(bad));}
    auto bad=original;bad["unitsConfirmed"]=false;QVERIFY(!screens::validateCadBackground(bad));bad=original;auto transform=bad["transform"].toObject();transform["scale"]=0;bad["transform"]=transform;QVERIFY(!screens::validateCadBackground(bad));
    bad=original;auto plan=bad["plan"].toObject();auto segment=plan["segments"].toArray()[0].toObject();segment["a"]=QJsonArray{100,100};plan["segments"]=QJsonArray{segment};bad["plan"]=plan;QVERIFY(!screens::validateCadBackground(bad));
    bad=original;plan=bad["plan"].toObject();QJsonArray segments;for(int i=0;i<8001;++i)segments.append(plan["segments"].toArray()[0]);plan["segments"]=segments;bad["plan"]=plan;QVERIFY(!screens::validateCadBackground(bad));
}

void ScreenSceneTest::supportsAllBuiltInSymbolsAndTypedBindings()
{
    auto input = scene();
    QJsonArray elements;
    QStringList kinds{"rectangle", "ellipse", "text", "value", "breaker", "disconnector",
        "transformer", "busbar", "ground", "generator", "motor", "indicator", "wire", "bar", "gauge", "trend"};
    kinds.append(additionalElectricalKinds());
    kinds.append(isometricKinds());
    kinds.append(monitoringKinds());
    kinds.append(stationKinds());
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
    symbolRoundTrip(kind);
}

void ScreenSceneTest::monitoringSymbolsRoundTrip_data()
{
    QTest::addColumn<QString>("kind");
    for (const auto &kind : monitoringKinds()) QTest::newRow(qPrintable(kind)) << kind;
}

void ScreenSceneTest::monitoringSymbolsRoundTrip()
{
    QFETCH(QString, kind);
    symbolRoundTrip(kind);
}

void ScreenSceneTest::stationSymbolsRoundTrip_data()
{
    QTest::addColumn<QString>("kind");
    for (const auto &kind : stationKinds()) QTest::newRow(qPrintable(kind)) << kind;
}

void ScreenSceneTest::stationSymbolsRoundTrip()
{
    QFETCH(QString, kind);
    symbolRoundTrip(kind);
    auto input = scene();
    QJsonObject decoded;
    for (const auto &field : {"script", "url", "svg", "geometry", "action", "control", "terminals"}) {
        auto symbol = element(kind); symbol[field] = "untrusted";
        input["elements"] = QJsonArray{symbol};
        QVERIFY2(!screens::decodeScreenScene(encode(input), &decoded), field);
    }
}

void ScreenSceneTest::secondaryStatesIncludeEveryAuthorizedReferenceAndPreserveMeaning()
{
    auto input = scene();
    auto symbol = element("scWithdrawableBreaker");
    symbol["binding"] = binding();
    QJsonObject statuses;
    int index = 0;
    for (const auto &key : secondaryStatusKeys()) {
        auto stateBinding = binding();
        stateBinding["pointId"] = QStringLiteral("point-%1").arg(++index);
        // Same source in primary and racking is intentionally deduplicated.
        statuses[key] = stateBinding;
    }
    auto racking = statuses["racking"].toObject();
    racking["states"] = QJsonArray{
        QJsonObject{{"value", "work"}, {"color", "#ff4444"}, {"label", "工作"}, {"meaning", "rackedIn"}},
        QJsonObject{{"value", "test"}, {"color", "#ffaa00"}, {"label", "试验"}, {"meaning", "test"}},
        QJsonObject{{"value", "out"}, {"color", "#00cc88"}, {"label", "移出"}, {"meaning", "rackedOut"}}};
    statuses["racking"] = racking;
    symbol["statusBindings"] = statuses;
    input["elements"] = QJsonArray{symbol};
    QJsonObject decoded;
    QString error;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
    const auto refs = screens::screenPointReferences(decoded);
    QCOMPARE(refs.size(), 8);
    QSet<QString> expected;
    for (int point = 1; point <= 8; ++point) expected.insert(QStringLiteral("point-%1/node-1").arg(point));
    for (const auto &ref : refs) QVERIFY(expected.remove(ref.pointId + "/" + ref.nodeId));
    QVERIFY(expected.isEmpty());
    // Equal logical IDs on distinct node assignments are distinct references.
    racking["nodeId"] = "node-2"; statuses["racking"] = racking;
    symbol["statusBindings"] = statuses; input["elements"] = QJsonArray{symbol};
    QVERIFY(screens::decodeScreenScene(encode(input), &decoded));
    QCOMPARE(screens::screenPointReferences(decoded).size(), 9);
    // Secondary-only equipment also enters the shared authorization/reference path.
    symbol.remove("binding"); input["elements"] = QJsonArray{symbol};
    QVERIFY(screens::decodeScreenScene(encode(input), &decoded));
    QCOMPARE(screens::screenPointReferences(decoded).size(), 8);
    for (const auto &meaning : {"open", "closed", "intermediate", "invalid", "earthed", "rackedIn",
             "rackedOut", "test", "active", "inactive"}) {
        auto b = binding(); auto states = b["states"].toArray();
        auto state = states.first().toObject(); state["meaning"] = meaning;
        states[0] = state; b["states"] = states; symbol["binding"] = b;
        input["elements"] = QJsonArray{symbol};
        QVERIFY2(screens::decodeScreenScene(encode(input), &decoded), meaning);
    }
    // Existing scenes remain valid without meaning or statusBindings.
    QVERIFY(screens::decodeScreenScene(encode(scene()), &decoded));
}

void ScreenSceneTest::secondaryStatesRejectUnknownUnsafeAndNonStateBindings()
{
    const auto reject = [](const QJsonObject &symbol) {
        auto input = scene(); input["elements"] = QJsonArray{symbol};
        QJsonObject decoded;
        return !screens::decodeScreenScene(encode(input), &decoded);
    };
    auto symbol = element("scThreePositionSwitch");
    symbol["statusBindings"] = QJsonArray{binding()}; QVERIFY(reject(symbol));
    symbol["statusBindings"] = QJsonObject{{"remoteCommand", binding()}}; QVERIFY(reject(symbol));
    QJsonObject excess;
    for (const auto &key : secondaryStatusKeys()) excess[key] = binding();
    excess["script"] = binding(); symbol["statusBindings"] = excess; QVERIFY(reject(symbol));
    for (const auto &badBinding : {QJsonValue(false), QJsonValue("point-1"), QJsonValue(QJsonObject{})}) {
        symbol["statusBindings"] = QJsonObject{{"trip", badBinding}}; QVERIFY(reject(symbol));
    }
    for (const auto &field : {"property", "nodeId", "pointId", "states", "expression", "action"}) {
        auto b = binding();
        if (field == QStringLiteral("property")) b[field] = "value";
        else if (field == QStringLiteral("nodeId")) b.remove(field);
        else if (field == QStringLiteral("pointId")) b[field] = "invalid id";
        else if (field == QStringLiteral("states")) b[field] = QJsonObject{};
        else b[field] = "run()";
        symbol["statusBindings"] = QJsonObject{{"trip", b}};
        QVERIFY2(reject(symbol), field);
    }
    for (const auto &meaning : {QJsonValue("command"), QJsonValue(""), QJsonValue(1), QJsonValue(QJsonObject{})}) {
        auto b = binding(); auto states = b["states"].toArray();
        auto state = states.first().toObject(); state["meaning"] = meaning;
        states[0] = state; b["states"] = states;
        symbol["statusBindings"] = QJsonObject{{"trip", b}}; QVERIFY(reject(symbol));
        symbol.remove("statusBindings"); symbol["binding"] = b; QVERIFY(reject(symbol));
    }
}

void ScreenSceneTest::secondaryBindingsShareTheSceneSourceCapacity()
{
    auto input = scene();
    QJsonArray elements;
    for (int index = 1; index <= 31; ++index) {
        auto symbol = element(); symbol["id"] = QStringLiteral("symbol-%1").arg(index);
        auto b = binding(); b["pointId"] = QStringLiteral("point-%1").arg(index);
        symbol["binding"] = b; elements.append(symbol);
    }
    auto last = element("scWithdrawableBreaker"); last["id"] = "secondary-only";
    auto b = binding(); b["pointId"] = "point-32";
    last["statusBindings"] = QJsonObject{{"racking", b}, {"trip", binding()}};
    elements.append(last); input["elements"] = elements;
    QJsonObject decoded;
    QString error;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(screens::screenPointReferences(decoded).size(), 32);
    b["pointId"] = "point-33";
    last["statusBindings"] = QJsonObject{{"racking", b}, {"trip", binding()}};
    // Add primary point-32 so the secondary source crosses the shared limit.
    auto primary = binding(); primary["pointId"] = "point-32"; last["binding"] = primary;
    elements[elements.size() - 1] = last; input["elements"] = elements;
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded, &error));
    QVERIFY(error.contains("32"));
    const screens::ScreenSceneRecord excess{"project-1", "revision-1", "main", 1, encode(input)};
    QVERIFY(project::ScreenScenePackageCodec::encode(excess, project::PackageCoverage::FullProject).isEmpty());
}

void ScreenSceneTest::secondaryBindingsRoundTripAllPackageModes()
{
    auto input = scene();
    auto symbol = element("scWithdrawableBreaker");
    symbol["binding"] = binding();
    auto trip = binding(); trip["pointId"] = "trip-point"; trip["nodeId"] = "trip-node";
    auto states = trip["states"].toArray();
    auto active = states.first().toObject(); active["meaning"] = "active";
    states[0] = active; trip["states"] = states;
    auto racking = binding(); racking["pointId"] = "racking-point"; racking["nodeId"] = "racking-node";
    symbol["statusBindings"] = QJsonObject{{"trip", trip}, {"racking", racking}};
    auto only = element("scFirePanel"); only["id"] = "secondary-only";
    only["statusBindings"] = QJsonObject{{"alarm", trip}};
    input["elements"] = QJsonArray{symbol, only};
    const screens::ScreenSceneRecord source{"project-1", "revision-1", "main", 8, encode(input)};
    project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-2"));
    QVERIFY(rewrites.add(u"projectRevision", u"revision-1", u"revision-2"));
    QVERIFY(rewrites.add(u"screen", u"main", u"main-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-1", u"point-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"trip-point", u"trip-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"racking-point", u"racking-copy"));
    QString error;
    for (const auto coverage : {project::PackageCoverage::FullProject, project::PackageCoverage::FullBackup,
             project::PackageCoverage::SanitizedTemplate}) {
        const auto bytes = project::ScreenScenePackageCodec::encode(source, coverage);
        QVERIFY(!bytes.isEmpty());
        if (coverage == project::PackageCoverage::SanitizedTemplate) {
            QVERIFY(!bytes.contains("trip-node")); QVERIFY(!bytes.contains("racking-node"));
            QVERIFY(!bytes.contains("node-1"));
        }
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QVERIFY2(project::ScreenScenePackageCodec::decode(bytes, mode, rewrites, &restored, &error), qPrintable(error));
            auto expected = input;
            auto elements = expected["elements"].toArray();
            const auto rewriteBinding = [&](QJsonObject b) {
                if (coverage == project::PackageCoverage::SanitizedTemplate
                    || mode != project::ProjectPackageImportMode::BackupRestore) b["nodeId"] = "unassigned";
                if (mode == project::ProjectPackageImportMode::Clone)
                    b["pointId"] = rewrites.rewrite(u"logicalPoint", b["pointId"].toString());
                return b;
            };
            for (qsizetype index = 0; index < elements.size(); ++index) {
                auto e = elements[index].toObject();
                if (e.contains("binding")) e["binding"] = rewriteBinding(e["binding"].toObject());
                auto statuses = e["statusBindings"].toObject();
                for (auto it = statuses.begin(); it != statuses.end(); ++it)
                    it.value() = rewriteBinding(it.value().toObject());
                e["statusBindings"] = statuses; elements[index] = e;
            }
            expected["elements"] = elements;
            if (mode == project::ProjectPackageImportMode::Clone) {
                expected["projectId"] = "project-2"; expected["screenId"] = "main-copy";
            }
            QCOMPARE(QJsonDocument::fromJson(restored.sceneJson).object(), expected);
            QCOMPARE(screens::screenPointReferences(expected).size(), 3);
        }
        // An otherwise complete clone map cannot skip a secondary-only point.
        project::ReferenceRewriteMap incomplete;
        QVERIFY(incomplete.add(u"project", u"project-1", u"project-2"));
        QVERIFY(incomplete.add(u"projectRevision", u"revision-1", u"revision-2"));
        QVERIFY(incomplete.add(u"screen", u"main", u"main-copy"));
        QVERIFY(incomplete.add(u"logicalPoint", u"point-1", u"point-copy"));
        screens::ScreenSceneRecord restored;
        QVERIFY(!project::ScreenScenePackageCodec::decode(bytes, project::ProjectPackageImportMode::Clone,
            incomplete, &restored, &error));
        QVERIFY(error.contains("附加状态"));
    }
}

void ScreenSceneTest::symbolRoundTrip(const QString &kind)
{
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

void ScreenSceneTest::navigationAcceptsOnlyExplicitStaticGroups()
{
    auto input = navigationScene(32);
    auto elements = input["elements"].toArray();
    auto label = elements[2].toObject();
    label["text"] = QStringLiteral("😀").repeated(32); // Exactly 64 UTF-16 code units.
    elements[2] = label;
    input["elements"] = elements;
    QJsonObject decoded;
    QString error;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
    QCOMPARE(screens::screenPointReferences(decoded).size(), 1);

    // An ordinary graphic group gets no navigation semantics without the
    // explicit scene metadata, even when some members carry ordinary links.
    input.remove("navigation");
    auto background = elements[1].toObject();
    background["kind"] = "breaker";
    background["binding"] = binding();
    elements[1] = background;
    input["elements"] = elements;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
}

void ScreenSceneTest::navigationRejectsUnsafeOrAmbiguousGroups_data()
{
    QTest::addColumn<QString>("scenario");
    for (const auto *scenario : {"null-navigation", "array-navigation", "missing-placement",
             "unknown-field", "wrong-placement", "invalid-group", "missing-group",
             "forbidden-kind", "missing-link", "invalid-link", "primary-binding",
             "null-primary-binding", "empty-status-bindings", "null-status-bindings",
             "binding-slot", "null-binding-slot", "missing-label", "blank-label",
             "long-label", "long-unicode-label", "duplicate-label", "too-many-targets"})
        QTest::newRow(scenario) << QString::fromLatin1(scenario);
}

void ScreenSceneTest::navigationRejectsUnsafeOrAmbiguousGroups()
{
    QFETCH(QString, scenario);
    auto input = navigationScene(scenario == "too-many-targets" ? 33 : 2);
    auto navigation = input["navigation"].toObject();
    auto elements = input["elements"].toArray();
    auto background = elements[1].toObject();
    auto label = elements[2].toObject();
    if (scenario == "missing-placement") navigation.remove("placement");
    else if (scenario == "unknown-field") navigation["url"] = "https://example.invalid";
    else if (scenario == "wrong-placement") navigation["placement"] = "top";
    else if (scenario == "invalid-group") navigation["groupId"] = "bad/group";
    else if (scenario == "missing-group") navigation["groupId"] = "absent-group";
    else if (scenario == "forbidden-kind") background["kind"] = "indicator";
    else if (scenario == "missing-link") background.remove("linkScreenId");
    else if (scenario == "invalid-link") background["linkScreenId"] = "bad/link";
    else if (scenario == "primary-binding") background["binding"] = binding();
    else if (scenario == "null-primary-binding") background["binding"] = QJsonValue::Null;
    else if (scenario == "empty-status-bindings") background["statusBindings"] = QJsonObject{};
    else if (scenario == "null-status-bindings") background["statusBindings"] = QJsonValue::Null;
    else if (scenario == "binding-slot") background["bindingSlot"] = QJsonObject{
        {"key", "status"}, {"label", "设备状态"}, {"property", "state"}, {"unit", ""}, {"decimals", 0}};
    else if (scenario == "null-binding-slot") background["bindingSlot"] = QJsonValue::Null;
    else if (scenario == "missing-label") label["kind"] = "rectangle";
    else if (scenario == "blank-label") label["text"] = " \t ";
    else if (scenario == "long-label") label["text"] = QString(65, QChar(u'站'));
    else if (scenario == "long-unicode-label") label["text"] = QStringLiteral("😀").repeated(33);
    elements[1] = background;
    elements[2] = label;
    if (scenario == "duplicate-label") {
        label["id"] = "duplicate-nav-label";
        elements.append(label);
    }
    input["elements"] = elements;
    input["navigation"] = navigation;
    if (scenario == "null-navigation") input["navigation"] = QJsonValue::Null;
    else if (scenario == "array-navigation") input["navigation"] = QJsonArray{};
    QJsonObject decoded;
    QString error;
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded, &error));
    QVERIFY(!error.isEmpty());
}

void ScreenSceneTest::navigationRoundTripsEveryPackageMode()
{
    const auto input = navigationScene();
    const screens::ScreenSceneRecord source{"project-1", "revision-1", "main", 7, encode(input)};
    project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-copy"));
    QVERIFY(rewrites.add(u"projectRevision", u"revision-1", u"revision-copy"));
    QVERIFY(rewrites.add(u"screen", u"main", u"main-copy"));
    QVERIFY(rewrites.add(u"screen", u"detail-1", u"detail-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-1", u"point-copy"));
    for (const auto coverage : {project::PackageCoverage::FullProject,
             project::PackageCoverage::FullBackup, project::PackageCoverage::SanitizedTemplate}) {
        const auto payload = project::ScreenScenePackageCodec::encode(source, coverage);
        QVERIFY(!payload.isEmpty());
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QString error;
            QVERIFY2(project::ScreenScenePackageCodec::decode(payload, mode, rewrites, &restored, &error), qPrintable(error));
            QVERIFY2(screens::validateScreenSceneRecord(restored, &error), qPrintable(error));
            const auto actual = QJsonDocument::fromJson(restored.sceneJson).object();
            // Outer graphic group IDs are scene-local and are preserved by the
            // existing codec; navigation must retain that exact local identity.
            QCOMPARE(actual["navigation"], input["navigation"]);
            const auto elements = actual["elements"].toArray();
            for (qsizetype index = 1; index < elements.size(); ++index) {
                const auto member = elements[index].toObject();
                QCOMPARE(member["groupId"], actual["navigation"].toObject()["groupId"]);
                const auto expected = mode == project::ProjectPackageImportMode::Clone
                    ? (index < 3 ? QStringLiteral("main-copy") : QStringLiteral("detail-copy"))
                    : input["elements"].toArray()[index].toObject()["linkScreenId"].toString();
                QCOMPARE(member["linkScreenId"].toString(), expected);
            }
            if (mode == project::ProjectPackageImportMode::Clone) {
                QCOMPARE(restored.screenId, QStringLiteral("main-copy"));
                screens::ScreenSceneRecord repeated;
                QVERIFY(project::ScreenScenePackageCodec::decode(payload, mode, rewrites, &repeated));
                QCOMPARE(repeated.sceneJson, restored.sceneJson);
            }
            QCOMPARE(restored.rowVersion, coverage == project::PackageCoverage::SanitizedTemplate
                || mode != project::ProjectPackageImportMode::BackupRestore ? quint64(1) : source.rowVersion);
        }
    }
    // The metadata introduces no parallel target reference: an absent rewrite
    // for an existing link still rejects the clone through the original codec.
    project::ReferenceRewriteMap incomplete;
    QVERIFY(incomplete.add(u"project", u"project-1", u"project-copy"));
    QVERIFY(incomplete.add(u"projectRevision", u"revision-1", u"revision-copy"));
    QVERIFY(incomplete.add(u"screen", u"main", u"main-copy"));
    QVERIFY(incomplete.add(u"logicalPoint", u"point-1", u"point-copy"));
    screens::ScreenSceneRecord restored;
    QVERIFY(!project::ScreenScenePackageCodec::decode(
        project::ScreenScenePackageCodec::encode(source, project::PackageCoverage::FullProject),
        project::ProjectPackageImportMode::Clone, incomplete, &restored));
}

void ScreenSceneTest::fillGradientsRemainDisplayOnlyAndRoundTripEveryPackageMode()
{
    auto input = scene();
    auto elements = input["elements"].toArray();
    for (const auto *kind : {"rectangle", "roundRectangle", "polygon", "ellipse"}) {
        for (const auto *direction : {"vertical", "horizontal", "diagonal"}) {
            auto symbol = element(QString::fromLatin1(kind));
            symbol["id"] = QStringLiteral("gradient-%1-%2").arg(QString::fromLatin1(kind), QString::fromLatin1(direction));
            symbol["fill"] = "#102c4b";
            symbol["fillGradient"] = QJsonObject{{"direction", direction}, {"from", "#215A8C"}, {"to", "#07172d"}};
            elements.append(symbol);
        }
    }
    input["elements"] = elements;
    QJsonObject decoded;
    QString error;
    QVERIFY2(screens::decodeScreenScene(encode(input), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded, input);
    QCOMPARE(screens::screenPointReferences(decoded).size(), 1);

    // Gradients do not prohibit an existing typed binding or create a source;
    // the renderer must continue to use that binding's runtime state colors.
    auto bound = input;
    auto boundElements = elements;
    auto boundShape = boundElements[1].toObject();
    boundShape["binding"] = binding();
    boundElements[1] = boundShape;
    bound["elements"] = boundElements;
    QVERIFY2(screens::decodeScreenScene(encode(bound), &decoded, &error), qPrintable(error));
    QCOMPARE(screens::screenPointReferences(decoded).size(), 1);

    const screens::ScreenSceneRecord source{"project-1", "revision-1", "main", 7, encode(input)};
    project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-copy"));
    QVERIFY(rewrites.add(u"projectRevision", u"revision-1", u"revision-copy"));
    QVERIFY(rewrites.add(u"screen", u"main", u"main-copy"));
    QVERIFY(rewrites.add(u"logicalPoint", u"point-1", u"point-copy"));
    for (const auto coverage : {project::PackageCoverage::FullProject,
             project::PackageCoverage::FullBackup, project::PackageCoverage::SanitizedTemplate}) {
        const auto payload = project::ScreenScenePackageCodec::encode(source, coverage);
        QVERIFY(!payload.isEmpty());
        for (const auto mode : {project::ProjectPackageImportMode::BackupRestore,
                 project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
            screens::ScreenSceneRecord restored;
            QVERIFY2(project::ScreenScenePackageCodec::decode(payload, mode, rewrites, &restored, &error), qPrintable(error));
            QVERIFY2(screens::validateScreenSceneRecord(restored, &error), qPrintable(error));
            const auto actual = QJsonDocument::fromJson(restored.sceneJson).object()["elements"].toArray();
            QCOMPARE(actual.size(), elements.size());
            for (qsizetype index = 1; index < elements.size(); ++index)
                QCOMPARE(actual[index], elements[index]);
        }
    }
}

void ScreenSceneTest::fillGradientsRejectUnsafeShapesAndPayloads_data()
{
    QTest::addColumn<QJsonObject>("symbol");
    const QJsonObject gradient{{"direction", "vertical"}, {"from", "#215a8c"}, {"to", "#07172d"}};
    const auto add = [](const QString &name, const QJsonObject &symbol) {
        QTest::newRow(name.toUtf8().constData()) << symbol;
    };
    for (const auto *kind : {"text", "value", "indicator", "breaker", "wire", "arc", "scGateway"}) {
        auto symbol = element(QString::fromLatin1(kind));
        symbol["fillGradient"] = gradient;
        add(QStringLiteral("unsupported-%1").arg(QString::fromLatin1(kind)), symbol);
    }
    auto shape = element("rectangle");
    for (const auto &value : {QJsonValue(QJsonValue::Null), QJsonValue(QJsonArray{}), QJsonValue("url(#external)")}) {
        shape["fillGradient"] = value;
        add(QStringLiteral("wrong-type-%1").arg(int(value.type())), shape);
    }
    for (const auto *field : {"direction", "from", "to"}) {
        auto bad = gradient;
        bad.remove(QString::fromLatin1(field));
        shape["fillGradient"] = bad;
        add(QStringLiteral("missing-%1").arg(QString::fromLatin1(field)), shape);
    }
    auto extra = gradient;
    extra["url"] = "https://example.invalid/style";
    shape["fillGradient"] = extra;
    add("unknown-field", shape);
    for (const auto &value : {QJsonValue("radial"), QJsonValue("VERTICAL"), QJsonValue(true)}) {
        auto bad = gradient;
        bad["direction"] = value;
        shape["fillGradient"] = bad;
        add(QStringLiteral("direction-%1-%2").arg(int(value.type())).arg(value.toString()), shape);
    }
    for (const auto *field : {"from", "to"}) {
        int index = 0;
        for (const auto &value : {QJsonValue("none"), QJsonValue("#fff"), QJsonValue("#ffffff80"),
                 QJsonValue("#12zz34"), QJsonValue("url(#resource)"), QJsonValue("red"), QJsonValue(123456)}) {
            auto bad = gradient;
            bad[QString::fromLatin1(field)] = value;
            shape["fillGradient"] = bad;
            add(QStringLiteral("color-%1-%2").arg(QString::fromLatin1(field)).arg(index++), shape);
        }
    }
    shape["fillGradient"] = gradient;
    shape.remove("fill");
    add("missing-solid-fallback", shape);
}

void ScreenSceneTest::fillGradientsRejectUnsafeShapesAndPayloads()
{
    QFETCH(QJsonObject, symbol);
    auto input = scene();
    input["elements"] = QJsonArray{symbol};
    QJsonObject decoded;
    QString error;
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded, &error));
    QVERIFY(!error.isEmpty());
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
    for (const auto &scenario : {"real-binding", "real-status-binding", "empty-status-bindings", "screen-link", "script", "path", "nested-template",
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
    else if (scenario == "real-status-binding") first["statusBindings"] = QJsonObject{{"trip", binding()}};
    else if (scenario == "empty-status-bindings") first["statusBindings"] = QJsonObject{};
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

void ScreenSceneTest::monitoringSymbolsRejectUnsafeFields_data()
{
    QTest::addColumn<QString>("kind");
    for (const auto &kind : monitoringKinds()) QTest::newRow(qPrintable(kind)) << kind;
}

void ScreenSceneTest::monitoringSymbolsRejectUnsafeFields()
{
    QFETCH(QString, kind);
    auto input = scene();
    QJsonObject decoded;
    for (const auto &field : {"svg", "markup", "html", "geometry", "script", "onclick", "url",
             "href", "src", "modelUrl", "gltf", "glb", "z", "action", "control", "terminals"}) {
        auto symbol = element(kind); symbol[field] = "untrusted";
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
        auto component = componentTemplate(); component["elements"] = QJsonArray{symbol};
        input["elements"] = QJsonArray{}; input["componentTemplates"] = QJsonArray{component};
        QVERIFY2(!screens::decodeScreenScene(encode(input), &decoded), field);
        input.remove("componentTemplates");
    }
    auto symbol = element(kind); symbol["templateVersion"] = 2;
    input["elements"] = QJsonArray{symbol};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
}

void ScreenSceneTest::monitoringConfigurationsAreBounded_data()
{
    QTest::addColumn<QJsonObject>("symbol");
    const auto add = [](const QString &label, const QJsonObject &symbol) {
        QTest::newRow(qPrintable(label)) << symbol;
    };
    for (const auto &kind : monitoringKinds()) {
        const auto valid = element(kind);
        for (const auto &field : {"range", "zones", "points", "flow", "arc", "cornerRadius"}) {
            // Required type-specific fields cannot disappear; every other configuration
            // is rejected on types that do not declare it. Optional zones may disappear.
            auto bad = valid;
            if (bad.contains(field)) {
                if (QString::fromLatin1(field) == QStringLiteral("zones")) continue;
                bad.remove(field);
            } else if (QString::fromLatin1(field) == QStringLiteral("zones")) {
                bad[field] = QJsonObject{{"warning", 70}, {"danger", 90}};
            } else if (QString::fromLatin1(field) == QStringLiteral("range")) {
                bad[field] = QJsonObject{{"minimum", 0}, {"maximum", 100}};
            } else if (QString::fromLatin1(field) == QStringLiteral("points")) {
                bad[field] = QJsonArray{QJsonObject{{"x", 0}, {"y", 0}}, QJsonObject{{"x", 1}, {"y", 1}}};
            } else if (QString::fromLatin1(field) == QStringLiteral("flow")) {
                bad[field] = QJsonObject{{"mode", "value"}, {"animated", false}};
            } else if (QString::fromLatin1(field) == QStringLiteral("arc")) {
                bad[field] = QJsonObject{{"startAngle", 0}, {"spanAngle", 180}};
            } else bad[field] = 12;
            add(kind + "-wrong-or-missing-" + field, bad);
        }
        if (valid.contains("range")) {
            const QList<QJsonObject> ranges{
                {{"minimum", 10}, {"maximum", 10}}, {{"minimum", 100}, {"maximum", 0}},
                {{"minimum", -1e12 - 1}, {"maximum", 100}}, {{"minimum", 0}, {"maximum", 1e12 + 1}},
                {{"minimum", std::numeric_limits<double>::quiet_NaN()}, {"maximum", 100}},
                {{"minimum", 0}, {"maximum", std::numeric_limits<double>::infinity()}},
                {{"minimum", "0"}, {"maximum", 100}}, {{"minimum", 0}},
                {{"minimum", 0}, {"maximum", 100}, {"script", "run()"}}};
            for (qsizetype index = 0; index < ranges.size(); ++index) {
                auto bad = valid; bad["range"] = ranges[index];
                add(kind + "-range-" + QString::number(index), bad);
            }
        }
        if (valid.contains("zones")) {
            const QList<QJsonObject> zones{
                {{"warning", 80}, {"danger", 80}}, {{"warning", 90}, {"danger", 70}},
                {{"warning", -1}, {"danger", 90}}, {{"warning", 70}, {"danger", 101}},
                {{"warning", -1e12 - 1}, {"danger", 90}}, {{"warning", 70}, {"danger", 1e12 + 1}},
                {{"warning", std::numeric_limits<double>::quiet_NaN()}, {"danger", 90}},
                {{"warning", 70}, {"danger", std::numeric_limits<double>::infinity()}},
                {{"warning", "70"}, {"danger", 90}}, {{"warning", 70}},
                {{"warning", 70}, {"danger", 90}, {"colorExpression", "eval()"}}};
            for (qsizetype index = 0; index < zones.size(); ++index) {
                auto bad = valid; bad["zones"] = zones[index];
                add(kind + "-zones-" + QString::number(index), bad);
            }
        }
    }
    const QList<QJsonObject> flows{{{"mode", "script()"}, {"animated", true}},
        {{"mode", "forward"}, {"animated", 1}}, {{"mode", "forward"}, {"animated", "true"}},
        {{"mode", "forward"}}, {{"animated", true}},
        {{"mode", "forward"}, {"animated", true}, {"speedExpression", "run()"}}};
    for (qsizetype index = 0; index < flows.size(); ++index) {
        auto bad = element("flowLine"); bad["flow"] = flows[index];
        add("flowLine-mode-" + QString::number(index), bad);
    }
    const QList<QJsonObject> arcs{{{"startAngle", -0.1}, {"spanAngle", 90}},
        {{"startAngle", 360.1}, {"spanAngle", 90}}, {{"startAngle", 0}, {"spanAngle", 0}},
        {{"startAngle", 0}, {"spanAngle", -360.1}}, {{"startAngle", 0}, {"spanAngle", 360.1}},
        {{"startAngle", "0"}, {"spanAngle", 90}}, {{"startAngle", 0}},
        {{"startAngle", 0}, {"spanAngle", std::numeric_limits<double>::infinity()}},
        {{"startAngle", 0}, {"spanAngle", 90}, {"path", "M0 0"}}};
    for (qsizetype index = 0; index < arcs.size(); ++index) {
        auto bad = element("arc"); bad["arc"] = arcs[index];
        add("arc-angles-" + QString::number(index), bad);
    }
    const QList<QJsonValue> radii{-0.1, 50.1, "12", QJsonValue::Null,
        std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()};
    for (qsizetype index = 0; index < radii.size(); ++index) {
        auto bad = element("roundRectangle"); bad["cornerRadius"] = radii[index];
        add("roundRectangle-radius-" + QString::number(index), bad);
    }
    for (const auto count : {2, 65}) {
        auto bad = element("polygon"); QJsonArray points;
        for (int index = 0; index < count; ++index) points.append(QJsonObject{{"x", index % 48}, {"y", index % 80}});
        bad["points"] = points; add("polygon-count-" + QString::number(count), bad);
    }
    const QList<QJsonObject> coordinates{{{"x", -0.1}, {"y", 0}}, {{"x", 48.1}, {"y", 0}},
        {{"x", 0}, {"y", -0.1}}, {{"x", 0}, {"y", 80.1}}, {{"x", "0"}, {"y", 0}},
        {{"x", 0}}, {{"x", 0}, {"y", 0}, {"z", 0}},
        {{"x", std::numeric_limits<double>::quiet_NaN()}, {"y", 0}},
        {{"x", 0}, {"y", std::numeric_limits<double>::infinity()}}};
    for (qsizetype index = 0; index < coordinates.size(); ++index) {
        auto bad = element("polygon"); auto points = bad["points"].toArray();
        points[0] = coordinates[index]; bad["points"] = points;
        add("polygon-coordinate-" + QString::number(index), bad);
    }
}

void ScreenSceneTest::monitoringConfigurationsAreBounded()
{
    QFETCH(QJsonObject, symbol);
    auto input = scene(); input["elements"] = QJsonArray{symbol};
    QJsonObject decoded;
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
    const screens::ScreenSceneRecord unsafe{"project-1", "revision-1", "main", 1, encode(input)};
    QVERIFY(project::ScreenScenePackageCodec::encode(unsafe, project::PackageCoverage::FullProject).isEmpty());
    auto component = componentTemplate(); component["elements"] = QJsonArray{symbol};
    input["elements"] = QJsonArray{}; input["componentTemplates"] = QJsonArray{component};
    QVERIFY(!screens::decodeScreenScene(encode(input), &decoded));
}

void ScreenSceneTest::monitoringConfigurationBoundaryValuesRemainValid()
{
    auto input = scene(); QJsonObject decoded; QString error;
    const auto valid = [&](const QJsonObject &symbol) {
        input["elements"] = QJsonArray{symbol};
        return screens::decodeScreenScene(encode(input), &decoded, &error);
    };
    for (const auto &mode : {"forward", "reverse", "both", "value"})
        for (const auto animated : {false, true}) {
            auto symbol = element("flowLine"); symbol["flow"] = QJsonObject{{"mode", mode}, {"animated", animated}};
            QVERIFY2(valid(symbol), qPrintable(error));
        }
    for (const auto start : {0.0, 360.0}) for (const auto span : {-360.0, -0.1, 0.1, 360.0}) {
        auto symbol = element("arc"); symbol["arc"] = QJsonObject{{"startAngle", start}, {"spanAngle", span}};
        QVERIFY2(valid(symbol), qPrintable(error));
    }
    for (const auto radius : {0.0, 50.0}) {
        auto symbol = element("roundRectangle"); symbol["cornerRadius"] = radius;
        QVERIFY2(valid(symbol), qPrintable(error));
    }
    for (const auto &kind : {"thermometer", "liquidLevel", "dialGauge", "comparisonColumn"}) {
        auto symbol = element(kind); symbol["range"] = QJsonObject{{"minimum", -1e12}, {"maximum", 1e12}};
        if (symbol.contains("zones")) {
            symbol["zones"] = QJsonObject{{"warning", -1e12}, {"danger", 1e12}};
            QVERIFY2(valid(symbol), qPrintable(error));
            symbol.remove("zones");
        }
        QVERIFY2(valid(symbol), qPrintable(error));
    }
    auto polygon = element("polygon"); QJsonArray polygonPoints;
    for (int index = 0; index < 64; ++index)
        polygonPoints.append(QJsonObject{{"x", index % 2 ? 48 : 0}, {"y", index % 3 ? 80 : 0}});
    polygon["points"] = polygonPoints; QVERIFY2(valid(polygon), qPrintable(error));
    auto wire = element("wire"); QJsonArray wirePoints;
    for (int index = 0; index < 128; ++index)
        wirePoints.append(QJsonObject{{"x", index % 2 ? 100000 : -100000}, {"y", index % 3 ? 100000 : -100000}});
    wire["points"] = wirePoints; QVERIFY2(valid(wire), qPrintable(error));
    wirePoints.append(QJsonObject{{"x", 0}, {"y", 0}}); wire["points"] = wirePoints;
    QVERIFY(!valid(wire));
}

QTEST_GUILESS_MAIN(ScreenSceneTest)
#include "test_screen_scene.moc"
