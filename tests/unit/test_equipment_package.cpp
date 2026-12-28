#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentOperationPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTest>

using namespace powercommscada;
namespace {
equipment::EquipmentDirectory sourceDirectory()
{
    const QByteArray json = R"json({"schemaVersion":1,"projectId":"project-1","stations":[{"stationId":"station-1","name":"示范站","code":"S1","description":""}],"areas":[{"areaId":"voltage-1","stationId":"station-1","parentAreaId":"","type":"voltageLevel","name":"110kV","code":"V110","description":"","sortOrder":-1},{"areaId":"bay-1","stationId":"station-1","parentAreaId":"voltage-1","type":"bay","name":"一号间隔","code":"B1","description":"","sortOrder":0}],"equipment":[{"equipmentId":"equipment-1","stationId":"station-1","areaId":"bay-1","name":"101断路器","category":"breaker","code":"QF101","description":"手工设备","configurationStatus":"ready","attributeDefinitions":[{"attributeId":"flag","name":"静态标志","type":"bool","unit":"","required":true},{"attributeId":"operations","name":"次数","type":"int64","unit":"次","required":true},{"attributeId":"rated","name":"额定电流","type":"decimal","unit":"A","required":true,"precision":2},{"attributeId":"model","name":"型号","type":"text","unit":"","required":false},{"attributeId":"mode","name":"模式","type":"enum","unit":"","required":true,"enumOptions":[{"key":"normal","label":"普通"}]},{"attributeId":"installed","name":"安装日期","type":"date","unit":"","required":true},{"attributeId":"tested","name":"测试时间","type":"datetime","unit":"","required":true}],"attributeValues":[{"attributeId":"flag","value":false},{"attributeId":"operations","value":"9223372036854775807"},{"attributeId":"rated","value":"9007199254740993.50"},{"attributeId":"model","value":""},{"attributeId":"mode","value":"normal"},{"attributeId":"installed","value":"2026-10-13"},{"attributeId":"tested","value":"2026-10-13T00:00:00.123Z"}],"slots":[{"slotId":"position","name":"位置","allowedPointTypes":["double_point"],"unit":"","required":true}],"pointBindings":[{"bindingId":"binding-1","slotId":"position","pointId":"point-1"}]}]})json";
    equipment::EquipmentDirectory directory;
    equipment::decodeEquipmentDirectory(json, &directory);
    auto second = directory.equipment.first();
    second.equipmentId = QStringLiteral("equipment-2");
    second.name = QStringLiteral("102断路器");
    second.code = QStringLiteral("QF102");
    second.pointBindings.first().bindingId = QStringLiteral("binding-2");
    directory.equipment.append(second);
    directory.auxiliaryModules = QStringList{"fire", "water", "general"};
    return directory;
}
equipment::EquipmentDirectoryRecord sourceRecord()
{
    const auto bytes = equipment::encodeEquipmentDirectory(sourceDirectory());
    return {QStringLiteral("project-1"), QStringLiteral("revision-1"), 9007199254740993ULL,
        bytes, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)};
}
project::ReferenceRewriteMap cloneRewrites(bool pointMapping = true)
{
    project::ReferenceRewriteMap rewrites;
    rewrites.add(u"project", u"project-1", u"project-copy");
    rewrites.add(u"projectRevision", u"revision-1", u"revision-copy");
    rewrites.add(u"station", u"station-1", u"station-copy");
    rewrites.add(u"area", u"voltage-1", u"voltage-copy");
    rewrites.add(u"area", u"bay-1", u"bay-copy");
    if (pointMapping) rewrites.add(u"logicalPoint", u"point-1", u"point-copy");
    for (const auto &instance : sourceDirectory().equipment) {
        const auto suffix = instance.equipmentId.endsWith(QLatin1Char('1')) ? QStringLiteral("1") : QStringLiteral("2");
        rewrites.add(u"equipment", instance.equipmentId, QStringLiteral("equipment-copy-") + suffix);
        rewrites.add(u"equipmentBinding", instance.pointBindings.first().bindingId, QStringLiteral("binding-copy-") + suffix);
        for (const auto &definition : instance.attributeDefinitions)
            rewrites.add(u"equipmentAttribute", project::EquipmentDirectoryPackageCodec::scopedLocalId(instance.equipmentId, definition.attributeId),
                QStringLiteral("attribute-copy-") + suffix + QLatin1Char('-') + definition.attributeId);
        rewrites.add(u"equipmentSlot", project::EquipmentDirectoryPackageCodec::scopedLocalId(instance.equipmentId, u"position"),
            QStringLiteral("position-copy-") + suffix);
    }
    return rewrites;
}
QByteArray encode(const QJsonObject &value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }

// The isolated third-batch point list deliberately excludes the two counters.
// Keep this expectation independent of the catalogue's role enumeration so a
// catalogue change cannot silently turn an omitted signal into a configured one.
equipment::EquipmentDirectory specializedDirectory()
{
    using equipment::PointSemantic;
    struct Signal {
        QString role;
        QString unit;
        std::optional<bool> activeValue;
    };
    struct Device {
        QString profile;
        QString category;
        QVector<Signal> signalDefinitions;
    };
    const QVector<Device> devices{
        {"intrusion", "security", {{"intrusion", "", true}, {"armed", "", false},
            {"tamper", "", true}, {"fault", "", true}}},
        {"access", "security", {{"open", "", true}, {"locked", "", false},
            {"timeout", "", true}, {"tamper", "", true}, {"fault", "", true}}},
        {"transformer", "monitoring", {{"oilTemperature", "℃", {}}, {"hydrogen", "ppm", {}},
            {"acetylene", "ppm", {}}, {"ironCurrent", "mA", {}}, {"fault", "", true}}},
        {"gis", "monitoring", {{"pressure", "MPa", {}}, {"density", "kg/m³", {}},
            {"temperature", "°C", {}}, {"fault", "", true}}},
        {"arrester", "monitoring", {{"leakageCurrent", "mA", {}}, {"resistiveCurrent", "mA", {}},
            {"fault", "", true}}},
        {"breaker", "monitoring", {{"pressure", "kPa", {}}, {"fault", "", true}}},
        {"dcPower", "power", {{"voltage", "V", {}}, {"current", "A", {}},
            {"batteryVoltage", "V", {}}, {"groundFault", "", true}, {"acLoss", "", false},
            {"fault", "", true}}},
        {"acPower", "power", {{"voltage", "V", {}}, {"current", "A", {}}, {"fault", "", true}}},
        {"ups", "power", {{"outputVoltage", "V", {}}, {"inputVoltage", "V", {}},
            {"batteryVoltage", "V", {}}, {"load", "%", {}}, {"bypass", "", true}, {"fault", "", true}}},
    };
    equipment::EquipmentDirectory result;
    result.projectId = "specialized-project";
    result.stations.append({"specialized-station", "隔离监视站", "SIM", "模拟验收"});
    result.areas = {
        {"north-zone", "specialized-station", {}, equipment::AreaType::General, "北侧防区", "N", {}, 0},
        {"south-zone", "specialized-station", {}, equipment::AreaType::General, "南侧防区", "S", {}, 1},
        {"monitoring-room", "specialized-station", {}, equipment::AreaType::Room, "监测设备间", "M", {}, 2},
    };
    result.auxiliaryModules = QStringList{"security", "monitoring", "power"};
    for (const auto &definition : devices) {
        equipment::Equipment instance;
        instance.equipmentId = "device-" + definition.profile;
        instance.stationId = "specialized-station";
        instance.areaId = definition.profile == "intrusion" ? "north-zone"
            : definition.profile == "access" ? "south-zone" : "monitoring-room";
        instance.name = definition.profile + "隔离模拟设备";
        instance.category = definition.category;
        instance.code = definition.profile;
        instance.configurationStatus = equipment::ConfigurationStatus::Ready;
        equipment::AuxiliaryMonitoring monitoring;
        monitoring.profileId = definition.profile;
        if (definition.category == "security") monitoring.zoneAreaId = instance.areaId;
        monitoring.externalSystemId = "isolated-forward";
        monitoring.externalObjectId = definition.profile + ":IEC104-simulator";
        for (const auto &signal : definition.signalDefinitions) {
            const auto slotId = "slot-" + signal.role;
            instance.pointSlots.append({slotId, signal.role,
                {signal.activeValue.has_value() ? PointSemantic::SinglePoint : PointSemantic::Analog},
                signal.unit, true});
            instance.pointBindings.append({"binding-" + definition.profile + "-" + signal.role,
                slotId, "point-" + definition.profile + "-" + signal.role});
            monitoring.signalBindings.append({signal.role, slotId, signal.activeValue});
        }
        instance.auxiliaryMonitoring = monitoring;
        result.equipment.append(instance);
    }
    return result;
}

