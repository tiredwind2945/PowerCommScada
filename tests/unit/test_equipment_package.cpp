#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentOperationPackageCodec.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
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
}

class EquipmentPackageTest : public QObject
{
    Q_OBJECT
private slots:
    void directoryRoundTripsAllCoverageAndExactValues();
    void cloneRewritesHierarchyAndInstanceLocalDefinitions();
    void rejectCorruptionAndIncompleteMappingsAtomically();
    void operationBackupIsEvidenceOnly();
    void participantDependencies();
};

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

QTEST_GUILESS_MAIN(EquipmentPackageTest)
#include "test_equipment_package.moc"
