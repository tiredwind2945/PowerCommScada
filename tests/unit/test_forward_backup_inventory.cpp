#include "powercommscada/project/ForwardBackupInventory.h"
#include "powercommscada/project/ForwardConfigurationCapture.h"
#include "powercommscada/project/ForwardConfigurationZip.h"
#include "powercommscada/project/ForwardConfigurationImport.h"

#include <QCryptographicHash>
#include <QBuffer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace powercommscada;
using namespace powercommscada::project;

namespace {
ForwardBackupInventory inventory()
{
    ForwardBackupInventory value;
    value.project.projectId = "project-1";
    value.project.name = "采集转发";
    value.revision.projectId = value.project.projectId;
    value.revision.revisionId = "revision-1";
    value.revision.revisionNumber = 1;
    value.setup = {value.project.projectId, value.revision.revisionId, 1,
        QJsonDocument(emptyEngineeringSetup(u"project-1", u"forward")).toJson(QJsonDocument::Compact)};
    Channel channel;
    channel.projectId = value.project.projectId;
    channel.revisionId = value.revision.revisionId;
    channel.channelId = "channel-1";
    channel.nodeId = "node-1";
    channel.protocolId = "iec104";
    value.channels.append(channel);
    LogicalPoint point;
    point.projectId = value.project.projectId;
    point.revisionId = value.revision.revisionId;
    point.pointId = "point-1";
    point.name = "开关";
    point.iec104Inputs.append({"binding-1", "channel-1", 1, 1, true});
    value.points.append(point);
    const auto now = QDateTime::currentDateTimeUtc();
    value.project.createdAtUtc = value.project.updatedAtUtc = now;
    value.revision.createdAtUtc = value.revision.updatedAtUtc = now;
    value.channels[0].createdAtUtc = value.channels[0].updatedAtUtc = now;
    value.points[0].createdAtUtc = value.points[0].updatedAtUtc = now;
    return value;
}

ForwardingConfigurationRecord forwarding(const ForwardingConfiguration &value)
{
    const auto bytes = encodeForwardingConfiguration(value);
    return {"project-1", "revision-1", 1, bytes,
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)};
}
}