equipment::EquipmentDirectoryRecord specializedRecord()
{
    const auto bytes = equipment::encodeEquipmentDirectory(specializedDirectory());
    return {"specialized-project", "specialized-revision", 37, bytes,
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)};
}

project::ReferenceRewriteMap specializedRewrites(QStringView omittedType = {}, QStringView omittedId = {})
{
    project::ReferenceRewriteMap result;
    const auto add = [&](QStringView type, QStringView id) {
        if (type != omittedType || id != omittedId)
            result.add(type, id, "copy-" + id.toString().replace('/', '-'));
    };
    add(u"project", u"specialized-project");
    add(u"projectRevision", u"specialized-revision");
    const auto source = specializedDirectory();
    for (const auto &station : source.stations) add(u"station", station.stationId);
    for (const auto &area : source.areas) add(u"area", area.areaId);
    for (const auto &instance : source.equipment) {
        add(u"equipment", instance.equipmentId);
        for (const auto &slot : instance.pointSlots)
            add(u"equipmentSlot", project::EquipmentDirectoryPackageCodec::scopedLocalId(instance.equipmentId, slot.slotId));
        for (const auto &binding : instance.pointBindings) {
            add(u"equipmentBinding", binding.bindingId);
            add(u"logicalPoint", binding.pointId);
        }
    }
    return result;
}
}

class EquipmentPackageTest : public QObject
{
    Q_OBJECT
private slots:
    void primaryWiringKeepsLocalKeysAndRewritesOwners()
    {
        auto d = sourceDirectory();
        d.primaryWiring = equipment::PrimaryWiring{
            {{"bus", "station-1", "Ⅰ段", "busbar", 110000}, {"end", "station-1", "出线", "junction", 110000}},
            {{"equipment-1", "breaker", {{"high", 1, "母线侧", "bus"}, {"low", 2, "负荷侧", ""}}},
             {"equipment-2", "breaker", {{"high", 1, "母线侧", "bus"}, {"low", 2, "负荷侧", ""}}}}};
        const equipment::SchemeDevice member{"breaker", "equipment-2", {{"high","bus"},{"low","end"}},
                                              QVector<equipment::SchemeSlot>{{"position","position"}}};
        d.primaryWiring->schemes.emplace().append({"plan", "station-1", "single", 2, "主接线", {
            {"local-bay", "feeder", 2, "出线", 0, 0, {{"bus","bus"},{"end","end"}}, {member}}}});
        auto record = sourceRecord();
        record.directoryJson = equipment::encodeEquipmentDirectory(d);
        QVERIFY(!record.directoryJson.isEmpty());
        record.sha256 = QCryptographicHash::hash(record.directoryJson, QCryptographicHash::Sha256);
        using Codec = project::EquipmentDirectoryPackageCodec;
        using Mode = project::ProjectPackageImportMode;
        QString error;
        equipment::EquipmentDirectoryRecord result;
        QVERIFY(Codec::encode(record, project::PackageCoverage::SanitizedTemplate).isEmpty());
        const auto backup = Codec::encode(record, project::PackageCoverage::FullBackup);
        QVERIFY2(Codec::decode(backup, Mode::BackupRestore, {}, &result, &error), qPrintable(error));
        QCOMPARE(result.directoryJson, record.directoryJson);
        const auto full = Codec::encode(record, project::PackageCoverage::FullProject);
        QVERIFY2(Codec::decode(full, Mode::Clone, cloneRewrites(), &result, &error), qPrintable(error));
        equipment::EquipmentDirectory copy;
        QVERIFY(equipment::decodeEquipmentDirectory(result.directoryJson, &copy));
        QVERIFY(copy.primaryWiring);
        QCOMPARE(copy.primaryWiring->nodes.size(), 2);
        QCOMPARE(copy.primaryWiring->nodes.first().stationId, QStringLiteral("station-copy"));
        QCOMPARE(copy.primaryWiring->nodes.first().nodeId, QStringLiteral("bus"));
        QCOMPARE(copy.primaryWiring->devices.size(), 2);
        QVERIFY(copy.primaryWiring->schemes && copy.primaryWiring->schemes->size() == 1);
        const auto &scheme = copy.primaryWiring->schemes->first();
        QCOMPARE(scheme.instanceId, "plan");
        QCOMPARE(scheme.stationId, "station-copy");
        QCOMPARE(scheme.bays.first().bayId, "local-bay");
        const auto &cloned = scheme.bays.first().devices.first();
        QCOMPARE(cloned.equipmentId, "equipment-copy-2");
        QCOMPARE(cloned.terminals.last().nodeId, "end");
        QCOMPARE(cloned.terminals.last().terminalId, "low");
        QVERIFY(cloned.slotRoles && cloned.slotRoles->size() == 1);
        QCOMPARE(cloned.slotRoles->first().slotId, "position-copy-2");
        for (int i = 0; i < 2; ++i) {
            const auto &device = copy.primaryWiring->devices.at(i);
            QCOMPARE(device.equipmentId, "equipment-copy-" + QString::number(i + 1));
            QCOMPARE(device.terminals.first().terminalId, QStringLiteral("high"));
            QCOMPARE(device.terminals.first().nodeId, QStringLiteral("bus"));
            QVERIFY(device.terminals.last().nodeId.isEmpty());
        }
    }

