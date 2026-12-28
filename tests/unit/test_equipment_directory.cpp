#include "powercommscada/equipment/EquipmentDirectory.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTest>

using namespace powercommscada::equipment;

namespace {
EquipmentDirectory sample()
{
    EquipmentDirectory result;
    result.projectId = QStringLiteral("project-1");
    result.stations.append({"station-1", QStringLiteral("变电站"), "STA", ""});
    result.stations.append({"station-2", QStringLiteral("控制楼"), "BUILDING", ""});
    result.areas.append({"voltage", "station-1", "", AreaType::VoltageLevel, "110kV", "110", "", 0});
    result.areas.append({"bay", "station-1", "voltage", AreaType::Bay, QStringLiteral("1号间隔"), "1", "", 0});
    result.areas.append({"room", "station-2", "", AreaType::Room, QStringLiteral("控制室"), "1", "", 0});
    Equipment breaker;
    breaker.equipmentId = "breaker-1";
    breaker.stationId = "station-1";
    breaker.areaId = "bay";
    breaker.name = QStringLiteral("101断路器");
    breaker.category = "breaker";
    breaker.code = "101";
    breaker.pointSlots.append({"position", QStringLiteral("位置"), {PointSemantic::DoublePoint}, "", true});
    breaker.pointBindings.append({"binding-1", "position", "point-1"});
    result.equipment.append(breaker);
    return result;
}

QByteArray json(const QJsonObject &object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }

AttributeDefinition attribute(const QString &id, AttributeType type)
{
    AttributeDefinition value;
    value.attributeId = id;
    value.name = id;
    value.type = type;
    value.required = true;
    return value;
}
}  // namespace

class EquipmentDirectoryTest final : public QObject
{
    Q_OBJECT
private slots:
    void primaryWiringExampleUsesDirectoryLocalIds();
    void primaryWiringIsOptionalAndRoundTripsExplicitOpenEnds();
    void primaryWiringValidatesDirectoryScopeAndPhysicalPins();
    void primaryWiringRejectsMalformedDataAtomically();
    void schemeSnapshotsValidateOwnersAndRetainManualEdits();
    void projectTemplateVersionsKeepTypedClosureAndRejectTampering();
    void pinnedTemplatesValidateStableRolesAndExactPolarity();
    void densityTemplatePreservesSourceUnitsAndRejectsConcentration();
    void millimetreLevelKeepsUnitAndRejectsMetres();
    void auxiliaryMonitoringChecksTopologyPolarityAndReadiness();
    void fireReadOnlyAllowsProvidedRolesWithoutFabricatedSummary();
    void auxiliaryMonitoringRejectsMalformedAndPreservesOutput();
    void auxiliarySpatialPinsAreStationLocalAndCategorySpecific();
    void auxiliarySpatialCatalogAcceptsEveryDeclaredAssociation();
    void auxiliarySpatialRestrictsProfilesAndScenes();
    void auxiliarySpatialRejectsMalformedPinsAtomically();
    void emptyLegacyDirectoryHasExplicitSchema();
    void auxiliaryPresentationIsExplicitBoundedAndBackwardCompatible();
    void identifiersUseStrict64CharacterAsciiBoundaries();
    void mixedElectricalAndAuxiliaryTreeRoundTrips();
    void rejectsCyclesOrphansCrossStationAndDepth();
    void normalizedCodesUseTheirDeclaredContainer();
    void supportsLosslessTypedAttributesAndReferences();
    void rejectsNumericCoercionAndInvalidConstraints();
    void rejectsInvalidDatesEnumsAndWrongTypedValues();
    void pendingAllowsMissingButReadyChecksRequiredData();
    void rejectsUnknownFieldsAndMalformedShapesAtomically();
    void bindingIsSingleValueAndDoesNotDeduplicatePoints();
    void enforcesAllBudgets();
    void validatesRecordOwnershipDigestAndReceipt();
};