class ForwardBackupInventoryTest : public QObject {
    Q_OBJECT
private slots:
    void auxiliaryScreensExcludeDynamicRulesAndPanels() {
        auto value = inventory();
        value.setup.setupJson = QJsonDocument(emptyEngineeringSetup(u"project-1", u"auxiliary")).toJson(QJsonDocument::Compact);
        value.auxiliary.emplace();
        QJsonObject element{{"id", "frame"}, {"kind", "rectangle"}, {"x", 0}, {"y", 0},
            {"width", 180}, {"height", 90}, {"rotation", 0}, {"layer", 0}, {"templateVersion", 1},
            {"stroke", "#334455"}, {"fill", "none"}, {"strokeWidth", 1}, {"text", ""}};
        QString error;
        const auto accepts = [&] {
            QJsonObject scene{{"schemaVersion", 1}, {"projectId", "project-1"}, {"screenId", "floor"},
                {"name", "楼层"}, {"width", 800}, {"height", 480}, {"background", "#ffffff"},
                {"gridSize", 10}, {"elements", QJsonArray{element}}, {"resources", QJsonArray{}}};
            value.auxiliary->screens = {{"project-1", "revision-1", "floor", 1,
                QJsonDocument(scene).toJson(QJsonDocument::Compact)}};
            return validateForwardBackupInventory(value, &error);
        };
        QVERIFY2(accepts(), qPrintable(error));
        element["panel"] = QJsonObject{{"type", "history"}, {"minutes", 60}};
        QVERIFY(!accepts());
        QCOMPARE(error, QStringLiteral("AUXILIARY_BACKUP_SCREEN_INVALID"));
        element.remove("panel");
        const QJsonObject condition{{"source", "primary"}, {"op", "gt"}, {"value", "10"}};
        element["displayRules"] = QJsonArray{QJsonObject{{"match", "all"}, {"conditions", QJsonArray{condition}},
            {"effect", "hide"}, {"text", ""}, {"color", "#333333"}}};
        QVERIFY(!accepts());
        QCOMPARE(error, QStringLiteral("AUXILIARY_BACKUP_SCREEN_INVALID"));
    }
    void validatesScopeAndBindings() {
        auto value = inventory(); QString error;
        QVERIFY2(validateForwardBackupInventory(value, &error), qPrintable(error));
        value.points[0].revisionId = "other";
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_POINT_INVALID"));
        value = inventory(); value.channels.clear();
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_INPUT_CHANNEL_MISSING"));
        value = inventory(); value.channels.append(value.channels.first());
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_CHANNEL_INVALID"));
        value = inventory(); value.points.append(value.points.first());
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_POINT_INVALID"));
    }
    void rejectsWrongScheme() {
        auto value = inventory(); QString error;
        value.setup.setupJson = QJsonDocument(emptyEngineeringSetup(u"project-1", u"central")).toJson(QJsonDocument::Compact);
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_SCHEME_INVALID"));
    }
    void checksForwardingReferences() {
        auto value = inventory(); QString error;
        ForwardingConfiguration configuration; configuration.projectId = "project-1";
        ForwardingDestination destination;
        destination.destinationId = "destination-1"; destination.name = "接收端";
        destination.nodeId = "node-1"; destination.enabled = true;
        destination.protocol = ForwardingProtocol::Iec104Server;
        destination.iec104Server = ForwardingIec104ServerSettings{};
        configuration.destinations.append(destination);
        configuration.iec104Ranges.append({"range-1", "destination-1", "channel-1", 1, 1, 10, 1, 1, true});
        value.forwarding = forwarding(configuration);
        QVERIFY2(validateForwardBackupInventory(value, &error), qPrintable(error));
        configuration.iec104Ranges[0].sourceChannelId = "missing";
        value.forwarding = forwarding(configuration);
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_RANGE_CHANNEL_MISSING"));
        value.forwarding->sha256 = QByteArray(32, 'x');
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_FORWARDING_INVALID"));
        configuration.iec104Ranges.clear();
        ForwardingMapping mapping;
        mapping.mappingId = "mapping-1"; mapping.destinationId = "destination-1";
        mapping.sourcePointId = "missing"; mapping.enabled = true;
        mapping.iec104Address = ForwardingIec104Address{1, 30};
        configuration.mappings.append(mapping);
        value.forwarding = forwarding(configuration);
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_MAPPING_POINT_MISSING"));
        configuration.mappings[0].sourcePointId = "point-1";
        value.forwarding = forwarding(configuration);
        QVERIFY2(validateForwardBackupInventory(value, &error), qPrintable(error));
    }
    void requiresDeclaredPointBaselines() {
        auto value = inventory(); QString error;
        auto input = emptyEngineeringSetup(u"project-1", u"forward");
        input["generated"] = QJsonObject{
            {"templateVersion", EngineeringTemplateVersion}, {"channels", QJsonObject{}},
            {"points", QJsonObject{}}, {"equipment", QJsonObject{}}, {"screens", QJsonObject{}},
            {"origins", QJsonObject{}}, {"screenKeys", QJsonObject{}},
            {"inputSha256", QString(64, '0')}, {"revisionRowVersion", "1"},
            {"pointStorage", QJsonObject{{"schemaVersion", 1}, {"count", 1}}}};
        value.setup.setupJson = QJsonDocument(input).toJson(QJsonDocument::Compact);
        QVERIFY2(validateEngineeringSetupRecord(value.setup, &error), qPrintable(error));
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_BASELINE_COUNT_MISMATCH"));
        EngineeringPointBaseline baseline;
        baseline.projectId = "project-1"; baseline.revisionId = "revision-1"; baseline.pointId = "point-1";
        baseline.point = {{"type", "single_point"}, {"name", "开关"}, {"unit", ""},
            {"inputs", QJsonDocument::fromJson(encodeIec104InputBindings(value.points[0].iec104Inputs)).array()},
            {"historyPolicy", QJsonValue::Null}};
        baseline.origin = {{"channelId", "channel-1"}, {"sourcePointKey", "source-1"},
            {"fileId", "file-1"}, {"row", 2}, {"equipmentId", ""}, {"equipmentCode", ""},
            {"stationId", "station-1"}, {"stationCode", "A"}, {"unassigned", true}};
        QVERIFY(validateEngineeringPointBaseline(baseline));
        value.baselines.append(baseline);
        QVERIFY2(validateForwardBackupInventory(value, &error), qPrintable(error));
        value.baselines[0].pointId = "missing";
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_BASELINE_REFERENCE_MISSING"));
        value.baselines[0].pointId = "point-1";
        auto secondPoint = value.points.first(); secondPoint.pointId = "point-2";
        value.points.append(secondPoint);
        auto secondBaseline = baseline; secondBaseline.pointId = "point-2";
        value.baselines.append(secondBaseline);
        auto generated = input["generated"].toObject();
        generated["pointStorage"] = QJsonObject{{"schemaVersion", 1}, {"count", 2}};
        input["generated"] = generated;
        value.setup.setupJson = QJsonDocument(input).toJson(QJsonDocument::Compact);
        QVERIFY(!validateForwardBackupInventory(value, &error));
        QCOMPARE(error, QString("FORWARD_BACKUP_BASELINE_SOURCE_DUPLICATE"));
    }
    void plaintextCaptureRoundTripAndFailureIsolation() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto value = inventory(); QString error;
        ForwardConfigurationCaptureControl control; control.authorize = [](QString *) { return true; };
        ForwardConfigurationCaptureMetadata meta{"backup-1", "prototype-1", "source-1", "domain-1", "1", QDateTime::currentDateTimeUtc()};
        const auto path = dir.filePath("capture");
        QVERIFY2(writeForwardConfigurationCapture(path, value, meta, control, &error), qPrintable(error));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto bytes = file.readAll();
        QVERIFY(bytes.startsWith("POWERCOMMSCADA-FORWARD-CONFIG-1\n"));
        QVERIFY(bytes.contains("channel-1")); QVERIFY(bytes.contains("project-1"));
        QVERIFY(!(file.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
        ForwardBackupInventory decoded;
        QVERIFY2(readForwardConfigurationCapture(file, control, &decoded, &error), qPrintable(error));
        QCOMPARE(decoded.project.projectId, value.project.projectId); QCOMPARE(decoded.revision.revisionId, value.revision.revisionId);
        QCOMPARE(decoded.channels, value.channels); QCOMPARE(decoded.points, value.points); QCOMPARE(decoded.setup.setupJson, value.setup.setupJson);
        QVERIFY(!writeForwardConfigurationCapture(path, value, meta, control, &error));
        file.close(); QFile bad(dir.filePath("bad")); QVERIFY(bad.open(QIODevice::ReadWrite));
        auto corrupted = bytes; const auto position = corrupted.indexOf("source-1"); QVERIFY(position > 0);
        corrupted[position] = 'S'; QCOMPARE(bad.write(corrupted), qint64(corrupted.size()));
        decoded.project.name = "must-clear"; QVERIFY(!readForwardConfigurationCapture(bad, control, &decoded, &error));
        QCOMPARE(error, QString("FORWARD_CAPTURE_DIGEST_INVALID")); QVERIFY(decoded.project.name.isEmpty());
        bad.close(); QVERIFY(bad.open(QIODevice::ReadWrite | QIODevice::Truncate));
        QCOMPARE(bad.write(bytes.first(bytes.size() - 1)), qint64(bytes.size() - 1));
        QVERIFY(!readForwardConfigurationCapture(bad, control, &decoded, &error));
        control.authorize = [](QString *) { return false; };
        QVERIFY(!writeForwardConfigurationCapture(dir.filePath("denied"), value, meta, control, &error));
        QVERIFY(!QFile::exists(dir.filePath("denied"))); QVERIFY(!readForwardConfigurationCapture(bad, control, &decoded, &error));
    }
    void incompleteOrDuplicateRecordsAreRejectedEvenWithValidDigest() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto value = inventory(); QString error;
        ForwardConfigurationCaptureControl control; control.authorize = [](QString *) { return true; };
        ForwardConfigurationCaptureMetadata meta{"backup-1", "prototype-1", "source-1", "domain-1", "1", QDateTime::currentDateTimeUtc()};
        const auto path = dir.filePath("good"); QVERIFY(writeForwardConfigurationCapture(path, value, meta, control, &error));
        QFile original(path); QVERIFY(original.open(QIODevice::ReadOnly)); const auto originalLines = original.readAll().split('\n');
        for (bool duplicate : {false, true}) {
            auto lines = originalLines; lines.removeLast(); lines.removeLast();
            if (duplicate) lines.insert(3, lines[2]); else lines.removeAt(4);
            QByteArray content; for (const auto &line : lines) content += line + '\n';
            const auto digest = QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex();
            content += QJsonDocument(QJsonObject{{"recordType", "forwardConfigurationEnd"},
                {"recordCount", QString::number(lines.size()-2)}, {"sha256", QString::fromLatin1(digest)}}).toJson(QJsonDocument::Compact) + '\n';
            QFile file(dir.filePath(duplicate ? "duplicate" : "missing")); QVERIFY(file.open(QIODevice::ReadWrite));
            QCOMPARE(file.write(content), qint64(content.size())); ForwardBackupInventory decoded; decoded.project.name = "must-clear";
            QVERIFY(!readForwardConfigurationCapture(file, control, &decoded, &error)); QVERIFY(decoded.project.name.isEmpty());
            QCOMPARE(error, duplicate ? QString("FORWARD_CAPTURE_RECORD_INVALID") : QString("FORWARD_CAPTURE_SCOPE_INVALID"));
        }
    }
    void plaintextBaselinesAndForwardingRoundTrip() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto value = inventory(); QString error;
        auto input = emptyEngineeringSetup(u"project-1", u"forward");
        input["generated"] = QJsonObject{{"templateVersion", EngineeringTemplateVersion},
            {"channels", QJsonObject{}}, {"points", QJsonObject{}}, {"equipment", QJsonObject{}},
            {"screens", QJsonObject{}}, {"origins", QJsonObject{}}, {"screenKeys", QJsonObject{}},
            {"inputSha256", QString(64, '0')}, {"revisionRowVersion", "1"},
            {"pointStorage", QJsonObject{{"schemaVersion", 1}, {"count", 1}}}};
        value.setup.setupJson = QJsonDocument(input).toJson(QJsonDocument::Compact);
        EngineeringPointBaseline baseline;
        baseline.projectId = "project-1"; baseline.revisionId = "revision-1"; baseline.pointId = "point-1";
        baseline.point = {{"type", "single_point"}, {"name", "开关"}, {"unit", ""},
            {"inputs", QJsonDocument::fromJson(encodeIec104InputBindings(value.points[0].iec104Inputs)).array()},
            {"historyPolicy", QJsonValue::Null}};
        baseline.origin = {{"channelId", "channel-1"}, {"sourcePointKey", "source-1"},
            {"fileId", "file-1"}, {"row", 2}, {"equipmentId", ""}, {"equipmentCode", ""},
            {"stationId", "station-1"}, {"stationCode", "A"}, {"unassigned", true}};
        value.baselines.append(baseline);
        ForwardingConfiguration config; config.projectId = "project-1";
        ForwardingDestination destination; destination.destinationId = "destination-1";
        destination.name = "接收端"; destination.nodeId = "node-1"; destination.enabled = true;
        destination.iec104Server = ForwardingIec104ServerSettings{}; config.destinations.append(destination);
        ForwardingMapping mapping; mapping.mappingId = "mapping-1"; mapping.destinationId = "destination-1";
        mapping.sourcePointId = "point-1"; mapping.enabled = true;
        mapping.iec104Address = ForwardingIec104Address{1, 30}; config.mappings.append(mapping);
        value.forwarding = forwarding(config);
        ForwardConfigurationCaptureControl control; control.authorize = [](QString *) { return true; };
        ForwardConfigurationCaptureMetadata meta{"backup-1", "prototype-1", "source-1", "domain-1", "1", QDateTime::currentDateTimeUtc()};
        const auto path = dir.filePath("capture");
        QVERIFY2(writeForwardConfigurationCapture(path, value, meta, control, &error), qPrintable(error));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); ForwardBackupInventory decoded;
        QVERIFY2(readForwardConfigurationCapture(file, control, &decoded, &error), qPrintable(error));
        QCOMPARE(decoded.baselines.size(), 1); QCOMPARE(decoded.baselines[0].origin, baseline.origin);
        QCOMPARE(decoded.baselines[0].point, baseline.point);
        QVERIFY(decoded.forwarding); QCOMPARE(decoded.forwarding->configurationJson, value.forwarding->configurationJson);
    }
    void revokedAuthorizationDoesNotPublishFile() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto value = inventory(); QString error; int calls = 0;
        ForwardConfigurationCaptureControl control;
        control.authorize = [&](QString *) { return ++calls < 4; };
        ForwardConfigurationCaptureMetadata meta{"backup-1", "prototype-1", "source-1", "domain-1", "1", QDateTime::currentDateTimeUtc()};
        const auto path = dir.filePath("capture");
        QVERIFY(!writeForwardConfigurationCapture(path, value, meta, control, &error));
        QCOMPARE(error, QString("FORWARD_CAPTURE_AUTHORIZATION_REVOKED"));
        QVERIFY(!QFile::exists(path));
        QVERIFY(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
    }
    void standardZipRoundTripAndCorruptionRejection() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto value=inventory(); QString error;
        ForwardConfigurationCaptureControl control; control.authorize=[](QString *){return true;};
        ForwardConfigurationCaptureMetadata metadata{"backup-1","test-1","source-1","domain-1","1",QDateTime::currentDateTimeUtc()};
        const auto path=dir.filePath("backup.zip");
        QVERIFY2(writeForwardConfigurationZip(path,value,metadata,control,&error),qPrintable(error));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));const auto bytes=file.readAll();
        QVERIFY(bytes.startsWith("PK\x03\x04"));
        const auto unzip=QStandardPaths::findExecutable("unzip");
        if(!unzip.isEmpty()){QProcess command;command.start(unzip,{"-t",path});QVERIFY(command.waitForFinished(30000));QCOMPARE(command.exitCode(),0);}
        ForwardBackupInventory restored;QVERIFY2(readForwardConfigurationZip(file,control,&restored,&error),qPrintable(error));
        QCOMPARE(restored.points,value.points);QCOMPARE(restored.channels,value.channels);
        QVERIFY(!writeForwardConfigurationZip(path,value,metadata,control,&error));
        for(int offset : {0,int(bytes.size()/2),int(bytes.size()-1)}) {
            auto damaged=bytes;damaged[offset]^=1;QBuffer broken(&damaged);QVERIFY(broken.open(QIODevice::ReadOnly));
            restored.project.name="must-clear";QVERIFY(!readForwardConfigurationZip(broken,control,&restored,&error));QVERIFY(restored.project.name.isEmpty());
        }
        auto truncated=bytes.first(bytes.size()-1);QBuffer shortFile(&truncated);QVERIFY(shortFile.open(QIODevice::ReadOnly));
        QVERIFY(!readForwardConfigurationZip(shortFile,control,&restored,&error));
        auto unsafe=bytes;unsafe.replace("manifest.json","../evil!.json");QBuffer unsafeFile(&unsafe);QVERIFY(unsafeFile.open(QIODevice::ReadOnly));
        QVERIFY(!readForwardConfigurationZip(unsafeFile,control,&restored,&error));
        auto trailing=bytes+QByteArray("extra");QBuffer trailingFile(&trailing);QVERIFY(trailingFile.open(QIODevice::ReadOnly));
        QVERIFY(!readForwardConfigurationZip(trailingFile,control,&restored,&error));
        int checks=0;control.authorize=[&](QString *){return ++checks<4;};
        QVERIFY(!writeForwardConfigurationZip(dir.filePath("denied.zip"),value,metadata,control,&error));
        QVERIFY(!QFile::exists(dir.filePath("denied.zip")));
    }
    void pointAssignmentsSurviveMultipleSegments() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto value=inventory(); QString error;
        equipment::EquipmentDirectory directory;directory.projectId=value.project.projectId;
        const auto directoryBytes=equipment::encodeEquipmentDirectory(directory);QVERIFY(!directoryBytes.isEmpty());
        value.directory=equipment::EquipmentDirectoryRecord{value.project.projectId,value.revision.revisionId,1,directoryBytes,QCryptographicHash::hash(directoryBytes,QCryptographicHash::Sha256)};
        equipment::PointAssignmentRecord assignments{value.project.projectId,value.revision.revisionId,5,{}};
        value.points.clear();
        for(int i=0;i<501;++i) {
            auto point=inventory().points.first();point.pointId=QString("point-%1").arg(i,4,10,QChar('0'));
            value.points.append(point);assignments.assignments.append({point.pointId,"unassigned","",1});
        }
        value.assignments=assignments;
        ForwardConfigurationCaptureControl control;control.authorize=[](QString *){return true;};
        ForwardConfigurationCaptureMetadata metadata{"backup-1","test-1","source-1","domain-1","1",QDateTime::currentDateTimeUtc()};
        const auto path=dir.filePath("backup.zip");QVERIFY2(writeForwardConfigurationZip(path,value,metadata,control,&error),qPrintable(error));
        QFile file(path);QVERIFY(file.open(QIODevice::ReadOnly));ForwardBackupInventory restored;
        QVERIFY2(readForwardConfigurationZip(file,control,&restored,&error),qPrintable(error));
        QVERIFY(restored.directory);QVERIFY(restored.assignments);QCOMPARE(restored.assignments->assignments.size(),501);
        QCOMPARE(restored.assignments->rowVersion,quint64(5));QCOMPARE(restored.assignments->assignments.last().pointId,QString("point-0500"));
        value.assignments->assignments.append(value.assignments->assignments.first());
        QVERIFY(!validateForwardBackupInventory(value,&error));QCOMPARE(error,QString("FORWARD_BACKUP_ASSIGNMENTS_INVALID"));
    }
    void importPreparesNewDraftAndRequiresNodeMapping() {
        const auto source=inventory();Project target;target.projectId="new-project";target.name="新工程";
        ProjectRevision draft;draft.projectId=target.projectId;draft.revisionId="new-draft";draft.revisionNumber=1;draft.rowVersion=3;
        ForwardBackupInventory prepared;QString error;
        QVERIFY(!prepareForwardConfigurationImport(source,target,draft,2,{},&prepared,&error));
        QCOMPARE(error,QString("FORWARD_IMPORT_NODE_MAPPING_MISSING"));QVERIFY(prepared.points.isEmpty());
        QVERIFY2(prepareForwardConfigurationImport(source,target,draft,2,{{"node-1","new-node"}},&prepared,&error),qPrintable(error));
        QCOMPARE(prepared.project.projectId,QString("new-project"));QCOMPARE(prepared.revision.rowVersion,quint64(4));
        QCOMPARE(prepared.setup.rowVersion,quint64(2));QCOMPARE(prepared.channels.first().nodeId,QString("new-node"));
        QCOMPARE(prepared.points.first().revisionId,QString("new-draft"));
        QCOMPARE(prepared.points.first().iec104Inputs.first().channelId,source.points.first().iec104Inputs.first().channelId);
        QCOMPARE(source.channels.first().nodeId,QString("node-1"));
        target.activeRevisionId="already-active";target.status=ProjectStatus::Active;
        QVERIFY(!prepareForwardConfigurationImport(source,target,draft,2,{{"node-1","new-node"}},&prepared,&error));
        QCOMPARE(error,QString("FORWARD_IMPORT_TARGET_INVALID"));
    }
    void zipFiftyThousandPoints() {
        if(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_FORWARD_BACKUP_50K")!=1)QSKIP("Explicit 50k backup test only");
        QTemporaryDir dir;QVERIFY(dir.isValid());auto value=inventory();const auto pointTemplate=value.points.first();value.points.clear();
        equipment::EquipmentDirectory directory;directory.projectId=value.project.projectId;
        const auto directoryBytes=equipment::encodeEquipmentDirectory(directory);QVERIFY(!directoryBytes.isEmpty());
        value.directory=equipment::EquipmentDirectoryRecord{value.project.projectId,value.revision.revisionId,1,directoryBytes,QCryptographicHash::hash(directoryBytes,QCryptographicHash::Sha256)};
        equipment::PointAssignmentRecord assignments{value.project.projectId,value.revision.revisionId,1,{}};
        for(int i=0;i<50000;++i){auto point=pointTemplate;point.pointId=QString("point-%1").arg(i,6,10,QChar('0'));assignments.assignments.append({point.pointId,"unassigned","",1});value.points.append(std::move(point));}
        value.assignments=std::move(assignments);
        ForwardConfigurationCaptureControl control;control.deadline=QDeadlineTimer(180000);control.authorize=[](QString *){return true;};
        ForwardConfigurationCaptureMetadata metadata{"backup-50k","test-1","source-1","domain-1","1",QDateTime::currentDateTimeUtc()};
        QString error;const auto path=dir.filePath("backup.zip");
        QVERIFY2(writeForwardConfigurationZip(path,value,metadata,control,&error),qPrintable(error));
        QFile file(path);QVERIFY(file.open(QIODevice::ReadOnly));ForwardBackupInventory restored;
        QVERIFY2(readForwardConfigurationZip(file,control,&restored,&error),qPrintable(error));
        QCOMPARE(restored.points.size(),50000);QCOMPARE(restored.points.last().pointId,QString("point-049999"));
        QVERIFY(restored.assignments);QCOMPARE(restored.assignments->assignments.size(),50000);
    }
    void importKeepsStaleGenerationStale() {
        auto source=inventory();source.revision.rowVersion=2;
        auto setup=emptyEngineeringSetup(u"project-1",u"forward");
        setup["generated"]=QJsonObject{{"templateVersion",EngineeringTemplateVersion},{"channels",QJsonObject{}},
            {"points",QJsonObject{}},{"equipment",QJsonObject{}},{"screens",QJsonObject{}},{"origins",QJsonObject{}},
            {"screenKeys",QJsonObject{}},{"inputSha256",QString(64,'0')},{"revisionRowVersion","1"}};
        source.setup.setupJson=QJsonDocument(setup).toJson(QJsonDocument::Compact);
        auto oldProjection=engineeringSetupReadProjection(source.setup);QVERIFY(oldProjection);QVERIFY(!oldProjection->generationInputCurrent);
        Project target;target.projectId="target-project";target.name="新工程";
        ProjectRevision draft;draft.projectId=target.projectId;draft.revisionId="target-draft";draft.revisionNumber=1;draft.rowVersion=3;
        ForwardBackupInventory result;QString error;
        QVERIFY2(prepareForwardConfigurationImport(source,target,draft,2,{{"node-1","target-node"}},&result,&error),qPrintable(error));
        auto projection=engineeringSetupReadProjection(result.setup);QVERIFY(projection);QVERIFY(!projection->generationInputCurrent);
        QCOMPARE(projection->generatedRevisionRowVersion,quint64(1));
        auto generated=setup["generated"].toObject();generated["inputSha256"]=QString::fromLatin1(engineeringDigest(engineeringEditableSetup(setup)));
        generated["revisionRowVersion"]="2";setup["generated"]=generated;source.setup.setupJson=QJsonDocument(setup).toJson(QJsonDocument::Compact);
        QVERIFY2(prepareForwardConfigurationImport(source,target,draft,2,{{"node-1","target-node"}},&result,&error),qPrintable(error));
        projection=engineeringSetupReadProjection(result.setup);QVERIFY(projection);QVERIFY(projection->generationInputCurrent);
        QCOMPARE(projection->generatedRevisionRowVersion,quint64(4));
    }
    void importPinsResolvedNodeOverOriginalPointFile() {
        auto source=inventory();auto setup=emptyEngineeringSetup(u"project-1",u"forward");
        const QByteArray csv="sourcePointId,name,type,ioa,typeId,nodeId\np1,Point,single_point,1,1,node-1\n";
        QJsonObject file{{"fileId","file-1"},{"name","points.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(csv.toBase64())},
            {"sha256",QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
        QJsonObject entry{{"channelId","channel-1"},{"name","Collection"},{"vendor","Vendor"},{"protocolId","iec104"},{"nodeId",""},
            {"remoteAddress","192.0.2.10"},{"port",2404},{"commonAddress",1},{"stationTimeZone","UTC"},{"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","site"},{"stationName","Station"},{"files",QJsonArray{file}}};
        setup["sources"]=QJsonArray{entry};source.setup.setupJson=QJsonDocument(setup).toJson(QJsonDocument::Compact);
        Project target;target.projectId="new-project";target.name="New";ProjectRevision draft;draft.projectId=target.projectId;draft.revisionId="new-draft";draft.revisionNumber=1;
        ForwardBackupInventory result;QString error;QVERIFY2(prepareForwardConfigurationImport(source,target,draft,2,{{"node-1","new-node"}},&result,&error),qPrintable(error));
        const auto imported=QJsonDocument::fromJson(result.setup.setupJson).object()["sources"].toArray().first().toObject();
        QCOMPARE(imported["nodeId"].toString(),QString("new-node"));
        QCOMPARE(imported["files"].toArray().first().toObject()["contentBase64"].toString(),QString::fromLatin1(csv.toBase64()));
        source.channels.clear();source.points.clear();const auto unresolved=forwardImportUnresolvedNodeKey(u"channel-1");QVERIFY(!unresolved.isEmpty());
        QVERIFY(!prepareForwardConfigurationImport(source,target,draft,2,{},&result,&error));QCOMPARE(error,QString("FORWARD_IMPORT_NODE_MAPPING_MISSING"));
        QVERIFY2(prepareForwardConfigurationImport(source,target,draft,2,{{unresolved,"new-node"}},&result,&error),qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(result.setup.setupJson).object()["sources"].toArray().first().toObject()["nodeId"].toString(),QString("new-node"));
    }
};
QTEST_APPLESS_MAIN(ForwardBackupInventoryTest)
#include "test_forward_backup_inventory.moc"