    void runtimeStatisticsClonesStableSlots() {
        auto d=sourceDirectory();
        for(auto &device:d.equipment)device.runtimeStatistics=equipment::RuntimeStatisticsConfig{true,{"position","doublePoint",{"on"},{"off"}},std::nullopt};
        auto record=sourceRecord();record.directoryJson=equipment::encodeEquipmentDirectory(d);record.sha256=QCryptographicHash::hash(record.directoryJson,QCryptographicHash::Sha256);
        const auto encoded=project::EquipmentDirectoryPackageCodec::encode(record);
        equipment::EquipmentDirectoryRecord cloned;QString error;
        QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(encoded,project::ProjectPackageImportMode::Clone,cloneRewrites(),&cloned,&error),qPrintable(error));
        equipment::EquipmentDirectory copy;QVERIFY(equipment::decodeEquipmentDirectory(cloned.directoryJson,&copy));
        for(int i=0;i<copy.equipment.size();++i){const auto &config=*copy.equipment[i].runtimeStatistics;QVERIFY(config.enabled);QCOMPARE(config.running.slotId,"position-copy-"+QString::number(i+1));QCOMPARE(config.running.activeValues,QJsonArray{"on"});}
    }
    void customTemplateClosureClonesTemplateAndInstanceMappings()
    {
        auto d=sourceDirectory();const auto item=equipment::equipmentDirectoryToJson(d)["equipment"].toArray()[0].toObject();
        QJsonObject definition{{"schemaVersion",1},{"name","断路器模板"},{"category","breaker"},{"attributeDefinitions",item["attributeDefinitions"]},{"slots",item["slots"]},{"roles",QJsonArray{QJsonObject{{"roleId","position"},{"slotId","position"}}}},{"suggestions",QJsonArray{}}};
        const auto version=equipment::projectTemplateDefinitionDigest(definition);
        d.projectTemplates=QJsonObject{{"schemaVersion",1},{"versions",QJsonArray{QJsonObject{{"templateId","breaker-template"},{"versionId",version},{"disabled",true},{"definition",definition}}}}};
        QJsonArray attributes;for(const auto&a:d.equipment[0].attributeDefinitions)attributes.append(QJsonObject{{"definitionId",a.attributeId},{"attributeId",a.attributeId}});
        d.equipment[0].projectTemplate=QJsonObject{{"schemaVersion",1},{"templateId","breaker-template"},{"versionId",version},{"slots",QJsonArray{QJsonObject{{"definitionId","position"},{"slotId","position"}}}},{"attributes",attributes}};
        const auto bytes=equipment::encodeEquipmentDirectory(d);QVERIFY(!bytes.isEmpty());equipment::EquipmentDirectoryRecord record{"project-1","revision-1",1,bytes,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)};
        const auto payload=project::EquipmentDirectoryPackageCodec::encode(record,project::PackageCoverage::FullProject);QVERIFY(!payload.isEmpty());
        auto rewrites=cloneRewrites();rewrites.add(u"equipmentTemplate",u"breaker-template",u"copied-template");equipment::EquipmentDirectoryRecord cloned;
        QVERIFY(project::EquipmentDirectoryPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,rewrites,&cloned));equipment::EquipmentDirectory result;QVERIFY(equipment::decodeEquipmentDirectory(cloned.directoryJson,&result));
        QCOMPARE((*result.projectTemplates)["versions"].toArray()[0].toObject()["templateId"].toString(),QStringLiteral("copied-template"));
        QCOMPARE((*result.equipment[0].projectTemplate)["templateId"].toString(),QStringLiteral("copied-template"));
        QCOMPARE((*result.equipment[0].projectTemplate)["slots"].toArray()[0].toObject()["slotId"].toString(),QStringLiteral("position-copy-1"));
        QCOMPARE((*result.equipment[0].projectTemplate)["versionId"].toString(),version);
        QCOMPARE(result.equipment[0].attributeValues[1].value.toString(),QStringLiteral("9223372036854775807"));
        QVERIFY(!project::EquipmentDirectoryPackageCodec::decode(payload,project::ProjectPackageImportMode::Clone,cloneRewrites(),&cloned));
    }
    void pinnedTemplateMappingsRoundTripAndClone();
    void auxiliarySpatialRoundTripsAndClonesOnlyStationIdentity();
    void auxiliarySpatialCloneRewritesMonitoredDevicesWithoutExternalIdentities();
    void directoryRoundTripsAllCoverageAndExactValues();
    void cloneRewritesHierarchyAndInstanceLocalDefinitions();
    void rejectCorruptionAndIncompleteMappingsAtomically();
    void operationBackupIsEvidenceOnly();
    void participantDependencies();
    void monitoringReferencesCloneAndBackupRoundTrip();
    void specializedMonitoringPackageRoundTrip_data();
    void specializedMonitoringPackageRoundTrip();
    void specializedMonitoringClonePreservesSemanticsAndRequiresCompleteReferences();
    void specializedMonitoringImportAndCloneRemainInactive();
    void specializedMonitoringRejectsResealedSemanticCorruption();
};

void EquipmentPackageTest::auxiliarySpatialRoundTripsAndClonesOnlyStationIdentity()
{
    auto directory = sourceDirectory();
    auto &device = directory.equipment.first();
    device.category = "water";
    device.auxiliarySpatial = equipment::AuxiliarySpatial{device.stationId, "graph_studio.auxiliary.water",
        "0.7.4", QString(64, u'c'), "motor_valve"};
    auto source = sourceRecord();
    source.directoryJson = equipment::encodeEquipmentDirectory(directory);
    source.sha256 = QCryptographicHash::hash(source.directoryJson, QCryptographicHash::Sha256);
    using Codec = project::EquipmentDirectoryPackageCodec;
    using Mode = project::ProjectPackageImportMode;
    QVERIFY(Codec::encode(source, project::PackageCoverage::SanitizedTemplate).isEmpty());
    for (auto coverage : {project::PackageCoverage::FullProject, project::PackageCoverage::FullBackup}) {
        const auto payload = Codec::encode(source, coverage);
        QVERIFY(!payload.isEmpty());
        for (auto mode : {Mode::ProjectImport, Mode::BackupRestore, Mode::Clone}) {
            equipment::EquipmentDirectoryRecord result;
            QString error;
            QVERIFY2(Codec::decode(payload, mode, cloneRewrites(), &result, &error), qPrintable(error));
            if (mode != Mode::Clone) QCOMPARE(result.directoryJson, source.directoryJson);
            equipment::EquipmentDirectory copy;
            QVERIFY(equipment::decodeEquipmentDirectory(result.directoryJson, &copy));
            const auto &first = copy.equipment.first();
            QVERIFY(first.auxiliarySpatial.has_value());
            QVERIFY(!copy.equipment.last().auxiliarySpatial);
            QCOMPARE(first.auxiliarySpatial->stationId, mode == Mode::Clone ? QStringLiteral("station-copy") : device.stationId);
            QCOMPARE(first.auxiliarySpatial->stationId, first.stationId);
            QCOMPARE(first.auxiliarySpatial->sceneId, device.auxiliarySpatial->sceneId);
            QCOMPARE(first.auxiliarySpatial->instanceId, device.auxiliarySpatial->instanceId);
            QCOMPARE(first.auxiliarySpatial->sceneVersion, device.auxiliarySpatial->sceneVersion);
            QCOMPARE(first.auxiliarySpatial->modelSha256, device.auxiliarySpatial->modelSha256);
        }
    }
}