void EquipmentDirectoryTest::primaryWiringExampleUsesDirectoryLocalIds()
{
    QFile file(QFINDTESTDATA("../../contracts/equipment/v1/primary-wiring.example.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto json = file.readAll();
    EquipmentDirectory directory;
    QString error;
    QVERIFY2(decodeEquipmentDirectory(json, &directory, &error), qPrintable(error));
    QCOMPARE(equipmentDirectoryToJson(directory), QJsonDocument::fromJson(json).object());
    QVERIFY(directory.primaryWiring);
    QCOMPARE(directory.primaryWiring->devices.size(), 3);
    QCOMPARE(directory.primaryWiring->nodes.size(), 3);
    QVERIFY(equipmentPointReferences(directory).isEmpty());
}

namespace {
EquipmentDirectory primarySample()
{
    auto directory = sample();
    directory.primaryWiring = PrimaryWiring{
        {{"bus", "station-1", "Ⅰ段母线", "busbar", 110000},
         {"tap", "station-1", "分支", "junction", 110000}},
        {{"breaker-1", "breaker", {{"load", 2, "负荷侧", "tap"}, {"line", 1, "母线侧", "bus"}}}}};
    return directory;
}
}

void EquipmentDirectoryTest::primaryWiringIsOptionalAndRoundTripsExplicitOpenEnds()
{
    auto directory = sample();
    QVERIFY(!equipmentDirectoryToJson(directory).contains("primaryWiring"));
    directory.primaryWiring.emplace();
    EquipmentDirectory result;
    QString reason;
    QVERIFY(decodeEquipmentDirectory(encodeEquipmentDirectory(directory), &result));
    QVERIFY(result.primaryWiring && result.primaryWiring->nodes.isEmpty());
    directory = primarySample();
    auto &wiring = *directory.primaryWiring;
    auto &device = wiring.devices.first();
    wiring.nodes.last().voltageV = 10000;
    device.kind = "threeWindingTransformer";
    device.terminals.append({"tertiary", 3, "未接入", ""});
    const auto payload = encodeEquipmentDirectory(directory);
    QVERIFY2(decodeEquipmentDirectory(payload, &result, &reason), qPrintable(reason));
    QCOMPARE(encodeEquipmentDirectory(result), payload);
    QVERIFY(result.primaryWiring);
    const auto &pins = result.primaryWiring->devices.first().terminals;
    QCOMPARE(pins.first().number, 2);
    QCOMPARE(pins.first().terminalId, QStringLiteral("load"));
    QVERIFY(pins.last().nodeId.isEmpty());
    QCOMPARE(equipmentPointReferences(result).size(), 1);
}

void EquipmentDirectoryTest::schemeSnapshotsValidateOwnersAndRetainManualEdits()
{
    auto source = primarySample();
    auto &wiring = *source.primaryWiring;
    auto &schemes = wiring.schemes.emplace();
    const auto roundTrip = [&] {
        EquipmentDirectory result;
        QString reason;
        const auto object = equipmentDirectoryToJson(source);
        QVERIFY2(decodeEquipmentDirectory(json(object), &result, &reason), qPrintable(reason));
        QCOMPARE(equipmentDirectoryToJson(result), object);
    };
    roundTrip(); // absent and explicit [] have different canonical bytes
    const SchemeDevice breaker{"breaker", "breaker-1", {{"line","bus"}, {"load","tap"}},
                               QVector<SchemeSlot>{{"position","position"}}};
    schemes.append({"plan", "station-1", "double", 2, "双母线", {
        {"f1", "feeder", 2, "出线", 1, 0, {{"end","tap"}}, {breaker}},
        {"b1", "bus", 1, "母线", 0, 1, {{"bus","bus"}}, {}}}});
    // A shared node is legal across schemes. The terminal was disconnected
    // manually and its last generated target still belongs to the first bay.
    schemes.append({"other", "station-1", "single", 1, "另一方案", {schemes.first().bays.last()}});
    wiring.devices.first().terminals.first().nodeId.clear();
    roundTrip();
    schemes.first().bays.first().devices.first().slotRoles->clear();
    roundTrip();
    schemes.first().bays.first().devices.first() = breaker;
    const auto invalid = [&](auto mutate) {
        auto candidate = source;
        auto &list = *candidate.primaryWiring->schemes;
        auto &bay = list.first().bays.first();
        mutate(list, bay, bay.devices.first());
        QVERIFY(!validateEquipmentDirectory(candidate));
        QVERIFY(encodeEquipmentDirectory(candidate).isEmpty());
        auto output = source;
        QVERIFY(!decodeEquipmentDirectory(json(equipmentDirectoryToJson(candidate)), &output));
        QCOMPARE(encodeEquipmentDirectory(output), encodeEquipmentDirectory(source));
    };
    invalid([](auto &s, auto &, auto &) { s.last().instanceId = "plan"; });
    invalid([](auto &s, auto &, auto &) { s.first().templateId = "unknown"; });
    invalid([](auto &s, auto &, auto &) { s.first().version = 1; });
    invalid([](auto &s, auto &, auto &) { s.first().stationId = "station-2"; });
    invalid([](auto &s, auto &b, auto &) { s.last().bays.append(b); s.last().version = 2; });
    invalid([](auto &, auto &b, auto &) { b.bayId = "b1"; });
    invalid([](auto &, auto &b, auto &) { b.kind = "unknown"; });
    invalid([](auto &, auto &b, auto &) { b.spares = 52; });
    invalid([](auto &, auto &b, auto &) { b.nodes.first().nodeId = "bus"; });
    invalid([](auto &, auto &b, auto &) { b.nodes.clear(); });
    invalid([](auto &, auto &, auto &d) { d.equipmentId = "unknown"; });
    invalid([](auto &, auto &, auto &d) { d.terminals.removeLast(); });
    invalid([](auto &, auto &, auto &d) { d.terminals.first().terminalId = "load"; });
    invalid([](auto &, auto &, auto &d) { d.terminals.first().nodeId = "tap"; });
    invalid([](auto &, auto &, auto &d) { d.slotRoles->first().slotId = "unknown"; });
    invalid([](auto &, auto &, auto &d) { d.slotRoles->first().role = "unknown"; });
    invalid([](auto &, auto &, auto &d) { d.slotRoles->append(SchemeSlot{"power","position"}); });
    const auto valid = encodeEquipmentDirectory(source);
    for (const auto &bytes : {QByteArray(valid).replace("\"schemes\":[", "\"schemes\":null,\"extra\":["),
                              QByteArray(valid).replace("\"bayId\":", "\"extra\":1,\"bayId\":"),
                              QByteArray(valid).replace("\"spares\":0", "\"spares\":0.5"),
                              QByteArray(valid).replace("\"role\":\"position\"", "\"role\":false")}) {
        EquipmentDirectory result;
        QVERIFY(!decodeEquipmentDirectory(bytes, &result));
    }
}

void EquipmentDirectoryTest::primaryWiringValidatesDirectoryScopeAndPhysicalPins()
{
    const auto source = primarySample();
    QVERIFY(validateEquipmentDirectory(source));
    const auto invalid = [&](auto mutate) {
        auto directory = source;
        auto &wiring = *directory.primaryWiring;
        mutate(wiring, wiring.devices.first());
        QString reason;
        QVERIFY(!validateEquipmentDirectory(directory, &reason));
        QVERIFY(!reason.isEmpty());
        QVERIFY(encodeEquipmentDirectory(directory).isEmpty());
        EquipmentDirectory output;
        QVERIFY(!decodeEquipmentDirectory(json(equipmentDirectoryToJson(directory)), &output));
    };
    invalid([](auto &w, auto &) { w.nodes[1].stationId = "station-2"; });
    invalid([](auto &w, auto &) { w.nodes[0].stationId = "missing"; });
    invalid([](auto &w, auto &) { w.nodes[1].nodeId = "bus"; });
    invalid([](auto &w, auto &) { w.nodes[0].kind = "source"; });
    invalid([](auto &w, auto &) { w.nodes[0].voltageV = 0; });
    invalid([](auto &w, auto &) { w.nodes[0].voltageV = 2000001; });
    invalid([](auto &w, auto &) { w.nodes[0].voltageV = 10000; });
    invalid([](auto &w, auto &) { w.nodes[0].name = "   "; });
    invalid([](auto &w, auto &) { w.nodes[0].nodeId = "bus\n"; });
    invalid([](auto &w, auto &) { const auto copy = w.devices.first(); w.devices.append(copy); });
    invalid([](auto &, auto &d) { d.kind = "unknown"; });
    invalid([](auto &, auto &d) { d.equipmentId = "other"; });
    invalid([](auto &, auto &d) { d.terminals[0].nodeId = "other"; });
    invalid([](auto &, auto &d) { d.terminals[0].nodeId = "bus"; });
    invalid([](auto &, auto &d) { d.terminals[0].terminalId = "line"; });
    invalid([](auto &, auto &d) { d.terminals[0].number = 1; });
    invalid([](auto &, auto &d) { d.terminals[0].number = 3; });
    invalid([](auto &, auto &d) { d.terminals[0].name = QString(129, QChar('A')); });
    invalid([](auto &, auto &d) { d.terminals.removeLast(); });
    invalid([](auto &, auto &d) { d.kind = "generator"; });
    invalid([](auto &, auto &d) { d.kind = "threeWindingTransformer"; });
    invalid([](auto &w, auto &) { w.nodes.resize(513); });
    invalid([](auto &w, auto &) { w.devices.resize(513); });
}

void EquipmentDirectoryTest::primaryWiringRejectsMalformedDataAtomically()
{
    auto directory = equipmentDirectoryToJson(primarySample());
    const auto valid = directory.value("primaryWiring").toObject();
    const auto reject = [&](const QJsonValue &broken) {
        directory["primaryWiring"] = broken;
        EquipmentDirectory target = sample();
        const auto before = encodeEquipmentDirectory(target);
        QString reason;
        QVERIFY(!decodeEquipmentDirectory(json(directory), &target, &reason));
        QVERIFY(!reason.isEmpty());
        QCOMPARE(encodeEquipmentDirectory(target), before);
    };
    reject(QJsonValue::Null);
    reject(QJsonArray{});
    auto object = valid;
    object["unexpected"] = true;
    reject(object);
    object = valid;
    object["schemaVersion"] = 2;
    reject(object);
    object = valid;
    object.remove("nodes");
    reject(object);
    object = valid;
    auto nodes = object["nodes"].toArray();
    auto bus = nodes.first().toObject();
    bus["voltageV"] = 110000.25;
    nodes[0] = bus;
    object["nodes"] = nodes;
    reject(object);
    object = valid;
    auto breaker = object["devices"].toArray().first().toObject();
    auto pins = breaker["terminals"].toArray();
    const auto original = pins.first().toObject();
    for (const auto &key : {"terminalId", "number", "name", "nodeId", "extra"}) {
        auto pin = original;
        pin[key] = false;
        pins[0] = pin;
        breaker["terminals"] = pins;
        object["devices"] = QJsonArray{breaker};
        reject(object);
    }
}

void EquipmentDirectoryTest::projectTemplateVersionsKeepTypedClosureAndRejectTampering() {
    QCOMPARE(projectTemplateDefinitionDigest(QJsonObject{{"small",1e-6},{"large",1e20},{"name",QString::fromUtf8("中文😀")}}),QStringLiteral("ea4999eb09cc851bd61322538a1d787dd569e318baae7b7e3d5fce0b248c6981"));
    auto d=sample();auto device=equipmentDirectoryToJson(d)["equipment"].toArray()[0].toObject();
    QJsonObject definition{{"schemaVersion",1},{"name","工程模板"},{"category","breaker"},
        {"attributeDefinitions",device["attributeDefinitions"]},{"slots",device["slots"]},
        {"roles",QJsonArray{QJsonObject{{"roleId","position"},{"slotId","position"}}}},{"suggestions",QJsonArray{}}};
    const auto hash=projectTemplateDefinitionDigest(definition);
    d.projectTemplates=QJsonObject{{"schemaVersion",1},{"versions",QJsonArray{QJsonObject{{"templateId","custom-breaker"},{"versionId",hash},{"disabled",false},{"definition",definition}}}}};
    d.equipment[0].projectTemplate=QJsonObject{{"schemaVersion",1},{"templateId","custom-breaker"},{"versionId",hash},{"slots",QJsonArray{QJsonObject{{"definitionId","position"},{"slotId","position"}}}},{"attributes",QJsonArray{}}};
    QString reason;QVERIFY2(validateEquipmentDirectory(d,&reason),qPrintable(reason));
    EquipmentDirectory restored;QVERIFY(decodeEquipmentDirectory(encodeEquipmentDirectory(d),&restored));QCOMPARE(restored.projectTemplates,d.projectTemplates);QCOMPARE(restored.equipment[0].pointBindings[0].pointId,QStringLiteral("point-1"));
    auto corrupt=d;auto library=*corrupt.projectTemplates;auto versions=library["versions"].toArray();auto v=versions[0].toObject();auto changed=definition;changed["name"]="偷偷改写";v["definition"]=changed;versions[0]=v;library["versions"]=versions;corrupt.projectTemplates=library;QVERIFY(!validateEquipmentDirectory(corrupt));
    auto removed=d;removed.projectTemplates.reset();removed.equipment[0].projectTemplate.reset();QVERIFY(!validateProjectTemplateTransition(d,removed));
    auto disabled=d;library=*disabled.projectTemplates;versions=library["versions"].toArray();v=versions[0].toObject();v["disabled"]=true;versions[0]=v;library["versions"]=versions;disabled.projectTemplates=library;QVERIFY(validateProjectTemplateTransition(d,disabled));
    auto adopting=disabled;adopting.equipment[0].equipmentId="new-instance";adopting.equipment[0].code="102";QVERIFY(!validateProjectTemplateTransition(disabled,adopting));
    auto missing=d;auto pin=*missing.equipment[0].projectTemplate;pin["slots"]=QJsonArray{};missing.equipment[0].projectTemplate=pin;QVERIFY(!validateEquipmentDirectory(missing));
}

namespace {
EquipmentDirectory monitoredDirectory() {
    auto d = sample(); d.equipment.clear();
    for (const auto &pair : {qMakePair("controller", "fireController"), qMakePair("detector", "fireDevice"),
                            qMakePair("camera", "camera"), qMakePair("door", "access")}) {
        Equipment e; e.equipmentId = QString::fromLatin1(pair.first); e.name = e.equipmentId;
        e.stationId = "station-1"; e.areaId = "bay"; e.category = "general";
        e.configurationStatus = ConfigurationStatus::Ready;
        e.pointSlots.append({"signal", "renamable", {PointSemantic::SinglePoint}, "", false});
        e.pointBindings.append({e.equipmentId + "-binding", "signal", "point-1"});
        AuxiliaryMonitoring m; m.profileId = QString::fromLatin1(pair.second);
        m.signalBindings.append({m.profileId == "camera" ? "online" : m.profileId == "access" ? "open" : "fire", "signal", false});
        if (m.profileId == "fireDevice") { m.controllerEquipmentId = "controller"; m.circuit = "loop-1"; m.relatedEquipmentIds = {"camera"}; }
        if (m.profileId == "fireDevice" || m.profileId == "access") m.zoneAreaId = "bay";
        e.auxiliaryMonitoring = m; d.equipment.append(e);
    }
    return d;
}
}
void EquipmentDirectoryTest::auxiliaryMonitoringChecksTopologyPolarityAndReadiness() {
    auto d = monitoredDirectory(); QString error;
    QVERIFY2(validateEquipmentDirectory(d, &error), qPrintable(error));
    EquipmentDirectory decoded;
    QVERIFY(decodeEquipmentDirectory(encodeEquipmentDirectory(d), &decoded));
    QVERIFY(decoded.equipment[1].auxiliaryMonitoring->signalBindings[0].activeValue.has_value());
    QCOMPARE(*decoded.equipment[1].auxiliaryMonitoring->signalBindings[0].activeValue, false);
    const auto reject = [&](auto change) { auto invalid = d; change(invalid); return !validateEquipmentDirectory(invalid); };
    QVERIFY(reject([](auto &x) { x.equipment.removeAt(0); }));
    QVERIFY(reject([](auto &x) { x.equipment[0].auxiliaryMonitoring->profileId = "camera"; }));
    QVERIFY(reject([](auto &x) { x.equipment[1].stationId = "station-2"; x.equipment[1].areaId.clear(); }));
    QVERIFY(reject([](auto &x) { x.equipment[1].auxiliaryMonitoring->zoneAreaId = "room"; }));
    QVERIFY(reject([](auto &x) { x.equipment[1].auxiliaryMonitoring->circuit.clear(); }));
    QVERIFY(reject([](auto &x) { x.equipment[1].auxiliaryMonitoring->signalBindings[0].activeValue.reset(); }));
    QVERIFY(reject([](auto &x) { x.equipment[1].pointSlots[0].allowedPointTypes = {PointSemantic::Analog}; }));
    QVERIFY(reject([](auto &x) { x.equipment[1].pointSlots[0].unit = "V"; }));
    QVERIFY(reject([](auto &x) { x.equipment[1].auxiliaryMonitoring->relatedEquipmentIds.append("camera"); }));
    QVERIFY(reject([](auto &x) { x.equipment[1].auxiliaryMonitoring->relatedEquipmentIds = {"door"}; }));
    QVERIFY(reject([](auto &x) { x.equipment[2].auxiliaryMonitoring->relatedEquipmentIds = {"camera"}; }));
    QVERIFY(reject([](auto &x) { x.equipment[2].auxiliaryMonitoring->externalSystemId = "video"; }));
    QVERIFY(reject([](auto &x) { x.equipment[1].pointBindings.clear(); }));
    QVERIFY(reject([](auto &x) { x.equipment[1].auxiliaryMonitoring->signalBindings.append(x.equipment[1].auxiliaryMonitoring->signalBindings[0]); }));
    d.equipment[1].configurationStatus = ConfigurationStatus::Pending;
    d.equipment[1].auxiliaryMonitoring->signalBindings.clear();
    d.equipment[1].auxiliaryMonitoring->controllerEquipmentId.clear();
    d.equipment[1].auxiliaryMonitoring->circuit.clear();
    d.equipment[1].auxiliaryMonitoring->zoneAreaId.clear();
    QVERIFY(validateEquipmentDirectory(d));
}
void EquipmentDirectoryTest::auxiliaryMonitoringRejectsMalformedAndPreservesOutput() {
    const auto d = monitoredDirectory(); auto preserved = sample();
    const auto original = encodeEquipmentDirectory(preserved);
    const auto change = [&](const char *key, QJsonValue value) {
        auto o = equipmentDirectoryToJson(d); auto instances = o["equipment"].toArray();
        auto e = instances[1].toObject(); auto m = e["auxiliaryMonitoring"].toObject();
        m[QLatin1String(key)] = value; e["auxiliaryMonitoring"] = m; instances[1] = e; o["equipment"] = instances;
        return json(o);
    };
    for (const auto &payload : {change("schemaVersion", 2), change("approved", true), change("signals", "bad"),
            change("relatedEquipmentIds", QJsonArray{3}), change("circuit", "loop\n"),
            change("signals", QJsonArray{QJsonObject{{"role", "fire"}, {"slotId", "signal"}, {"activeValue", 0}}})}) {
        QVERIFY(!decodeEquipmentDirectory(payload, &preserved));
        QCOMPARE(encodeEquipmentDirectory(preserved), original);
    }
}

void EquipmentDirectoryTest::auxiliarySpatialPinsAreStationLocalAndCategorySpecific()
{
    auto model = sample();
    auto &item = model.equipment.first();
    item.category = "water";
    const auto legacy = encodeEquipmentDirectory(model);
    QVERIFY(!legacy.contains("auxiliarySpatial"));
    const AuxiliarySpatial pin{item.stationId, "graph_studio.auxiliary.water", "0.1.2",
        QString(64, u'a'), "drain_pump"};
    item.auxiliarySpatial = pin;
    for (const auto &instance : {"level_transmitter", "water_meter", "drain_pump", "motor_valve", "network_pressure"}) {
        item.auxiliarySpatial->instanceId = instance;
        const auto bytes = encodeEquipmentDirectory(model);
        EquipmentDirectory restored;
        QVERIFY(decodeEquipmentDirectory(bytes, &restored));
        QVERIFY(restored.equipment.first().auxiliarySpatial.has_value());
        QCOMPARE(restored.equipment.first().auxiliarySpatial->instanceId, QString::fromLatin1(instance));
        QCOMPARE(encodeEquipmentDirectory(restored), bytes);
        restored.equipment.first().auxiliarySpatial.reset();
        QCOMPARE(encodeEquipmentDirectory(restored), legacy);
    }
    for (const auto &type : QStringList{"pump", "level", "levelMm"}) {
        for (int version : {1, 2}) {
            item.category = "aux." + type + ".v" + QString::number(version);
            item.cardTemplate = CardTemplateInstance{type, version, {}};
            item.auxiliarySpatial->instanceId = type == "pump" ? "drain_pump" : "level_transmitter";
            QVERIFY(validateEquipmentDirectory(model));
            item.auxiliarySpatial->instanceId = type == "pump" ? "level_transmitter" : "drain_pump";
            QVERIFY(!validateEquipmentDirectory(model));
        }
    }
    item.cardTemplate.reset();
    item.auxiliarySpatial = pin;
    item.category = "general";
    QVERIFY(!validateEquipmentDirectory(model));
    item.category = "water";
    item.auxiliaryMonitoring = AuxiliaryMonitoring{};
    item.auxiliaryMonitoring->profileId = "fireWater";
    QVERIFY(!validateEquipmentDirectory(model));
    item.auxiliaryMonitoring.reset();
    auto other = item;
    other.equipmentId = "second";
    other.code.clear();
    other.pointBindings.clear();
    other.auxiliarySpatial->modelSha256 = QString(64, u'b');
    other.auxiliarySpatial->sceneVersion = "1.0.0";
    model.equipment.append(other);
    QVERIFY(!validateEquipmentDirectory(model));
    model.equipment.last().stationId = "station-2";
    model.equipment.last().areaId = "room";
    QVERIFY(!validateEquipmentDirectory(model));
    model.equipment.last().auxiliarySpatial->stationId = "station-2";
    QVERIFY(validateEquipmentDirectory(model));
}

void EquipmentDirectoryTest::auxiliarySpatialCatalogAcceptsEveryDeclaredAssociation()
{
    QFile file(QFINDTESTDATA("../../contracts/equipment/v1/auxiliary-spatial.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto catalog = QJsonDocument::fromJson(file.readAll()).object();
    QCOMPARE(catalog.value("schemaVersion").toInt(), 2);
    QSet<QString> modules;
    int count = 0;
    for (const auto &entry : catalog.value("scenes").toArray()) {
        const auto scene = entry.toObject();
        modules.insert(scene.value("module").toString());
        for (const auto &value : scene.value("instances").toArray()) {
            const auto instance = value.toObject();
            auto model = sample();
            auto &item = model.equipment.first();
            item.auxiliarySpatial = AuxiliarySpatial{item.stationId, scene.value("id").toString(),
                scene.value("version").toString(), scene.value("sha256").toString(), instance.value("id").toString()};
            const auto categories = instance.value("categories").toArray();
            const auto profiles = instance.value("profiles").toArray();
            QVERIFY(!categories.isEmpty() || !profiles.isEmpty());
            QString error;
            for (const auto &category : categories) {
                item.category = category.toString();
                item.cardTemplate.reset();
                if (item.category.endsWith(".v2"))
                    item.cardTemplate = CardTemplateInstance{item.category.section('.', 1, 1), 2, {}};
                QVERIFY2(validateEquipmentDirectory(model, &error), qPrintable(item.category + " " + error));
            }
            item.cardTemplate.reset();
            item.category = "general";
            for (const auto &profile : profiles) {
                item.auxiliaryMonitoring = AuxiliaryMonitoring{};
                item.auxiliaryMonitoring->profileId = profile.toString();
                QVERIFY2(validateEquipmentDirectory(model, &error), qPrintable(profile.toString() + " " + error));
            }
            ++count;
        }
    }
    QCOMPARE(modules, (QSet<QString>{"water", "environment", "monitoring", "security", "fire", "lighting"}));
    QCOMPARE(count, 35);
}

void EquipmentDirectoryTest::auxiliarySpatialRestrictsProfilesAndScenes()
{
    auto model = monitoredDirectory();
    const auto pin = [](QString scene, QString instance) {
        return AuxiliarySpatial{"station-1", "graph_studio.auxiliary." + scene, "0.9.0", QString(64, u'c'), instance};
    };
    model.equipment[0].auxiliarySpatial = pin("fire", "fire_alarm_panel");
    model.equipment[1].auxiliarySpatial = pin("fire", "smoke_detector");
    model.equipment[2].auxiliarySpatial = pin("security", "video_intercom");
    model.equipment[3].auxiliarySpatial = pin("security", "access_controller");
    QString error;
    QVERIFY2(validateEquipmentDirectory(model, &error), qPrintable(error));
    EquipmentDirectory copy;
    QVERIFY(decodeEquipmentDirectory(encodeEquipmentDirectory(model), &copy));
    QCOMPARE(encodeEquipmentDirectory(copy), encodeEquipmentDirectory(model));
    auto &camera = copy.equipment[2];
    camera.category = "security";
    camera.auxiliarySpatial = pin("security", "infrared_detector");
    QVERIFY(!validateEquipmentDirectory(copy)); // Generic security cannot override the camera profile.
    camera.auxiliarySpatial = pin("fire", "video_intercom");
    QVERIFY(!validateEquipmentDirectory(copy));
    camera.auxiliarySpatial = pin("security", "video_intercom");
    QVERIFY(validateEquipmentDirectory(copy));

    auto simple = sample();
    auto &item = simple.equipment.first();
    item.category = "aux.water.v1";
    item.auxiliarySpatial = pin("water", "water_meter");
    QVERIFY(!validateEquipmentDirectory(simple));
    item.auxiliarySpatial = AuxiliarySpatial{item.stationId, "infrastructure.station_demo.auxiliary_monitoring_room",
        "2.1.0", QString(64, u'b'), "water_leak_monitor"};
    QVERIFY(validateEquipmentDirectory(simple));
    item.auxiliarySpatial->instanceId = "cooling_unit";
    QVERIFY(!validateEquipmentDirectory(simple));
    item.category = "aux.air.v1";
    QVERIFY(validateEquipmentDirectory(simple));
    item.category = "aux.air.v10";
    QVERIFY(!validateEquipmentDirectory(simple));
}

void EquipmentDirectoryTest::auxiliarySpatialRejectsMalformedPinsAtomically()
{
    auto model = sample();
    model.equipment.first().category = "water";
    model.equipment.first().auxiliarySpatial = AuxiliarySpatial{"station-1", "graph_studio.auxiliary.water",
        "1.0.0", QString(64, u'a'), "water_meter"};
    auto preserved = sample();
    const auto before = encodeEquipmentDirectory(preserved);
    auto object = equipmentDirectoryToJson(model);
    auto device = object["equipment"].toArray().first().toObject();
    const auto pin = device["auxiliarySpatial"].toObject();
    const auto reject = [&](const QJsonValue &value) {
        device["auxiliarySpatial"] = value;
        object["equipment"] = QJsonArray{device};
        return !decodeEquipmentDirectory(json(object), &preserved) && encodeEquipmentDirectory(preserved) == before;
    };
    QVERIFY(reject(QJsonValue::Null));
    for (const auto &key : pin.keys()) {
        auto missing = pin;
        missing.remove(key);
        QVERIFY(reject(missing));
    }
    for (const auto &patch : {QJsonObject{{"schemaVersion", 2}}, QJsonObject{{"schemaVersion", "1"}},
        QJsonObject{{"sceneId", "graph_studio.auxiliary.site"}}, QJsonObject{{"stationId", "station-2"}},
        QJsonObject{{"sceneVersion", "1.0"}}, QJsonObject{{"sceneVersion", "1.0.1000000"}},
        QJsonObject{{"sceneVersion", "1.0.0\n"}}, QJsonObject{{"modelSha256", QString(64, u'F')}},
        QJsonObject{{"modelSha256", QString(63, u'c')}}, QJsonObject{{"instanceId", "other"}},
        QJsonObject{{"equipmentId", "spoof"}}, QJsonObject{{"pointId", "hidden"}}}) {
        auto changed = pin;
        changed.insert(patch.begin().key(), patch.begin().value());
        QVERIFY(reject(changed));
    }
}

void EquipmentDirectoryTest::fireReadOnlyAllowsProvidedRolesWithoutFabricatedSummary() {
    auto d = monitoredDirectory(); QString error;
    d.equipment[0].auxiliaryMonitoring->signalBindings[0].role = "online";
    for (const auto &role : {QStringLiteral("feedback"), QStringLiteral("supervisory")}) {
        d.equipment[1].auxiliaryMonitoring->signalBindings[0].role = role;
        QVERIFY2(validateEquipmentDirectory(d, &error), qPrintable(error));
        EquipmentDirectory decoded;
        QVERIFY(decodeEquipmentDirectory(encodeEquipmentDirectory(d), &decoded));
        QCOMPARE(decoded.equipment[0].auxiliaryMonitoring->signalBindings[0].role, QStringLiteral("online"));
        QCOMPARE(decoded.equipment[1].auxiliaryMonitoring->signalBindings.size(), 1);
        QCOMPARE(decoded.equipment[1].auxiliaryMonitoring->signalBindings[0].role, role);
    }
    d.equipment[0].auxiliaryMonitoring->signalBindings[0].activeValue.reset();
    QVERIFY(!validateEquipmentDirectory(d));
    d.equipment[0].auxiliaryMonitoring->signalBindings.clear();
    QVERIFY(!validateEquipmentDirectory(d));
}

void EquipmentDirectoryTest::emptyLegacyDirectoryHasExplicitSchema()
{
    EquipmentDirectory empty;
    empty.projectId = "old-project";
    const auto payload = encodeEquipmentDirectory(empty);
    QVERIFY(!payload.isEmpty());
    const auto object = QJsonDocument::fromJson(payload).object();
    QCOMPARE(object.value("schemaVersion").toInt(), 1);
    QCOMPARE(object.size(), 5);
    EquipmentDirectory decoded;
    QVERIFY(decodeEquipmentDirectory(payload, &decoded));
    QVERIFY(decoded.stations.isEmpty());
    QVERIFY(decoded.equipment.isEmpty());
}

void EquipmentDirectoryTest::mixedElectricalAndAuxiliaryTreeRoundTrips()
{
    auto directory = sample();
    auto auxiliary = directory.equipment.first();
    auxiliary.equipmentId = "aircon-1";
    auxiliary.stationId = "station-2";
    auxiliary.areaId = "room";
    auxiliary.category = "airConditioner";
    auxiliary.pointBindings.first().bindingId = "binding-2";
    directory.equipment.append(auxiliary);
    QString error;
    QVERIFY2(validateEquipmentDirectory(directory, &error), qPrintable(error));
    const auto payload = encodeEquipmentDirectory(directory);
    EquipmentDirectory decoded;
    QVERIFY2(decodeEquipmentDirectory(payload, &decoded, &error), qPrintable(error));
    QCOMPARE(encodeEquipmentDirectory(decoded), payload);
    decoded.equipment.first().name = QStringLiteral("改名后的设备");
    decoded.equipment.first().areaId.clear();
    QVERIFY(validateEquipmentDirectory(decoded));
    QCOMPARE(decoded.equipment.first().equipmentId, directory.equipment.first().equipmentId);
    QCOMPARE(decoded.equipment.first().pointBindings.first().pointId, QStringLiteral("point-1"));
}

void EquipmentDirectoryTest::auxiliaryPresentationIsExplicitBoundedAndBackwardCompatible()
{
    auto directory = sample();
    const auto legacy = encodeEquipmentDirectory(directory);
    QVERIFY(!QJsonDocument::fromJson(legacy).object().contains("auxiliaryPresentation"));
    for (const auto &modules : {QStringList{}, QStringList{"fire", "environment", "general"}}) {
        directory.auxiliaryModules = modules;
        const auto payload = encodeEquipmentDirectory(directory);
        EquipmentDirectory restored;
        QVERIFY(decodeEquipmentDirectory(payload, &restored));
        QVERIFY(restored.auxiliaryModules.has_value());
        QCOMPARE(*restored.auxiliaryModules, modules);
        QCOMPARE(encodeEquipmentDirectory(restored), payload);
    }
    for (const auto &modules : {QStringList{"fire", "fire"}, QStringList{"unknown"}}) {
        directory.auxiliaryModules = modules;
        QVERIFY(!validateEquipmentDirectory(directory));
    }
    for (const auto &presentation : {QJsonValue{}, QJsonValue(true), QJsonValue(QJsonObject{{"schemaVersion", 2}, {"enabledModules", QJsonArray{}}}), QJsonValue(QJsonObject{{"schemaVersion", 1}, {"enabledModules", QJsonArray{true}}}), QJsonValue(QJsonObject{{"schemaVersion", 1}, {"enabledModules", QJsonArray{}}, {"ignored", true}})}) {
        auto object = QJsonDocument::fromJson(legacy).object();object.insert("auxiliaryPresentation", presentation);
        EquipmentDirectory restored;
        QVERIFY(!decodeEquipmentDirectory(QJsonDocument(object).toJson(), &restored));
    }
    directory.auxiliaryModules.reset();
    QCOMPARE(encodeEquipmentDirectory(directory), legacy);
}

void EquipmentDirectoryTest::identifiersUseStrict64CharacterAsciiBoundaries()
{
    const QString valid(64, QLatin1Char('a'));
    QVERIFY(isEquipmentIdentifier(valid));
    QVERIFY(!isEquipmentIdentifier(valid + QLatin1Char('a')));
    QVERIFY(!isEquipmentIdentifier(QStringLiteral("station-1\n")));
    QVERIFY(!isEquipmentIdentifier(QStringLiteral("station-1\r\n")));
    QVERIFY(!isEquipmentIdentifier(QStringLiteral("station/1")));
    auto directory = sample();
    directory.projectId = valid;
    QVERIFY(validateEquipmentDirectory(directory));
    directory.projectId += QLatin1Char('a');
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    directory.equipment.first().equipmentId = QStringLiteral("equipment-1\n");
    QVERIFY(!validateEquipmentDirectory(directory));
}

void EquipmentDirectoryTest::rejectsCyclesOrphansCrossStationAndDepth()
{
    auto directory = sample();
    directory.areas[0].parentAreaId = "bay";
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    directory.areas[1].parentAreaId = "absent";
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    directory.areas[1].parentAreaId = "room";
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    directory.equipment.first().areaId = "room";
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    directory.areas.clear();
    directory.equipment.clear();
    for (int i = 1; i <= 8; ++i)
        directory.areas.append({QString::number(i), "station-1", i == 1 ? QString{} : QString::number(i - 1),
            AreaType::General, QString::number(i), "", "", 0});
    QVERIFY(validateEquipmentDirectory(directory));
    directory.areas.append({"9", "station-1", "8", AreaType::General, "9", "", "", 0});
    QVERIFY(!validateEquipmentDirectory(directory));
}

void EquipmentDirectoryTest::normalizedCodesUseTheirDeclaredContainer()
{
    auto directory = sample();
    directory.stations.last().code = " sta ";
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    directory.stations.first().code = QString::fromUtf8("caf\xc3\xa9");
    directory.stations.last().code = QString::fromUtf8("cafe\xcc\x81");
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    // The same area code is valid in different stations/parent containers.
    QVERIFY(validateEquipmentDirectory(directory));
    auto duplicate = directory.areas[1];
    duplicate.areaId = "another-bay";
    duplicate.code = " 1 ";
    directory.areas.append(duplicate);
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    auto other = directory.equipment.first();
    other.equipmentId = "breaker-2";
    other.areaId.clear();
    other.code = " 101 ";
    other.pointBindings.first().bindingId = "binding-2";
    directory.equipment.append(other);
    QVERIFY(!validateEquipmentDirectory(directory));
    directory.equipment.last().stationId = "station-2";
    QVERIFY(validateEquipmentDirectory(directory));
}

void EquipmentDirectoryTest::supportsLosslessTypedAttributesAndReferences()
{
    auto directory = sample();
    auto &device = directory.equipment.first();
    const QVector<AttributeType> types{AttributeType::Boolean, AttributeType::Int64, AttributeType::Decimal,
        AttributeType::Text, AttributeType::Enumeration, AttributeType::Date, AttributeType::DateTime};
    const QVector<QJsonValue> values{false, "9223372036854775807", "12345678901234567890.123456789012345678",
        "", "stable-key", "2024-02-29", "2026-10-13T00:00:00.123Z"};
    for (int i = 0; i < types.size(); ++i) {
        auto definition = attribute(QString::number(i), types[i]);
        if (definition.type == AttributeType::Decimal) definition.precision = 18;
        if (definition.type == AttributeType::Enumeration) definition.enumOptions.append({"stable-key", QStringLiteral("枚举标签")});
        device.attributeDefinitions.append(definition);
        device.attributeValues.append({definition.attributeId, values[i]});
    }
    device.configurationStatus = ConfigurationStatus::Ready;
    QString error;
    QVERIFY2(validateEquipmentDirectory(directory, &error), qPrintable(error));
    EquipmentDirectory decoded;
    QVERIFY2(decodeEquipmentDirectory(encodeEquipmentDirectory(directory), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.equipment.first().attributeValues[1].value.toString(), QStringLiteral("9223372036854775807"));
    QCOMPARE(decoded.equipment.first().attributeValues[2].value.toString(), values[2].toString());
    const auto references = equipmentPointReferences(decoded);
    QCOMPARE(references.size(), 1);
    QCOMPARE(references.first().allowedPointTypes.first(), PointSemantic::DoublePoint);
    QCOMPARE(references.first().pointId, QStringLiteral("point-1"));
}

void EquipmentDirectoryTest::rejectsNumericCoercionAndInvalidConstraints()
{
    auto directory = sample();
    auto &device = directory.equipment.first();
    auto definition = attribute("rated", AttributeType::Decimal);
    definition.precision = 2;
    definition.minimum = "9007199254740992.01";
    definition.maximum = "9007199254740992.02";
    device.attributeDefinitions.append(definition);
    device.attributeValues.append(AttributeValue{"rated", "9007199254740992.01"});
    QVERIFY(validateEquipmentDirectory(directory));
    device.attributeValues.first().value = "9007199254740992.00";
    QVERIFY(!validateEquipmentDirectory(directory));
    for (const QJsonValue &bad : QVector<QJsonValue>{1.5, "01", "+1", "1e2", "-0", "1.001", "NaN", "9007199254740992.01\n", "1\n"}) {
        device.attributeValues.first().value = bad;
        QVERIFY(!validateEquipmentDirectory(directory));
    }
    device.attributeDefinitions.first().type = AttributeType::Int64;
    device.attributeDefinitions.first().precision.reset();
    device.attributeDefinitions.first().minimum.reset();
    device.attributeDefinitions.first().maximum.reset();
    device.attributeValues.first().value = "-9223372036854775808";
    QVERIFY(validateEquipmentDirectory(directory));
    device.attributeValues.first().value = "9223372036854775808";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeValues.first().value = "1\n";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeValues.first().value = "1";
    device.attributeDefinitions.first().minimum = "2";
    device.attributeDefinitions.first().maximum = "1";
    QVERIFY(!validateEquipmentDirectory(directory));
    auto object = equipmentDirectoryToJson(sample());
    auto instances = object.value("equipment").toArray();
    auto instance = instances.first().toObject();
    instance["attributeDefinitions"] = QJsonArray{QJsonObject{{"attributeId", "text"}, {"name", "name"},
        {"type", "text"}, {"unit", ""}, {"required", false}, {"enumOptions", QJsonArray{}}}};
    instances[0] = instance;
    object["equipment"] = instances;
    EquipmentDirectory decoded;
    QVERIFY(!decodeEquipmentDirectory(json(object), &decoded));
}

void EquipmentDirectoryTest::pendingAllowsMissingButReadyChecksRequiredData()
{
    auto directory = sample();
    auto &device = directory.equipment.first();
    device.attributeDefinitions.append(attribute("model", AttributeType::Text));
    device.pointBindings.clear();
    QVERIFY(validateEquipmentDirectory(directory));
    device.configurationStatus = ConfigurationStatus::Ready;
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeValues.append(AttributeValue{"model", "101A"});
    QVERIFY(!validateEquipmentDirectory(directory));
    device.pointBindings.append({"binding-1", "position", "point-1"});
    QVERIFY(validateEquipmentDirectory(directory));
    device.attributeValues.first().value = QJsonValue::Null;
    QVERIFY(!validateEquipmentDirectory(directory));
}

void EquipmentDirectoryTest::rejectsInvalidDatesEnumsAndWrongTypedValues()
{
    auto directory = sample();
    auto &device = directory.equipment.first();
    device.attributeDefinitions.append(attribute("typed", AttributeType::Date));
    device.attributeValues.append(AttributeValue{"typed", "2023-02-29"});
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeValues.first().value = "2024-2-29";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeDefinitions.first().type = AttributeType::DateTime;
    for (const auto &bad : {"2026-10-13T08:00:00.000+08:00", "2026-10-13T00:00:00Z", "2026-02-30T00:00:00.000Z"}) {
        device.attributeValues.first().value = bad;
        QVERIFY(!validateEquipmentDirectory(directory));
    }
    device.attributeValues.first().value = "2026-10-13T00:00:00.000Z";
    QVERIFY(validateEquipmentDirectory(directory));
    device.attributeDefinitions.first().type = AttributeType::Enumeration;
    device.attributeDefinitions.first().enumOptions.append(EnumOption{"stable", "label"});
    device.attributeValues.first().value = "label";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeValues.first().value = "stable";
    QVERIFY(validateEquipmentDirectory(directory));
    device.attributeDefinitions.first().enumOptions.append(EnumOption{"stable", "other-label"});
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeDefinitions.first().enumOptions.clear();
    device.attributeDefinitions.first().type = AttributeType::Boolean;
    device.attributeValues.first().value = "false";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.attributeValues.first().value = false;
    QVERIFY(validateEquipmentDirectory(directory));
}

void EquipmentDirectoryTest::rejectsUnknownFieldsAndMalformedShapesAtomically()
{
    auto directory = sample();
    const auto oldPayload = encodeEquipmentDirectory(directory);
    auto object = equipmentDirectoryToJson(directory);
    object["approved"] = true;
    QVERIFY(!decodeEquipmentDirectory(json(object), &directory));
    QCOMPARE(encodeEquipmentDirectory(directory), oldPayload);
    object = equipmentDirectoryToJson(sample());
    object["schemaVersion"] = "1";
    QVERIFY(!decodeEquipmentDirectory(json(object), &directory));
    object["schemaVersion"] = 1.5;
    QVERIFY(!decodeEquipmentDirectory(json(object), &directory));
    object["schemaVersion"] = 2;
    QVERIFY(!decodeEquipmentDirectory(json(object), &directory));
    object = equipmentDirectoryToJson(sample());
    object.remove("areas");
    QVERIFY(!decodeEquipmentDirectory(json(object), &directory));
    object = equipmentDirectoryToJson(sample());
    auto stations = object.value("stations").toArray();
    auto station = stations.first().toObject();
    station["trustedAncestor"] = "station-1";
    stations[0] = station;
    object["stations"] = stations;
    QVERIFY(!decodeEquipmentDirectory(json(object), &directory));
    QVERIFY(!decodeEquipmentDirectory("[]", &directory));
    QVERIFY(!decodeEquipmentDirectory("{", &directory));
}

void EquipmentDirectoryTest::bindingIsSingleValueAndDoesNotDeduplicatePoints()
{
    auto directory = sample();
    auto &device = directory.equipment.first();
    device.pointSlots.append({"reference", "reference", {PointSemantic::DoublePoint}, "", false});
    device.pointBindings.append({"binding-2", "reference", "point-1"});
    QVERIFY(validateEquipmentDirectory(directory));
    QCOMPARE(equipmentPointReferences(directory).size(), 2);
    device.pointBindings.last().slotId = "position";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.pointBindings.last().slotId = "absent";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.pointBindings.last().slotId = "reference";
    device.pointBindings.last().bindingId = "binding-1";
    QVERIFY(!validateEquipmentDirectory(directory));
    device.pointBindings.last().bindingId = "binding-2";
    device.pointSlots.last().allowedPointTypes.append(PointSemantic::DoublePoint);
    QVERIFY(!validateEquipmentDirectory(directory));
}

void EquipmentDirectoryTest::enforcesAllBudgets()
{
    EquipmentDirectory directory;
    directory.projectId = "project-1";
    for (int i = 0; i < MaximumEquipmentDirectoryNodes; ++i)
        directory.stations.append({QString::number(i), "station", "", ""});
    QVERIFY(validateEquipmentDirectory(directory));
    directory.stations.append({"overflow", "station", "", ""});
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    auto &device = directory.equipment.first();
    for (int i = 0; i < MaximumEquipmentAttributes; ++i)
        device.attributeDefinitions.append(attribute(QString::number(i), AttributeType::Text));
    QVERIFY(validateEquipmentDirectory(directory));
    device.attributeDefinitions.append(attribute("overflow", AttributeType::Text));
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    auto prototype = directory.equipment.first();
    prototype.pointSlots.clear();
    prototype.pointBindings.clear();
    for (int i = 0; i < 128; ++i) {
        prototype.attributeDefinitions.append(attribute(QString::number(i), AttributeType::Text));
        prototype.attributeValues.append({QString::number(i), ""});
    }
    directory.equipment.clear();
    for (int i = 0; i < 39; ++i) {
        auto instance = prototype;
        instance.equipmentId = QString::number(i);
        instance.code.clear();
        directory.equipment.append(instance);
    }
    QVERIFY(validateEquipmentDirectory(directory));
    prototype.equipmentId = "overflow";
    prototype.code.clear();
    directory.equipment.append(prototype);
    QVERIFY(!validateEquipmentDirectory(directory));
    directory = sample();
    directory.equipment.clear();
    directory.areas.clear();
    for (int i = 0; i < 1100; ++i)
        directory.stations.append({"large-" + QString::number(i), "station", "", QString(2048, QLatin1Char('x'))});
    QVERIFY(!validateEquipmentDirectory(directory));
    EquipmentDirectory decoded;
    QVERIFY(!decodeEquipmentDirectory(QByteArray(MaximumEquipmentDirectoryBytes + 1, ' '), &decoded));
}

void EquipmentDirectoryTest::validatesRecordOwnershipDigestAndReceipt()
{
    EquipmentDirectoryRecord record;
    record.projectId = "project-1";
    record.revisionId = "draft-1";
    record.directoryJson = encodeEquipmentDirectory(sample());
    record.sha256 = QCryptographicHash::hash(record.directoryJson, QCryptographicHash::Sha256);
    QVERIFY(validateEquipmentDirectoryRecord(record));
    record.projectId = "other-project";
    QVERIFY(!validateEquipmentDirectoryRecord(record));
    record.projectId = "project-1";
    record.sha256[0] = char(record.sha256[0] ^ 1);
    QVERIFY(!validateEquipmentDirectoryRecord(record));
    EquipmentOperationRecord operation{"project-1", "draft-1", "operation-1", "user-1",
        QByteArray(32, 'a'), QByteArray(32, 'b'), 1, 2, QDateTime::currentDateTimeUtc()};
    QVERIFY(validateEquipmentOperationRecord(operation));
    operation.directoryRowVersion = 0;
    QVERIFY(!validateEquipmentOperationRecord(operation));
}


void EquipmentDirectoryTest::millimetreLevelKeepsUnitAndRejectsMetres()
{
    auto d=sample();auto &e=d.equipment[0];e.category="aux.levelMm.v2";
    e.pointSlots={{"level","renamed-level",{PointSemantic::Analog},"mm",true},
        {"comm","renamed-comm",{PointSemantic::SinglePoint},"",false}};
    e.pointBindings={{"level-binding","level","level-point"},{"comm-binding","comm","comm-point"}};
    e.cardTemplate=CardTemplateInstance{"levelMm",2,{{"level","level",std::nullopt},{"communicationFault","comm",false}}};
    e.configurationStatus=ConfigurationStatus::Ready;
    QString error;QVERIFY2(validateEquipmentDirectory(d,&error),qPrintable(error));
    const auto bytes=encodeEquipmentDirectory(d);EquipmentDirectory copy;QVERIFY(decodeEquipmentDirectory(bytes,&copy));QCOMPARE(encodeEquipmentDirectory(copy),bytes);
    for(const auto &unit:{QString("m"),QString("cm"),QString("")}){auto invalid=d;invalid.equipment[0].pointSlots[0].unit=unit;QVERIFY(!validateEquipmentDirectory(invalid));}
    auto invalid=d;invalid.equipment[0].pointBindings.removeFirst();QVERIFY(!validateEquipmentDirectory(invalid));
    e.category="aux.levelMm.v1";e.cardTemplate.reset();QVERIFY(validateEquipmentDirectory(d));
}

void EquipmentDirectoryTest::densityTemplatePreservesSourceUnitsAndRejectsConcentration()
{
    auto d=sample();auto &e=d.equipment[0];e.category="aux.gasDensity.v2";
    e.pointSlots={{"density","renamed-density",{PointSemantic::Analog},QStringLiteral("单位：g/l"),true},
        {"pressure","renamed-pressure",{PointSemantic::Analog},QStringLiteral("单位：Mpa"),false},
        {"temperature","renamed-temperature",{PointSemantic::Analog},QStringLiteral("单位：℃"),false},
        {"comm","renamed-comm",{PointSemantic::SinglePoint},"",false}};
    e.pointBindings={{"density-binding","density","density-point"},{"pressure-binding","pressure","pressure-point"},{"temperature-binding","temperature","temperature-point"},{"comm-binding","comm","comm-point"}};
    e.cardTemplate=CardTemplateInstance{"gasDensity",2,{{"density","density",std::nullopt},{"pressure","pressure",std::nullopt},{"temperature","temperature",std::nullopt},{"communicationFault","comm",false}}};
    e.configurationStatus=ConfigurationStatus::Ready;
    QString error;QVERIFY2(validateEquipmentDirectory(d,&error),qPrintable(error));
    const auto bytes=encodeEquipmentDirectory(d);EquipmentDirectory restored;QVERIFY(decodeEquipmentDirectory(bytes,&restored));QCOMPARE(encodeEquipmentDirectory(restored),bytes);
    QVERIFY(!*restored.equipment[0].cardTemplate->roles[3].activeValue);
    for(const auto &unit:{QString("ppm"),QString("kg/m3"),QString("")}){auto invalid=d;invalid.equipment[0].pointSlots[0].unit=unit;QVERIFY(!validateEquipmentDirectory(invalid));}
    auto invalid=d;invalid.equipment[0].pointSlots[1].unit="kPa";QVERIFY(!validateEquipmentDirectory(invalid));
    invalid=d;invalid.equipment[0].pointSlots[0].allowedPointTypes={PointSemantic::SinglePoint};QVERIFY(!validateEquipmentDirectory(invalid));
    invalid=d;invalid.equipment[0].pointBindings.removeFirst();QVERIFY(!validateEquipmentDirectory(invalid));
    e.category="aux.gasDensity.v1";e.cardTemplate.reset();QVERIFY(validateEquipmentDirectory(d));
}

void EquipmentDirectoryTest::pinnedTemplatesValidateStableRolesAndExactPolarity()
{
    auto d = sample(); auto &e = d.equipment[0]; e.category = "aux.water.v2";
    e.pointSlots[0].allowedPointTypes = {PointSemantic::SinglePoint};
    e.cardTemplate = CardTemplateInstance{"water", 2, {{"alarm", "position", false}}};
    e.configurationStatus = ConfigurationStatus::Ready;
    QString error; QVERIFY2(validateEquipmentDirectory(d, &error), qPrintable(error));
    const auto bytes = encodeEquipmentDirectory(d); EquipmentDirectory restored;
    QVERIFY(decodeEquipmentDirectory(bytes, &restored));
    QCOMPARE(*restored.equipment[0].cardTemplate->roles[0].activeValue, false);
    QCOMPARE(restored.equipment[0].cardTemplate->version, 2);
    restored.equipment[0].pointSlots[0].name = "renamed-local-slot";
    QVERIFY(validateEquipmentDirectory(restored));
    const auto rejects = [&](auto change) { auto invalid = d; change(invalid.equipment[0]); return !validateEquipmentDirectory(invalid); };
    QVERIFY(rejects([](auto &x) { x.cardTemplate->version = 3; }));
    QVERIFY(rejects([](auto &x) { x.cardTemplate->templateId = "fan"; }));
    QVERIFY(rejects([](auto &x) { x.cardTemplate->roles[0].roleId = "unknown"; }));
    QVERIFY(rejects([](auto &x) { x.cardTemplate->roles[0].slotId = "missing"; }));
    QVERIFY(rejects([](auto &x) { x.cardTemplate->roles[0].activeValue.reset(); }));
    QVERIFY(rejects([](auto &x) { x.cardTemplate->roles.append(x.cardTemplate->roles[0]); }));
    QVERIFY(rejects([](auto &x) { x.pointSlots[0].allowedPointTypes.append(PointSemantic::Text); }));
    QVERIFY(rejects([](auto &x) { x.pointSlots[0].unit = "V"; }));
    QVERIFY(rejects([](auto &x) { x.cardTemplate->roles.clear(); }));
    QVERIFY(rejects([](auto &x) { x.pointSlots[0].required = false; x.pointBindings.clear(); }));
    QVERIFY(rejects([](auto &x) { x.cardTemplate.reset(); }));
    e.configurationStatus = ConfigurationStatus::Pending; e.cardTemplate->roles.clear();
    QVERIFY(validateEquipmentDirectory(d));
    e.category = "aux.water.v1"; e.cardTemplate.reset(); QVERIFY(validateEquipmentDirectory(d));
    const QJsonArray invalidRoles{QJsonObject{{"roleId", "alarm"}, {"slotId", "position"}, {"activeValue", 0}}};
    for (const auto &change : {QJsonObject{{"version", 3}}, QJsonObject{{"extra", true}}, QJsonObject{{"roles", invalidRoles}}}) {
        auto object = QJsonDocument::fromJson(bytes).object(); auto equipment = object["equipment"].toArray();
        auto instance = equipment[0].toObject(), pin = instance["cardTemplate"].toObject();
        for (auto it = change.begin(); it != change.end(); ++it) pin[it.key()] = it.value();
        instance["cardTemplate"] = pin; equipment[0] = instance; object["equipment"] = equipment;
        const auto before = encodeEquipmentDirectory(restored);
        QVERIFY(!decodeEquipmentDirectory(json(object), &restored)); QCOMPARE(encodeEquipmentDirectory(restored), before);
    }
}

QTEST_APPLESS_MAIN(EquipmentDirectoryTest)
#include "test_equipment_directory.moc"