void EquipmentPackageTest::auxiliarySpatialCloneRewritesMonitoredDevicesWithoutExternalIdentities()
{
    auto model = specializedDirectory();
    auto record = specializedRecord();
    const QHash<QString, QPair<QString, QString>> pins{
        {"intrusion", {"graph_studio.auxiliary.security", "electric_fence"}},
        {"access", {"graph_studio.auxiliary.security", "access_controller"}},
        {"gis", {"graph_studio.auxiliary.monitoring", "sf6_pressure"}},
        {"ups", {"graph_studio.auxiliary.monitoring", "ups"}}};
    for (auto &device : model.equipment) {
        const auto match = pins.constFind(device.auxiliaryMonitoring->profileId);
        if (match != pins.cend())
            device.auxiliarySpatial = equipment::AuxiliarySpatial{device.stationId, match->first,
                "0.1.0", QString(64, u'b'), match->second};
    }
    record.directoryJson = equipment::encodeEquipmentDirectory(model);
    record.sha256 = QCryptographicHash::hash(record.directoryJson, QCryptographicHash::Sha256);
    using Codec = project::EquipmentDirectoryPackageCodec;
    const auto payload = Codec::encode(record, project::PackageCoverage::FullProject);
    QVERIFY(!payload.isEmpty());
    equipment::EquipmentDirectoryRecord restored;
    QVERIFY(Codec::decode(payload, project::ProjectPackageImportMode::Clone, specializedRewrites(), &restored));
    equipment::EquipmentDirectory copy;
    QVERIFY(equipment::decodeEquipmentDirectory(restored.directoryJson, &copy));
    qsizetype seen = 0;
    for (const auto &device : copy.equipment) {
        QVERIFY(device.auxiliaryMonitoring);
        const auto &monitor = *device.auxiliaryMonitoring;
        QVERIFY(monitor.externalSystemId.isEmpty() && monitor.externalObjectId.isEmpty());
        QCOMPARE(device.configurationStatus, equipment::ConfigurationStatus::Pending);
        const auto match = pins.constFind(monitor.profileId);
        QCOMPARE(device.auxiliarySpatial.has_value(), match != pins.cend());
        if (match == pins.cend()) continue;
        const auto &spatial = *device.auxiliarySpatial;
        QCOMPARE(spatial.stationId, QStringLiteral("copy-specialized-station"));
        QCOMPARE(spatial.sceneId, match->first);
        QCOMPARE(spatial.instanceId, match->second);
        QCOMPARE(spatial.sceneVersion, QStringLiteral("0.1.0"));
        QCOMPARE(spatial.modelSha256, QString(64, u'b'));
        ++seen;
    }
    QCOMPARE(seen, pins.size());
}

void EquipmentPackageTest::directoryRoundTripsAllCoverageAndExactValues()
{
    const auto source = sourceRecord();
    QString error;
    QVERIFY2(equipment::validateEquipmentDirectoryRecord(source, &error), qPrintable(error));
    for (auto coverage : {project::PackageCoverage::FullProject, project::PackageCoverage::FullBackup}) {
        const auto payload = project::EquipmentDirectoryPackageCodec::encode(source, coverage);
        QVERIFY(!payload.isEmpty());
        for (auto mode : {project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::BackupRestore}) {
            equipment::EquipmentDirectoryRecord restored;
            QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(payload, mode, {}, &restored, &error), qPrintable(error));
            QCOMPARE(restored.directoryJson, source.directoryJson);
            QCOMPARE(restored.rowVersion, mode == project::ProjectPackageImportMode::BackupRestore ? source.rowVersion : 1ULL);
            QCOMPARE(restored.sha256, source.sha256);
            equipment::EquipmentDirectory directory;
            QVERIFY(equipment::decodeEquipmentDirectory(restored.directoryJson, &directory));
            QCOMPARE(directory.equipment.first().attributeValues.at(1).value.toString(), QStringLiteral("9223372036854775807"));
            QCOMPARE(directory.equipment.first().attributeValues.at(2).value.toString(), QStringLiteral("9007199254740993.50"));
            QCOMPARE(directory.equipment.first().attributeValues.at(3).value.toString(), QStringLiteral(""));
            QCOMPARE(directory.equipment.first().pointBindings.first().pointId, QStringLiteral("point-1"));
        }
    }
}

void EquipmentPackageTest::cloneRewritesHierarchyAndInstanceLocalDefinitions()
{
    const auto payload = project::EquipmentDirectoryPackageCodec::encode(sourceRecord());
    equipment::EquipmentDirectoryRecord restored;
    QString error;
    QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::Clone,
        cloneRewrites(), &restored, &error), qPrintable(error));
    QCOMPARE(restored.projectId, QStringLiteral("project-copy"));
    QCOMPARE(restored.revisionId, QStringLiteral("revision-copy"));
    QCOMPARE(restored.rowVersion, 1ULL);
    equipment::EquipmentDirectory directory;
    QVERIFY(equipment::decodeEquipmentDirectory(restored.directoryJson, &directory));
    QCOMPARE(directory.projectId, restored.projectId);
    QVERIFY(directory.auxiliaryModules.has_value());
    QCOMPARE(*directory.auxiliaryModules, (QStringList{"fire", "water", "general"}));
    QCOMPARE(directory.areas.last().parentAreaId, QStringLiteral("voltage-copy"));
    QCOMPARE(directory.areas.last().stationId, QStringLiteral("station-copy"));
    for (qsizetype index = 0; index < directory.equipment.size(); ++index) {
        const auto &instance = directory.equipment.at(index);
        const auto suffix = QString::number(index + 1);
        QCOMPARE(instance.areaId, QStringLiteral("bay-copy"));
        QCOMPARE(instance.stationId, QStringLiteral("station-copy"));
        QCOMPARE(instance.attributeDefinitions.first().attributeId, QStringLiteral("attribute-copy-") + suffix + QStringLiteral("-flag"));
        QCOMPARE(instance.attributeValues.first().attributeId, instance.attributeDefinitions.first().attributeId);
        QCOMPARE(instance.pointSlots.first().slotId, QStringLiteral("position-copy-") + suffix);
        QCOMPARE(instance.pointBindings.first().slotId, instance.pointSlots.first().slotId);
        QCOMPARE(instance.pointBindings.first().bindingId, QStringLiteral("binding-copy-") + suffix);
        QCOMPARE(instance.pointBindings.first().pointId, QStringLiteral("point-copy"));
        QCOMPARE(instance.attributeDefinitions.at(4).enumOptions.first().key, QStringLiteral("normal"));
    }
}

void EquipmentPackageTest::rejectCorruptionAndIncompleteMappingsAtomically()
{
    const auto payload = project::EquipmentDirectoryPackageCodec::encode(sourceRecord());
    equipment::EquipmentDirectoryRecord restored = sourceRecord();
    const auto original = restored.directoryJson;
    QVERIFY(!project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::Clone,
        cloneRewrites(false), &restored));
    QCOMPARE(restored.directoryJson, original);
    const auto package = QJsonDocument::fromJson(payload).object();
    for (const auto &change : {QJsonObject{{"schemaVersion", 2}}, QJsonObject{{"rowVersion", "01"}}, QJsonObject{{"rowVersion", "0"}},
        QJsonObject{{"rowVersion", "18446744073709551616"}}, QJsonObject{{"unknown", true}},
        QJsonObject{{"contentSha256", QString(64, QLatin1Char('0'))}}}) {
        auto invalid = package;
        for (auto it = change.begin(); it != change.end(); ++it) invalid.insert(it.key(), it.value());
        QVERIFY(!project::EquipmentDirectoryPackageCodec::decode(encode(invalid), project::ProjectPackageImportMode::BackupRestore, {}, &restored));
        QCOMPARE(restored.directoryJson, original);
    }
    auto invalid = package;
    auto directory = invalid.value("directory").toObject();
    directory["activeRevision"] = QStringLiteral("revision-1");
    invalid["directory"] = directory;
    QVERIFY(!project::EquipmentDirectoryPackageCodec::decode(encode(invalid), project::ProjectPackageImportMode::ProjectImport, {}, &restored));
}

void EquipmentPackageTest::operationBackupIsEvidenceOnly()
{
    equipment::EquipmentOperationRecord source{QStringLiteral("project-1"), QStringLiteral("revision-1"),
        QStringLiteral("operation-1"), QStringLiteral("user-1"), QByteArray(32, 'r'), QByteArray(32, 'c'),
        9007199254740993ULL, 9007199254740995ULL,
        QDateTime::fromString(QStringLiteral("2026-10-13T00:00:00.123Z"), Qt::ISODateWithMs)};
    const auto payload = project::EquipmentOperationPackageCodec::encode(source);
    QVERIFY(!payload.isEmpty());
    std::optional<equipment::EquipmentOperationRecord> restored;
    QVERIFY(project::EquipmentOperationPackageCodec::decode(payload, project::ProjectPackageImportMode::BackupRestore, &restored));
    QVERIFY(restored);
    QCOMPARE(restored->directoryRowVersion, source.directoryRowVersion);
    QCOMPARE(restored->revisionRowVersion, source.revisionRowVersion);
    QCOMPARE(restored->actorUserId, source.actorUserId);
    QCOMPARE(restored->requestSha256, source.requestSha256);
    QCOMPARE(restored->contentSha256, source.contentSha256);
    QCOMPARE(restored->createdAtUtc, source.createdAtUtc);
    for (auto mode : {project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
        restored = source;
        QVERIFY(project::EquipmentOperationPackageCodec::decode(payload, mode, &restored));
        QVERIFY(!restored);
    }
    auto invalid = QJsonDocument::fromJson(payload).object();
    invalid["actorUserId"] = QStringLiteral("");
    QVERIFY(!project::EquipmentOperationPackageCodec::decode(encode(invalid), project::ProjectPackageImportMode::BackupRestore, &restored));
    source.contentSha256 = QByteArray("short");
    QVERIFY(project::EquipmentOperationPackageCodec::encode(source).isEmpty());
}

void EquipmentPackageTest::participantDependencies()
{
    const auto directory = project::EquipmentDirectoryPackageCodec::descriptor();
    const auto operations = project::EquipmentOperationPackageCodec::descriptor();
    QCOMPARE(directory.participantId, QStringLiteral("equipment.directory"));
    QVERIFY(directory.dependencies.contains(QStringLiteral("project.revisions")));
    QVERIFY(directory.dependencies.contains(QStringLiteral("project.logicalPoints")));
    QCOMPARE(directory.coverage.size(), 2);
    auto missing = sourceRecord();missing.rowVersion = 0;
    QVERIFY(project::EquipmentDirectoryPackageCodec::encode(missing).isEmpty());
    QVERIFY(project::EquipmentDirectoryPackageCodec::encode(sourceRecord(), project::PackageCoverage::SanitizedTemplate).isEmpty());
    QCOMPARE(operations.coverage, QVector<project::PackageCoverage>{project::PackageCoverage::FullBackup});
    QVERIFY(operations.dependencies.contains(directory.participantId));
    QVERIFY(operations.dependencies.contains(QStringLiteral("identity.accounts")));
}

void EquipmentPackageTest::monitoringReferencesCloneAndBackupRoundTrip() {
    auto d = sourceDirectory();
    for (auto &e : d.equipment) {
        e.pointSlots[0].allowedPointTypes = {equipment::PointSemantic::SinglePoint};
        equipment::AuxiliaryMonitoring m;
        m.profileId = e.equipmentId == "equipment-1" ? "fireController" : "fireDevice";
        m.signalBindings.append({"fire", e.pointSlots[0].slotId, false});
        if (m.profileId == "fireDevice") { m.controllerEquipmentId = "equipment-1"; m.zoneAreaId = "bay-1"; m.circuit = "loop-1"; }
        m.externalSystemId = "vendor"; m.externalObjectId = "object-1";
        e.auxiliaryMonitoring = m;
    }
    equipment::Equipment camera; camera.equipmentId = "camera"; camera.stationId = "station-1";
    camera.name = "camera"; camera.category = "security";
    camera.pointSlots.append({"online", "online", {equipment::PointSemantic::SinglePoint}, "", false});
    camera.pointBindings.append({"camera-ref", "online", "point-1"});
    equipment::AuxiliaryMonitoring media; media.profileId = "camera";
    media.signalBindings.append({"online", "online", true}); camera.auxiliaryMonitoring = media;
    d.equipment.append(camera); d.equipment[1].auxiliaryMonitoring->relatedEquipmentIds = {"camera"};
    auto mappings = cloneRewrites();
    mappings.add(u"equipment", u"camera", u"camera-copy");
    mappings.add(u"equipmentSlot", u"camera/online", u"online-copy");
    mappings.add(u"equipmentBinding", u"camera-ref", u"camera-ref-copy");
    auto record = sourceRecord(); record.directoryJson = equipment::encodeEquipmentDirectory(d);
    QVERIFY(!record.directoryJson.isEmpty());
    record.sha256 = QCryptographicHash::hash(record.directoryJson, QCryptographicHash::Sha256);
    const auto payload = project::EquipmentDirectoryPackageCodec::encode(record); QVERIFY(!payload.isEmpty());
    equipment::EquipmentDirectoryRecord restored;
    QVERIFY(project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::BackupRestore, {}, &restored));
    QCOMPARE(restored.directoryJson, record.directoryJson);
    QString error;
    QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::Clone, mappings, &restored, &error), qPrintable(error));
    equipment::EquipmentDirectory copy; QVERIFY(equipment::decodeEquipmentDirectory(restored.directoryJson, &copy));
    const auto &m = *copy.equipment[1].auxiliaryMonitoring;
    QCOMPARE(m.controllerEquipmentId, QString("equipment-copy-1"));
    QCOMPARE(m.zoneAreaId, QString("bay-copy"));
    QCOMPARE(m.relatedEquipmentIds, QStringList{"camera-copy"});
    QCOMPARE(m.signalBindings[0].slotId, QString("position-copy-2"));
    QCOMPARE(*m.signalBindings[0].activeValue, false);
    QVERIFY(m.externalSystemId.isEmpty() && m.externalObjectId.isEmpty());
    QCOMPARE(copy.equipment[1].configurationStatus, equipment::ConfigurationStatus::Pending);
    QVERIFY(!project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::Clone, {}, &restored));
}


void EquipmentPackageTest::pinnedTemplateMappingsRoundTripAndClone()
{
    for(const auto &type:{QString("water"),QString("gasDensity"),QString("levelMm"),QString("gasP20")}) {
        const bool density=type=="gasDensity", millimetre=type=="levelMm", p20=type=="gasP20", analog=density||millimetre||p20;
        const QString role=density?"density":millimetre?"level":p20?"p20":"alarm";
        auto d = sourceDirectory(); auto &e = d.equipment[0]; e.category = "aux."+type+".v2";
        e.pointSlots[0].allowedPointTypes = {analog?equipment::PointSemantic::Analog:equipment::PointSemantic::SinglePoint};
        e.pointSlots[0].unit=density?QStringLiteral("单位：g/l"):millimetre?QString("mm"):p20?QString("MPa"):QString{};
        if (p20) e.pointBindings[0].reportedName = QStringLiteral("P20");
        e.cardTemplate = equipment::CardTemplateInstance{type, 2, {{role, "position", analog?std::nullopt:std::optional<bool>{false}}}};
        auto record = sourceRecord(); record.directoryJson = equipment::encodeEquipmentDirectory(d);
        record.sha256 = QCryptographicHash::hash(record.directoryJson, QCryptographicHash::Sha256);
        for (const auto coverage : {project::PackageCoverage::FullProject, project::PackageCoverage::FullBackup}) {
            const auto payload = project::EquipmentDirectoryPackageCodec::encode(record, coverage); QVERIFY(!payload.isEmpty());
            equipment::EquipmentDirectoryRecord restored;
            QVERIFY(project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::BackupRestore, {}, &restored));
            QCOMPARE(restored.directoryJson, record.directoryJson);
            QString error;
            QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::Clone, cloneRewrites(), &restored, &error), qPrintable(error));
            equipment::EquipmentDirectory copy; QVERIFY(equipment::decodeEquipmentDirectory(restored.directoryJson, &copy));
            const auto &pin = *copy.equipment[0].cardTemplate;
            QCOMPARE(pin.templateId, type); QCOMPARE(pin.version, 2);
            QCOMPARE(pin.roles[0].slotId, QString("position-copy-1")); QCOMPARE(pin.roles[0].roleId, role);
            if(analog)QVERIFY(!pin.roles[0].activeValue.has_value());else QCOMPARE(*pin.roles[0].activeValue, false);
            QCOMPARE(copy.equipment[0].pointSlots[0].unit,e.pointSlots[0].unit);
            QCOMPARE(copy.equipment[0].pointBindings[0].pointId, QString("point-copy"));
            QCOMPARE(copy.equipment[0].pointBindings[0].reportedName,e.pointBindings[0].reportedName);
            QCOMPARE(copy.equipment[0].attributeValues[2].value.toString(), QString("9007199254740993.50"));
        }
    }
}

void EquipmentPackageTest::specializedMonitoringPackageRoundTrip_data()
{
    QTest::addColumn<bool>("fullBackup");
    QTest::addColumn<bool>("restore");
    QTest::newRow("full-project-import") << false << false;
    QTest::newRow("full-project-restore") << false << true;
    QTest::newRow("full-backup-import") << true << false;
    QTest::newRow("full-backup-restore") << true << true;
}

void EquipmentPackageTest::specializedMonitoringPackageRoundTrip()
{
    QFETCH(bool, fullBackup);
    QFETCH(bool, restore);
    const auto source = specializedRecord();
    QString error;
    QVERIFY2(equipment::validateEquipmentDirectoryRecord(source, &error), qPrintable(error));
    const auto payload = project::EquipmentDirectoryPackageCodec::encode(source,
        fullBackup ? project::PackageCoverage::FullBackup : project::PackageCoverage::FullProject);
    QVERIFY(!payload.isEmpty());
    equipment::EquipmentDirectoryRecord record;
    QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(payload,
        restore ? project::ProjectPackageImportMode::BackupRestore : project::ProjectPackageImportMode::ProjectImport,
        {}, &record, &error), qPrintable(error));
    QCOMPARE(record.directoryJson, source.directoryJson);
    QCOMPARE(record.sha256, source.sha256);
    QCOMPARE(record.rowVersion, restore ? 37ULL : 1ULL);
    equipment::EquipmentDirectory directory;
    QVERIFY(equipment::decodeEquipmentDirectory(record.directoryJson, &directory));
    QCOMPARE(directory.equipment.size(), 9);
    QCOMPARE(*directory.auxiliaryModules, (QStringList{"security", "monitoring", "power"}));
    QCOMPARE(directory.areas[0].name, QString("北侧防区"));
    QCOMPARE(directory.areas[1].name, QString("南侧防区"));
    const QStringList profiles{"intrusion", "access", "transformer", "gis", "arrester", "breaker", "dcPower", "acPower", "ups"};
    const QList<qsizetype> counts{4, 5, 5, 4, 3, 2, 6, 3, 6};
    QSet<QString> points, units;
    qsizetype booleanCount = 0, analogCount = 0, reversePolarityCount = 0;
    for (qsizetype index = 0; index < directory.equipment.size(); ++index) {
        const auto &instance = directory.equipment[index];
        QVERIFY(instance.auxiliaryMonitoring.has_value());
        const auto &monitoring = *instance.auxiliaryMonitoring;
        QCOMPARE(monitoring.profileId, profiles[index]);
        QCOMPARE(instance.pointBindings.size(), counts[index]);
        QCOMPARE(instance.pointSlots.size(), counts[index]);
        QCOMPARE(monitoring.signalBindings.size(), counts[index]);
        QCOMPARE(instance.configurationStatus, equipment::ConfigurationStatus::Ready);
        QCOMPARE(monitoring.externalSystemId, QString("isolated-forward"));
        QCOMPARE(monitoring.externalObjectId, profiles[index] + ":IEC104-simulator");
        if (index < 2) QCOMPARE(monitoring.zoneAreaId, index == 0 ? QString("north-zone") : QString("south-zone"));
        else QVERIFY(monitoring.zoneAreaId.isEmpty());
        for (qsizetype signalIndex = 0; signalIndex < monitoring.signalBindings.size(); ++signalIndex) {
            const auto &signal = monitoring.signalBindings[signalIndex];
            const auto &slot = instance.pointSlots[signalIndex];
            const auto &binding = instance.pointBindings[signalIndex];
            QCOMPARE(signal.slotId, slot.slotId);
            QCOMPARE(binding.slotId, slot.slotId);
            QCOMPARE(binding.pointId, "point-" + profiles[index] + "-" + signal.role);
            QVERIFY(!points.contains(binding.pointId));
            points.insert(binding.pointId);
            QVERIFY(signal.role != "dischargeCount" && signal.role != "operationCount");
            if (slot.allowedPointTypes == QVector<equipment::PointSemantic>{equipment::PointSemantic::SinglePoint}) {
                ++booleanCount;
                QVERIFY(signal.activeValue.has_value());
                if (!*signal.activeValue) ++reversePolarityCount;
                QVERIFY(slot.unit.isEmpty());
            } else {
                ++analogCount;
                QCOMPARE(slot.allowedPointTypes, QVector<equipment::PointSemantic>{equipment::PointSemantic::Analog});
                QVERIFY(!signal.activeValue.has_value());
                units.insert(slot.unit);
            }
        }
    }
    QCOMPARE(points.size(), 38);
    QCOMPARE(booleanCount, 19);
    QCOMPARE(analogCount, 19);
    QCOMPARE(reversePolarityCount, 3);
    QCOMPARE(units, (QSet<QString>{"℃", "°C", "ppm", "mA", "MPa", "kPa", "kg/m³", "V", "A", "%"}));
    const auto references = equipment::equipmentPointReferences(directory);
    QCOMPARE(references.size(), 38);
    // Directory payloads carry configuration only; neither import nor restore
    // fabricates a command, a live sample or an activation field.
    const auto object = QJsonDocument::fromJson(record.directoryJson).object();
    QVERIFY(!object.contains("activeRevision"));
    QVERIFY(!object.contains("controlTargets"));
    QVERIFY(!object.contains("currentValues"));
}

void EquipmentPackageTest::specializedMonitoringClonePreservesSemanticsAndRequiresCompleteReferences()
{
    const auto source = specializedDirectory();
    const auto payload = project::EquipmentDirectoryPackageCodec::encode(specializedRecord());
    const auto mappings = specializedRewrites();
    equipment::EquipmentDirectoryRecord record;
    QString error;
    QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::Clone,
        mappings, &record, &error), qPrintable(error));
    QCOMPARE(record.projectId, QString("copy-specialized-project"));
    QCOMPARE(record.revisionId, QString("copy-specialized-revision"));
    QCOMPARE(record.rowVersion, 1ULL);
    equipment::EquipmentDirectory copy;
    QVERIFY(equipment::decodeEquipmentDirectory(record.directoryJson, &copy));
    QCOMPARE(copy.projectId, record.projectId);
    QCOMPARE(copy.equipment.size(), source.equipment.size());
    for (qsizetype index = 0; index < source.areas.size(); ++index) {
        QCOMPARE(copy.areas[index].areaId, "copy-" + source.areas[index].areaId);
        QCOMPARE(copy.areas[index].stationId, QString("copy-specialized-station"));
        QCOMPARE(copy.areas[index].name, source.areas[index].name);
    }
    for (qsizetype index = 0; index < source.equipment.size(); ++index) {
        const auto &original = source.equipment[index];
        const auto &cloned = copy.equipment[index];
        QCOMPARE(cloned.equipmentId, "copy-" + original.equipmentId);
        QCOMPARE(cloned.stationId, QString("copy-specialized-station"));
        QCOMPARE(cloned.areaId, "copy-" + original.areaId);
        QCOMPARE(cloned.configurationStatus, equipment::ConfigurationStatus::Pending);
        QCOMPARE(cloned.auxiliaryMonitoring->profileId, original.auxiliaryMonitoring->profileId);
        QCOMPARE(cloned.auxiliaryMonitoring->zoneAreaId, original.auxiliaryMonitoring->zoneAreaId.isEmpty()
            ? QString{} : "copy-" + original.auxiliaryMonitoring->zoneAreaId);
        QVERIFY(cloned.auxiliaryMonitoring->externalSystemId.isEmpty());
        QVERIFY(cloned.auxiliaryMonitoring->externalObjectId.isEmpty());
        for (qsizetype signalIndex = 0; signalIndex < original.pointSlots.size(); ++signalIndex) {
            const auto &slot = original.pointSlots[signalIndex];
            const auto &clonedSlot = cloned.pointSlots[signalIndex];
            const auto &binding = original.pointBindings[signalIndex];
            const auto &clonedBinding = cloned.pointBindings[signalIndex];
            const auto &signal = original.auxiliaryMonitoring->signalBindings[signalIndex];
            const auto &clonedSignal = cloned.auxiliaryMonitoring->signalBindings[signalIndex];
            QCOMPARE(clonedSlot.slotId, "copy-" + original.equipmentId + "-" + slot.slotId);
            QCOMPARE(clonedSlot.unit, slot.unit);
            QCOMPARE(clonedSlot.allowedPointTypes, slot.allowedPointTypes);
            QCOMPARE(clonedBinding.bindingId, "copy-" + binding.bindingId);
            QCOMPARE(clonedBinding.pointId, "copy-" + binding.pointId);
            QCOMPARE(clonedBinding.slotId, clonedSlot.slotId);
            QCOMPARE(clonedSignal.slotId, clonedSlot.slotId);
            QCOMPARE(clonedSignal.role, signal.role);
            QCOMPARE(clonedSignal.activeValue, signal.activeValue);
        }
    }
    const auto before = record.directoryJson;
    const QVector<QPair<QString, QString>> omissions{
        {"area", "north-zone"}, {"area", "south-zone"},
        {"equipmentSlot", "device-access/slot-locked"},
        {"logicalPoint", "point-ups-load"}, {"equipmentBinding", "binding-gis-density"},
    };
    for (const auto &[type, id] : omissions) {
        QVERIFY2(!project::EquipmentDirectoryPackageCodec::decode(payload, project::ProjectPackageImportMode::Clone,
            specializedRewrites(type, id), &record, &error), qPrintable(type + ":" + id));
        QCOMPARE(record.directoryJson, before);
        QCOMPARE(record.projectId, QString("copy-specialized-project"));
    }
}

void EquipmentPackageTest::specializedMonitoringImportAndCloneRemainInactive()
{
    const auto sourceDirectoryRecord = specializedRecord();
    const auto now = QDateTime::fromString("2026-10-23T01:02:03.456Z", Qt::ISODateWithMs);
    const project::Project sourceProject{sourceDirectoryRecord.projectId, "专用监视隔离验收",
        project::ProjectStatus::Active, sourceDirectoryRecord.revisionId, 42, now, now};
    project::ProjectRevision sourceRevision;
    sourceRevision.projectId = sourceDirectoryRecord.projectId;
    sourceRevision.revisionId = sourceDirectoryRecord.revisionId;
    sourceRevision.revisionNumber = 3;
    sourceRevision.status = project::ProjectRevisionStatus::Published;
    sourceRevision.rowVersion = 37;
    sourceRevision.createdAtUtc = now;
    sourceRevision.updatedAtUtc = now;
    sourceRevision.forwardRuntimeModelJson = R"({"schemaVersion":6,"channels":[]})";
    sourceRevision.forwardRuntimeModelSha256 = QCryptographicHash::hash(
        sourceRevision.forwardRuntimeModelJson, QCryptographicHash::Sha256).toHex();
    sourceRevision.forwardRuntimeSourceRowVersion = sourceRevision.rowVersion;
    QVERIFY(sourceRevision.hasCurrentForwardRuntimeArtifact());
    const auto projectPayload = project::ProjectPackageCodec::encode(sourceProject);
    const auto revisionPayload = project::ProjectRevisionPackageCodec::encode(sourceRevision);
    QVERIFY(!projectPayload.isEmpty());
    QVERIFY(!revisionPayload.isEmpty());
    for (const auto mode : {project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
        const auto mappings = mode == project::ProjectPackageImportMode::Clone
            ? specializedRewrites() : project::ReferenceRewriteMap{};
        project::Project importedProject;
        project::ProjectRevision importedRevision;
        equipment::EquipmentDirectoryRecord importedDirectory;
        QString error;
        QVERIFY2(project::ProjectPackageCodec::decode(projectPayload, mode, mappings, &importedProject, &error), qPrintable(error));
        QVERIFY2(project::ProjectRevisionPackageCodec::decode(revisionPayload, mode, mappings, &importedRevision, &error), qPrintable(error));
        QVERIFY2(project::EquipmentDirectoryPackageCodec::decode(
            project::EquipmentDirectoryPackageCodec::encode(sourceDirectoryRecord), mode, mappings, &importedDirectory, &error), qPrintable(error));
        QCOMPARE(importedProject.status, project::ProjectStatus::PendingActivation);
        QVERIFY(importedProject.activeRevisionId.isEmpty());
        QCOMPARE(importedRevision.status, project::ProjectRevisionStatus::Draft);
        QVERIFY(importedRevision.forwardRuntimeModelJson.isEmpty());
        QVERIFY(importedRevision.forwardRuntimeModelSha256.isEmpty());
        QCOMPARE(importedRevision.forwardRuntimeSourceRowVersion, 0ULL);
        QVERIFY(!importedRevision.hasCurrentForwardRuntimeArtifact());
        QCOMPARE(importedDirectory.projectId, importedProject.projectId);
        QCOMPARE(importedDirectory.revisionId, importedRevision.revisionId);
        QCOMPARE(importedDirectory.rowVersion, 1ULL);
        equipment::EquipmentDirectory directory;
        QVERIFY(equipment::decodeEquipmentDirectory(importedDirectory.directoryJson, &directory));
        QCOMPARE(equipment::equipmentPointReferences(directory).size(), 38);
    }
}

void EquipmentPackageTest::specializedMonitoringRejectsResealedSemanticCorruption()
{
    const auto payload = project::EquipmentDirectoryPackageCodec::encode(specializedRecord());
    QVERIFY(!payload.isEmpty());
    equipment::EquipmentDirectoryRecord destination = sourceRecord();
    const auto before = destination.directoryJson;
    for (int mutation = 0; mutation < 4; ++mutation) {
        auto envelope = QJsonDocument::fromJson(payload).object();
        auto directory = envelope.value("directory").toObject();
        auto devices = directory.value("equipment").toArray();
        const int deviceIndex = mutation == 2 ? 3 : mutation == 3 ? 4 : 0;
        auto instance = devices[deviceIndex].toObject();
        auto monitoring = instance.value("auxiliaryMonitoring").toObject();
        if (mutation == 0) {
            auto roleEntries = monitoring.value("signals").toArray();
            auto armed = roleEntries[1].toObject();
            armed.remove("activeValue");
            roleEntries[1] = armed;
            monitoring["signals"] = roleEntries;
        } else if (mutation == 1) {
            monitoring["zoneAreaId"] = "missing-zone";
        } else if (mutation == 2) {
            auto slotEntries = instance.value("slots").toArray();
            auto pressure = slotEntries[0].toObject();
            pressure["unit"] = "V";
            slotEntries[0] = pressure;
            instance["slots"] = slotEntries;
        } else {
            auto roleEntries = monitoring.value("signals").toArray();
            auto current = roleEntries[0].toObject();
            current["role"] = "dischargeCount";
            roleEntries[0] = current;
            monitoring["signals"] = roleEntries;
        }
        instance["auxiliaryMonitoring"] = monitoring;
        devices[deviceIndex] = instance;
        directory["equipment"] = devices;
        envelope["directory"] = directory;
        envelope["contentSha256"] = QString::fromLatin1(QCryptographicHash::hash(
            encode(directory), QCryptographicHash::Sha256).toHex());
        QString error;
        QVERIFY2(!project::EquipmentDirectoryPackageCodec::decode(encode(envelope),
            project::ProjectPackageImportMode::BackupRestore, {}, &destination, &error), qPrintable(QString::number(mutation)));
        QVERIFY(!error.isEmpty());
        QCOMPARE(destination.directoryJson, before);
        QCOMPARE(destination.projectId, QString("project-1"));
    }
}

QTEST_GUILESS_MAIN(EquipmentPackageTest)
#include "test_equipment_package.moc"
