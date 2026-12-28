#include "powercommscada/project/SclAcquisition.h"
#include "powercommscada/project/EngineeringReview.h"
#include "powercommscada/project/EngineeringPointBaseline.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/EngineeringStaging.h"
#include "powercommscada/project/EngineeringInspection.h"
#include "../support/central_engineering_input.h"
#include <algorithm>
#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include "powercommscada/business/auxiliary/LocationDrawingNames.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/EngineeringSourceOrder.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include <QJsonDocument>
#include <QBuffer>
#include <QFile>
#include <QDir>
#include <QImage>
#include <QTest>
#include <QSet>
#include <QtEndian>
using powercommscada::business::auxiliary::planAuxiliaryStructure;
using namespace powercommscada;
using namespace powercommscada::project;
namespace {
QByteArray encoded(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QByteArray siteTriangleGlb() {
    QByteArray json=R"({
        "asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
        "buffers":[{"byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,0,1]}]
    })";
    while(json.size()%4)json.append(' ');
    QByteArray glb("glTF");
    const auto append=[&](quint32 value){
        const auto word=qToLittleEndian(value);
        glb.append(reinterpret_cast<const char *>(&word),sizeof(word));
    };
    append(2);append(28+json.size()+36);append(json.size());
    glb.append("JSON");glb.append(json);
    append(36);glb.append("BIN\0",4);
    // Three little-endian FLOAT VEC3 positions on the XZ plane.
    for(int i=0;i<9;++i)append(i==3||i==8?0x3f800000u:0u);
    return glb;
}
QJsonObject upload(QByteArray csv,QString id="file-1") {
    return {{"fileId",id},{"name","vendor.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(csv.toBase64())},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex())},
        {"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
}
const QByteArray goodCsv="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,equipmentName,category\n"
    "t01,Temperature,analog,100,13,C,env01,Environment,environment\n"
    "s01,Smoke,single_point,101,1,,fire01,Fire,fire\n";
EngineeringSnapshot snapshot() {
    EngineeringSnapshot s;s.project.projectId="project-1";s.project.name="Station";
    s.revision.projectId=s.project.projectId;s.revision.revisionId="draft-1";s.revision.revisionNumber=1;
    auto input=emptyEngineeringSetup(u"project-1",u"auxiliary");
    QJsonObject source{{"channelId","channel-1"},{"name","Collection"},{"vendor","Vendor"},{"protocolId","iec104"},
        {"nodeId","node-1"},{"remoteAddress","192.0.2.10"},{"port",2404},{"commonAddress",1},{"stationTimeZone","UTC"},
        {"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","site"},{"stationName","Station"},
        {"files",QJsonArray{upload(goodCsv)}}};
    input.insert("sources",QJsonArray{source});s.setup={s.project.projectId,s.revision.revisionId,1,encoded(input)};return s;
}
void replaceFiles(EngineeringSnapshot &s,const QJsonArray &files) {
    auto input=QJsonDocument::fromJson(s.setup.setupJson).object();auto sources=input.value("sources").toArray();auto source=sources[0].toObject();
    source.insert("files",files);sources[0]=source;input.insert("sources",sources);s.setup.setupJson=encoded(input);
}
EngineeringSnapshot generated() {
    auto s=snapshot();const auto plan=planEngineeringSetup(s,{"node-1"});s.channels=plan.projection.channels;s.points=plan.projection.points;
    s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
    s.screens=plan.projection.screens;auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input.insert("generated",plan.projection.generated);s.setup.setupJson=encoded(input);return s;
}
bool has(const EngineeringPlan &p,const QString &code){for(const auto &v:p.report.value("issues").toArray())if(v.toObject().value("code")==code)return true;return false;}
EngineeringSnapshot runtimeDraft(const QByteArray &table=QStringLiteral("RTU,名称\n0,温湿度1#温度\n1,温湿度1#湿度\n").toUtf8(),int typeId=36){
    auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
    input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
    auto source=input["sources"].toArray()[0].toObject();source["remoteAddress"]="127.0.0.1";source["files"]=QJsonArray{upload(table)};input["sources"]=QJsonArray{source};s.setup.setupJson=encoded(input);
    const auto structure=planAuxiliaryStructure(s,{});input["generated"]=structure.projection.generated;
    s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(structure.projection.directory)};
    QJsonArray mappings;int n=0;
    for(const auto &v:structure.report["auxiliaryAnalysis"].toObject()["records"].toArray()){const auto r=v.toObject();if(r["disposition"]!="input_slot")continue;++n;
        mappings.append(QJsonObject{{"equipmentId",r["equipmentId"]},{"slotId",r["slotId"]},{"pointId",QString("p-%1").arg(n)},{"inputBindingId",QString("i-%1").arg(n)},{"equipmentBindingId",QString("b-%1").arg(n)},{"channelId",r["channelId"]},{"fileId",r["fileId"]},{"sourceKey",r["recordId"]},{"sourceSheet",r["sheet"]},{"sourceRow",r["row"]},{"ioa",10000+n},{"typeId",typeId},{"unit",""}});}
    auto a=input["auxiliaryDraft"].toObject();a["runtime"]=QJsonObject{{"schemaVersion",1},{"purpose","simulation"},{"confirmed",true},{"mappings",mappings}};input["auxiliaryDraft"]=a;s.setup.setupJson=encoded(input);return s;
}
}
class EngineeringSetupTest:public QObject {
    Q_OBJECT
private slots:
    void stationSclSelectionKeepsOriginalAndPointIdentity() {
        using namespace powercommscada::project;
        QFile file(QFINDTESTDATA("../forward/data/iec61850_minimal.scd"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto xml=file.readAll();
        const auto catalog=inspectStationScl(xml,"IED1","S1");
        QVERIFY2(catalog.error.isEmpty(),qPrintable(catalog.error));QCOMPARE(catalog.points.size(),2);
        const auto select=[&](QByteArray bytes,QJsonArray reports,QJsonArray points,QJsonObject instances={}){
            const auto sha=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
            QJsonObject selection{{"ied","IED1"},{"accessPoint","S1"},{"sha256",sha},{"reports",reports},{"points",points},{"reportInstances",instances}};
            return selectSclPoints({{"channelId","channel"},{"mms",selection}},
                {{sha,QJsonObject{{"sha256",sha},{"bytes",bytes.size()},{"packed",QString::fromLatin1(qCompress(bytes).toBase64())}}}});
        };
        const auto report=catalog.reports.first().toObject()["key"].toString();
        const auto key=catalog.points.first().toObject()["key"].toString();
        auto missingConfRev=xml;
        missingConfRev.replace("configRef=\"true\"","configRef=\"false\"");
        const auto unavailable=inspectStationScl(missingConfRev,"IED1","S1");
        QVERIFY(!unavailable.reports.first().toObject()["subscribable"].toBool());
        QVERIFY(!select(missingConfRev,{report},{key}).error.isEmpty());
        auto numericFlags=xml;
        numericFlags.replace("dataSet=\"true\"","dataSet=\"1\"");
        QVERIFY(select(numericFlags,{report},{key}).error.isEmpty());
        const auto valid=select(xml,{report},{key});
        QVERIFY2(valid.error.isEmpty(),qPrintable(valid.error));
        QCOMPARE(valid.points.size(),1);
        QVERIFY(!valid.points.first().toObject()["timestamp"].toString().isEmpty());
        const auto revised=select(xml+"\n",{report},{key});
        QCOMPARE(valid.points.first().toObject()["id"],revised.points.first().toObject()["id"]);
        QVERIFY(!select(xml,{"unknown"},{key}).error.isEmpty());
        QVERIFY(!select(xml,{report},{key,key}).error.isEmpty());
        QVERIFY(!inspectStationScl("<!DOCTYPE SCL><SCL/>").error.isEmpty());
        xml.replace("RptEnabled max=\"1\"","RptEnabled max=\"3\"");
        QVERIFY(!select(xml,{report},{key}).error.isEmpty());
        const auto indexed=select(xml,{report},{key},{{report,2}});
        QVERIFY2(indexed.error.isEmpty(),qPrintable(indexed.error));
        QCOMPARE(indexed.reports.first().toObject()["reference"].toString(),"LLN0$RP$urcb02");
        QVERIFY(indexed.runtimeXml.contains("name=\"urcb02\""));
    }
    void historyRetentionPeriodValidationAndPackageRoundTrip() {
        auto record=snapshot().setup;auto input=emptyEngineeringSetup(record.projectId,u"auxiliary");
        for(int days:{1,365,36500}){
            input["historyRetentionDays"]=days;record.setupJson=encoded(input);QJsonObject decoded;
            QVERIFY(decodeEngineeringSetup(record.setupJson,&decoded));QCOMPARE(engineeringSetupSummary(record)["historyRetentionDays"],QJsonValue(days));
            EngineeringSetupRecord restored;const auto payload=EngineeringSetupPackageCodec::encode(record);QVERIFY(!payload.isEmpty());
            QVERIFY(EngineeringSetupPackageCodec::decode(payload,ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(restored.setupJson,record.setupJson);
        }
        for(const auto value:{QJsonValue(0),QJsonValue(36501),QJsonValue(1.5),QJsonValue("365"),QJsonValue(true),QJsonValue()}){
            input["historyRetentionDays"]=value;QJsonObject decoded;QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
        }
    }
    void stationInformationValidationAndPackageRoundTrip() {
        const QJsonObject station{{"name",QStringLiteral("育仁变电站")},{"voltageLevel","110"},{"city",QStringLiteral("杭州市")}};
        QVERIFY(validateStationInfo(station));
        for(const auto key:{"name","voltageLevel","city"}){auto bad=station;bad[key]="";QVERIFY(!validateStationInfo(bad));}
        auto bad=station;bad["address"]="extra";QVERIFY(!validateStationInfo(bad));
        bad=station;bad["city"]="bad\ncity";QVERIFY(!validateStationInfo(bad));
        auto record=snapshot().setup;auto input=emptyEngineeringSetup(record.projectId,u"auxiliary");input["stationInfo"]=station;record.setupJson=encoded(input);
        QJsonObject decoded;QVERIFY(decodeEngineeringSetup(record.setupJson,&decoded));
        QCOMPARE(engineeringSetupSummary(record)["stationInfo"].toObject(),station);
        const auto payload=EngineeringSetupPackageCodec::encode(record);QVERIFY(!payload.isEmpty());
        EngineeringSetupRecord restored;QString error;
        QVERIFY2(EngineeringSetupPackageCodec::decode(payload,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
        QCOMPARE(restored.setupJson,record.setupJson);
    }
    void auxiliarySiteDraftAndPackageRoundTrip() {
        const auto glb=siteTriangleGlb();
        const QJsonObject anchor{{"equipmentId","meter"},{"point",QJsonArray{.25,0,.5}}};
        const QJsonObject model{
            {"schemaVersion",1},{"stationId","station"},{"name",QStringLiteral("控制室")},
            {"glbBase64",QString::fromLatin1(glb.toBase64())},
            {"sha256",QString::fromLatin1(QCryptographicHash::hash(glb,QCryptographicHash::Sha256).toHex())},
            {"calibration",QJsonObject{{"origin",QJsonArray{0,0,0}},{"axis",QJsonArray{1,0,0}},
                {"east",12},{"north",34},{"height",-1},{"distance",4.8},{"bearing",90}}},
            {"anchors",QJsonArray{anchor}}};
        const QJsonObject sites{{"schemaVersion",1},{"models",QJsonArray{model}}};
        auto record=snapshot().setup;
        const auto base=emptyEngineeringSetup(record.projectId,u"auxiliary");
        record.setupJson=encoded(base);
        const auto summary=engineeringSetupSummary(record);
        QVERIFY(!summary.isEmpty());
        auto input=base;
        input["auxiliarySites"]=sites;
        record.setupJson=encoded(input);
        QString error;
        QJsonObject decoded;
        QVERIFY2(validateEngineeringSetupRecord(record,&error),qPrintable(error));
        QVERIFY2(decodeEngineeringSetup(record.setupJson,&decoded,&error),qPrintable(error));
        QCOMPARE(decoded.value("auxiliarySites").toObject(),sites);
        QCOMPARE(engineeringSetupSummary(record),summary);
        const auto projection=engineeringSetupReadProjection(record);
        QVERIFY(projection);
        QCOMPARE(projection->summary,summary);
        QVERIFY(!engineeringEditableSetup(decoded).contains("auxiliarySites"));
        QCOMPARE(engineeringDigest(engineeringEditableSetup(decoded)),engineeringDigest(engineeringEditableSetup(base)));
        QCOMPARE(engineeringStructureDigest(decoded),engineeringStructureDigest(base));
        QVERIFY(engineeringDigest(decoded)!=engineeringDigest(base));
        for(const auto scheme:{"forward","central"}){
            auto invalid=input;
            invalid["scheme"]=scheme;
            QVERIFY(!decodeEngineeringSetup(encoded(invalid),&decoded));
        }

        equipment::EquipmentDirectory directory;
        directory.projectId=record.projectId;
        directory.stations.append({"station","Station","S1",{}});
        directory.equipment.append({"meter","station",{},"Temperature","environment","T1",{}});
        QVERIFY(auxiliarySiteReferences(sites,directory));
        auto wrong=directory;
        wrong.equipment.first().stationId="other";
        QVERIFY(!auxiliarySiteReferences(sites,wrong));
        const auto directoryJson=equipment::encodeEquipmentDirectory(directory);
        const equipment::EquipmentDirectoryRecord directoryRecord{record.projectId,record.revisionId,1,
            directoryJson,QCryptographicHash::hash(directoryJson,QCryptographicHash::Sha256)};
        const auto package=EngineeringSetupPackageCodec::encode(record,PackageCoverage::FullProject);
        QVERIFY(validateProductionPackagePayload(u"project.engineeringSetups",package));
        const auto backup=EngineeringSetupPackageCodec::encode(record,PackageCoverage::FullBackup);
        EngineeringSetupRecord restored;
        QVERIFY2(EngineeringSetupPackageCodec::decode(backup,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
        QCOMPARE(restored.setupJson,record.setupJson);
        QVERIFY(EngineeringSetupPackageCodec::encode(record,PackageCoverage::SanitizedTemplate).isEmpty());

        ReferenceRewriteMap rewrites;
        QVERIFY(rewrites.add(u"project",record.projectId,u"new-project"));
        QVERIFY(rewrites.add(u"projectRevision",record.revisionId,u"new-revision"));
        QVERIFY(!EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::Clone,rewrites,&restored));
        QVERIFY(rewrites.add(u"station",u"station",u"new-station"));
        QVERIFY(!EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::Clone,rewrites,&restored));
        QVERIFY(rewrites.add(u"equipment",u"meter",u"new-meter"));
        QVERIFY2(EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::Clone,rewrites,&restored,&error),qPrintable(error));
        QCOMPARE(restored.projectId,QString("new-project"));
        QCOMPARE(restored.revisionId,QString("new-revision"));
        QVERIFY(decodeEngineeringSetup(restored.setupJson,&decoded));
        const auto clonedSites=decoded.value("auxiliarySites").toObject();
        auto expectedModel=model,expectedAnchor=anchor;
        expectedModel["stationId"]="new-station";
        expectedAnchor["equipmentId"]="new-meter";
        expectedModel["anchors"]=QJsonArray{expectedAnchor};
        QCOMPARE(clonedSites.value("models").toArray(),QJsonArray{expectedModel});
        const auto clonedModel=clonedSites.value("models").toArray().first().toObject();
        QCOMPARE(QByteArray::fromBase64(clonedModel.value("glbBase64").toString().toLatin1()),glb);
        equipment::EquipmentDirectoryRecord clonedRecord;
        QVERIFY2(EquipmentDirectoryPackageCodec::decode(EquipmentDirectoryPackageCodec::encode(directoryRecord),
            ProjectPackageImportMode::Clone,rewrites,&clonedRecord,&error),qPrintable(error));
        equipment::EquipmentDirectory clonedDirectory;
        QVERIFY(equipment::decodeEquipmentDirectory(clonedRecord.directoryJson,&clonedDirectory));
        QVERIFY(auxiliarySiteReferences(clonedSites,clonedDirectory));
        QVERIFY(!auxiliarySiteReferences(sites,clonedDirectory));
    }
    void realStationPdfEvidenceWhenProvided() {
        const auto evidence=qEnvironmentVariable("POWERCOMM_TEST_PDF_EVIDENCE"),originals=qEnvironmentVariable("POWERCOMM_TEST_PDF_ORIGINALS");
        if(evidence.isEmpty()||originals.isEmpty())QSKIP("Explicit real PDF evidence directory required");
        auto s=generated();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();QJsonArray files,documents;int n=0;
        for(const auto &name:QDir(originals).entryList({"*.pdf"},QDir::Files,QDir::Name)){
            QFile raw(QDir(originals).filePath(name));QVERIFY(raw.open(QIODevice::ReadOnly));auto f=upload(raw.readAll(),QString("pdf-%1").arg(++n));f["format"]="pdf";f["name"]=name;files.append(f);
            QFile file(QDir(evidence).filePath(name+".json"));QVERIFY(file.open(QIODevice::ReadOnly));auto d=QJsonDocument::fromJson(file.readAll()).object();d["fileId"]=f["fileId"];d["sourceSha256"]=f["sha256"];documents.append(d);
        }
        input["drawings"]=files;s.setup.setupJson=encoded(input);equipment::EquipmentDirectory directory;
        QVERIFY(equipment::decodeEquipmentDirectory(s.directory.directoryJson,&directory));QCOMPARE(directory.equipment.size(),2);
        directory.equipment[0].code="TT09";directory.equipment[0].name=QStringLiteral("温度传感器 TT09");
        directory.equipment[1].code="HT09";directory.equipment[1].name=QStringLiteral("湿度传感器 HT09");s.directory.directoryJson=equipment::encodeEquipmentDirectory(directory);
        const auto plan=business::auxiliary::planAuxiliaryLocations(s,documents,directory.stations[0].stationId);
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        const auto pages=plan.report["locationAnalysis"].toObject()["pages"].toArray();
        QStringList names;
        for(const auto &value:pages) {
            const auto page=value.toObject();
            const auto name=page.value("name").toString();
            QCOMPARE(page.value("preview").toObject().value("name").toString(),name);
            names.append(name);
        }
        QCOMPARE(names,(QStringList{"B1","1F","2F",QStringLiteral("1F · SF6")}));
        QCOMPARE(plan.report["locationAnalysis"].toObject()["matched"].toInt(),2);
        QFile report(QDir(evidence).filePath("real-plan.json"));QVERIFY(report.open(QIODevice::WriteOnly));report.write(encoded(plan.report));
        QJsonArray scenes;for(const auto &scene:plan.projection.screens)scenes.append(QJsonDocument::fromJson(scene.sceneJson).object());
        QFile output(QDir(evidence).filePath("real-scenes.json"));QVERIFY(output.open(QIODevice::WriteOnly));output.write(QJsonDocument(scenes).toJson());
    }

    void locationDrawingNamesUsePageEvidenceAndAvoidUnverifiedFloors() {
        using business::auxiliary::locationDrawingNames;
        using business::auxiliary::locationFloorHint;
        QVERIFY(locationFloorHint(QStringLiteral("双鉴_#2楼梯间西门")).isEmpty());
        QCOMPARE(locationFloorHint(QStringLiteral("二楼#2楼梯间西门")),QString("2F"));
        const auto names=locationDrawingNames({
            {"explicit","station-a","1F.pdf",{QStringLiteral("二层平面图")},{}},
            {"basement","station-a","underground.pdf",{QStringLiteral("地下二层布置图")},{}},
            {"roof","station-a","3F.pdf",{QStringLiteral("屋面层平面图")},{}},
            {"second","station-a","2F.pdf",{},{}},
            {"custom","station-a","2F.pdf",{},QStringLiteral("人工位置图")},
            {"original-1","station-b","PW3586BS-BD0207-08.pdf",{},{}},
            {"original-2","station-b",QStringLiteral("4.800m层平面布置图.pdf"),{},{}},
            {"original-3","station-c",QStringLiteral("%%p0.000m层平面布置图.pdf"),{},{}},
        });
        QCOMPARE(names.value("explicit"),QString("2F"));
        QCOMPARE(names.value("basement"),QString("B2"));
        QCOMPARE(names.value("roof"),QStringLiteral("屋面"));
        QCOMPARE(names.value("second"),QStringLiteral("2F · 图2"));
        QCOMPARE(names.value("custom"),QStringLiteral("人工位置图"));
        QCOMPARE(names.value("original-1"),QStringLiteral("平面图 1"));
        QCOMPARE(names.value("original-2"),QStringLiteral("标高 4.800m"));
        QCOMPARE(names.value("original-3"),QString("1F"));
    }

    void existingStationDrawingGenerationPreservesSourcesAndManualPositions() {
        auto s=generated();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        auto pdf=upload("%PDF-1.4\noriginal source\n%%EOF\n","pdf-1");pdf["format"]="pdf";pdf["name"]="floor.pdf";input["drawings"]=QJsonArray{pdf};s.setup.setupJson=encoded(input);
        equipment::EquipmentDirectory directory;QVERIFY(equipment::decodeEquipmentDirectory(s.directory.directoryJson,&directory));
        const auto station=directory.stations[0].stationId;
        const QJsonObject geometry{{"schemaVersion",1},{"units","relative"},{"bounds",QJsonArray{100,-300,500,-100}},
            {"layers",QJsonArray{QJsonObject{{"name","pdf:source-v3"},{"count",0}},QJsonObject{{"name","pdf:wall"},{"count",4}}}},
            {"segments",QJsonArray{QJsonObject{{"a",QJsonArray{100,-300}},{"b",QJsonArray{500,-300}},{"layer","pdf:wall"}},QJsonObject{{"a",QJsonArray{500,-300}},{"b",QJsonArray{500,-100}},{"layer","pdf:wall"}},QJsonObject{{"a",QJsonArray{500,-100}},{"b",QJsonArray{100,-100}},{"layer","pdf:wall"}},QJsonObject{{"a",QJsonArray{100,-100}},{"b",QJsonArray{100,-300}},{"layer","pdf:wall"}}}},
            {"polygons",QJsonArray{}},{"texts",QJsonArray{}},{"warnings",QJsonArray{}}};
        const auto device=directory.equipment[0];
        QJsonObject word{{"text",device.code},{"bbox",QJsonArray{190,190,210,210}},{"anchorEligible",true}};
        QJsonObject page{{"number",1},{"sourceOutlinePlan",geometry},{"words",QJsonArray{word}},
            {"textMethod","recognized"},{"detectedTitles",QJsonArray{QStringLiteral("二层平面图")}}};
        QJsonObject document{{"fileId","pdf-1"},{"sourceSha256",pdf["sha256"]},{"pageCount",1},{"pages",QJsonArray{page}}};
        using business::auxiliary::planAuxiliaryLocations;
        auto plan=planAuxiliaryLocations(s,{document},station);
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));QVERIFY(plan.projection.locationsOnly);
        QCOMPARE(equipment::encodeEquipmentDirectory(plan.projection.directory),s.directory.directoryJson);
        QCOMPARE(plan.projection.points.size(),s.points.size());QCOMPARE(plan.projection.channels.size(),s.channels.size());
        QCOMPARE(plan.projection.generated["inputSha256"],input["generated"].toObject()["inputSha256"]);
        QCOMPARE(plan.report["locationAnalysis"].toObject()["matched"].toInt(),1);
        QCOMPARE(plan.report["locationAnalysis"].toObject()["pending"].toInt(),1);
        auto scene=QJsonDocument::fromJson(plan.projection.screens[0].sceneJson).object();auto elements=scene["elements"].toArray();
        QCOMPARE(scene.value("name").toString(),QString("2F"));
        auto preview=scene;preview["resources"]=QJsonArray{};
        QCOMPARE(plan.report["locationAnalysis"].toObject()["pages"].toArray()[0].toObject()["preview"].toObject(),preview);
        auto secondPage=page;secondPage["number"]=2;auto multiple=document;multiple["pageCount"]=2;multiple["pages"]=QJsonArray{page,secondPage};
        QCOMPARE(planAuxiliaryLocations(s,{multiple},station).report["locationAnalysis"].toObject()["matched"].toInt(),0);
        const QJsonArray selected{QJsonObject{{"fileId","pdf-1"},{"page",1}}};
        const auto selectedPlan=planAuxiliaryLocations(s,{multiple},station,selected);QVERIFY(selectedPlan.ready);
        QVERIFY(selectedPlan.sha256!=plan.sha256); // Selection is part of the generation token's evidence.
        QCOMPARE(selectedPlan.report["locationAnalysis"].toObject()["pages"].toArray().size(),1);
        QCOMPARE(selectedPlan.report["locationAnalysis"].toObject()["pages"].toArray()[0].toObject().value("name").toString(),QString("2F"));
        QCOMPARE(selectedPlan.report["locationAnalysis"].toObject()["matched"].toInt(),1);
        QCOMPARE(selectedPlan.projection.points.size(),s.points.size());
        QVERIFY(has(planAuxiliaryLocations(s,{multiple},station,{QJsonObject{{"fileId","pdf-1"},{"page",3}}}),"LOCATION_SELECTION_CHANGED"));
        QCOMPARE(elements.size(),1);QCOMPARE(elements[0].toObject()["equipmentId"].toString(),device.equipmentId);
        QCOMPARE(elements[0].toObject()["placementStatus"].toString(),QString("automatic"));
        auto marker=elements[0].toObject();marker["x"]=123;marker["placementStatus"]="manual";elements[0]=marker;scene["elements"]=elements;
        s.screens=plan.projection.screens;s.screens[0].sceneJson=encoded(scene);input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto repeat=planAuxiliaryLocations(s,{document},station);QVERIFY(repeat.ready);QCOMPARE(repeat.projection.screens[0].sceneJson,s.screens[0].sceneJson);
        QCOMPARE(repeat.report["locationAnalysis"].toObject()["preserved"].toInt(),1);
        auto legacy=scene;legacy["name"]="floor";s.screens[0].sceneJson=encoded(legacy);
        auto baseline=plan.projection.generated;auto oldScreens=baseline["screens"].toObject();
        oldScreens[scene.value("screenId").toString()]=legacy;baseline["screens"]=oldScreens;
        input["generated"]=baseline;s.setup.setupJson=encoded(input);
        const auto renamed=planAuxiliaryLocations(s,{document},station);QVERIFY(renamed.ready);
        QCOMPARE(renamed.projection.screens[0].sceneJson,encoded(scene));
        auto custom=legacy;custom["name"]=QStringLiteral("现场手工楼层名");s.screens[0].sceneJson=encoded(custom);
        const auto keepName=planAuxiliaryLocations(s,{document},station);QVERIFY(keepName.ready);
        QCOMPARE(keepName.projection.screens[0].sceneJson,encoded(custom));
        QVERIFY(has(planAuxiliaryLocations(s,{document},"other-station"),"LOCATION_STATION_INVALID"));
        document["sourceSha256"]=QString(64,'f');QVERIFY(has(planAuxiliaryLocations(s,{document},station),"LOCATION_SOURCE_INVALID"));document["sourceSha256"]=pdf["sha256"];
        s.screens.clear();page["words"]=QJsonArray{word,word};document["pages"]=QJsonArray{page};
        const auto ambiguous=planAuxiliaryLocations(s,{document},station);QVERIFY(ambiguous.ready);QCOMPARE(ambiguous.report["locationAnalysis"].toObject()["matched"].toInt(),0);
        word["anchorEligible"]=false;page["words"]=QJsonArray{word};document["pages"]=QJsonArray{page};
        QCOMPARE(planAuxiliaryLocations(s,{document},station).report["locationAnalysis"].toObject()["matched"].toInt(),0);
        word["anchorEligible"]=true;word["bbox"]=QJsonArray{900,900,920,920};page["words"]=QJsonArray{word};document["pages"]=QJsonArray{page};
        QCOMPARE(planAuxiliaryLocations(s,{document},station).report["locationAnalysis"].toObject()["matched"].toInt(),0);

        directory.equipment[0].name=QStringLiteral("传感器");
        directory.equipment[1].name=QStringLiteral("双鉴_10kV开关室东侧");
        s.directory.directoryJson=equipment::encodeEquipmentDirectory(directory);
        const auto boundPoint=std::find_if(s.points.begin(),s.points.end(),[&](const auto &p){return p.pointId==device.pointBindings[0].pointId;});
        QVERIFY(boundPoint!=s.points.end());
        boundPoint->name=QStringLiteral("传感器_1楼10kV开关室西北角_状态");
        const QJsonObject room{{"text",QStringLiteral("10kV配电装置室")},{"bbox",QJsonArray{190,190,210,210}},{"anchorEligible",true}};
        page["detectedTitles"]=QJsonArray{QStringLiteral("一层平面图")};page["words"]=QJsonArray{room};
        document["pages"]=QJsonArray{page};
        const auto roomPlan=planAuxiliaryLocations(s,{document},station);
        QVERIFY2(roomPlan.ready,qPrintable(QString::fromUtf8(encoded(roomPlan.report))));
        QVERIFY(roomPlan.projection.locationRoomsChanged);
        auto withoutNewRooms=roomPlan.projection.directory;
        withoutNewRooms.areas=directory.areas;
        for(int i=0;i<withoutNewRooms.equipment.size();++i)withoutNewRooms.equipment[i].areaId=directory.equipment[i].areaId;
        QCOMPARE(equipment::encodeEquipmentDirectory(withoutNewRooms),s.directory.directoryJson);
        const auto &roomDirectory=roomPlan.projection.directory;
        QCOMPARE(roomDirectory.areas.size(),directory.areas.size()+2);
        QCOMPARE(roomDirectory.areas.last().name,QStringLiteral("10kV配电装置室"));
        QCOMPARE(roomDirectory.equipment[0].areaId,roomDirectory.areas.last().areaId);
        QCOMPARE(roomDirectory.equipment[1].areaId,roomDirectory.areas.last().areaId);
        QCOMPARE(roomPlan.projection.points,s.points);
        const auto roomAnalysis=roomPlan.report["locationAnalysis"].toObject();
        QCOMPARE(roomAnalysis["matched"].toInt(),2);
        QCOMPARE(roomAnalysis["roomsAssigned"].toInt(),2);
        const auto roomElements=roomAnalysis["pages"].toArray()[0].toObject()["preview"].toObject()["elements"].toArray();
        QVERIFY(roomElements[0].toObject()["x"]!=roomElements[1].toObject()["x"] || roomElements[0].toObject()["y"]!=roomElements[1].toObject()["y"]);
        for(const auto &v:roomAnalysis["equipment"].toArray()){
            QCOMPARE(v.toObject()["matchMethod"].toString(),QString("room"));
            QCOMPARE(v.toObject()["label"],room["text"]);
        }
        secondPage=page;secondPage["number"]=2;secondPage["detectedTitles"]=QJsonArray{QStringLiteral("二层平面图")};
        document["pageCount"]=2;document["pages"]=QJsonArray{page,secondPage};
        const auto repeatedRoom=planAuxiliaryLocations(s,{document},station,selected).report["locationAnalysis"].toObject();
        QCOMPARE(repeatedRoom["matched"].toInt(),1);
        QCOMPARE(repeatedRoom["equipment"].toArray()[1].toObject()["status"].toString(),QString("ambiguous"));

        s.screens=roomPlan.projection.screens;
        input["generated"]=roomPlan.projection.generated;s.setup.setupJson=encoded(input);
        auto legacyPositions=QJsonDocument::fromJson(s.screens[0].sceneJson).object();
        auto legacyElements=legacyPositions["elements"].toArray();
        for(qsizetype i=0;i<legacyElements.size();++i){
            auto marker=legacyElements[i].toObject();marker["placementStatus"]="provisional";legacyElements[i]=marker;
        }
        legacyPositions["elements"]=legacyElements;s.screens[0].sceneJson=encoded(legacyPositions);
        document["pageCount"]=1;document["pages"]=QJsonArray{page};
        const auto backfill=planAuxiliaryLocations(s,{document},station);
        QVERIFY(backfill.ready);
        QCOMPARE(backfill.report["locationAnalysis"].toObject()["roomsAssigned"].toInt(),2);
        QCOMPARE(backfill.report["locationAnalysis"].toObject()["preserved"].toInt(),2);
        QCOMPARE(backfill.report["locationAnalysis"].toObject()["positionsConfirmed"].toInt(),2);
        QCOMPARE(backfill.projection.screens[0].sceneJson,roomPlan.projection.screens[0].sceneJson);
        auto editedDirectory=backfill.projection.directory;
        editedDirectory.areas.append({"manual-room",station,{},equipment::AreaType::Room,QStringLiteral("人工房间"),{},{},0});
        editedDirectory.equipment[0].areaId="manual-room";
        s.directory.directoryJson=equipment::encodeEquipmentDirectory(editedDirectory);
        s.screens=backfill.projection.screens;
        const auto unchanged=planAuxiliaryLocations(s,{document},station);
        QVERIFY(unchanged.ready);QVERIFY(!unchanged.projection.locationRoomsChanged);
        QCOMPARE(unchanged.report["locationAnalysis"].toObject()["positionsConfirmed"].toInt(),0);
        QCOMPARE(equipment::encodeEquipmentDirectory(unchanged.projection.directory),s.directory.directoryJson);
    }

    void localPointImportKeepsFullPlanDecisionsAndSourceOrder() {
        const QList<QByteArray> inputs{goodCsv, QByteArray("sourcePointId,name,type,ioa,typeId,unit,equipmentCode,equipmentName,category\np1,First,single_point,1,1,,,,\np2,Broken,single_point,2,255,,,,\n"),
            QByteArray("name,typeId,ioa\nSwitch,1,1\nVoltage,13,2\n"),QByteArray("name,typeId,ioa\nSwitch,1,1\nBroken,255,2\n"),
            QByteArray("name,typeId,ioa\nSwitch,1,1\nVoltage,13,1\n"),QByteArray("name,typeId,ioa\nSwitch,1,0\n")};
        for (int index=0;index<inputs.size();++index) {
            auto s=snapshot();auto file=upload(inputs[index]);
            if(index>=2){file["autoRecognize"]=true;file["ioaStart"]=1;}
            replaceFiles(s,QJsonArray{file});
            auto setup=QJsonDocument::fromJson(s.setup.setupJson).object();setup["scheme"]="forward";s.setup.setupJson=encoded(setup);
            const auto full=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Full);
            const auto automatic=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic);
            QCOMPARE(automatic.ready,full.ready);
            for(const auto &key:{"issueCount","issues","warnings","files"})QCOMPARE(automatic.report[key],full.report[key]);
            const auto checked=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::PointFileCheck);
            QCOMPARE(checked.ready,full.ready);
            for(const auto &key:{"issueCount","issues","warnings","files"})QCOMPARE(checked.report[key],full.report[key]);
            QVERIFY(checked.sha256.isEmpty());QVERIFY(checked.projection.points.isEmpty());
            QVERIFY(checked.projection.channels.isEmpty());QVERIFY(checked.projection.generated.isEmpty());
            QCOMPARE(checked.report["generationEligible"],false);
            const auto compact=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::LocalPointImport);
            QCOMPARE(compact.ready,full.ready);QCOMPARE(compact.sha256,full.sha256);
            QCOMPARE(compact.report["issues"],full.report["issues"]);
            QCOMPARE(compact.report["warnings"],full.report["warnings"]);
            QCOMPARE(compact.projection.points.size(),full.projection.points.size());
            const auto fullRows=full.report["candidates"].toArray(),compactRows=compact.report["candidates"].toArray();
            QCOMPARE(compactRows.size(),fullRows.size());
            for(int i=0;i<fullRows.size();++i)for(const auto &key:{"pointId","fileId","channelId","sourceSheet","row"})
                QCOMPARE(compactRows[i].toObject().value(key),fullRows[i].toObject().value(key));
            for(int i=0;i<full.projection.points.size();++i) {
                const auto &a=full.projection.points[i],&b=compact.projection.points[i];
                QVERIFY(a==b);
            }
        }
        // Existing points and generated baselines must still use normal merge
        // and conflict handling instead of the standalone fast path.
        const auto existing=generated();
        const auto full=planEngineeringSetup(existing,{"node-1"},EngineeringPlanDetail::Full);
        const auto compact=planEngineeringSetup(existing,{"node-1"},EngineeringPlanDetail::LocalPointImport);
        QCOMPARE(compact.ready,full.ready);QCOMPARE(compact.report["issues"],full.report["issues"]);
        QCOMPARE(compact.projection.generated,full.projection.generated);
        QCOMPARE(compact.projection.points.size(),full.projection.points.size());
        for(int i=0;i<full.projection.points.size();++i)QVERIFY(full.projection.points[i]==compact.projection.points[i]);
    }
    void localPointImportMatchesFullPlanForWorkbooks() {
        for(const auto &name:{"automatic-two-sheets.xlsx","device-channel-format.xlsx",
                              "device-channel-unsupported-formula.xlsx","automatic-multisheet-10000.xlsx",
                              "automatic-multisheet-10001.xlsx"}) {
            QFile file(QFINDTESTDATA(QStringLiteral("../fixtures/pointtables/")+name));
            QVERIFY2(file.open(QIODevice::ReadOnly),name);
            auto table=upload(file.readAll());table["name"]=QString::fromLatin1(name);table["format"]="xlsx";
            table["autoRecognize"]=true;table["ioaStart"]=1;
            auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
            input["scheme"]="forward";s.setup.setupJson=encoded(input);replaceFiles(s,{table});
            const auto full=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Full);
            const auto checked=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::PointFileCheck);
            QCOMPARE(checked.ready,full.ready);
            for(const auto &key:{"issueCount","issues","warnings","files"})QCOMPARE(checked.report[key],full.report[key]);
            QVERIFY(checked.sha256.isEmpty());QVERIFY(checked.projection.points.isEmpty());
            QVERIFY(checked.projection.channels.isEmpty());QVERIFY(checked.projection.generated.isEmpty());
            QCOMPARE(checked.report["generationEligible"],false);
            const auto compact=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::LocalPointImport);
            QCOMPARE(compact.ready,full.ready);QCOMPARE(compact.report["issues"],full.report["issues"]);
            QCOMPARE(compact.report["warnings"],full.report["warnings"]);QCOMPARE(compact.sha256,full.sha256);
            QCOMPARE(compact.projection.points.size(),full.projection.points.size());
            const auto rows=compact.report["candidates"].toArray(),fullRows=full.report["candidates"].toArray();
            QCOMPARE(rows.size(),fullRows.size());
            for(int i=0;i<rows.size();++i)for(const auto &key:{"pointId","fileId","channelId","sourceSheet","row"})
                QCOMPARE(rows[i].toObject().value(key),fullRows[i].toObject().value(key));
            for(int i=0;i<full.projection.points.size();++i)QVERIFY(full.projection.points[i]==compact.projection.points[i]);
        }
    }
    void pointFileCheckKeepsConflictsAfterPreviewRows() {
        for(const auto &tail:{QByteArray("p7,Seventh,single_point,7,1,,same,Changed,general\n"),
                              QByteArray("p1,Duplicate,single_point,7,1,,same,Device,general\n"),
                              QByteArray("p7,DuplicateAddress,single_point,1,1,,same,Device,general\n")}) {
            QByteArray csv="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,equipmentName,category\n";
            for(int i=1;i<=6;++i)csv+=QString("p%1,Point%1,single_point,%1,1,,same,Device,general\n").arg(i).toUtf8();
            auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";
            s.setup.setupJson=encoded(input);replaceFiles(s,{upload(csv+tail)});
            const auto full=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Full);
            const auto checked=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::PointFileCheck);
            QVERIFY(!full.ready);QVERIFY(!checked.ready);
            for(const auto &key:{"issueCount","issues","warnings","files"})QCOMPARE(checked.report[key],full.report[key]);
        }
    }
    void pointFileCheckFallsBackForExistingOrNonisolatedInputs() {
        for(int variant=0;variant<6;++variant) {
            auto s=variant==0?generated():snapshot();
            auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";
            if(variant==1)input["scheme"]="auxiliary";
            if(variant==2)input["resolutions"]=QJsonObject{{"point.test.removed","retain"}};
            if(variant==3) {
                auto sources=input["sources"].toArray();auto second=sources.first().toObject();
                second["channelId"]="second";second["files"]=QJsonArray{upload(goodCsv,"second-file")};sources.append(second);input["sources"]=sources;
            }
            if(variant==4) {
                auto sources=input["sources"].toArray();auto source=sources.first().toObject();
                auto files=source["files"].toArray();files.append(upload(goodCsv,"second-file"));source["files"]=files;sources[0]=source;input["sources"]=sources;
            }
            if(variant==5)s.directory.directoryJson="invalid existing directory";
            s.setup.setupJson=encoded(input);
            const auto normal=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic);
            const auto checked=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::PointFileCheck);
            QCOMPARE(checked.ready,normal.ready);QCOMPARE(checked.report,normal.report);QCOMPARE(checked.sha256,normal.sha256);
            QCOMPARE(checked.projection.generated,normal.projection.generated);
        }
    }
    void sourceOrderPreservesFileRowsAndAppendsUnidentified() {
        const auto s=snapshot();
        const auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        const QJsonObject origins{{"p-z",QJsonObject{{"fileId","file-1"},{"row",2}}},
            {"p-a",QJsonObject{{"fileId","file-1"},{"row",3}}},
            {"p-missing",QJsonObject{{"fileId","gone"},{"row",1}}}};
        const auto order=engineeringSourceOrder(input,origins,{"p-a","p-missing","p-z","p-other"});
        QVERIFY(order);QCOMPARE(*order,QStringList({"p-z","p-a","p-missing","p-other"}));
        QVERIFY(!engineeringSourceOrder(input,origins,{"p-z","p-z"}));
    }
    void originalOrderReparsesRowsAndRejectsAmbiguousOrChangedSources() {
        auto s=generated();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        const auto origins=input["generated"].toObject()["origins"].toObject();
        const auto order=engineeringOriginalOrder(input,origins,u"channel-1");
        QVERIFY(order);QCOMPARE(order->size(),2);
        QMap<int,QJsonObject> rows;for(const auto &item:*order)rows.insert(item.toObject()["sourceOrder"].toInt(),item.toObject());
        QCOMPARE(rows[1]["sourceRow"].toInt(),2);QCOMPARE(rows[2]["sourceRow"].toInt(),3);
        QCOMPARE(rows[1]["fileName"].toString(),QStringLiteral("vendor.csv"));
        QCOMPARE(rows[1]["sourceSheetOrder"].toInt(),1);
        auto duplicate=origins;duplicate.insert("duplicate",origins.begin().value());
        const auto partial=engineeringOriginalOrder(input,duplicate,u"channel-1");QVERIFY(partial);QCOMPARE(partial->size(),1);
        input["resolutions"]=QJsonObject{{"changed","retain"}};
        const auto changed=engineeringOriginalOrder(input,origins,u"channel-1");QVERIFY(changed);QVERIFY(changed->isEmpty());
    }
    void originalOrderPreservesFilesSheetsAndTenThousandRows() {
        for(const auto &name:{QString("automatic-two-sheets.xlsx"),QString("automatic-multisheet-10000.xlsx")}) {
            QFile file(QFINDTESTDATA(QStringLiteral("../fixtures/pointtables/")+name));QVERIFY(file.open(QIODevice::ReadOnly));
            auto table=upload(file.readAll());table["name"]=name;table["format"]="xlsx";table["autoRecognize"]=true;table["ioaStart"]=1;
            auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";s.setup.setupJson=encoded(input);
            QJsonArray files{table};const bool small=name==u"automatic-two-sheets.xlsx";
            if(small)files.append(upload("sourcePointId,name,type,ioa,typeId\nextra,Extra,single_point,500,1\n","file-2"));
            replaceFiles(s,files);const auto plan=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::LocalPointImport);QVERIFY(plan.ready);
            input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;
            QJsonObject origins;for(const auto &value:plan.report["candidates"].toArray()) {
                auto row=value.toObject();row["channelId"]="channel-1";origins.insert(row["pointId"].toString(),row);
            }
            const auto order=engineeringOriginalOrder(input,origins,u"channel-1");QVERIFY(order);QCOMPARE(order->size(),small?5:10000);
            QMap<int,QSet<int>> groups;QSet<QString> names;
            for(const auto &value:*order){const auto row=value.toObject();groups[row["sourceSheetOrder"].toInt()].insert(row["sourceOrder"].toInt());names.insert(row["fileId"].toString());QVERIFY(row["sourceRow"].toInt()>=2);}
            QCOMPARE(groups.size(),small?3:2);QCOMPARE(names.size(),small?2:1);
            for(const auto &ordinals:groups)for(int i=1;i<=ordinals.size();++i)QVERIFY(ordinals.contains(i));
            if(small)for(const auto &value:*order)if(value.toObject()["fileId"]=="file-2")QCOMPARE(value.toObject()["sourceSheetOrder"].toInt(),3);
        }
    }
    void historySwitchSurvivesSummaryBackupAndDoesNotOverwritePolicies() {
        QCOMPARE(history::MaximumHistoryPoints,qsizetype(50000));
        QVERIFY(history::historyRecordingSupported(0));
        QVERIFY(history::historyRecordingSupported(50000));
        QVERIFY(!history::historyRecordingSupported(50001));
        QVERIFY(!emptyEngineeringSetup(u"project-1",u"forward").contains("historyRecordingEnabled"));
        QVERIFY(!emptyEngineeringSetup(u"project-1",u"auxiliary").contains("historyRecordingEnabled"));
        QVERIFY(!emptyEngineeringSetup(u"project-1",u"central").contains("historyRecordingEnabled"));
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";
        const auto legacy=planEngineeringSetup(s,{"node-1"});QVERIFY(legacy.ready);
        input["historyRecordingEnabled"]=false;s.setup.setupJson=encoded(input);
        QJsonObject decoded;QVERIFY(decodeEngineeringSetup(s.setup.setupJson,&decoded));
        QCOMPARE(engineeringSetupSummary(s.setup)["historyRecordingEnabled"],QJsonValue(false));
        const auto disabled=planEngineeringSetup(s,{"node-1"});QVERIFY(disabled.ready);
        QCOMPARE(disabled.projection.points.size(),legacy.projection.points.size());
        for(const auto &point:disabled.projection.points)QVERIFY(point.historyPolicy);
        s.points=disabled.projection.points;s.points[0].historyPolicy.reset();
        s.channels=disabled.projection.channels;s.screens=disabled.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(disabled.projection.directory)};
        input["generated"]=disabled.projection.generated;
        input["historyRecordingEnabled"]=true;s.setup.setupJson=encoded(input);
        const auto enabled=planEngineeringSetup(s,{"node-1"});QVERIFY2(enabled.ready,qPrintable(QString::fromUtf8(encoded(enabled.report))));
        for(const auto &point:enabled.projection.points) {
            const auto before=std::find_if(s.points.cbegin(),s.points.cend(),[&](const auto &p){return p.pointId==point.pointId;});
            QVERIFY(before!=s.points.cend());QCOMPARE(point.historyPolicy,before->historyPolicy);
        }
        input["historyRecordingEnabled"]=false;s.setup.setupJson=encoded(input);
        for(auto coverage:{PackageCoverage::FullProject,PackageCoverage::FullBackup}) {
            const auto raw=EngineeringSetupPackageCodec::encode(s.setup,coverage);QVERIFY(!raw.isEmpty());
            EngineeringSetupRecord restored;QVERIFY(EngineeringSetupPackageCodec::decode(raw,ProjectPackageImportMode::BackupRestore,{},&restored));
            QCOMPARE(QJsonDocument::fromJson(restored.setupJson).object()["historyRecordingEnabled"],QJsonValue(false));
        }
        input["historyRecordingEnabled"]="false";QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
        input["historyRecordingEnabled"]=QJsonValue::Null;QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
    }
    void forwardBulkInspectionPreservesLimitsAndScheme() {
        auto s=snapshot();auto input=test::centralEngineeringInput(s.project.projectId,750);input["scheme"]="forward";s.setup.setupJson=encoded(input);
        QJsonObject decoded;QString error;QVERIFY2(decodeEngineeringSetup(s.setup.setupJson,&decoded,&error),qPrintable(error));
        auto task=createEngineeringInspection(s,u"forward-inspect",u"actor");QVERIFY(task);
        while(task&&task->state=="pending")task=advanceEngineeringInspection(*task,s);
        QVERIFY(task);QCOMPARE(task->state,QString("completed"));QVERIFY(task->semanticCompleted);QCOMPARE(engineeringInspectionJson(*task)["rowCount"].toInt(),60000);QCOMPARE(engineeringInspectionJson(*task)["errorCount"].toInt(),0);
        auto chunk=parseEngineeringStagingChunk(s,*task,79,0,[]{return false;});QVERIFY(chunk);QCOMPARE(chunk->rows.size(),500);QVERIFY(chunk->more);
        auto changed=input;changed["scheme"]="central";s.setup.setupJson=encoded(changed);QVERIFY(!engineeringInspectionMatches(*task,s));
        auto sources=input["sources"].toArray();auto extra=sources.first().toObject();extra["channelId"]="channel-extra";sources.append(extra);input["sources"]=sources;QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
        input["scheme"]="auxiliary";QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
    }
    void pointBaselineRoundTripCloneAndTampering() {
        auto s=snapshot();const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);
        const auto generated=plan.projection.generated;const auto points=generated["points"].toObject(),origins=generated["origins"].toObject();
        const auto id=points.begin().key();EngineeringPointBaseline source{s.project.projectId,s.revision.revisionId,id,7,points[id].toObject(),origins[id].toObject()};
        const auto raw=EngineeringPointBaselinePackageCodec::encode(source);QVERIFY(!raw.isEmpty());EngineeringPointBaseline restored;
        QVERIFY(EngineeringPointBaselinePackageCodec::decode(raw,ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(restored.point,source.point);QCOMPARE(restored.origin,source.origin);QCOMPARE(restored.rowVersion,quint64(7));
        auto bad=QJsonDocument::fromJson(raw).object();bad["pointId"]="invalid id";QVERIFY(!EngineeringPointBaselinePackageCodec::decode(encoded(bad),ProjectPackageImportMode::BackupRestore,{},&restored));
        bad=QJsonDocument::fromJson(raw).object();auto origin=source.origin;origin["sourcePointKey"]="tampered";bad["origin"]=origin;QVERIFY(!EngineeringPointBaselinePackageCodec::decode(encoded(bad),ProjectPackageImportMode::BackupRestore,{},&restored));
        ReferenceRewriteMap map;QVERIFY(map.add(u"project",source.projectId,u"new-project"));QVERIFY(map.add(u"projectRevision",source.revisionId,u"new-revision"));QVERIFY(map.add(u"logicalPoint",source.pointId,u"new-point"));
        QVERIFY(map.add(u"channel",source.origin["channelId"].toString(),u"new-channel"));QVERIFY(map.add(u"equipment",source.origin["equipmentId"].toString(),u"new-equipment"));QVERIFY(map.add(u"station",source.origin["stationId"].toString(),u"new-station"));QVERIFY(map.add(u"sourceBinding",source.point["inputs"].toArray().first().toObject()["bindingId"].toString(),u"new-binding"));
        QVERIFY(EngineeringPointBaselinePackageCodec::decode(raw,ProjectPackageImportMode::Clone,map,&restored));QCOMPARE(restored.pointId,QString("new-point"));QCOMPARE(restored.origin["channelId"].toString(),QString("new-channel"));QCOMPARE(restored.point["inputs"].toArray().first().toObject()["enabled"],QJsonValue(false));QCOMPARE(restored.origin["sourcePointKey"],source.origin["sourcePointKey"]);
        QVERIFY(!EngineeringPointBaselinePackageCodec::decode(raw,ProjectPackageImportMode::Clone,{},&restored));
    }

    void reviewDecisionsValidateOwnersGlobalInputsReferencesAndCodecs() {
        auto state=snapshot();auto input=QJsonDocument::fromJson(state.setup.setupJson).object();input["scheme"]="central";state.setup.setupJson=encoded(input);
        auto inspection=createEngineeringInspection(state,u"inspect",u"actor");while(inspection->state=="pending")inspection=advanceEngineeringInspection(*inspection,state);
        auto chunk=parseEngineeringStagingChunk(state,*inspection,0,0,[]{return false;});QVERIFY(chunk);
        auto candidate=chunk->rows[0].toObject();auto row=engineeringStagedDifference(candidate,std::nullopt,{});
        row["schemaVersion"]=1;row["recordType"]="engineeringStagedRow";row["projectId"]="project-1";row["revisionId"]="draft-1";row["taskId"]="stage";row["sequence"]=1;row["generationEligible"]=false;
        const auto now=QDateTime::currentDateTimeUtc();auto decision=[&](QString choice,QString owner=QString{}){return QJsonObject{{"schemaVersion",1},{"choice",choice},{"ownerEquipmentId",owner},{"actorUserId","actor"},{"taskRowVersion","2"},{"decidedAt",now.toString(Qt::ISODateWithMs)}};};
        EngineeringReviewContext context;context.projectId="project-1";context.directory.projectId="project-1";
        auto evaluate=[&](QJsonArray rows,EngineeringReviewContext c){EngineeringReviewBuilder b(c);for(const auto &v:rows)if(!b.append(v.toObject()))return QJsonObject{};return b.finish(3,now);};
        auto plan=evaluate({row},context);QVERIFY(validateEngineeringReviewPlan(plan));QCOMPARE(plan["readyForGeneration"],QJsonValue(true));QCOMPARE(plan["generationEligible"],QJsonValue(false));
        auto hasCode=[](const QJsonObject &p,QString code){for(const auto &v:p["blockers"].toArray())if(v.toObject()["code"]==code)return true;return false;};
        auto full=context;full.directory.stations.append({"station-1","Station",candidate["stationCode"].toString(),{}});for(int i=0;i<1998;++i){equipment::Area a;a.areaId="area-"+QString::number(i);a.stationId="station-1";a.name="Area";a.code=QString::number(i);full.directory.areas.append(a);}QVERIFY(!equipment::encodeEquipmentDirectory(full.directory).isEmpty());QCOMPARE(evaluate({row},full)["readyForGeneration"],QJsonValue(true));auto extra=full.directory.areas.last();extra.areaId="area-extra";extra.code="extra";full.directory.areas.append(extra);QVERIFY(hasCode(evaluate({row},full),"DIRECTORY_CAPACITY"));
        auto duplicate=row;auto c=candidate;c["pointId"]="other";c["bindingId"]="other-binding";duplicate["candidate"]=c;duplicate["pointId"]="other";duplicate["sequence"]=2;QVERIFY(hasCode(evaluate({row,duplicate},context),"INPUT_DUPLICATE"));
        auto absent=row;auto noOwner=candidate;noOwner["stationCode"]="";absent["candidate"]=noOwner;QVERIFY(hasCode(evaluate({absent},context),"OWNER_SOURCE_REQUIRED"));
        auto conflict=row;conflict["status"]="conflict";conflict["reason"]="MANUAL_REMOVAL";QVERIFY(hasCode(evaluate({conflict},context),"UNRESOLVED_CONFLICT"));conflict["decision"]=decision("keep_current");plan=evaluate({conflict},context);QCOMPARE(plan["readyForGeneration"],QJsonValue(true));QCOMPARE(plan["pointCount"].toInt(),0);
        conflict["decision"]=decision("use_source","nonexistent");QVERIFY(hasCode(evaluate({conflict},context),"OWNER_NOT_FOUND"));
        LogicalPoint point;point.projectId="project-1";point.revisionId="draft-1";point.pointId=candidate["pointId"].toString();point.name=candidate["name"].toString();point.unit=candidate["unit"].toString();parseLogicalPointType(candidate["type"].toString(),&point.type);point.iec104Inputs={{candidate["bindingId"].toString(),candidate["channelId"].toString(),quint32(candidate["ioa"].toInt()),quint8(candidate["typeId"].toInt()),true}};
        auto removed=row;removed["candidate"]=QJsonValue(QJsonValue::Null);removed["current"]=engineeringComparablePoint(point);removed["status"]="source_removed";removed["reason"]="SOURCE_REMOVED";removed["decision"]=decision("delete");context.references[point.pointId].insert("画面");QVERIFY(hasCode(evaluate({removed},context),"POINT_REFERENCED"));context.references.clear();QCOMPARE(evaluate({removed},context)["readyForGeneration"],QJsonValue(true));
        const auto raw=EngineeringStagingPackageCodec::encodeRow(removed);QVERIFY(!raw.isEmpty());std::optional<QJsonObject> restored;QVERIFY(EngineeringStagingPackageCodec::decodeRow(raw,ProjectPackageImportMode::BackupRestore,&restored));QCOMPARE(*restored,removed);QVERIFY(EngineeringStagingPackageCodec::decodeRow(raw,ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
        row["decision"]=decision("delete");QVERIFY(!validateEngineeringStagedRow(row));row.remove("decision");
        auto moved=row;moved["current"]=engineeringComparablePoint(point);moved["status"]="modified";moved["reason"]="SOURCE_CHANGED";c=candidate;c["ioa"]=201;moved["candidate"]=c;context.references[point.pointId].insert("告警");QVERIFY(hasCode(evaluate({moved},context),"REFERENCE_REVIEW_REQUIRED"));
        context.assignments[point.pointId]={point.pointId,"station","station-1",1};QVERIFY(hasCode(evaluate({moved},context),"OWNER_SCOPE_REVIEW_REQUIRED"));
        EngineeringStagingTask task;task.projectId="project-1";task.revisionId="draft-1";task.taskId="stage";task.inspectionId="inspect";task.actorUserId="actor";task.inputSha256=QString(64,'a');task.rowVersion=3;task.revisionRowVersion=task.setupRowVersion=1;task.rowCount=1;task.state="completed";task.createdAt=task.updatedAt=now;task.counts={{"added",1},{"modified",0},{"unchanged",0},{"conflict",0},{"source_removed",0}};
        context.assignments.clear();context.references.clear();task.reviewPlan=evaluate({row},context);QVERIFY(!EngineeringStagingPackageCodec::encode(task).isEmpty());auto corrupt=task;corrupt.reviewPlan["taskRowVersion"]="2";QVERIFY(EngineeringStagingPackageCodec::encode(corrupt).isEmpty());corrupt=task;corrupt.reviewPlan["generationEligible"]=true;QVERIFY(EngineeringStagingPackageCodec::encode(corrupt).isEmpty());
        const auto prepared=prepareEngineeringRow(row,std::nullopt,task.rowVersion);QVERIFY(!prepared.isEmpty());QVERIFY(prepared["point"].toObject()["historyPolicy"].isNull());
        auto preparedRow=row;preparedRow["prepared"]=prepared;QVERIFY(validateEngineeringStagedRow(preparedRow));
        auto altered=prepared;auto alteredPoint=prepared["point"].toObject();alteredPoint["name"]="tampered";altered["point"]=alteredPoint;preparedRow["prepared"]=altered;QVERIFY(!validateEngineeringStagedRow(preparedRow));preparedRow["prepared"]=prepared;
        std::optional<QJsonObject> restoredPrepared;QVERIFY(EngineeringStagingPackageCodec::decodeRow(EngineeringStagingPackageCodec::encodeRow(preparedRow),ProjectPackageImportMode::BackupRestore,&restoredPrepared));QCOMPARE(*restoredPrepared,preparedRow);QVERIFY(EngineeringStagingPackageCodec::decodeRow(EngineeringStagingPackageCodec::encodeRow(preparedRow),ProjectPackageImportMode::Clone,&restoredPrepared));QVERIFY(!restoredPrepared);
        auto retained=row;retained["status"]="conflict";retained["reason"]="UNOWNED_COLLISION";retained["current"]=engineeringComparablePoint(point);retained["decision"]=decision("keep_current");point.historyPolicy.reset();point.rowVersion=7;
        const auto preserved=prepareEngineeringRow(retained,point,3);QVERIFY(!preserved.isEmpty());QVERIFY(preserved["point"].toObject()["historyPolicy"].isNull());QCOMPARE(preserved["point"].toObject()["sourceRowVersion"],QJsonValue("7"));point.name="changed";QVERIFY(prepareEngineeringRow(retained,point,3).isEmpty());
        auto frozen=task;frozen.rowVersion=4;frozen.preparation={{"schemaVersion",1},{"state","completed"},{"planTaskRowVersion","3"},{"planContentSha256",task.reviewPlan["contentSha256"]},{"sourceSha256",task.reviewPlan["contentSha256"]},{"preparedSha256",QString(64,'c')},{"afterRow",1},{"pointCount",1},{"startedAt",now.toString(Qt::ISODateWithMs)}};QVERIFY(!EngineeringStagingPackageCodec::encode(frozen).isEmpty());auto invalidFrozen=frozen;invalidFrozen.preparation["afterRow"]=0;QVERIFY(EngineeringStagingPackageCodec::encode(invalidFrozen).isEmpty());
        frozen.preparation["preparedSha256"]=QString::fromLatin1(QCryptographicHash::hash(engineeringReviewSeed(context)+encoded(prepared),QCryptographicHash::Sha256).toHex());
        EngineeringPreparedVerificationBuilder verifier(frozen,context);QVERIFY(verifier.append(preparedRow,std::nullopt));auto receipt=verifier.finish(5,now);QVERIFY(!receipt.isEmpty());QCOMPARE(receipt["draftCommitted"],QJsonValue(false));
        auto verified=frozen;verified.rowVersion=5;verified.verification=receipt;QVERIFY(!EngineeringStagingPackageCodec::encode(verified).isEmpty());std::optional<EngineeringStagingTask> restoredTask;QVERIFY(EngineeringStagingPackageCodec::decode(EngineeringStagingPackageCodec::encode(verified),ProjectPackageImportMode::BackupRestore,&restoredTask));QCOMPARE(restoredTask->verification,receipt);QVERIFY(EngineeringStagingPackageCodec::decode(EngineeringStagingPackageCodec::encode(verified),ProjectPackageImportMode::Clone,&restoredTask));QVERIFY(!restoredTask);
        auto badReceipt=verified;badReceipt.verification["draftCommitted"]=true;QVERIFY(EngineeringStagingPackageCodec::encode(badReceipt).isEmpty());badReceipt=verified;badReceipt.verification["verifiedTaskRowVersion"]="4";QVERIFY(EngineeringStagingPackageCodec::encode(badReceipt).isEmpty());
        auto committed=verified;committed.rowVersion=6;committed.commit={{"schemaVersion",1},{"taskRowVersion","6"},{"setupRowVersion","2"},{"revisionRowVersion","2"},{"preparedSha256",committed.preparation["preparedSha256"]},{"committedAt",now.toString(Qt::ISODateWithMs)}};
        QVERIFY(EngineeringStagingPackageCodec::decode(EngineeringStagingPackageCodec::encode(committed),ProjectPackageImportMode::BackupRestore,&restoredTask));QCOMPARE(restoredTask->commit,committed.commit);
        auto invalidCommit=committed;invalidCommit.commit["revisionRowVersion"]="3";QVERIFY(EngineeringStagingPackageCodec::encode(invalidCommit).isEmpty());invalidCommit=committed;invalidCommit.commit["preparedSha256"]=QString(64,'a');QVERIFY(EngineeringStagingPackageCodec::encode(invalidCommit).isEmpty());
        auto emptyCommit=engineeringStagingJson(verified);emptyCommit["commit"]=QJsonObject{};EngineeringStagingTask decodedCommit;QVERIFY(!decodeEngineeringStaging(QJsonDocument(emptyCommit).toJson(),&decodedCommit));
        EngineeringPreparedVerificationBuilder missing(frozen,context);QVERIFY(missing.finish(5,now).isEmpty());
        EngineeringPreparedVerificationBuilder wrongOrder(frozen,context);auto outOfOrder=preparedRow;outOfOrder["sequence"]=2;QVERIFY(!wrongOrder.append(outOfOrder,std::nullopt));
        auto wrongHash=frozen;wrongHash.preparation["preparedSha256"]=QString(64,'f');EngineeringPreparedVerificationBuilder aggregate(wrongHash,context);QVERIFY(aggregate.append(preparedRow,std::nullopt));QVERIFY(aggregate.finish(5,now).isEmpty());
        auto forged=prepared;auto forgedPoint=forged["point"].toObject();forgedPoint["historyPolicy"]=QJsonDocument::fromJson(encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})).object();forged["point"]=forgedPoint;forged.remove("sha256");forged["sha256"]=QString::fromLatin1(QCryptographicHash::hash(encoded(forged),QCryptographicHash::Sha256).toHex());auto forgedRow=preparedRow;forgedRow["prepared"]=forged;QVERIFY(validateEngineeringStagedRow(forgedRow));EngineeringPreparedVerificationBuilder semantic(frozen,context);QVERIFY(!semantic.append(forgedRow,std::nullopt));
        auto changedOwner=context;changedOwner.assignments[point.pointId]={point.pointId,"station","station-1",1};EngineeringPreparedVerificationBuilder ownerCheck(frozen,changedOwner);QVERIFY(ownerCheck.append(preparedRow,std::nullopt));QVERIFY(ownerCheck.finish(5,now).isEmpty());
        auto differentChannel=duplicate;auto differentCandidate=differentChannel["candidate"].toObject();differentCandidate["remoteAddress"]="192.0.2.99";differentChannel["candidate"]=differentCandidate;QVERIFY(hasCode(evaluate({row,differentChannel},context),"CHANNEL_DEFINITION_CONFLICT"));
        PackageParticipantRegistry registry;QVERIFY(registerProductionPackageParticipants(&registry));
        {PackageRecoveryCatalogProjector projector(registry);QString error;QVERIFY(projector.appendValidatedRecord(u"project.engineeringStagingTasks",EngineeringStagingPackageCodec::encode(frozen),&error));QVERIFY(projector.appendValidatedRecord(u"project.engineeringStagedRows",EngineeringStagingPackageCodec::encodeRow(row),&error));PackageRecoveryCatalog catalog;QVERIFY(!projector.finish(49,false,&catalog,&error));QCOMPARE(error,QString("RECOVERY_PREPARATION_PROGRESS_MISMATCH"));}
        for(const bool wrongActor:{true,false}){auto badRow=row;auto d=decision("use_source");d[wrongActor?"actorUserId":"taskRowVersion"]=wrongActor?"other":"4";badRow["decision"]=d;QVERIFY(validateEngineeringStagedRow(badRow));PackageRecoveryCatalogProjector projector(registry);QString error;QVERIFY2(projector.appendValidatedRecord(u"project.engineeringStagingTasks",EngineeringStagingPackageCodec::encode(task),&error),qPrintable(error));QVERIFY2(projector.appendValidatedRecord(u"project.engineeringStagedRows",EngineeringStagingPackageCodec::encodeRow(badRow),&error),qPrintable(error));PackageRecoveryCatalog catalog;QVERIFY(!projector.finish(49,false,&catalog,&error));QCOMPARE(error,QString("RECOVERY_STAGING_DECISION_VERSION"));}

    }
    void stagingChunkAndThreeWayDifferencePreserveManualChanges() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        EngineeringInputState state{s.project,s.revision,s.setup};auto inspection=createEngineeringInspection(state,u"inspect",u"actor");QVERIFY(inspection);
        while(inspection->state=="pending")inspection=advanceEngineeringInspection(*inspection,state,[] {return false;});
        QVERIFY(inspection);QCOMPARE(engineeringInspectionJson(*inspection)["errorCount"].toInt(),0);
        auto chunk=parseEngineeringStagingChunk(state,*inspection,0,0,[] {return false;});QVERIFY(chunk);QCOMPARE(chunk->rows.size(),2);QVERIFY(!chunk->more);
        auto candidate=chunk->rows[0].toObject();auto added=engineeringStagedDifference(candidate,std::nullopt,{});QCOMPARE(added["status"].toString(),QString("added"));
        LogicalPoint point;point.projectId="project-1";point.revisionId="draft-1";point.pointId=candidate["pointId"].toString();point.name=candidate["name"].toString();point.unit=candidate["unit"].toString();QVERIFY(parseLogicalPointType(candidate["type"].toString(),&point.type));
        point.iec104Inputs={{candidate["bindingId"].toString(),candidate["channelId"].toString(),quint32(candidate["ioa"].toInt()),quint8(candidate["typeId"].toInt()),true}};
        const QJsonObject baseline{{"points",QJsonObject{{point.pointId,engineeringComparablePoint(point)}}}};
        QCOMPARE(engineeringStagedDifference(candidate,point,baseline)["reason"].toString(),QString("SAME"));
        point.name="Manual name";QCOMPARE(engineeringStagedDifference(candidate,point,baseline)["reason"].toString(),QString("MANUAL_PRESERVED"));
        candidate["name"]="Source name";QCOMPARE(engineeringStagedDifference(candidate,point,baseline)["reason"].toString(),QString("BOTH_CHANGED"));
        point.name="Temperature";QCOMPARE(engineeringStagedDifference(candidate,point,baseline)["reason"].toString(),QString("SOURCE_CHANGED"));
        QCOMPARE(engineeringStagedDifference(candidate,point,{})["reason"].toString(),QString("UNOWNED_COLLISION"));
        QCOMPARE(engineeringStagedDifference(candidate,std::nullopt,baseline)["reason"].toString(),QString("MANUAL_REMOVAL"));
        added["schemaVersion"]=1;added["recordType"]="engineeringStagedRow";added["projectId"]="project-1";added["revisionId"]="draft-1";added["taskId"]="stage";added["sequence"]=1;added["generationEligible"]=false;
        const auto raw=EngineeringStagingPackageCodec::encodeRow(added);QVERIFY(!raw.isEmpty());std::optional<QJsonObject> restored;QVERIFY(EngineeringStagingPackageCodec::decodeRow(raw,ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QCOMPARE(*restored,added);
        QVERIFY(EngineeringStagingPackageCodec::decodeRow(raw,ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
        added["sequence"]=0;QVERIFY(EngineeringStagingPackageCodec::encodeRow(added).isEmpty());
        auto cancelled=parseEngineeringStagingChunk(state,*inspection,0,0,[]{return true;});QVERIFY(!cancelled);
    }

    void preparesCentralSinglePointWithEmptyUnit() {
        auto s=snapshot();s.setup.setupJson=encoded(test::centralEngineeringInput(s.project.projectId,1));auto inspection=createEngineeringInspection(s,u"i",u"actor");while(inspection->state=="pending")inspection=advanceEngineeringInspection(*inspection,s);auto chunk=parseEngineeringStagingChunk(s,*inspection,0,0,[]{return false;});QVERIFY(chunk);
        auto row=engineeringStagedDifference(chunk->rows[0].toObject(),std::nullopt,{});row["schemaVersion"]=1;row["recordType"]="engineeringStagedRow";row["projectId"]=s.project.projectId;row["revisionId"]=s.revision.revisionId;row["taskId"]="t";row["sequence"]=1;row["generationEligible"]=false;QVERIFY(validateEngineeringStagedRow(row));QVERIFY2(!prepareEngineeringRow(row,std::nullopt,2).isEmpty(),qPrintable(QString::fromUtf8(encoded(row))));
        const auto candidate=row["candidate"].toObject();LogicalPoint point;point.projectId=s.project.projectId;point.revisionId=s.revision.revisionId;point.pointId=candidate["pointId"].toString();point.name=candidate["name"].toString();point.unit=candidate["unit"].toString();point.iec104Inputs={{candidate["bindingId"].toString(),candidate["channelId"].toString(),quint32(candidate["ioa"].toInt()),quint8(candidate["typeId"].toInt()),true}};point.stateSemantics=SinglePointStateSemantics{"断开","闭合","manual",{}, {}};history::HistoryRecordPolicy history;history.onValueChange=false;history.periodicMillis=123000;point.historyPolicy=history;row["current"]=engineeringComparablePoint(point);row["status"]="modified";row["reason"]="SOURCE_CHANGED";
        const auto prepared=prepareEngineeringRow(row,point,2);QVERIFY(!prepared.isEmpty());QCOMPARE(prepared["point"].toObject()["stateSemantics"].toObject(),QJsonDocument::fromJson(encodeSinglePointStateSemantics(*point.stateSemantics)).object());QCOMPARE(prepared["point"].toObject()["historyPolicy"].toObject(),QJsonDocument::fromJson(encodeHistoryRecordPolicy(history)).object());

    }
    void inspectionResumesAll100kRowsAndDoesNotGrantGeneration() {
        auto s=snapshot();s.setup.setupJson=encoded(test::centralEngineeringInput(s.project.projectId));
        auto task=createEngineeringInspection(s,u"inspection-1",u"actor-1");QVERIFY(task);
        for(int i=0;i<80;++i){auto next=advanceEngineeringInspection(*task,s);QVERIFY(next);task=next;QCOMPARE(task->reports.size(),i+1);}
        QCOMPARE(task->state,QString("pending"));QVERIFY(!task->semanticCompleted);
        // The all-file index is rebuilt in one final, separately committed step.
        task=advanceEngineeringInspection(*task,s);QVERIFY(task);QVERIFY(task->semanticCompleted);QCOMPARE(task->rowVersion,quint64(82));
        const auto result=engineeringInspectionJson(*task);QCOMPARE(result["rowCount"].toInt(),100000);QCOMPARE(result["errorCount"].toInt(),0);QCOMPARE(task->state,QString("completed"));QCOMPARE(result["generationEligible"],QJsonValue(false));
        QVERIFY(!advanceEngineeringInspection(*task,s));
        const auto bytes=EngineeringInspectionPackageCodec::encode(*task);std::optional<EngineeringInspectionTask> restored;
        QVERIFY(EngineeringInspectionPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QCOMPARE(engineeringInspectionJson(*restored),result);
        QVERIFY(validateProductionPackagePayload(u"project.engineeringInspections",bytes));
        QVERIFY(EngineeringInspectionPackageCodec::decode(bytes,ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
        auto corrupt=result;corrupt["rowCount"]=99999;EngineeringInspectionTask checked;QVERIFY(!decodeEngineeringInspection(encoded(corrupt),&checked));
        corrupt=result;corrupt["generationEligible"]=true;QVERIFY(!decodeEngineeringInspection(encoded(corrupt),&checked));
        auto pending=createEngineeringInspection(s,u"inspection-2",u"actor-1");QVERIFY(pending);QVERIFY(!advanceEngineeringInspection(*pending,s,[]{return true;}));
        ++s.setup.rowVersion;QVERIFY(!engineeringInspectionMatches(*pending,s));QVERIFY(!advanceEngineeringInspection(*pending,s));
    }
    void inspectionFindsTailErrorsAndRejectsMoreThan100kRows() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        replaceFiles(s,{upload("name,type\nSignal,single_point\nTail,wrong,extra\n")});
        auto task=createEngineeringInspection(s,u"inspection-1",u"actor-1");QVERIFY(task);task=advanceEngineeringInspection(*task,s);QVERIFY(task);
        QCOMPARE(task->state,QString("pending"));QCOMPARE(engineeringInspectionJson(*task)["errorCount"].toInt(),1);QCOMPARE(task->reports[0].toObject()["issues"].toArray()[0].toObject()["row"].toInt(),3);
        replaceFiles(s,{upload("name,type\nSignal,single_point\n\"unterminated")});task=createEngineeringInspection(s,u"inspection-2",u"actor-1");QVERIFY(task);task=advanceEngineeringInspection(*task,s);QVERIFY(task);QVERIFY(!task->reports[0].toObject()["complete"].toBool());
        s.setup.setupJson=encoded(test::centralEngineeringInput(s.project.projectId,1260));task=createEngineeringInspection(s,u"inspection-limit",u"actor-1");QVERIFY(task);
        while(task->state=="pending"){task=advanceEngineeringInspection(*task,s);QVERIFY(task);}
        QCOMPARE(task->state,QString("failed"));QCOMPARE(engineeringInspectionJson(*task)["rowCount"].toInt(),100001);
    }
    void inspectionSemanticTypesIdentityAndCrossFileAddresses() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        auto first=upload("sourcePointId,name,type,ioa,typeId\nsame,First,single_point,1,1\nbad,Wrong,double_point,2,13\n");
        auto second=upload("sourcePointId,name,type,ioa,typeId\nsame,Duplicate,single_point,1,1\ncounter,Counter,counter,3,16\ncontrol,Command,single_point,4,45\nmissing,Address,analog,16777216,13\n,No identity,analog,5,13\n", "file-2");
        replaceFiles(s,{first,second});auto task=createEngineeringInspection(s,u"semantics",u"actor-1");QVERIFY(task);
        task=advanceEngineeringInspection(*task,s);QVERIFY(task);task=advanceEngineeringInspection(*task,s);QVERIFY(task);
        QCOMPARE(task->reports.size(),2);QCOMPARE(engineeringInspectionJson(*task)["errorCount"].toInt(),0);
        int checks=0;QVERIFY(!advanceEngineeringInspection(*task,s,[&]{return ++checks>5;}));QVERIFY(!task->semanticCompleted);QCOMPARE(task->rowVersion,quint64(3));
        task=advanceEngineeringInspection(*task,s);QVERIFY(task);QCOMPARE(task->state,QString("completed"));
        QSet<QString> codes;for(const auto &r:task->reports)for(const auto &e:r.toObject()["issues"].toArray())codes.insert(e.toObject()["code"].toString());
        for(const auto &code:{"POINT_INVALID","SOURCE_DUPLICATE","INPUT_DUPLICATE","IOA_INVALID","SOURCE_KEY_REQUIRED"})QVERIFY2(codes.contains(code),code);
        auto report=task->reports[1].toObject();QVERIFY(report["issues"].toArray()[0].toObject()["message"].toString().contains("file-1:2"));
        // A legacy persisted task keeps structural-only semantics and round trips.
        auto legacy=createEngineeringInspection(s,u"legacy",u"actor-1");QVERIFY(legacy);legacy->validationProfile.clear();
        const auto raw=EngineeringInspectionPackageCodec::encode(*legacy);EngineeringInspectionTask decoded;QVERIFY(decodeEngineeringInspection(raw,&decoded));QVERIFY(decoded.validationProfile.isEmpty());
        while(decoded.state=="pending"){auto next=advanceEngineeringInspection(decoded,s);QVERIFY(next);decoded=*next;}
        QCOMPARE(engineeringInspectionJson(decoded)["errorCount"].toInt(),0);QVERIFY(!engineeringInspectionJson(decoded).contains("validation"));
    }
    void inspectionSemanticSupportedTypesAndSelectedRange() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        QByteArray csv="sourcePointId,name,ioa,typeId\n";int n=0;
        for(const auto type:{1,3,9,11,13,15,30,31,34,35,36,37}){const auto id=QByteArray::number(n++);csv+="p"+id+",Value,"+id+","+QByteArray::number(type)+"\n";}
        auto file=upload(csv);replaceFiles(s,{file});auto task=createEngineeringInspection(s,u"types",u"actor-1");
        while(task&&task->state=="pending")task=advanceEngineeringInspection(*task,s);QVERIFY(task);QCOMPARE(engineeringInspectionJson(*task)["errorCount"].toInt(),0);
        file=upload("sourcePointId,name,ioa,typeId\nx,First,0,1\nx,Outside,0,45\n");file["dataEndRow"]=2;replaceFiles(s,{file});task=createEngineeringInspection(s,u"range",u"actor-1");
        while(task&&task->state=="pending")task=advanceEngineeringInspection(*task,s);QVERIFY(task);
        QCOMPARE(engineeringInspectionJson(*task)["errorCount"].toInt(),0);QCOMPARE(engineeringInspectionJson(*task)["rowCount"].toInt(),1);QCOMPARE(task->reports[0].toObject()["excludedRows"].toInt(),1);
        // Save can retain incomplete configuration, but a new whole-input check
        // must not omit a source that has no point table.
        input=QJsonDocument::fromJson(s.setup.setupJson).object();auto sources=input["sources"].toArray();auto missing=sources[0].toObject();missing["channelId"]="empty-source";missing["files"]=QJsonArray{};sources.append(missing);input["sources"]=sources;s.setup.setupJson=encoded(input);
        QVERIFY(!createEngineeringInspection(s,u"empty-source-task",u"actor-1"));
    }
    void inspectionSemanticMappingAndPhysicalEndpoints() {
        auto s=snapshot();auto input=test::centralEngineeringInput(s.project.projectId,0);auto sources=input["sources"].toArray();
        while(sources.size()>2)sources.removeLast();auto a=sources[0].toObject(),b=sources[1].toObject();
        auto table=upload(QStringLiteral("点编码,点名,类型标识,编号,设备IP\nx,双点,31,0,invalid\ny,累计,37,0,invalid\nz,测量,13,0,invalid\n").toUtf8());
        table["mapping"]=QJsonObject{{"ioa",-1}};table["ioaStart"]=100;
        a["files"]=QJsonArray{table};a["remoteAddress"]="192.0.2.1";
        auto other=table;other["fileId"]="file-other";b["files"]=QJsonArray{other};b["remoteAddress"]="::ffff:192.0.2.1";b["nodeId"]="other-node";
        sources[0]=a;sources[1]=b;input["sources"]=sources;s.setup.setupJson=encoded(input);
        auto run=[&](){auto t=createEngineeringInspection(s,u"semantics",u"actor-1");while(t&&t->state=="pending")t=advanceEngineeringInspection(*t,s);return t;};
        auto task=run();QVERIFY(task);QCOMPARE(task->reports[0].toObject()["errorCount"].toInt(),0);
        QSet<QString> codes;for(const auto &e:task->reports[1].toObject()["issues"].toArray())codes.insert(e.toObject()["code"].toString());
        QVERIFY(codes.contains("ENDPOINT_DUPLICATE"));QVERIFY(codes.contains("INPUT_DUPLICATE"));QVERIFY(!codes.contains("SOURCE_DUPLICATE"));
        b["commonAddress"]=2;sources[1]=b;input["sources"]=sources;s.setup.setupJson=encoded(input);task=run();QVERIFY(task);QCOMPARE(engineeringInspectionJson(*task)["errorCount"].toInt(),0);
        // Type and IOA defaults are used only when a cell is absent/ignored.
        table=upload("sourcePointId,name,ioa,typeId\nx,Default,99999999,45\n");table["mapping"]=QJsonObject{{"ioa",-1},{"typeId",-1}};
        table["defaults"]=QJsonObject{{"ioa","123"},{"typeId","15"}};a["files"]=QJsonArray{table};input["sources"]=QJsonArray{a};s.setup.setupJson=encoded(input);
        task=run();QVERIFY(task);QCOMPARE(engineeringInspectionJson(*task)["errorCount"].toInt(),0);
        // Ambiguous headers and inconsistent per-row connections are reported.
        a["remoteAddress"]="";a["files"]=QJsonArray{upload("sourcePointId,name,name,ioa,typeId,ip\nx,A,B,1,1,192.0.2.1\ny,A,B,2,1,192.0.2.2\n")};input["sources"]=QJsonArray{a};s.setup.setupJson=encoded(input);
        task=run();QVERIFY(task);codes.clear();for(const auto &e:task->reports[0].toObject()["issues"].toArray())codes.insert(e.toObject()["code"].toString());
        QVERIFY(codes.contains("HEADER_AMBIGUOUS"));QVERIFY(codes.contains("CHANNEL_CONFLICT"));
        a["protocolId"]="iec61850";input["sources"]=QJsonArray{a};s.setup.setupJson=encoded(input);task=run();QVERIFY(task);
        QCOMPARE(task->reports[0].toObject()["issues"].toArray()[0].toObject()["code"].toString(),QString("PROTOCOL_UNSUPPORTED"));
        a["protocolId"]="iec104";a["stationTimeZone"]="";a["remoteAddress"]="192.0.2.1";
        a["files"]=QJsonArray{upload("sourcePointId,name,ioa,typeId\nx,Timed,1,30\n")};input["sources"]=QJsonArray{a};s.setup.setupJson=encoded(input);task=run();QVERIFY(task);
        QCOMPARE(task->reports[0].toObject()["issues"].toArray()[0].toObject()["code"].toString(),QString("TIMEZONE_REQUIRED"));
        auto corrupt=engineeringInspectionJson(*task);corrupt["validation"]=QJsonObject{{"profile","iec104-input-v1"},{"completed",false}};EngineeringInspectionTask decoded;QVERIFY(!decodeEngineeringInspection(encoded(corrupt),&decoded));
    }
    void centralPointFileBudgetIsGlobalAndProvenanceIsChecked() {
        auto input=test::centralEngineeringInput(u"project-1",0);auto sources=input["sources"].toArray();
        for(int i=0;i<sources.size();++i){auto source=sources[i].toObject();auto files=source["files"].toArray();
            auto extra=files.first().toObject();extra["fileId"]=QString("extra-%1").arg(i);files.append(extra);source["files"]=files;sources[i]=source;}
        input["sources"]=sources;QJsonObject decoded;QString error;QVERIFY2(decodeEngineeringSetup(encoded(input),&decoded,&error),qPrintable(error));
        // The fixture now has two files per source (160); add one to 41 sources
        // to cross the 200-file project budget without exceeding a source-local limit.
        for(int i=0;i<41;++i){auto source=sources[i].toObject();auto files=source["files"].toArray();auto extra=files.first().toObject();extra["fileId"]=QString("over-limit-%1").arg(i);files.append(extra);source["files"]=files;sources[i]=source;}
        input["sources"]=sources;
        QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded,&error));QVERIFY(error.contains(QStringLiteral("文件总数")));
        input=test::centralEngineeringInput(u"project-1",0);sources=input["sources"].toArray();auto source=sources[79].toObject();auto files=source["files"].toArray();auto extra=files[0].toObject();extra["sha256"]=QString(64,'0');files[0]=extra;source["files"]=files;sources[79]=source;input["sources"]=sources;
        QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
    }
    void centralInputRetains100kRowsWithoutClaimingGeneration() {
        auto s=snapshot();auto input=test::centralEngineeringInput(s.project.projectId);s.setup.setupJson=encoded(input);
        QJsonObject decoded;QString error;QVERIFY2(decodeEngineeringSetup(s.setup.setupJson,&decoded,&error),qPrintable(error));
        QCOMPARE(decoded["sources"].toArray().size(),80);
        const auto package=EngineeringSetupPackageCodec::encode(s.setup);QVERIFY(!package.isEmpty());
        QVERIFY(validateProductionPackagePayload(u"project.engineeringSetups",package));
        EngineeringSetupRecord restored;
        QVERIFY2(EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
        QCOMPARE(restored.setupJson,s.setup.setupJson);
        ReferenceRewriteMap rewrites;QVERIFY(rewrites.add(u"project",s.project.projectId,u"cloned-project"));
        QVERIFY(rewrites.add(u"projectRevision",s.revision.revisionId,u"cloned-revision"));
        for(int i=0;i<80;++i)QVERIFY(rewrites.add(u"channel",QString("channel-%1").arg(i),QString("cloned-channel-%1").arg(i)));
        QVERIFY2(EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::Clone,rewrites,&restored,&error),qPrintable(error));
        auto cloned=QJsonDocument::fromJson(restored.setupJson).object()["sources"].toArray();QCOMPARE(cloned.size(),80);
        for(int i=0;i<80;++i){const auto source=cloned[i].toObject();QCOMPARE(source["channelId"].toString(),QString("cloned-channel-%1").arg(i));
            QCOMPARE(source["files"],input["sources"].toArray()[i].toObject()["files"]);QVERIFY(source["remoteAddress"].toString().isEmpty());}
        input["scheme"]="forward";QVERIFY(decodeEngineeringSetup(encoded(input),&decoded));
        input["scheme"]="auxiliary";QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
        input["scheme"]="central";auto sources=input["sources"].toArray();for(int i=0;i<21;++i){auto extra=sources.first().toObject();extra["channelId"]=QString("extra-%1").arg(i);extra["files"]=QJsonArray{};sources.append(extra);}input["sources"]=sources;
        QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
    }

    void automaticTextFileAllowsTenThousandRowsAndBoundedFooters() {
        auto s=snapshot();
        QByteArray csv=QStringLiteral("序号,sourcePointId,name,type,ioa,typeId\n").toUtf8();
        for(int i=1;i<=10000;++i)csv+=QByteArray::number(i)+",p"+QByteArray::number(i)+",Signal,single_point,"+QByteArray::number(i)+",1\n";
        QByteArray footers=QStringLiteral("序号,sourcePointId,name,type,ioa,typeId\n").toUtf8();
        for(int i=0;i<11000;++i)footers+=QStringLiteral("编制,,,,,\n").toUtf8();
        QByteArray invalid=QStringLiteral("序号,sourcePointId,name,type,ioa,typeId\n").toUtf8();
        for(int i=0;i<10001;++i)invalid+="invalid,p,Signal,single_point,1,1\n";
        for(const auto format:{"csv","txt"}) {
            auto f=upload(csv+QStringLiteral("编制,,,,,\n审核,,,,,\n").toUtf8());f["format"]=format;f["name"]=QString("test.")+format;f["autoRecognize"]=true;replaceFiles(s,{f});
            auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(!has(plan,"ROW_LIMIT_EXCEEDED"));QVERIFY(!has(plan,"FILE_ROW_LIMIT"));
            f=upload(csv+"10001,p10001,Signal,single_point,10001,1\n");f["format"]=format;f["name"]=QString("test.")+format;f["autoRecognize"]=true;replaceFiles(s,{f});
            plan=planEngineeringSetup(s,{"node-1"});QVERIFY(has(plan,"ROW_LIMIT_EXCEEDED"));
            f=upload(invalid);f["format"]=format;f["name"]=QString("test.")+format;f["autoRecognize"]=true;replaceFiles(s,{f});plan=planEngineeringSetup(s,{"node-1"});
            QVERIFY(has(plan,"ROW_LIMIT_EXCEEDED"));QVERIFY(!plan.ready);
            f=upload(footers);f["format"]=format;f["name"]=QString("test.")+format;f["autoRecognize"]=true;replaceFiles(s,{f});plan=planEngineeringSetup(s,{"node-1"});
            QVERIFY(has(plan,"ROW_LIMIT_EXCEEDED")||has(plan,"FILE_ROW_LIMIT"));QVERIFY(!plan.ready);
        }
    }
    void centralQuickGenerationAllows100kRows() {
        auto s=snapshot();
        auto makeUnassigned=[](QJsonObject input) {
            auto sources=input["sources"].toArray();
            for(int i=0;i<sources.size();++i){auto source=sources[i].toObject();source["equipmentCode"]="";source["equipmentName"]="";auto files=source["files"].toArray();auto file=files[0].toObject();file["autoRecognize"]=true;files[0]=file;source["files"]=files;sources[i]=source;}
            input["sources"]=sources;return input;
        };
        auto input=makeUnassigned(test::centralEngineeringInput(s.project.projectId,1250)); // 80 x 1250
        s.setup.setupJson=encoded(input);
        auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report["issues"].toArray()).toJson(QJsonDocument::Compact))));
        QCOMPARE(plan.projection.points.size(),100000);
        QCOMPARE(plan.report["pointCount"].toInt(),100000);
        QJsonObject checked;input["generated"]=plan.projection.generated;
        QVERIFY(decodeEngineeringSetup(encoded(input),&checked));
    }
    void forwardInputBudgets() {
        QCOMPARE(engineeringQuickRowLimit(u"forward"),qsizetype(200000));
        QCOMPARE(engineeringQuickRowLimit(u"central"),qsizetype(100000));
        QCOMPARE(engineeringQuickRowLimit(u"auxiliary"),qsizetype(40000));
        QCOMPARE(MaximumEngineeringFileRows,qsizetype(10000));
        auto input=test::centralEngineeringInput(u"project-1",0);input["scheme"]="forward";
        auto sources=input["sources"].toArray();while(sources.size()>20)sources.removeLast();
        const QByteArray bytes(2*1024*1024,'x');const auto digest=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
        const auto content=QString::fromLatin1(bytes.toBase64());
        for(int i=0;i<sources.size();++i){auto source=sources[i].toObject();auto file=source["files"].toArray()[0].toObject();file["contentBase64"]=content;file["sha256"]=digest;source["files"]=QJsonArray{file};sources[i]=source;}
        input["sources"]=sources;QJsonObject decoded;QString error;
        QVERIFY2(decodeEngineeringSetup(encoded(input),&decoded,&error),qPrintable(error));
        auto extra=sources[0].toObject();extra["channelId"]="extra-source";auto extraFile=upload("x");extraFile["fileId"]="extra-file";extra["files"]=QJsonArray{extraFile};sources.append(extra);input["sources"]=sources;
        QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded,&error));QVERIFY(error.contains(QStringLiteral("40 MiB")));
        sources.removeLast();input["sources"]=sources;input["scheme"]="central";QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded,&error));
    }
    void forwardQuickGenerationAllows200kRows() {
        if(!qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_200K"))QSKIP("Run in the dedicated 200k capacity test");
        auto s=snapshot();auto input=test::centralEngineeringInput(s.project.projectId,0);input["scheme"]="forward";
        auto sources=input["sources"].toArray();while(sources.size()>20)sources.removeLast();
        QByteArray csv="sourcePointId,name,type,ioa,typeId\n";
        for(int row=0;row<10000;++row){const auto n=QByteArray::number(row);csv+="p"+n+",Signal "+n+",single_point,"+n+",1\n";}
        for(int i=0;i<sources.size();++i){auto source=sources[i].toObject();source["equipmentCode"]="";source["equipmentName"]="";auto files=source["files"].toArray();auto file=files[0].toObject();file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());file["autoRecognize"]=true;file["ioaStart"]=1;file["mapping"]=QJsonObject{{"ioa",-1}};files[0]=file;source["files"]=files;sources[i]=source;}
        input["sources"]=sources;s.setup.setupJson=encoded(input);
        QElapsedTimer timer;timer.start();auto automatic=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic);const auto automaticMs=timer.elapsed();
        qInfo() << "automatic planning ms:" << automaticMs;QVERIFY(automaticMs<240000);
        QVERIFY2(automatic.ready,qPrintable(QString::fromUtf8(QJsonDocument(automatic.report["issues"].toArray()).toJson(QJsonDocument::Compact))));
        QCOMPARE(automatic.report["pointCount"].toInt(),200000);QVERIFY(automatic.report["candidates"].toArray().isEmpty());
        const auto evidence=automatic.report["files"].toArray();QCOMPARE(evidence.size(),20);QSet<QString> evidenceKeys;
        for(const auto &v:evidence){const auto file=v.toObject();evidenceKeys.insert(file["channelId"].toString()+"/"+file["fileId"].toString());const auto samples=file["sampleRows"].toArray();QVERIFY(!samples.isEmpty());int expected=1;for(const auto &row:samples){const auto sample=row.toObject();QCOMPARE(sample["plannedIoa"].toInt(-1),expected);QCOMPARE(sample["resultIoa"].toInt(-1),expected);++expected;}}
        for(int i=0;i<20;++i)QVERIFY(evidenceKeys.contains(QString("channel-%1/file-%1").arg(i)));
        const auto automaticSha=automatic.sha256;automatic={};
        timer.restart();auto plan=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);
        qInfo() << "initial planning ms:" << timer.elapsed();QCOMPARE(plan.sha256,automaticSha);
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report["issues"].toArray()).toJson(QJsonDocument::Compact))));
        QCOMPARE(plan.projection.points.size(),200000);QCOMPARE(plan.report["pointCount"].toInt(),200000);
        input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);QJsonObject checked;QString error;
        QVERIFY2(decodeEngineeringSetup(s.setup.setupJson,&checked,&error),qPrintable(error));
        s.points=plan.projection.points;s.channels=plan.projection.channels;s.screens=plan.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
        plan={};checked={};qInfo() << "200000-point encoded setup bytes:" << s.setup.setupJson.size();
        timer.restart();auto repeat=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);qInfo() << "repeat planning ms:" << timer.elapsed();
        QVERIFY2(repeat.ready,qPrintable(QString::fromUtf8(QJsonDocument(repeat.report["issues"].toArray()).toJson(QJsonDocument::Compact))));
        QCOMPARE(repeat.projection.points.size(),200000);
    }
    void forwardQuickGenerationRejects200001Rows() {
        if(!qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_200K"))QSKIP("Run in the dedicated 200k capacity test");
        auto s=snapshot();auto input=test::centralEngineeringInput(s.project.projectId,0);input["scheme"]="forward";
        auto sources=input["sources"].toArray();while(sources.size()>21)sources.removeLast();
        QByteArray csv="sourcePointId,name,type,ioa,typeId\n";for(int row=0;row<10000;++row){const auto n=QByteArray::number(row);csv+="p"+n+",Signal "+n+",single_point,"+n+",1\n";}
        for(int i=0;i<sources.size();++i){auto source=sources[i].toObject();source["equipmentCode"]="";source["equipmentName"]="";auto file=source["files"].toArray()[0].toObject();const auto contents=i==20?QByteArray("sourcePointId,name,type,ioa,typeId\np-extra,Extra,single_point,1,1\n"):csv;file["contentBase64"]=QString::fromLatin1(contents.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(contents,QCryptographicHash::Sha256).toHex());file["autoRecognize"]=true;source["files"]=QJsonArray{file};sources[i]=source;}
        input["sources"]=sources;s.setup.setupJson=encoded(input);QElapsedTimer timer;timer.start();
        const auto overflow=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);qInfo() << "overflow planning ms:" << timer.elapsed();
        QVERIFY2(has(overflow,"ROW_LIMIT"),qPrintable(QString::fromUtf8(QJsonDocument(overflow.report["issues"].toArray()).toJson(QJsonDocument::Compact))));QVERIFY(!overflow.ready);
    }
    void centralQuickGenerationRejects100001Rows() {
        auto s=snapshot();
        auto input=test::centralEngineeringInput(s.project.projectId,1250);
        auto initialSources=input["sources"].toArray();
        for(int i=0;i<initialSources.size();++i){auto source=initialSources[i].toObject();source["equipmentCode"]="";source["equipmentName"]="";auto files=source["files"].toArray();auto file=files[0].toObject();file["autoRecognize"]=true;files[0]=file;source["files"]=files;initialSources[i]=source;}
        input["sources"]=initialSources;
        auto sources=input["sources"].toArray();auto source=sources[79].toObject();auto files=source["files"].toArray();auto file=files[0].toObject();
        auto csv=QByteArray::fromBase64(file["contentBase64"].toString().toLatin1());csv+="p1250,Signal 1250,single_point,1250,1\n";
        file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());files[0]=file;source["files"]=files;sources[79]=source;input["sources"]=sources; // 100001
        s.setup.setupJson=encoded(input);
        auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY(has(plan,"ROW_LIMIT"));
        QVERIFY(!plan.ready);
    }

    void stateDefaultsOnlyApplyToNewUnambiguousSinglePoints() {
        auto s=snapshot();
        const auto csv=QStringLiteral("sourcePointId,name,type,ioa,typeId\na,田12电压回路断线,single_point,1,1\nb,风机故障,single_point,2,1\nc,风机故障告警,single_point,3,1\nd,备用断线,single_point,4,1\ne,未断线,single_point,5,1\nf,断线,analog,6,13\ng,断路器位置,single_point,7,1\nh,故障录波器运行,single_point,8,1\ni,电压断线保护投入,single_point,9,1\nj,告警指示灯运行,single_point,10,1\nk,故障录波启动,single_point,11,1\nl,故障录波器故障,single_point,12,1\nm,电压告警,single_point,13,1\nn,保护动作,single_point,14,1\n").toUtf8();
        replaceFiles(s,{upload(csv)});
        auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QHash<QString,LogicalPoint> points;for(const auto &p:plan.projection.points)points.insert(p.name,p);
        QVERIFY(points.value(QStringLiteral("田12电压回路断线")).stateSemantics);
        QCOMPARE(points.value(QStringLiteral("田12电压回路断线")).stateSemantics->trueText,QStringLiteral("断线"));
        QCOMPARE(points.value(QStringLiteral("田12电压回路断线")).stateSemantics->origin,QStringLiteral("default"));
        const auto defaultVersion=points.value(QStringLiteral("田12电压回路断线")).stateSemantics->ruleVersion;
        QCOMPARE(defaultVersion.size(),64);
        const auto row=plan.report.value("candidates").toArray()[0].toObject();
        QCOMPARE(row.value("stateDefaultCandidate").toObject().value("evidence").toArray()[0].toString(),QStringLiteral("断线"));
        QCOMPARE(row.value("plannedPoint").toObject().value("name").toString(),QStringLiteral("田12电压回路断线"));
        QCOMPARE(row.value("plannedPoint").toObject().value("iec104Inputs").toArray()[0].toObject().value("ioa").toInt(),1);
        QCOMPARE(points.value(QStringLiteral("断路器位置")).stateSemantics->category,QStringLiteral("switch_position"));
        QVERIFY(points.value(QStringLiteral("电压告警")).stateSemantics);
        QVERIFY(points.value(QStringLiteral("保护动作")).stateSemantics);
        for(const auto &name:{QStringLiteral("风机故障告警"),QStringLiteral("备用断线"),QStringLiteral("未断线"),QStringLiteral("断线"),
            QStringLiteral("故障录波器运行"),QStringLiteral("电压断线保护投入"),QStringLiteral("告警指示灯运行"),
            QStringLiteral("故障录波启动"),QStringLiteral("故障录波器故障")})
            QVERIFY(!points.value(name).stateSemantics);
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["stateDefaults"]=QJsonObject{{"schemaVersion",1},{"rules",QJsonArray{
            QJsonObject{{"category","disconnect"},{"enabled",true},{"falseText",QStringLiteral("断开")},{"trueText",QStringLiteral("接通")}},
            QJsonObject{{"category","fault"},{"enabled",false},{"falseText",QStringLiteral("正常")},{"trueText",QStringLiteral("故障")}}}}};
        s.setup.setupJson=encoded(input);plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);
        points.clear();for(const auto &p:plan.projection.points)points.insert(p.name,p);
        QCOMPARE(points.value(QStringLiteral("田12电压回路断线")).stateSemantics->trueText,QStringLiteral("接通"));
        QVERIFY(points.value(QStringLiteral("田12电压回路断线")).stateSemantics->ruleVersion!=defaultVersion);
        QVERIFY(!points.value(QStringLiteral("风机故障")).stateSemantics);
        s.points=plan.projection.points;s.channels=plan.projection.channels;s.screens=plan.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
        input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        for(auto &p:s.points)if(p.name==QStringLiteral("田12电压回路断线"))p.stateSemantics.reset();
        plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);
        const auto oldDigest=plan.sha256;
        for(auto &p:s.points)if(p.name==QStringLiteral("田12电压回路断线"))p.stateSemantics=SinglePointStateSemantics{QStringLiteral("甲"),QStringLiteral("乙")};
        QVERIFY(planEngineeringSetup(s,{"node-1"}).sha256!=oldDigest);
        for(auto &p:s.points)if(p.name==QStringLiteral("田12电压回路断线"))p.stateSemantics.reset();
        for(const auto &p:plan.projection.points)if(p.name==QStringLiteral("田12电压回路断线"))QVERIFY(!p.stateSemantics);
        auto bad=input;auto rules=bad["stateDefaults"].toObject();auto entries=rules["rules"].toArray();entries.append(entries[0]);rules["rules"]=entries;bad["stateDefaults"]=rules;
        s.setup.setupJson=encoded(bad);QVERIFY(!planEngineeringSetup(s,{"node-1"}).ready);
    }
    void frameworkSemanticCandidatesRemainUnconfirmed() {
        auto s=snapshot();
        const auto csv=QStringLiteral("sourcePointId,name,type,ioa,typeId\na,101断路器,single_point,1,1\nb,102断路器地刀,single_point,2,1\nc,田12电压回路断线,single_point,3,1\nd,%1,single_point,4,1\n").arg(QStringLiteral("开关").repeated(20));
        replaceFiles(s,{upload(csv.toUtf8())});
        const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        const auto candidates=plan.report.value("candidates").toArray();
        QCOMPARE(candidates.size(),4);
        const auto fieldsFor=[&](int index){return candidates[index].toObject().value("semanticMatch").toObject().value("fields").toArray();};
        const auto findField=[](const QJsonArray &fields,const QString &name){
            for(const auto &v:fields)if(v.toObject().value("field")==name)return v.toObject();
            return QJsonObject{};
        };
        auto field=findField(fieldsFor(0),"deviceConcept");
        QCOMPARE(field.value("value").toString(),QString("breaker"));
        QCOMPARE(field.value("confirmation").toString(),QString("pending"));
        QCOMPARE(field.value("evidence").toArray()[0].toObject().value("version").toString(),QString("1"));
        QCOMPARE(findField(fieldsFor(0),"deviceIdentity").value("value").toString(),QString("101"));
        field=findField(fieldsFor(1),"deviceConcept");
        QCOMPARE(field.value("confirmation").toString(),QString("conflict"));
        QCOMPARE(field.value("evidence").toArray().size(),2);
        QVERIFY(fieldsFor(2).isEmpty());
        field=findField(fieldsFor(3),"deviceConcept");
        QVERIFY(field.value("evidenceTruncated").toBool());
        QCOMPARE(field.value("evidence").toArray().size(),16);
        for(const auto &point:plan.projection.points)QVERIFY(point.unit.isEmpty());
    }
    void reimportPreservesStateSemanticsAndRequiresReview() {
        auto s=snapshot();
        const auto csv=QStringLiteral("sourcePointId,name,type,ioa,typeId\ns,开关位置,single_point,1,1\n").toUtf8();
        replaceFiles(s,{upload(csv)});
        auto first=planEngineeringSetup(s,{"node-1"});QVERIFY(first.ready);
        s.points=first.projection.points;s.channels=first.projection.channels;s.screens=first.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        s.points[0].stateSemantics=SinglePointStateSemantics{QStringLiteral("分位"),QStringLiteral("合位")};
        auto unchanged=planEngineeringSetup(s,{"node-1"});QVERIFY(unchanged.ready);
        QVERIFY(unchanged.projection.points[0].stateSemantics==s.points[0].stateSemantics);
        auto changed=csv;changed.replace("single_point,1,1","single_point,2,1");replaceFiles(s,{upload(changed)});
        const auto review=planEngineeringSetup(s,{"node-1"});QVERIFY(!review.ready);QVERIFY(has(review,"STATE_SEMANTICS_REVIEW"));
        QString key;for(const auto &v:review.report.value("issues").toArray())if(v.toObject().value("code")=="STATE_SEMANTICS_REVIEW")key=v.toObject().value("resolutionKey").toString();
        QVERIFY(!key.isEmpty());input=QJsonDocument::fromJson(s.setup.setupJson).object();input["resolutions"]=QJsonObject{{key,"keep_manual"}};s.setup.setupJson=encoded(input);
        const auto confirmed=planEngineeringSetup(s,{"node-1"});QVERIFY2(confirmed.ready,qPrintable(QString::fromUtf8(encoded(confirmed.report))));
        QVERIFY(confirmed.projection.points[0].stateSemantics==s.points[0].stateSemantics);
        changed.replace("single_point,2,1","single_point,3,1");replaceFiles(s,{upload(changed)});
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"STATE_SEMANTICS_REVIEW"));
        s.points[0].stateSemantics.reset();
        const auto cleared=planEngineeringSetup(s,{"node-1"});QVERIFY(cleared.ready);QVERIFY(!cleared.projection.points[0].stateSemantics);
    }
    void unitDefaultsPreserveManualAndClearing() {
        auto s=snapshot();
        const auto csv=QStringLiteral("sourcePointId,name,type,ioa,typeId,unit\na,母线电压(kV),analog,1,13,\nb,电流(A),analog,2,13,mA\nc,母线电压,analog,3,13,\nd,电流越限(A),single_point,4,1,\ne,功率因数,analog,5,13,\n").toUtf8();
        replaceFiles(s,{upload(csv)});auto first=planEngineeringSetup(s,{"node-1"});QVERIFY(first.ready);
        QHash<QString,QString> expected{{QStringLiteral("母线电压(kV)"),"kV"},{QStringLiteral("电流(A)"),"mA"},{QStringLiteral("母线电压"),""},{QStringLiteral("电流越限(A)"),""},{QStringLiteral("功率因数"),""}};
        for(const auto &p:first.projection.points)QCOMPARE(p.unit,expected.value(p.name));
        s.points=first.projection.points;s.channels=first.projection.channels;s.screens=first.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        for(auto &p:s.points){if(p.name==QStringLiteral("母线电压(kV)"))p.unit="V";if(p.name==QStringLiteral("电流(A)"))p.unit.clear();}
        auto changed=csv;changed.replace("analog,1,13,", "analog,1,13,MV");changed.replace("analog,2,13,mA", "analog,2,13,kA");replaceFiles(s,{upload(changed)});
        for(int repeat=0;repeat<2;++repeat){
            const auto next=planEngineeringSetup(s,{"node-1"});QVERIFY2(next.ready,qPrintable(QString::fromUtf8(encoded(next.report))));
            for(const auto &p:next.projection.points){if(p.name==QStringLiteral("母线电压(kV)"))QCOMPARE(p.unit,QString("V"));if(p.name==QStringLiteral("电流(A)"))QVERIFY(p.unit.isEmpty());}
            input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=next.projection.generated;s.setup.setupJson=encoded(input);s.points=next.projection.points;s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(next.projection.directory)};
        }
    }
    void defaultsHistoryOnlyForNewPoints() {
        auto s=snapshot();
        auto forward=QJsonDocument::fromJson(s.setup.setupJson).object();forward["scheme"]="forward";s.setup.setupJson=encoded(forward);
        replaceFiles(s,{upload("sourcePointId,name,type,ioa,typeId\na,A,analog,1,13\ns,S,single_point,2,1\nd,D,double_point,3,3\nc,C,counter,4,15\n")});
        const auto first=planEngineeringSetup(s,{"node-1"});QVERIFY(first.ready);QCOMPARE(first.projection.points.size(),4);
        for(const auto &point:first.projection.points) {
            QVERIFY(point.historyPolicy);const auto &policy=*point.historyPolicy;
            QVERIFY(policy.onQualityChange);QCOMPARE(policy.inputSource,history::HistoryInputSource::Realtime);
            const bool numeric=point.type==LogicalPointType::Analog||point.type==LogicalPointType::Counter;
            QCOMPARE(policy.onValueChange,!numeric);
            QCOMPARE(policy.periodicMillis,numeric?std::optional<quint64>(60000):std::nullopt);
            QVERIFY(!policy.maximumGapMillis);
        }
        s.points=first.projection.points;s.channels=first.projection.channels;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};s.screens=first.projection.screens;
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        for(auto &point:s.points) {
            if(point.type==LogicalPointType::SinglePoint)point.historyPolicy.reset();
            if(point.type==LogicalPointType::Analog){point.historyPolicy->periodicMillis=15000;point.historyPolicy->onValueChange=true;point.historyPolicy->floatDeadband=0.5;}
        }
        const auto second=planEngineeringSetup(s,{"node-1"});QVERIFY2(second.ready,qPrintable(QString::fromUtf8(encoded(second.report))));
        for(const auto &point:second.projection.points) {
            const auto previous=std::find_if(s.points.cbegin(),s.points.cend(),[&](const auto &p){return p.pointId==point.pointId;});
            QVERIFY(previous!=s.points.cend());QVERIFY(point.historyPolicy==previous->historyPolicy);
        }
    }
    void centralNewPointsRequireManualHistorySelection() {
        auto s=snapshot();
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        const auto first=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(first.ready,qPrintable(QString::fromUtf8(encoded(first.report))));
        QVERIFY(!first.projection.points.isEmpty());
        for(const auto &point:first.projection.points) QVERIFY(!point.historyPolicy);
        s.points=first.projection.points;s.channels=first.projection.channels;s.screens=first.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        auto &chosen=s.points.first();history::HistoryRecordPolicy policy;policy.periodicMillis=30000;chosen.historyPolicy=policy;
        const auto second=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(second.ready,qPrintable(QString::fromUtf8(encoded(second.report))));
        for(const auto &point:second.projection.points){
            const auto previous=std::find_if(s.points.cbegin(),s.points.cend(),[&](const auto &p){return p.pointId==point.pointId;});
            QVERIFY(previous!=s.points.cend());QVERIFY(point.historyPolicy==previous->historyPolicy);
        }
    }
    void auxiliaryNewPointsRequireManualHistorySelection() {
        auto s=snapshot();
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="auxiliary";s.setup.setupJson=encoded(input);
        const auto first=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(first.ready,qPrintable(QString::fromUtf8(encoded(first.report))));
        QVERIFY(!first.projection.points.isEmpty());
        for(const auto &point:first.projection.points) QVERIFY(!point.historyPolicy);
        s.points=first.projection.points;s.channels=first.projection.channels;s.screens=first.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        auto &chosen=s.points.first();history::HistoryRecordPolicy policy;policy.periodicMillis=30000;chosen.historyPolicy=policy;
        const auto second=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(second.ready,qPrintable(QString::fromUtf8(encoded(second.report))));
        for(const auto &point:second.projection.points){
            const auto previous=std::find_if(s.points.cbegin(),s.points.cend(),[&](const auto &p){return p.pointId==point.pointId;});
            QVERIFY(previous!=s.points.cend());QVERIFY(point.historyPolicy==previous->historyPolicy);
        }
    }
    void automaticDangtianRecognizesAndRetainsIdentity() {
        const auto path=qEnvironmentVariable("POWERCOMM_DANGTIAN_SAMPLE_XLSX");if(path.isEmpty())QSKIP("POWERCOMM_DANGTIAN_SAMPLE_XLSX not provided");
        QFile in(path);QVERIFY(in.open(QIODevice::ReadOnly));const auto raw=in.readAll();auto f=upload(raw);f["name"]="dang.xlsx";f["format"]="xlsx";f["autoRecognize"]=true;f["ioaStart"]=1;
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";s.setup.setupJson=encoded(input);replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});QSet<QString> codes;for(const auto &v:plan.report.value("issues").toArray())codes.insert(v.toObject().value("code").toString());
        QVERIFY2(plan.ready,qPrintable(QStringLiteral("issues=%1 codes=%2").arg(plan.report.value("issueCount").toInt()).arg(QStringList(codes.begin(),codes.end()).join(','))));
        QCOMPARE(plan.projection.points.size(),1252);QCOMPARE(plan.projection.channels.size(),1);
        QSet<quint32> addresses;int single=0,analog=0;for(const auto &point:plan.projection.points){QCOMPARE(point.iec104Inputs.size(),1);addresses.insert(point.iec104Inputs[0].ioa);single+=point.iec104Inputs[0].typeId==1;analog+=point.iec104Inputs[0].typeId==13;}
        QCOMPARE(single,1051);QCOMPARE(analog,201);
        QCOMPARE(addresses.size(),1252);QVERIFY(addresses.contains(1));QVERIFY(addresses.contains(1051));
        QVERIFY(addresses.contains(16385));QVERIFY(addresses.contains(16585));
        s.points=plan.projection.points;s.channels=plan.projection.channels;input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto repeated=planEngineeringSetup(s,{"node-1"});QVERIFY(repeated.ready);QCOMPARE(repeated.projection.points.size(),1252);
        QSet<QString> firstIds,repeatedIds;for(const auto &p:plan.projection.points)firstIds.insert(p.pointId);for(const auto &p:repeated.projection.points)repeatedIds.insert(p.pointId);QCOMPARE(firstIds,repeatedIds);
        f["sha256"]=QString::fromLatin1(QCryptographicHash::hash(raw+QByteArray(" "),QCryptographicHash::Sha256).toHex());f["contentBase64"]=QString::fromLatin1((raw+QByteArray(" ")).toBase64());replaceFiles(s,{f});
        const auto changed=planEngineeringSetup(s,{"node-1"});QVERIFY(!changed.ready);QVERIFY(has(changed,"AUTO_IDENTITY_SOURCE_CHANGED"));
    }
    void automaticDeviceChannelTemplateUsesFormulaInputsAndKeepsDuplicateNames() {
        auto makePlan=[](const QString &path) {
            QFile in(path);if(!in.open(QIODevice::ReadOnly))return EngineeringPlan{};
            auto f=upload(in.readAll());f["name"]="device.xlsx";f["format"]="xlsx";f["autoRecognize"]=true;
            auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";s.setup.setupJson=encoded(input);replaceFiles(s,{f});
            return planEngineeringSetup(s,{"node-1"});
        };
        const auto good=makePlan(QFINDTESTDATA("../fixtures/pointtables/device-channel-format.xlsx"));
        QVERIFY2(good.ready,qPrintable(QString::fromUtf8(encoded(good.report))));
        QCOMPARE(good.projection.points.size(),6);QSet<QString> ids;int single=0,analog=0;
        for(const auto &p:good.projection.points){ids.insert(p.pointId);QCOMPARE(p.iec104Inputs.size(),1);if(p.iec104Inputs[0].typeId==1){++single;QCOMPARE(p.name,QStringLiteral("设备甲状态"));}else {++analog;QCOMPARE(p.name,QStringLiteral("设备甲电压"));}}
        QCOMPARE(ids.size(),6);QCOMPARE(single,3);QCOMPARE(analog,3);
        const auto bad=makePlan(QFINDTESTDATA("../fixtures/pointtables/device-channel-unsupported-formula.xlsx"));
        QVERIFY(!bad.ready);QVERIFY(has(bad,"XLSX_FORMULA_UNSUPPORTED"));
        const auto badRange=makePlan(QFINDTESTDATA("../fixtures/pointtables/device-channel-invalid-shared-range.xlsx"));
        QVERIFY(!badRange.ready);QVERIFY(has(badRange,"XLSX_FORMULA_UNSUPPORTED"));
        const auto extra=makePlan(QFINDTESTDATA("../fixtures/pointtables/device-channel-unexpected-extra.xlsx"));
        QVERIFY(!extra.ready);QVERIFY(has(extra,"ROW_COLUMN_COUNT"));
        const auto nested=makePlan(QFINDTESTDATA("../fixtures/pointtables/device-channel-nested-formula.xlsx"));
        QVERIFY(!nested.ready);QVERIFY(has(nested,"XLSX_CELL_INVALID"));
        const auto attribute=makePlan(QFINDTESTDATA("../fixtures/pointtables/device-channel-formula-attribute.xlsx"));
        QVERIFY(!attribute.ready);QVERIFY(has(attribute,"XLSX_FORMULA_UNSUPPORTED"));
        const auto numeric=makePlan(QFINDTESTDATA("../fixtures/pointtables/device-channel-numeric-reference.xlsx"));
        QVERIFY(!numeric.ready);QVERIFY(has(numeric,"XLSX_FORMULA_UNSUPPORTED"));
    }
    void auxiliaryAutomaticWorkbookUsesBothSheetsAndPreservesRowIdentity() {
        QFile in(QFINDTESTDATA("../fixtures/pointtables/automatic-two-sheets.xlsx"));QVERIFY(in.open(QIODevice::ReadOnly));
        auto f=upload(in.readAll());f["name"]="multi.xlsx";f["format"]="xlsx";f["autoRecognize"]=true;
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        s.setup.setupJson=encoded(input);replaceFiles(s,{f});
        const auto plan=planAuxiliaryStructure(s,{});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        const auto records=plan.report["auxiliaryAnalysis"].toObject()["records"].toArray();QCOMPARE(records.size(),4);
        QSet<QString> ids,sheets;for(const auto &v:records){const auto r=v.toObject();ids.insert(r["recordId"].toString());sheets.insert(r["sheet"].toString());}
        QCOMPARE(ids.size(),4);QCOMPARE(sheets.size(),2);QVERIFY(sheets.contains(QStringLiteral("遥信")));QVERIFY(sheets.contains(QStringLiteral("遥测")));
        const auto repeat=planAuxiliaryStructure(s,{});QCOMPARE(repeat.report["auxiliaryAnalysis"].toObject()["records"],plan.report["auxiliaryAnalysis"].toObject()["records"]);
        f["sheetName"]=QStringLiteral("遥信");replaceFiles(s,{f});const auto selected=planAuxiliaryStructure(s,{});QVERIFY(selected.ready);QCOMPARE(selected.report["auxiliaryAnalysis"].toObject()["records"].toArray().size(),2);
        f["sheetName"]="";f["autoRecognize"]=false;replaceFiles(s,{f});QVERIFY(has(planAuxiliaryStructure(s,{}),"SHEET_REQUIRED"));
    }
    void auxiliaryAutomaticPlantCWorkbookReportsStructureLimits() {
        const auto path=qEnvironmentVariable("POWERCOMM_PLANT_C_SAMPLE_XLSX");if(path.isEmpty())QSKIP("POWERCOMM_PLANT_C_SAMPLE_XLSX not provided");
        QFile in(path);QVERIFY(in.open(QIODevice::ReadOnly));auto f=upload(in.readAll());f["name"]="plant-c.xlsx";f["format"]="xlsx";f["autoRecognize"]=true;
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};s.setup.setupJson=encoded(input);replaceFiles(s,{f});
        const auto plan=planAuxiliaryStructure(s,{});const auto analysis=plan.report["auxiliaryAnalysis"].toObject();
        QCOMPARE(analysis["sourceRows"].toInt(),10000);QCOMPARE(analysis["records"].toArray().size(),10000);
        QVERIFY(!plan.ready);QVERIFY(has(plan,"DIRECTORY_INVALID"));
    }
    void automaticPlantCWorkbook() {
        const auto path=qEnvironmentVariable("POWERCOMM_PLANT_C_SAMPLE_XLSX");
        if(path.isEmpty())QSKIP("POWERCOMM_PLANT_C_SAMPLE_XLSX not provided");
        QFile in(path);QVERIFY(in.open(QIODevice::ReadOnly));const auto raw=in.readAll();
        auto f=upload(raw);f["name"]="plant-c.xlsx";f["format"]="xlsx";f["autoRecognize"]=true;f["ioaStart"]=1;
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";
        s.setup.setupJson=encoded(input);replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),qsizetype(10000));
        int status=0,analog=0;QSet<quint32> addresses;
        for(const auto &point:plan.projection.points){
            QCOMPARE(point.iec104Inputs.size(),qsizetype(1));const auto &binding=point.iec104Inputs.first();
            const auto ordinal=point.name.right(5).toUInt();
            if(point.name.startsWith("PLANT_C_DI_")){++status;QCOMPARE(binding.typeId,quint8(1));QCOMPARE(binding.ioa,ordinal);}
            else if(point.name.startsWith("PLANT_C_AI_")){++analog;QCOMPARE(binding.typeId,quint8(13));QCOMPARE(binding.ioa,quint32(0x4000)+ordinal);}
            else QFAIL("Unexpected point name");
            addresses.insert(binding.ioa);
        }
        QCOMPARE(status,5000);QCOMPARE(analog,5000);QCOMPARE(addresses.size(),qsizetype(10000));
        QStringList ids;QHash<QString,QString> names;
        for(const auto &point:plan.projection.points){ids.append(point.pointId);names.insert(point.pointId,point.name);}
        const auto ordered=engineeringSourceOrder(QJsonDocument::fromJson(s.setup.setupJson).object(),plan.projection.generated["origins"].toObject(),ids);
        QVERIFY(ordered);QCOMPARE(ordered->size(),qsizetype(10000));
        QCOMPARE(names.value(ordered->at(0)),QStringLiteral("PLANT_C_DI_00001"));
        QCOMPARE(names.value(ordered->at(4999)),QStringLiteral("PLANT_C_DI_05000"));
        QCOMPARE(names.value(ordered->at(5000)),QStringLiteral("PLANT_C_AI_00001"));
        s.points=plan.projection.points;s.channels=plan.projection.channels;s.screens=plan.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
        input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto repeated=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(encoded(repeated.report))));
        QCOMPARE(repeated.projection.points.size(),qsizetype(10000));
        QHash<QString,QPair<quint32,quint8>> first;
        for(const auto &point:plan.projection.points)first.insert(point.pointId,{point.iec104Inputs.first().ioa,point.iec104Inputs.first().typeId});
        for(const auto &point:repeated.projection.points){QVERIFY(first.contains(point.pointId));QCOMPARE(point.iec104Inputs.size(),qsizetype(1));QCOMPARE(first.value(point.pointId),qMakePair(point.iec104Inputs.first().ioa,point.iec104Inputs.first().typeId));}
    }
    void automaticPlantCUnassignedPoints() {
        const auto path=qEnvironmentVariable("POWERCOMM_PLANT_C_SAMPLE_XLSX");
        if(path.isEmpty())QSKIP("POWERCOMM_PLANT_C_SAMPLE_XLSX not provided");
        QFile in(path);QVERIFY(in.open(QIODevice::ReadOnly));const auto raw=in.readAll();
        auto f=upload(raw);f["name"]="plant-c.xlsx";f["format"]="xlsx";f["autoRecognize"]=true;f["ioaStart"]=1;
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";
        s.setup.setupJson=encoded(input);replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),qsizetype(10000));
        QCOMPARE(plan.projection.directory.equipment.size(),qsizetype(0));
        QCOMPARE(plan.projection.screens.size(),qsizetype(0));
        int status=0,analog=0;QSet<quint32> addresses;
        for(const auto &point:plan.projection.points){const auto &binding=point.iec104Inputs.first();
            const auto ordinal=point.name.right(5).toUInt();
            if(point.name.startsWith("PLANT_C_DI_")){++status;QCOMPARE(binding.typeId,quint8(1));QCOMPARE(binding.ioa,ordinal);}
            else if(point.name.startsWith("PLANT_C_AI_")){++analog;QCOMPARE(binding.typeId,quint8(13));QCOMPARE(binding.ioa,quint32(0x4000)+ordinal);}
            else QFAIL("Unexpected point name");addresses.insert(binding.ioa);}
        QCOMPARE(status,5000);QCOMPARE(analog,5000);QCOMPARE(addresses.size(),qsizetype(10000));
        const auto origins=plan.projection.generated.value("origins").toObject();QCOMPARE(origins.size(),10000);
        for(const auto &v:origins)QVERIFY(v.toObject().value("unassigned").toBool());
        s.points=plan.projection.points;s.channels=plan.projection.channels;s.screens=plan.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
        input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        QJsonObject decoded;QString error;QVERIFY2(decodeEngineeringSetup(s.setup.setupJson,&decoded,&error),qPrintable(error));
        const auto repeated=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(encoded(repeated.report))));
        QCOMPARE(repeated.projection.points.size(),qsizetype(10000));
        QCOMPARE(repeated.projection.generated.value("origins"),plan.projection.generated.value("origins"));
        const auto changedRaw=raw+QByteArray(" ");f["sha256"]=QString::fromLatin1(QCryptographicHash::hash(changedRaw,QCryptographicHash::Sha256).toHex());
        f["contentBase64"]=QString::fromLatin1(changedRaw.toBase64());replaceFiles(s,{f});
        const auto changed=planEngineeringSetup(s,{"node-1"});QVERIFY(!changed.ready);QVERIFY(has(changed,"AUTO_IDENTITY_SOURCE_CHANGED"));
        const auto replacementPath=qEnvironmentVariable("POWERCOMM_PLANT_C_REPLACEMENT_XLSX");
        if(!replacementPath.isEmpty()) {
            QFile replacement(replacementPath);QVERIFY(replacement.open(QIODevice::ReadOnly));auto next=upload(replacement.readAll());
            next["name"]="replacement.xlsx";next["format"]="xlsx";next["autoRecognize"]=true;next["ioaStart"]=1;replaceFiles(s,{next});
            const auto review=planEngineeringSetup(s,{"node-1"});QVERIFY(!review.ready);QVERIFY(has(review,"AUTO_IDENTITY_REVIEW"));
            const auto evidence=review.report["identityReviews"].toArray().first().toObject();QCOMPARE(evidence["pointCount"].toInt(),10000);
            QCOMPARE(evidence["changes"].toArray().size(),311);
            input=QJsonDocument::fromJson(s.setup.setupJson).object();input["resolutions"]=QJsonObject{{evidence["resolutionKey"].toString(),"use_source"}};s.setup.setupJson=encoded(input);
            const auto accepted=planEngineeringSetup(s,{"node-1"});QVERIFY2(accepted.ready,qPrintable(QString::fromUtf8(encoded(accepted.report))));
            QCOMPARE(accepted.projection.points.size(),qsizetype(10000));QSet<QString> firstIds,nextIds;
            for(const auto &point:plan.projection.points)firstIds.insert(point.pointId);
            for(const auto &point:accepted.projection.points)nextIds.insert(point.pointId);QCOMPARE(firstIds,nextIds);
        }
    }
    void changedAutomaticFileRequiresIdenticalPointEvidence() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        const QByteArray original="name,typeId,ioa\nFirst,1,1\nSecond,1,2\n";
        auto f=upload(original);f["autoRecognize"]=true;replaceFiles(s,{f});
        const auto first=planEngineeringSetup(s,{"node-1"});QVERIFY2(first.ready,qPrintable(QString::fromUtf8(encoded(first.report))));
        s.points=first.projection.points;s.channels=first.projection.channels;s.screens=first.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        const auto check=[&](QByteArray raw,bool expected){auto next=upload(raw);next["autoRecognize"]=true;replaceFiles(s,{next});
            const auto plan=planEngineeringSetup(s,{"node-1"});QCOMPARE(plan.ready,expected);
            if(expected){QCOMPARE(plan.projection.points.size(),first.projection.points.size());
                for(const auto &point:first.projection.points)QVERIFY(std::any_of(plan.projection.points.cbegin(),plan.projection.points.cend(),[&](const auto &p){return p.pointId==point.pointId&&p.name==point.name&&p.iec104Inputs==point.iec104Inputs;}));}
            else QVERIFY(has(plan,"AUTO_IDENTITY_SOURCE_CHANGED"));};
        check("name,typeId,ioa\r\nFirst,1,1\r\nSecond,1,2\r\n",true);
        auto renamed=upload("name,typeId,ioa\nRenamed,1,1\nSecond,1,2\n");renamed["autoRecognize"]=true;replaceFiles(s,{renamed});
        const auto review=planEngineeringSetup(s,{"node-1"});QVERIFY(!review.ready);QVERIFY(has(review,"AUTO_IDENTITY_REVIEW"));
        const auto reviews=review.report["identityReviews"].toArray();QCOMPARE(reviews.size(),1);
        const auto item=reviews.first().toObject();QCOMPARE(item["pointCount"].toInt(),2);QCOMPARE(item["changes"].toArray().size(),1);
        const auto key=item["resolutionKey"].toString();QVERIFY(key.startsWith("auto-identity."));
        auto withDecision=QJsonDocument::fromJson(s.setup.setupJson).object();withDecision["resolutions"]=QJsonObject{{key,"use_source"}};s.setup.setupJson=encoded(withDecision);
        const auto accepted=planEngineeringSetup(s,{"node-1"});QVERIFY2(accepted.ready,qPrintable(QString::fromUtf8(encoded(accepted.report))));
        QCOMPARE(accepted.projection.points.size(),first.projection.points.size());
        const auto changedName=std::find_if(accepted.projection.points.cbegin(),accepted.projection.points.cend(),[](const auto &p){return p.name=="Renamed";});
        QVERIFY(changedName!=accepted.projection.points.cend());
        const auto originalPoint=std::find_if(first.projection.points.cbegin(),first.projection.points.cend(),[](const auto &p){return p.name=="First";});
        QVERIFY(originalPoint!=first.projection.points.cend());QCOMPARE(changedName->pointId,originalPoint->pointId);QCOMPARE(changedName->iec104Inputs,originalPoint->iec104Inputs);
        ++s.revision.rowVersion;++s.setup.rowVersion;const auto afterSave=planEngineeringSetup(s,{"node-1"});QVERIFY(afterSave.ready);
        s.points[0].name+=" manually changed";
        const auto stale=planEngineeringSetup(s,{"node-1"});QVERIFY(!stale.ready);QVERIFY(has(stale,"AUTO_IDENTITY_REVIEW"));
        s.points=first.projection.points;
        withDecision=QJsonDocument::fromJson(s.setup.setupJson).object();withDecision["resolutions"]=QJsonObject{};s.setup.setupJson=encoded(withDecision);
        check("name,typeId,ioa\nSecond,1,2\nFirst,1,1\n",false);
        check("name,typeId,ioa\nFirst,1,1\n",false);
        check("name,typeId,ioa\nFirst,1,1\nSecond,1,2\nThird,1,3\n",false);
        check("name,typeId,ioa\nFirst,1,3\nSecond,1,2\n",false);
        check("name,typeId,ioa\nFirst,3,1\nSecond,1,2\n",false);
    }
    void automaticUnknownDevicesRemainUnassignedThroughPackage() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        auto f=upload("sourcePointId,name,typeId,ioa\np1,PLANT_C_DI_00001,1,1\np2,PLANT_C_AI_00001,13,16385\n");f["autoRecognize"]=true;replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),qsizetype(2));QVERIFY(plan.projection.directory.equipment.isEmpty());QVERIFY(plan.projection.screens.isEmpty());
        for(const auto &v:plan.report["candidates"].toArray()){const auto row=v.toObject();QCOMPARE(row["equipmentId"].toString(),QString{});QCOMPARE(row["equipmentName"].toString(),QStringLiteral("未分配设备"));QCOMPARE(row["structure"].toObject()["application"].toString(),QStringLiteral("unassigned"));}
        input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto raw=EngineeringSetupPackageCodec::encode(s.setup);QVERIFY(!raw.isEmpty());EngineeringSetupRecord restored;
        QVERIFY(EngineeringSetupPackageCodec::decode(raw,ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(restored.setupJson,s.setup.setupJson);
        ReferenceRewriteMap map;QVERIFY(map.add(u"project",s.project.projectId,u"new-project"));QVERIFY(map.add(u"projectRevision",s.revision.revisionId,u"new-revision"));
        QVERIFY(map.add(u"channel",u"channel-1",u"new-channel"));
        const auto origins=plan.projection.generated["origins"].toObject();
        QSet<QString> stationIds;int n=0;for(const auto &point:plan.projection.points){++n;const auto origin=origins[point.pointId].toObject();QVERIFY(origin["unassigned"].toBool());QCOMPARE(origin["equipmentId"].toString(),QString{});stationIds.insert(origin["stationId"].toString());
            QVERIFY(map.add(u"logicalPoint",point.pointId,QString("new-point-%1").arg(n)));QVERIFY(map.add(u"sourceBinding",point.iec104Inputs.first().bindingId,QString("new-binding-%1").arg(n)));}
        QCOMPARE(stationIds.size(),1);QVERIFY(map.add(u"station",*stationIds.begin(),u"new-station"));
        QVERIFY(EngineeringSetupPackageCodec::decode(raw,ProjectPackageImportMode::Clone,map,&restored));
        const auto cloned=QJsonDocument::fromJson(restored.setupJson).object()["generated"].toObject()["origins"].toObject();QCOMPARE(cloned.size(),2);
        for(const auto &origin:cloned){QVERIFY(origin.toObject()["unassigned"].toBool());QCOMPARE(origin.toObject()["equipmentId"].toString(),QString{});}
    }
    void automaticWorkbookReportsOtherSheets() {
        QFile in(QFINDTESTDATA("../fixtures/pointtables/automatic-with-unknown-sheet.xlsx"));QVERIFY(in.open(QIODevice::ReadOnly));
        auto f=upload(in.readAll());f["name"]="multi.xlsx";f["format"]="xlsx";f["autoRecognize"]=true;
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),qsizetype(4));bool warned=false;
        for(const auto &v:plan.report["warnings"].toArray())if(v.toObject()["code"]=="SHEET_SKIPPED"&&v.toObject()["message"].toString().contains(QStringLiteral("说明")))warned=true;
        QVERIFY(warned);
    }
    void automaticAddressesUseTypeAndPreserveExplicitIoa() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";s.setup.setupJson=encoded(input);
        auto f=upload("sourcePointId,name,typeId,ioa\na1,Analog 1,13,\ns1,Status 1,1,\na2,Analog explicit,13,30000\ns2,Status 2,1,\na3,Analog 3,13,\nc1,Counter,15,\n");
        f["autoRecognize"]=true;f["ioaStart"]=1;replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        const QMap<QString,quint32> expected{{"Analog 1",16385},{"Status 1",1},{"Analog explicit",30000},
            {"Status 2",2},{"Analog 3",16387},{"Counter",25601}};
        QCOMPARE(plan.projection.points.size(),expected.size());
        for(const auto &point:plan.projection.points){QVERIFY(expected.contains(point.name));QCOMPARE(point.iec104Inputs.first().ioa,expected.value(point.name));}
        f["ioaStart"]=16385;replaceFiles(s,{f});
        const auto collision=planEngineeringSetup(s,{"node-1"});QVERIFY(!collision.ready);QVERIFY(has(collision,"ADDRESS_DUPLICATE"));
    }
    void automaticAddressRuleChangeRequiresReview() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="forward";s.setup.setupJson=encoded(input);
        auto f=upload("sourcePointId,name,typeId\na,Analog,13\ns,Status,1\n");f["ioaStart"]=1;f["autoRecognize"]=false;replaceFiles(s,{f});
        const auto initial=planEngineeringSetup(s,{"node-1"});QVERIFY(initial.ready);
        s.channels=initial.projection.channels;s.points=initial.projection.points;s.screens=initial.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(initial.projection.directory)};
        input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=initial.projection.generated;s.setup.setupJson=encoded(input);
        f["autoRecognize"]=true;replaceFiles(s,{f});
        const auto changed=planEngineeringSetup(s,{"node-1"});QVERIFY(!changed.ready);QVERIFY(has(changed,"IOA_SEQUENCE_CHANGED"));
    }
    void monitorIndexesAreOptionalExplicitAndValidated() {
        auto s=snapshot();replaceFiles(s,{upload("sourcePointId,name,typeId,ioa,monitorIndex\na,A,1,1,0\nb,B,13,2,77\n")});
        auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);
        const auto rows=plan.report["candidates"].toArray();QCOMPARE(rows[0].toObject()["monitorIndex"].toInt(-1),0);QCOMPARE(rows[1].toObject()["monitorIndex"].toInt(-1),77);
        replaceFiles(s,{upload("sourcePointId,name,typeId,ioa,monitorIndex\na,A,1,1,7\nb,B,13,2,7\n")});
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"MONITOR_INDEX_DUPLICATE"));
        replaceFiles(s,{upload("sourcePointId,name,typeId,ioa,monitorIndex\na,A,1,1,65536\n")});
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"MONITOR_INDEX_INVALID"));
    }
    void missingNodeIsReportedOncePerChannel() {
        auto s=snapshot();auto f=upload("sourcePointId,name,typeId,ioa\na,A,1,1\nb,B,1,2\n");replaceFiles(s,{f});
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();auto sources=input["sources"].toArray();auto source=sources[0].toObject();source["nodeId"]="";sources[0]=source;input["sources"]=sources;s.setup.setupJson=encoded(input);
        const auto plan=planEngineeringSetup(s,{});QVERIFY(!plan.ready);QVERIFY(plan.projection.points.isEmpty());
        int count=0;for(const auto &v:plan.report["issues"].toArray())if(v.toObject()["code"]=="NODE_REQUIRED")++count;QCOMPARE(count,1);
    }
    void sequentialIoaUsesDataOrderAndPreservesExplicitValues() {
        auto s=snapshot();auto f=upload(QStringLiteral("sourcePointId,name,typeId,ioa\na,一,1,\n\nb,备用,1,20\nc,三,1,\n,审核人,,\n").toUtf8());
        f["ioaStart"]=1;f["dataEndRow"]=5;replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QMap<QString,quint32> values;for(const auto &p:plan.projection.points)values[p.name]=p.iec104Inputs.first().ioa;
        QCOMPARE(values.value(QStringLiteral("一")),quint32(1));QCOMPARE(values.value(QStringLiteral("备用")),quint32(20));QCOMPARE(values.value(QStringLiteral("三")),quint32(3));
        const auto automatic=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic);
        QVERIFY(automatic.ready);QCOMPARE(plan.report["files"],automatic.report["files"]);QCOMPARE(plan.report["issues"],automatic.report["issues"]);QCOMPARE(plan.report["warnings"],automatic.report["warnings"]);QCOMPARE(plan.report["identityReviews"],automatic.report["identityReviews"]);QCOMPARE(plan.projection.generated,automatic.projection.generated);
        const auto evidence=plan.report["files"].toArray()[0].toObject();QCOMPARE(evidence["excludedRows"].toInt(),1);
        const auto samples=evidence["sampleRows"].toArray();QCOMPARE(samples[0].toObject()["plannedIoa"].toInt(),1);QCOMPARE(samples[0].toObject()["ioaSource"].toString(),QString("sequence"));
        QCOMPARE(samples[1].toObject()["plannedIoa"].toInt(),20);QCOMPARE(samples[1].toObject()["ioaSource"].toString(),QString("explicit"));QCOMPARE(samples[1].toObject()["resultIoa"].toInt(),20);
        f.remove("dataEndRow");replaceFiles(s,{f});QVERIFY(!planEngineeringSetup(s,{"node-1"}).ready);
        f["dataEndRow"]=5;f["ioaStart"]=16777215;replaceFiles(s,{f});QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"IOA_INVALID"));
        f["ioaStart"]=0;replaceFiles(s,{f});QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"SETUP_INVALID"));
    }
    void sequentialIoaReorderRequiresSpecificConfirmationAndDetectsCollisions() {
        auto s=snapshot();auto f=upload("sourcePointId,name,typeId\na,A,1\nb,B,1\n");f["ioaStart"]=1;replaceFiles(s,{f});
        auto initial=planEngineeringSetup(s,{"node-1"});QVERIFY2(initial.ready,qPrintable(QString::fromUtf8(encoded(initial.report))));
        s.channels=initial.projection.channels;s.points=initial.projection.points;s.screens=initial.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(initial.projection.directory)};
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=initial.projection.generated;s.setup.setupJson=encoded(input);
        auto repeated=planEngineeringSetup(s,{"node-1"});QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(encoded(repeated.report))));
        f["dataEndRow"]=2;replaceFiles(s,{f});QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"SOURCE_REMOVED"));
        f=upload("sourcePointId,name,typeId\nb,B,1\na,A,1\n");f["ioaStart"]=1;replaceFiles(s,{f});
        auto changed=planEngineeringSetup(s,{"node-1"});QVERIFY(!changed.ready);QVERIFY(has(changed,"IOA_SEQUENCE_CHANGED"));
        QVERIFY(!changed.report["files"].toArray()[0].toObject()["sampleRows"].toArray()[0].toObject().contains("resultIoa"));
        input=QJsonDocument::fromJson(s.setup.setupJson).object();QJsonObject resolutions;
        for(const auto &v:changed.report["issues"].toArray()){const auto i=v.toObject();if(i["code"]=="IOA_SEQUENCE_CHANGED")resolutions[i["resolutionKey"].toString()]="use_source";}
        QCOMPARE(resolutions.size(),2);input["resolutions"]=resolutions;s.setup.setupJson=encoded(input);
        changed=planEngineeringSetup(s,{"node-1"});QVERIFY2(changed.ready,qPrintable(QString::fromUtf8(encoded(changed.report))));
        QCOMPARE(changed.report["files"].toArray()[0].toObject()["sampleRows"].toArray()[0].toObject()["resultIoa"].toInt(),1);
        for(auto it=resolutions.begin();it!=resolutions.end();++it)it.value()="keep_manual";
        input["resolutions"]=resolutions;s.setup.setupJson=encoded(input);changed=planEngineeringSetup(s,{"node-1"});QVERIFY(changed.ready);
        QCOMPARE(changed.report["files"].toArray()[0].toObject()["sampleRows"].toArray()[0].toObject()["plannedIoa"].toInt(),1);
        QCOMPARE(changed.report["files"].toArray()[0].toObject()["sampleRows"].toArray()[0].toObject()["resultIoa"].toInt(),2);
        f["ioaStart"]=2;replaceFiles(s,{f});QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"IOA_SEQUENCE_CHANGED"));
        auto collision=upload("sourcePointId,name,typeId,ioa\na,A,1,2\nb,B,1,\n");collision["ioaStart"]=1;replaceFiles(s,{collision});
        auto duplicatePlan=planEngineeringSetup(s,{"node-1"});input=QJsonDocument::fromJson(s.setup.setupJson).object();resolutions=QJsonObject{};
        for(const auto &v:duplicatePlan.report["issues"].toArray()){const auto i=v.toObject();if(i["code"]=="IOA_SEQUENCE_CHANGED")resolutions[i["resolutionKey"].toString()]="use_source";}
        input["resolutions"]=resolutions;s.setup.setupJson=encoded(input);QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"ADDRESS_DUPLICATE"));
    }
    void sequentialIoaCannotSilentlyChangeThroughExplicitColumnOrDefault() {
        auto s=snapshot();auto f=upload("sourcePointId,name,typeId\na,A,1\n");f["ioaStart"]=1;replaceFiles(s,{f});
        auto initial=planEngineeringSetup(s,{"node-1"});QVERIFY(initial.ready);s.points=initial.projection.points;s.channels=initial.projection.channels;s.screens=initial.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(initial.projection.directory)};
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=initial.projection.generated;s.setup.setupJson=encoded(input);
        QJsonObject decoded;QString error;QVERIFY2(decodeEngineeringSetup(s.setup.setupJson,&decoded,&error),qPrintable(error));
        QVERIFY(initial.projection.generated["origins"].toObject().begin().value().toObject()["ioaSequenceUsed"].toBool());
        const auto saved=EngineeringSetupPackageCodec::encode(s.setup);EngineeringSetupRecord restored;
        QVERIFY2(EngineeringSetupPackageCodec::decode(saved,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
        QCOMPARE(restored.setupJson,s.setup.setupJson);
        // Removing the rule and replacing the sequence with an explicit column is still guarded.
        f=upload("sourcePointId,name,typeId,ioa\na,A,1,100\n");replaceFiles(s,{f});auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY(has(plan,"IOA_SEQUENCE_CHANGED"));QJsonObject choices;
        for(const auto &v:plan.report["issues"].toArray()){const auto i=v.toObject();if(i["code"]=="IOA_SEQUENCE_CHANGED")choices[i["resolutionKey"].toString()]="keep_manual";}
        input=QJsonDocument::fromJson(s.setup.setupJson).object();input["resolutions"]=choices;s.setup.setupJson=encoded(input);plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);QCOMPARE(plan.projection.points[0].iec104Inputs[0].ioa,quint32(1));
        for(auto it=choices.begin();it!=choices.end();++it)it.value()="use_source";input["resolutions"]=choices;s.setup.setupJson=encoded(input);
        plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);QCOMPARE(plan.projection.points[0].iec104Inputs[0].ioa,quint32(100));
        // Source acceptance cannot bypass a later manual edit conflict.
        s.points[0].iec104Inputs[0].ioa=7;plan=planEngineeringSetup(s,{"node-1"});QVERIFY(has(plan,"MANUAL_CONFLICT"));
        // A file-level default has the same guard and a distinct confirmation token.
        s.points[0].iec104Inputs[0].ioa=1;f=upload("sourcePointId,name,typeId\na,A,1\n");f["defaults"]=QJsonObject{{"ioa","200"}};replaceFiles(s,{f});
        plan=planEngineeringSetup(s,{"node-1"});QVERIFY(has(plan,"IOA_SEQUENCE_CHANGED"));
        // Conversely, enabling the sequence rule on an older explicit source also requires review.
        auto old=generated();auto seq=upload("sourcePointId,name,type,typeId,unit,equipmentCode,equipmentName,category\nt01,Temperature,analog,13,C,env01,Environment,environment\ns01,Smoke,single_point,1,,fire01,Fire,fire\n");seq["ioaStart"]=1;replaceFiles(old,{seq});
        QVERIFY(has(planEngineeringSetup(old,{"node-1"}),"IOA_SEQUENCE_CHANGED"));
    }
    void missingSourceKeysDoNotCreateDuplicateOrDerivedErrors() {
        auto s=snapshot();replaceFiles(s,{upload(QStringLiteral("序号,名称\n1,信号一\n2,信号二\n").toUtf8())});
        const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY(!plan.ready);QVERIFY(has(plan,"SOURCE_KEY_REQUIRED"));QVERIFY(has(plan,"IOA_INVALID"));QVERIFY(has(plan,"TYPE_ID_REQUIRED"));
        QVERIFY(!has(plan,"SOURCE_DUPLICATE"));QVERIFY(!has(plan,"POINT_TYPE_REQUIRED"));QVERIFY(!has(plan,"POINT_TYPE_UNSUPPORTED"));QVERIFY(!has(plan,"POINT_INVALID"));QVERIFY(!has(plan,"EQUIPMENT_CODE_REQUIRED"));
        auto invalid=snapshot();replaceFiles(invalid,{upload("sourcePointId,name,type,ioa,typeId\na,point,analog,100,1\n")});
        QVERIFY(has(planEngineeringSetup(invalid,{"node-1"}),"POINT_INVALID"));
    }
    void commonPointTableNameHeadersDoNotInventAddressesOrIdentity() {
        for(const auto &heading:QStringList{QStringLiteral("信号描述"),QStringLiteral("描述"),QStringLiteral("名称"),QStringLiteral("遥信量名称"),QStringLiteral("遥测量名称")}) {
            auto s=snapshot();replaceFiles(s,{upload((QStringLiteral("序号,")+heading+QStringLiteral("\n1,真实信号\n")).toUtf8())});
            const auto plan=planEngineeringSetup(s,{"node-1"});
            const auto files=plan.report.value("files").toArray();QVERIFY(!files.isEmpty());
            QCOMPARE(files.first().toObject().value("mapping").toObject().value("name").toInt(-1),1);
            QVERIFY(!has(plan,"POINT_NAME_REQUIRED"));
            QVERIFY(has(plan,"IOA_INVALID"));QVERIFY(has(plan,"SOURCE_KEY_REQUIRED"));QVERIFY(!plan.ready);
        }
    }
    void auxiliaryAcceptsDescriptiveNameHeadersButDoesNotCreateBindings() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        auto source=input["sources"].toArray()[0].toObject();auto f=upload(QStringLiteral("RTU地址\t描述\n0\t温湿度1#温度\n").toUtf8());f["format"]="txt";f["name"]="auxiliary.txt";source["files"]=QJsonArray{f};
        input["sources"]=QJsonArray{source};s.setup.setupJson=encoded(input);
        const auto plan=planAuxiliaryStructure(s,{});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        const auto rows=plan.report["auxiliaryAnalysis"].toObject()["records"].toArray();QCOMPARE(rows.size(),1);
        QCOMPARE(rows[0].toObject()["name"].toString(),QStringLiteral("温湿度1#温度"));
        QVERIFY(plan.projection.points.isEmpty());QVERIFY(plan.projection.channels.isEmpty());
    }
    void strongNameHeaderWinsOverDescriptionInBothPlanners() {
        auto s=snapshot();auto f=upload(QStringLiteral("sourcePointId,点名,描述,ioa,typeId\na,实际点名,说明文字,100,36\n").toUtf8());replaceFiles(s,{f});
        auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.first().name,QStringLiteral("实际点名"));
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        s.setup.setupJson=encoded(input);plan=planAuxiliaryStructure(s,{});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.report["auxiliaryAnalysis"].toObject()["records"].toArray()[0].toObject()["name"].toString(),QStringLiteral("实际点名"));
        f=upload(QStringLiteral("sourcePointId,点名,name,ioa,typeId\na,实际点名,other,100,36\n").toUtf8());replaceFiles(s,{f});
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"HEADER_AMBIGUOUS"));
        QVERIFY(has(planAuxiliaryStructure(s,{}),"NAME_COLUMN_AMBIGUOUS"));
    }
    void textPointTablePreservesOriginalAndChecksDelimiterAndEncoding() {
        auto s=snapshot();auto f=upload(QByteArray("sourcePointId\tname\ttype\tioa\ttypeId\nkey\tPoint\tanalog\t123\t13\n"));
        f["name"]="points.txt";f["format"]="txt";replaceFiles(s,{f});
        QJsonObject saved;QString error;QVERIFY2(decodeEngineeringSetup(s.setup.setupJson,&saved,&error),qPrintable(error));
        QCOMPARE(saved["sources"].toArray()[0].toObject()["files"].toArray()[0].toObject()["contentBase64"],f["contentBase64"]);
        auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));QCOMPARE(plan.projection.points.size(),1);
        const auto package=EngineeringSetupPackageCodec::encode(s.setup);QVERIFY(!package.isEmpty());
        EngineeringSetupRecord restored;QVERIFY2(EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
        QCOMPARE(restored.setupJson,s.setup.setupJson);
        ReferenceRewriteMap rewrites;QVERIFY(rewrites.add(u"project",s.project.projectId,u"cloned-project"));
        QVERIFY(rewrites.add(u"projectRevision",s.revision.revisionId,u"cloned-revision"));
        QVERIFY(rewrites.add(u"channel",u"channel-1",u"cloned-channel"));
        QVERIFY2(EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::Clone,rewrites,&restored,&error),qPrintable(error));
        const auto clone=QJsonDocument::fromJson(restored.setupJson).object();
        QCOMPARE(clone["sources"].toArray()[0].toObject()["files"].toArray()[0].toObject()["contentBase64"],f["contentBase64"]);
        auto ambiguous=upload(QByteArray("name,type\tioa\nA,analog\t1\n"));ambiguous["format"]="txt";replaceFiles(s,{ambiguous});
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"TEXT_DELIMITER_AMBIGUOUS"));
        auto invalid=upload(QByteArray("name\tioa\n")+QByteArray::fromHex("ff")+"\t1\n");invalid["format"]="txt";replaceFiles(s,{invalid});
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"INVALID_UTF8"));
        auto cr=upload(QByteArray("sourcePointId\tname\ttype\tioa\ttypeId\rkey\tPoint\tanalog\t123\t13\r"));cr["format"]="txt";replaceFiles(s,{cr});
        QVERIFY(planEngineeringSetup(s,{"node-1"}).ready);
        auto multi=upload(QByteArray("\"title\ncontinued\"\r\nsourcePointId\tname\ttype\tioa\ttypeId\r\nkey\tPoint\tanalog\t123\t13\n"));multi["format"]="txt";multi["headerRow"]=2;replaceFiles(s,{multi});
        QVERIFY(planEngineeringSetup(s,{"node-1"}).ready);
        auto quoted=upload(QByteArray("sourcePointId\t\"na\nme\"\ttype\tioa\ttypeId\nkey\tPoint\tanalog\t123\t13\n"));quoted["format"]="txt";replaceFiles(s,{quoted});
        auto quotedPlan=planEngineeringSetup(s,{"node-1"});QVERIFY(!has(quotedPlan,"TEXT_DELIMITER_AMBIGUOUS"));QVERIFY(quotedPlan.ready);
        QCOMPARE(quotedPlan.projection.points.first().name,QString("Point"));
        QCOMPARE(quotedPlan.report["files"].toArray()[0].toObject()["headers"].toArray()[1].toObject()["name"].toString(),QString("na\nme"));
    }
    void optionalRealMultisheetXlsxNamePreview() {
        const auto path=qEnvironmentVariable("POWERCOMM_POINTTABLE_SAMPLE_XLSX");
        if(path.isEmpty())QSKIP("POWERCOMM_POINTTABLE_SAMPLE_XLSX not provided");
        QFile source(path);QVERIFY(source.open(QIODevice::ReadOnly));auto raw=source.readAll();
        auto f=upload(raw);f["name"]="sample.xlsx";f["format"]="xlsx";auto s=snapshot();replaceFiles(s,{f});
        auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(has(plan,"SHEET_REQUIRED"));QVERIFY(!has(plan,"POINTS_EMPTY"));
        auto files=plan.report["files"].toArray();QVERIFY(!files.isEmpty());auto sheets=files[0].toObject()["sheets"].toArray();
        QVERIFY(sheets.size()>1);f["sheetName"]=sheets[0].toObject()["name"];
        bool headerOk=false;const int header=qEnvironmentVariable("POWERCOMM_POINTTABLE_SAMPLE_HEADER_ROW").toInt(&headerOk);
        if(headerOk)f["headerRow"]=header;replaceFiles(s,{f});
        plan=planEngineeringSetup(s,{"node-1"});files=plan.report["files"].toArray();QVERIFY(!files.isEmpty());
        QVERIFY2(!has(plan,"POINT_NAME_REQUIRED"),qPrintable(QString::fromUtf8(encoded(plan.report))));
        QVERIFY(files[0].toObject()["mapping"].toObject().contains("name"));
        QVERIFY(!plan.ready);QVERIFY(has(plan,"SOURCE_KEY_REQUIRED"));
    }
    void optionalDangtianWhitespaceBeyondHeader() {
        const auto path=qEnvironmentVariable("POWERCOMM_DANGTIAN_SAMPLE_XLSX");if(path.isEmpty())QSKIP("POWERCOMM_DANGTIAN_SAMPLE_XLSX not provided");
        QFile source(path);QVERIFY(source.open(QIODevice::ReadOnly));auto f=upload(source.readAll());
        f["name"]="sample.xlsx";f["format"]="xlsx";f["sheetName"]=QStringLiteral("遥信表");f["headerRow"]=2;
        auto s=snapshot();replaceFiles(s,{f});const auto plan=planEngineeringSetup(s,{"node-1"});
        for(const auto &v:plan.report["issues"].toArray()){const auto e=v.toObject();QVERIFY2(!(e["code"]=="ROW_COLUMN_COUNT"&&e["row"]==9),qPrintable(QString::fromUtf8(encoded(e))));}
        QVERIFY(!plan.ready);QVERIFY(has(plan,"IOA_INVALID"));QVERIFY(has(plan,"SOURCE_KEY_REQUIRED"));
    }
    void incompleteFileInspectionDoesNotMisreportEmptyTable() {
        auto s=snapshot();auto bad=upload(QByteArray("not a workbook"));bad["name"]="broken.xlsx";bad["format"]="xlsx";replaceFiles(s,{bad});
        const auto invalid=planEngineeringSetup(s,{"node-1"});QVERIFY(!invalid.ready);QVERIFY(!has(invalid,"POINTS_EMPTY"));
        auto missing=upload("name,ioa\npoint,1\n");missing["headerRow"]=100;replaceFiles(s,{missing});
        const auto noHeader=planEngineeringSetup(s,{"node-1"});QVERIFY(has(noHeader,"HEADER_MISSING"));QVERIFY(!has(noHeader,"POINTS_EMPTY"));
        auto empty=upload("name,ioa\n");replaceFiles(s,{empty});
        const auto trulyEmpty=planEngineeringSetup(s,{"node-1"});QVERIFY(has(trulyEmpty,"POINTS_EMPTY"));QVERIFY(!trulyEmpty.ready);
    }
    void optionalRealXlsUsesOriginalAndExplicitSheet(){
        const auto path=qEnvironmentVariable("POWERCOMM_POINTTABLE_SAMPLE_XLS");if(path.isEmpty())QSKIP("POWERCOMM_POINTTABLE_SAMPLE_XLS not provided");
        QFile in(path);QVERIFY(in.open(QIODevice::ReadOnly));auto raw=in.readAll();auto f=upload(raw);f["name"]="sample.xls";f["format"]="xls";
        auto s=snapshot();replaceFiles(s,{f});QJsonObject saved;QString error;QVERIFY2(decodeEngineeringSetup(s.setup.setupJson,&saved,&error),qPrintable(error));
        QCOMPARE(saved["sources"].toArray()[0].toObject()["files"].toArray()[0].toObject()["contentBase64"],f["contentBase64"]);
        auto center=planEngineeringSetup(s,{"node-1"});QVERIFY(has(center,"SHEET_REQUIRED"));QVERIFY(!has(center,"POINTS_EMPTY"));QCOMPARE(center.report["files"].toArray()[0].toObject()["sheets"].toArray().size(),4);
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};s.setup.setupJson=encoded(input);
        auto aux=planAuxiliaryStructure(s,{});QVERIFY(has(aux,"SHEET_REQUIRED"));QCOMPARE(aux.report["files"].toArray()[0].toObject()["sheets"].toArray().size(),4);
        f["sheetName"]=QStringLiteral("单点遥信");replaceFiles(s,{f});center=planEngineeringSetup(s,{"node-1"});auto evidence=center.report["files"].toArray()[0].toObject();QCOMPARE(evidence["mapping"].toObject()["name"].toInt(-1),2);QCOMPARE(evidence["sampleRows"].toArray()[0].toObject()["cells"].toArray()[2].toString(),QStringLiteral("备用"));QVERIFY(has(center,"ROW_LIMIT"));QVERIFY(!center.ready);
        aux=planAuxiliaryStructure(s,{});evidence=aux.report["files"].toArray()[0].toObject();QCOMPARE(evidence["sheets"].toArray().size(),4);QCOMPARE(evidence["mapping"].toObject()["name"].toInt(-1),2);QVERIFY(!evidence["sampleRows"].toArray().isEmpty());QVERIFY(has(aux,"ROW_LIMIT"));QVERIFY(aux.projection.points.isEmpty());
        auto package=EngineeringSetupPackageCodec::encode(s.setup);EngineeringSetupRecord restored;QVERIFY(EngineeringSetupPackageCodec::decode(package,ProjectPackageImportMode::BackupRestore,{},&restored,&error));QCOMPARE(restored.setupJson,s.setup.setupJson);
    }
    void counterInputGenerationAndPackageRemainTyped(){
        auto s=snapshot();
        replaceFiles(s,{upload(QStringLiteral("sourcePointId,name,type,ioa,typeId,unit,equipmentCode,equipmentName,category\n"
            "c1,Discharge,counter,101,15,次,arr,Arrester,monitoring\n"
            "c2,Operations,累计量,102,37,次,brk,Breaker,monitoring\n").toUtf8())});
        const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),2);
        for(auto point:plan.projection.points){
            QCOMPARE(point.type,LogicalPointType::Counter);
            point.historyPolicy=history::HistoryRecordPolicy{};
            QVERIFY(validateLogicalPoint(point));
            point.createdAtUtc=QDateTime::currentDateTimeUtc();point.updatedAtUtc=point.createdAtUtc;
            const auto payload=LogicalPointPackageCodec::encode(point,PackageCoverage::FullBackup);
            QVERIFY(!payload.isEmpty());LogicalPoint restored;
            QVERIFY(LogicalPointPackageCodec::decode(payload,ProjectPackageImportMode::BackupRestore,{},&restored));
            QCOMPARE(restored.type,LogicalPointType::Counter);QCOMPARE(restored.unit,point.unit);
            QCOMPARE(restored.iec104Inputs.first().typeId,point.iec104Inputs.first().typeId);
            QCOMPARE(restored.historyPolicy->inputSource,history::HistoryInputSource::Realtime);
            ReferenceRewriteMap rewrites;
            QVERIFY(rewrites.add(u"project",point.projectId,u"cloned-project"));
            QVERIFY(rewrites.add(u"projectRevision",point.revisionId,u"cloned-revision"));
            QVERIFY(rewrites.add(u"logicalPoint",point.pointId,u"cloned-counter"));
            QVERIFY(rewrites.add(u"sourceBinding",point.iec104Inputs.first().bindingId,u"cloned-input"));
            QVERIFY(rewrites.add(u"channel",point.iec104Inputs.first().channelId,u"cloned-channel"));
            QVERIFY(LogicalPointPackageCodec::decode(payload,ProjectPackageImportMode::Clone,rewrites,&restored));
            QCOMPARE(restored.type,LogicalPointType::Counter);QCOMPARE(restored.pointId,QString("cloned-counter"));
            QCOMPARE(restored.iec104Inputs.first().channelId,QString("cloned-channel"));
            QVERIFY(!restored.iec104Inputs.first().enabled);

            point.historyPolicy->inputSource=history::HistoryInputSource::Events;QVERIFY(!validateLogicalPoint(point));
            point.historyPolicy->inputSource=history::HistoryInputSource::Realtime;
            for(quint8 typeId:{13,16,35,36}){point.iec104Inputs[0].typeId=typeId;QVERIFY(!validateLogicalPoint(point));}
        }
    }
    void centralAcquisitionDoesNotGenerateCategoryScreens() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["scheme"]="central";s.setup.setupJson=encoded(input);
        QByteArray csv="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,equipmentName,category\n";
        // More than 100 batches of 32, spread over devices to respect the
        // equipment directory's per-device slot limit.
        for(int i=0;i<3201;++i)csv+=QString("p%1,Point %1,single_point,%2,1,,e%3,Device %3,general\n").arg(i).arg(10000+i).arg(i/100).toUtf8();
        replaceFiles(s,{upload(csv)});
        const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),qsizetype(3201));
        QVERIFY(plan.projection.screens.isEmpty());
        QVERIFY(plan.projection.generated["screens"].toObject().isEmpty());
        QVERIFY(plan.projection.generated["screenKeys"].toObject().isEmpty());
    }
    void centralAcquisitionPreservesExistingScreensAndBaselines() {
        auto s=generated();
        // Explicitly seed an existing diagram, independent of acquisition.
        QJsonObject existing{{"schemaVersion",1},{"projectId",s.project.projectId},{"screenId","existing-screen"},{"name","Existing diagram"},
            {"width",1200},{"height",720},{"background","#ffffff"},{"gridSize",20},{"elements",QJsonArray{}},{"resources",QJsonArray{}}};
        s.screens.append({s.project.projectId,s.revision.revisionId,"existing-screen",1,encoded(existing)});
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        auto storedBaseline=input["generated"].toObject();storedBaseline["screens"]=QJsonObject{{"existing-screen",existing}};
        input["generated"]=storedBaseline;
        const auto baseline=input["generated"].toObject();
        auto edited=QJsonDocument::fromJson(s.screens[0].sceneJson).object();
        edited["name"]="Operator edited screen";s.screens[0].sceneJson=encoded(edited);
        const auto original=s.screens;
        input["scheme"]="central";s.setup.setupJson=encoded(input);
        const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.screens.size(),original.size());
        for(qsizetype i=0;i<original.size();++i){
            QCOMPARE(plan.projection.screens[i].screenId,original[i].screenId);
            QCOMPARE(plan.projection.screens[i].sceneJson,original[i].sceneJson);
        }
        QCOMPARE(plan.projection.generated["screens"],baseline["screens"]);
        QCOMPARE(plan.projection.generated["screenKeys"],baseline["screenKeys"]);
        s.channels=plan.projection.channels;s.points=plan.projection.points;s.screens=plan.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
        input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto repeated=planEngineeringSetup(s,{"node-1"});
        QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(encoded(repeated.report))));
        QCOMPARE(repeated.projection.generated["screens"],baseline["screens"]);
        QCOMPARE(repeated.projection.generated["screenKeys"],baseline["screenKeys"]);
        QCOMPARE(repeated.projection.screens.size(),original.size());
    }
    void auxiliaryAcquisitionDoesNotGenerateCategoryScreens_data(){
        QTest::addColumn<int>("count");
        for(int count:{31,32,33,117})QTest::newRow(qPrintable(QString::number(count)))<<count;
    }
    void auxiliaryAcquisitionDoesNotGenerateCategoryScreens(){
        QFETCH(int,count);auto s=snapshot();
        QByteArray csv="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,equipmentName,category\n";
        for(int i=0;i<count;++i)csv+=QString("s%1,Fire %1,single_point,%2,30,,e%1,Device %1,fire\n").arg(i).arg(10000+i).toUtf8();
        replaceFiles(s,{upload(csv)});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),count);
        QVERIFY(plan.projection.screens.isEmpty());
        QVERIFY(plan.projection.generated["screens"].toObject().isEmpty());
        s.channels=plan.projection.channels;s.points=plan.projection.points;s.screens=plan.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto repeated=planEngineeringSetup(s,{"node-1"});QVERIFY(repeated.ready);
        QCOMPARE(repeated.projection.screens.size(),s.screens.size());
        for(int i=0;i<s.screens.size();++i)QCOMPARE(repeated.projection.screens[i].sceneJson,s.screens[i].sceneJson);
    }
    void namesAreAppliedByDefaultToStructureAndOutputRemainsSourceOnly() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        auto source=input["sources"].toArray()[0].toObject();
        auto output=upload(QStringLiteral("RTU,名称\n1,空调适配器1#开关\n").toUtf8(),"outputs");output["sheetName"]=QStringLiteral("遥控");
        source["files"]=QJsonArray{upload(QStringLiteral("RTU,名称\n1,空调适配器1#温度\n2,空调控制器1#湿度\n3,SF6_110kVGIS室#风机状态\n4,SF6_110kVGIS室#SF6监测1_SF6浓度\n5,SF6_110kVGIS室#SF6监测1_O2浓度\n6,空调与风机状态\n7,未知前缀#A\n8,未知前缀#B\n9,预留2\n").toUtf8()),output};
        input["sources"]=QJsonArray{source};s.setup.setupJson=encoded(input);
        const auto plan=planAuxiliaryStructure(s,{});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.directory.equipment.size(),6);QCOMPARE(plan.projection.points.size(),0);QCOMPARE(plan.projection.channels.size(),0);
        const auto analysis=plan.report["auxiliaryAnalysis"].toObject();const auto rows=analysis["records"].toArray();
        QCOMPARE(rows.size(),10);QCOMPARE(analysis["inputSlots"].toInt(),8);QCOMPARE(analysis["outputRows"].toInt(),1);QCOMPARE(analysis["reservedRows"].toInt(),1);
        QCOMPARE(rows[0].toObject()["equipmentId"],rows[1].toObject()["equipmentId"]);
        QCOMPARE(rows[3].toObject()["equipmentId"],rows[4].toObject()["equipmentId"]);
        QVERIFY(rows[2].toObject()["equipmentId"]!=rows[3].toObject()["equipmentId"]);
        QVERIFY(rows[6].toObject()["equipmentId"]!=rows[7].toObject()["equipmentId"]);
        QCOMPARE(rows[5].toObject()["structure"].toObject()["application"].toString(),QString("separate"));
        QCOMPARE(rows[9].toObject()["disposition"].toString(),QString("output_preserved"));QVERIFY(!rows[9].toObject().contains("slotId"));
        QCOMPARE(rows[0].toObject()["name"].toString(),QStringLiteral("空调适配器1#温度"));
        for(const auto &device:plan.projection.directory.equipment)for(const auto &slot:device.pointSlots)QVERIFY(slot.unit.isEmpty());
        // Simulate an older rule set that kept the second AC point in a separate group.
        auto prior=plan.projection.directory;auto baseline=plan.projection.generated;auto equipment=baseline["equipment"].toObject();
        const auto owner=rows[0].toObject()["equipmentId"].toString();auto original=equipment[owner].toObject();
        auto pointSlots=original["slots"].toArray();auto legacy=original;legacy["equipmentId"]="legacy-device";legacy["code"]="legacy-device";legacy["name"]="Legacy manual name";legacy["slots"]=QJsonArray{pointSlots.takeAt(1)};original["slots"]=pointSlots;equipment[owner]=original;equipment["legacy-device"]=legacy;baseline["equipment"]=equipment;
        auto directory=equipment::equipmentDirectoryToJson(prior);QJsonArray equipmentRows;for(const auto &value:equipment)equipmentRows.append(value);directory["equipment"]=equipmentRows;
        s.directory={s.project.projectId,s.revision.revisionId,1,encoded(directory)};input["generated"]=baseline;s.setup.setupJson=encoded(input);
        const auto repeated=planAuxiliaryStructure(s,{});QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(encoded(repeated.report))));
        const auto repeatedRows=repeated.report["auxiliaryAnalysis"].toObject()["records"].toArray();
        QCOMPARE(repeatedRows[1].toObject()["equipmentId"].toString(),QString("legacy-device"));QCOMPARE(repeatedRows[1].toObject()["slotId"],rows[1].toObject()["slotId"]);
        QCOMPARE(repeatedRows[1].toObject()["structure"].toObject()["application"].toString(),QString("preserved"));
        QCOMPARE(repeated.projection.directory.equipment.size(),7);
    }
    void typedImportAutomaticallyGroupsNamesWhileKeepingSourceIdentityAndExplicitValues() {
        auto s=snapshot();replaceFiles(s,{upload(QStringLiteral("sourcePointId,name,ioa,typeId,unit\na,空调适配器1#温度,100,36,C\nb,空调控制器1#湿度,101,36,percent\nc,空调与风机状态,102,30,\n").toUtf8())});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.directory.equipment.size(),2);QCOMPARE(plan.projection.points.size(),3);
        const auto rows=plan.report["candidates"].toArray();QCOMPARE(rows[0].toObject()["equipmentId"],rows[1].toObject()["equipmentId"]);
        QCOMPARE(rows[0].toObject()["category"].toString(),QString("environment"));QCOMPARE(rows[0].toObject()["unit"].toString(),QString("C"));
        QCOMPARE(rows[2].toObject()["category"].toString(),QString("general"));
        s.channels=plan.projection.channels;s.points=plan.projection.points;s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};s.screens=plan.projection.screens;
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto repeated=planEngineeringSetup(s,{"node-1"});QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(encoded(repeated.report))));
        QCOMPARE(repeated.projection.points[0].pointId,plan.projection.points[0].pointId);QCOMPARE(repeated.report["candidates"].toArray()[0].toObject()["equipmentId"],rows[0].toObject()["equipmentId"]);
        replaceFiles(s,{upload(QStringLiteral("sourcePointId,name,ioa,typeId,unit\na,空调适配器1#温度,,36,C\n").toUtf8())});QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"IOA_INVALID"));
        auto explicitDraft=snapshot();replaceFiles(explicitDraft,{upload(QStringLiteral("sourcePointId,name,ioa,typeId,equipmentCode,equipmentName,category\na,空调适配器1#温度,100,36,manual,Explicit device,power\n").toUtf8())});
        const auto explicitPlan=planEngineeringSetup(explicitDraft,{"node-1"});QVERIFY(explicitPlan.ready);QCOMPARE(explicitPlan.projection.directory.equipment[0].name,QString("Explicit device"));QCOMPARE(explicitPlan.projection.directory.equipment[0].category,QString("power"));
    }
    void pdfOutlinePlacesRealDevicesProvisionallyAndPreservesManualPositions(){
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        auto source=input["sources"].toArray()[0].toObject();source["files"]=QJsonArray{upload(QStringLiteral("RTU,名称\n0,温湿度1#温度\n1,温湿度1#湿度\n").toUtf8())};input["sources"]=QJsonArray{source};
        auto pdf=upload("%PDF-1.7\n outline test\n%%EOF\n","pdf-1");pdf["format"]="pdf";pdf["name"]="floor.pdf";input["drawings"]=QJsonArray{pdf};s.setup.setupJson=encoded(input);
        QImage image(100,100,QImage::Format_RGB888);image.fill(Qt::white);QByteArray jpeg;QBuffer buffer(&jpeg);QVERIFY(buffer.open(QIODevice::WriteOnly));QVERIFY(image.save(&buffer,"JPEG"));
        QJsonArray segments;for(const auto &ends:QList<QPair<QJsonArray,QJsonArray>>{{{0,0},{100,0}},{{100,0},{100,80}},{{100,80},{0,80}},{{0,80},{0,0}}})segments.append(QJsonObject{{"a",ends.first},{"b",ends.second},{"layer","pdf:wall"}});
        QJsonObject outline{{"schemaVersion",1},{"units","relative"},{"layers",QJsonArray{QJsonObject{{"name","pdf:wall"},{"count",4}}}},{"segments",segments},{"polygons",QJsonArray{}},{"texts",QJsonArray{}},{"bounds",QJsonArray{0,0,100,80}},{"warnings",QJsonArray{}}};
        QJsonObject page{{"number",1},{"title","Floor"},{"width",100},{"height",100},{"widthPt",100},{"heightPt",100},{"rooms",QJsonArray{}},{"words",QJsonArray{}},{"outlinePlan",outline},{"outlineRooms",QJsonArray{}},{"imageBase64",QString::fromLatin1(jpeg.toBase64())},{"imageSha256",QString::fromLatin1(QCryptographicHash::hash(jpeg,QCryptographicHash::Sha256).toHex())}};
        QJsonObject document{{"fileId","pdf-1"},{"sourceSha256",pdf["sha256"]},{"pageCount",1},{"pages",QJsonArray{page}},{"pageEvidence",QJsonArray{}}};
        const auto first=planAuxiliaryStructure(s,{document});QVERIFY2(first.ready,qPrintable(QString::fromUtf8(encoded(first.report))));QCOMPARE(first.projection.directory.equipment.size(),1);QCOMPARE(first.projection.points.size(),0);
        auto scene=QJsonDocument::fromJson(first.projection.screens[0].sceneJson).object();QVERIFY(scene.contains("cadBackground"));QCOMPARE(scene["cadBackground"].toObject()["plan"],outline);
        auto elements=scene["elements"].toArray();int marker=-1;for(int i=0;i<elements.size();++i)if(elements[i].toObject().contains("equipmentId")){marker=i;break;}QVERIFY(marker>=0);auto moved=elements[marker].toObject();QCOMPARE(moved["placementStatus"].toString(),QString("provisional"));const auto equipmentId=moved["equipmentId"].toString();moved["x"]=500;moved["y"]=300;moved["placementStatus"]="manual";elements[marker]=moved;scene["elements"]=elements;
        s.screens=first.projection.screens;s.screens[0].sceneJson=encoded(scene);s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        const auto again=planAuxiliaryStructure(s,{document},{},true);QVERIFY2(again.ready,qPrintable(QString::fromUtf8(encoded(again.report))));QCOMPARE(again.projection.screens[0].sceneJson,s.screens[0].sceneJson);QCOMPARE(again.projection.directory.equipment[0].equipmentId,equipmentId);QCOMPARE(again.projection.directory.equipment[0].pointSlots.size(),2);QCOMPARE(again.projection.points.size(),0);
        auto changed=document;changed["sourceSha256"]=QString(64,'b');QVERIFY(has(planAuxiliaryStructure(s,{changed},{},true),"PDF_OUTLINE_INVALID"));
        // Upgrade an untouched generated CAD trace into the semantic diagram.
        // Device identities and an operator's relative position must survive.
        auto schematic=outline;schematic["bounds"]=QJsonArray{0,-560,960,0};
        schematic["layers"]=QJsonArray{QJsonObject{{"name","pdf:schematic-v2"},{"count",0}},QJsonObject{{"name","pdf:wall"},{"count",4}}};
        QJsonArray semanticWalls;for(const auto &ends:QList<QPair<QJsonArray,QJsonArray>>{{{70,-488},{890,-488}},{{890,-488},{890,-64}},{{890,-64},{70,-64}},{{70,-64},{70,-488}}})semanticWalls.append(QJsonObject{{"a",ends.first},{"b",ends.second},{"layer","pdf:wall"}});
        schematic["segments"]=semanticWalls;page["outlinePlan"]=schematic;document["pages"]=QJsonArray{page};
        const auto upgraded=planAuxiliaryStructure(s,{document},{},true);QVERIFY2(upgraded.ready,qPrintable(QString::fromUtf8(encoded(upgraded.report))));
        const auto upgradedScene=QJsonDocument::fromJson(upgraded.projection.screens[0].sceneJson).object();
        QCOMPARE(upgradedScene["width"].toInt(),960);QCOMPARE(upgradedScene["height"].toInt(),560);
        QCOMPARE(upgradedScene["cadBackground"].toObject()["plan"],schematic);
        const auto oldTransform=scene["cadBackground"].toObject()["transform"].toObject();
        const double expectedX=70+((500+moved["width"].toDouble()/2-oldTransform["offsetX"].toDouble())/oldTransform["scale"].toDouble())/100*820;
        bool manualFound=false;for(const auto &v:upgradedScene["elements"].toArray()){
            const auto e=v.toObject();QVERIFY(e.contains("equipmentId"));
            if(e["id"]==moved["id"]){manualFound=true;QCOMPARE(e["placementStatus"].toString(),QString("manual"));QVERIFY(qAbs(e["x"].toDouble()+e["width"].toDouble()/2-expectedX)<.00001);}}
        QVERIFY(manualFound);QCOMPARE(upgraded.projection.directory.equipment[0].equipmentId,equipmentId);QCOMPARE(upgraded.projection.directory.equipment[0].pointSlots.size(),2);
        auto edited=s;auto altered=scene;auto alteredBg=altered["cadBackground"].toObject();auto alteredTransform=oldTransform;alteredTransform["offsetX"]=12;alteredBg["transform"]=alteredTransform;altered["cadBackground"]=alteredBg;edited.screens[0].sceneJson=encoded(altered);
        QVERIFY(has(planAuxiliaryStructure(edited,{document},{},true),"PDF_OUTLINE_INVALID"));
        s.screens=upgraded.projection.screens;input["generated"]=upgraded.projection.generated;s.setup.setupJson=encoded(input);
        const auto repeated=planAuxiliaryStructure(s,{document},{},true);QVERIFY(repeated.ready);QCOMPARE(repeated.projection.screens[0].sceneJson,s.screens[0].sceneJson);
        // A compact-wall upgrade leaves every persisted equipment element
        // byte-for-byte equivalent, including manual and provisional XY.
        auto compact=schematic;auto compactLayers=compact["layers"].toArray();compactLayers.append(QJsonObject{{"name","pdf:compact-v1"},{"count",0}});compact["layers"]=compactLayers;
        page["outlinePlan"]=compact;document["pages"]=QJsonArray{page};
        const auto compacted=planAuxiliaryStructure(s,{document},{},true);QVERIFY2(compacted.ready,qPrintable(QString::fromUtf8(encoded(compacted.report))));
        const auto compactScene=QJsonDocument::fromJson(compacted.projection.screens[0].sceneJson).object();
        QCOMPARE(compactScene["cadBackground"].toObject()["plan"],compact);
        QCOMPARE(compactScene["elements"],upgradedScene["elements"]);
        auto manuallyEdited=s;auto changedScene=upgradedScene;auto changedBg=changedScene["cadBackground"].toObject();auto shifted=changedBg["transform"].toObject();shifted["offsetX"]=8;changedBg["transform"]=shifted;changedScene["cadBackground"]=changedBg;manuallyEdited.screens[0].sceneJson=encoded(changedScene);
        QVERIFY(has(planAuxiliaryStructure(manuallyEdited,{document},{},true),"PDF_OUTLINE_INVALID"));
        s.screens=compacted.projection.screens;input["generated"]=compacted.projection.generated;s.setup.setupJson=encoded(input);
        const auto compactRepeated=planAuxiliaryStructure(s,{document},{},true);QVERIFY(compactRepeated.ready);QCOMPARE(compactRepeated.projection.screens[0].sceneJson,s.screens[0].sceneJson);
    }
    void auxiliaryRuntimeSharesDefaultsAndPreservesManualOrClearedStates(){
        auto s=runtimeDraft(QStringLiteral("RTU,名称\n0,消防1#故障\n1,消防1#告警\n").toUtf8(),30);
        auto plan=planAuxiliaryStructure(s,{}, {"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));QCOMPARE(plan.projection.points.size(),2);
        for(const auto &p:plan.projection.points){QVERIFY(p.stateSemantics);QCOMPARE(p.stateSemantics->origin,QString("default"));QVERIFY(p.name.endsWith(p.stateSemantics->trueText));}
        QCOMPARE(plan.report["candidates"].toArray().size(),2);
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);s.channels=plan.projection.channels;s.points=plan.projection.points;s.directory.directoryJson=equipment::encodeEquipmentDirectory(plan.projection.directory);
        s.points[0].stateSemantics=SinglePointStateSemantics{QStringLiteral("人工0"),QStringLiteral("人工1")};s.points[1].stateSemantics.reset();
        plan=planAuxiliaryStructure(s,{}, {"node-1"});QVERIFY(plan.ready);QCOMPARE(plan.projection.points[0].stateSemantics->trueText,QStringLiteral("人工1"));QVERIFY(!plan.projection.points[1].stateSemantics);
        const auto rows=plan.report["candidates"].toArray();QCOMPARE(rows.size(),2);QCOMPARE(rows[1].toObject()["plannedPoint"].toObject()["iec104Inputs"].toArray()[0].toObject()["typeId"],30);
        input["stateDefaults"]=QJsonObject{{"schemaVersion",1},{"rules",QJsonArray{QJsonObject{{"category","fault"},{"enabled",false},{"falseText",QStringLiteral("正常")},{"trueText",QStringLiteral("故障")}}}}};
        QVERIFY(!engineeringStateDefault(QStringLiteral("故障"),LogicalPointType::SinglePoint,input));QVERIFY(!engineeringStateDefault(QStringLiteral("未故障"),LogicalPointType::SinglePoint,input));QVERIFY(!engineeringStateDefault(QStringLiteral("故障"),LogicalPointType::Analog,input));
    }
    void auxiliaryRuntimeBindsExplicitAddressesWithoutChangingStructure(){
        auto s=runtimeDraft();QString error;QVERIFY2(validateEngineeringSetupRecord(s.setup,&error),qPrintable(error));
        equipment::EquipmentDirectory before;QVERIFY(equipment::decodeEquipmentDirectory(s.directory.directoryJson,&before));before.equipment[0].name="Manual equipment";s.directory.directoryJson=equipment::encodeEquipmentDirectory(before);
        const auto plan=planAuxiliaryStructure(s,{}, {"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.channels.size(),1);QCOMPARE(plan.projection.points.size(),2);QCOMPARE(plan.projection.directory.equipment[0].equipmentId,before.equipment[0].equipmentId);QCOMPARE(plan.projection.directory.equipment[0].name,QString("Manual equipment"));
        QCOMPARE(plan.projection.directory.equipment[0].pointSlots.size(),before.equipment[0].pointSlots.size());for(int i=0;i<before.equipment[0].pointSlots.size();++i)QCOMPARE(plan.projection.directory.equipment[0].pointSlots[i].slotId,before.equipment[0].pointSlots[i].slotId);QCOMPARE(plan.projection.directory.equipment[0].pointBindings.size(),2);
        QCOMPARE(plan.projection.points[0].iec104Inputs[0].ioa,quint32(10001));QCOMPARE(plan.report["generationKind"].toString(),QString("auxiliary_runtime"));QVERIFY(s.project.activeRevisionId.isEmpty());
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);s.channels=plan.projection.channels;s.points=plan.projection.points;s.directory.directoryJson=equipment::encodeEquipmentDirectory(plan.projection.directory);
        const auto again=planAuxiliaryStructure(s,{}, {"node-1"});QVERIFY2(again.ready,qPrintable(QString::fromUtf8(encoded(again.report))));QCOMPARE(again.projection.points[0].pointId,plan.projection.points[0].pointId);QCOMPARE(again.projection.directory.equipment[0].pointBindings.size(),2);
    }
    void auxiliaryRuntimePreservesPendingMonitoringAndItsDirectoryAuthority(){
        auto s=runtimeDraft();equipment::EquipmentDirectory d;QVERIFY(equipment::decodeEquipmentDirectory(s.directory.directoryJson,&d));
        equipment::AuxiliaryMonitoring m;m.profileId="fireDevice";m.zoneAreaId="special-zone";m.externalSystemId="fire-system";m.externalObjectId="source-1";
        d.areas.append({"special-zone",d.equipment[0].stationId,"",equipment::AreaType::General,"Fire zone","","",0});
        d.equipment[0].auxiliaryMonitoring=m;d.equipment[0].configurationStatus=equipment::ConfigurationStatus::Pending;
        s.directory.directoryJson=equipment::encodeEquipmentDirectory(d);QVERIFY(!s.directory.directoryJson.isEmpty());
        for(int n=0;n<2;++n){
            const auto plan=planAuxiliaryStructure(s,{}, {"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
            const auto &e=plan.projection.directory.equipment[0];QVERIFY(e.auxiliaryMonitoring.has_value());
            QCOMPARE(e.auxiliaryMonitoring->zoneAreaId,QString("special-zone"));QCOMPARE(e.auxiliaryMonitoring->externalObjectId,QString("source-1"));
            QCOMPARE(e.configurationStatus,equipment::ConfigurationStatus::Pending);
            QVERIFY(!plan.projection.generated["equipment"].toObject()[e.equipmentId].toObject().contains("auxiliaryMonitoring"));
            auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
            s.channels=plan.projection.channels;s.points=plan.projection.points;s.directory.directoryJson=equipment::encodeEquipmentDirectory(plan.projection.directory);
        }
    }
    void auxiliaryRuntimeRejectsIncompleteDuplicateUnregisteredAndChangedSources(){
        const auto base=runtimeDraft();auto mutate=[&](auto edit){auto s=base;auto input=QJsonDocument::fromJson(s.setup.setupJson).object();edit(input);s.setup.setupJson=encoded(input);return planAuxiliaryStructure(s,{}, {"node-1"});};
        QVERIFY(has(planAuxiliaryStructure(base,{},{}),"RUNTIME_CONNECTION_REQUIRED"));
        QVERIFY(has(mutate([](auto &input){auto a=input["auxiliaryDraft"].toObject(),runtime=a["runtime"].toObject();runtime["confirmed"]=false;a["runtime"]=runtime;input["auxiliaryDraft"]=a;}),"RUNTIME_MAPPING_CONFIRMATION_REQUIRED"));
        QVERIFY(has(mutate([](auto &input){auto a=input["auxiliaryDraft"].toObject(),runtime=a["runtime"].toObject();auto mappings=runtime["mappings"].toArray();auto m=mappings[1].toObject();m["ioa"]=10001;mappings[1]=m;runtime["mappings"]=mappings;a["runtime"]=runtime;input["auxiliaryDraft"]=a;}),"RUNTIME_SOURCE_DUPLICATE"));
        QVERIFY(has(mutate([](auto &input){auto a=input["auxiliaryDraft"].toObject(),runtime=a["runtime"].toObject();auto mappings=runtime["mappings"].toArray();mappings.removeLast();runtime["mappings"]=mappings;a["runtime"]=runtime;input["auxiliaryDraft"]=a;}),"RUNTIME_SLOT_UNBOUND"));
        QVERIFY(has(mutate([](auto &input){auto sources=input["sources"].toArray();auto source=sources[0].toObject();source["stationName"]="changed";sources[0]=source;input["sources"]=sources;}),"STRUCTURE_SOURCE_CHANGED"));
        QVERIFY(has(mutate([](auto &input){auto sources=input["sources"].toArray();auto source=sources[0].toObject();source["remoteAddress"]="192.0.2.10";sources[0]=source;input["sources"]=sources;}),"RUNTIME_CONNECTION_REQUIRED"));
    }
    void auxiliaryRuntimeArchiveRewritesMappingsAndResetsConfirmation(){
        auto s=runtimeDraft();const auto plan=planAuxiliaryStructure(s,{}, {"node-1"});QVERIFY(plan.ready);
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=encoded(input);
        const auto payload=EngineeringSetupPackageCodec::encode(s.setup);QVERIFY(!payload.isEmpty());EngineeringSetupRecord restored;QString error;
        QVERIFY(EngineeringSetupPackageCodec::decode(payload,ProjectPackageImportMode::BackupRestore,{},&restored,&error));QCOMPARE(restored.setupJson,s.setup.setupJson);
        ReferenceRewriteMap rewrites;int n=0;auto add=[&](QString type,QString key){QVERIFY(rewrites.add(type,key,QString("new-%1").arg(++n)));};
        add("project",s.project.projectId);add("projectRevision",s.revision.revisionId);add("channel",plan.projection.channels[0].channelId);
        for(const auto &point:plan.projection.points){add("logicalPoint",point.pointId);for(const auto &binding:point.iec104Inputs)add("sourceBinding",binding.bindingId);}
        for(const auto &station:plan.projection.directory.stations)add("station",station.stationId);
        for(const auto &device:plan.projection.directory.equipment){add("equipment",device.equipmentId);for(const auto &slot:device.pointSlots)add("equipmentSlot",EquipmentDirectoryPackageCodec::scopedLocalId(device.equipmentId,slot.slotId));for(const auto &binding:device.pointBindings)add("equipmentBinding",binding.bindingId);}
        QVERIFY2(EngineeringSetupPackageCodec::decode(payload,ProjectPackageImportMode::Clone,rewrites,&restored,&error),qPrintable(error));
        const auto cloned=QJsonDocument::fromJson(restored.setupJson).object(),runtime=cloned["auxiliaryDraft"].toObject()["runtime"].toObject();QVERIFY(!runtime["confirmed"].toBool());
        const auto before=input["auxiliaryDraft"].toObject()["runtime"].toObject()["mappings"].toArray()[0].toObject(),after=runtime["mappings"].toArray()[0].toObject();
        QCOMPARE(after["pointId"].toString(),rewrites.rewrite(u"logicalPoint",before["pointId"].toString()));QCOMPARE(after["slotId"].toString(),rewrites.rewrite(u"equipmentSlot",EquipmentDirectoryPackageCodec::scopedLocalId(before["equipmentId"].toString(),before["slotId"].toString())));
        QCOMPARE(after["sourceKey"],before["sourceKey"]);QCOMPARE(cloned["sources"].toArray()[0].toObject()["files"],input["sources"].toArray()[0].toObject()["files"]);
        QCOMPARE(cloned["generated"].toObject()["structureInputSha256"].toString().toLatin1(),engineeringStructureDigest(cloned));
    }
    void onlyUniquePdfEquipmentLabelsProduceProvisionalCoordinates() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        auto source=input["sources"].toArray()[0].toObject();source["files"]=QJsonArray{upload(QStringLiteral("RTU,名称\n0,温湿度1#温度\n1,温湿度1#湿度\n").toUtf8())};input["sources"]=QJsonArray{source};s.setup.setupJson=encoded(input);
        QImage image(100,100,QImage::Format_RGB888);image.fill(Qt::white);QByteArray jpeg;QBuffer buffer(&jpeg);QVERIFY(buffer.open(QIODevice::WriteOnly));QVERIFY(image.save(&buffer,"JPEG"));
        QJsonObject label{{"text",QStringLiteral("温湿度1")},{"bbox",QJsonArray{10,10,30,20}}};
        QJsonObject page{{"number",1},{"title","Plan"},{"width",100},{"height",100},{"widthPt",100},{"heightPt",100},{"rooms",QJsonArray{}},{"words",QJsonArray{label}},{"imageBase64",QString::fromLatin1(jpeg.toBase64())},{"imageSha256",QString::fromLatin1(QCryptographicHash::hash(jpeg,QCryptographicHash::Sha256).toHex())}};
        QJsonObject document{{"fileId","pdf-1"},{"pageCount",1},{"pages",QJsonArray{page}},{"pageEvidence",QJsonArray{}}};
        const auto plan=planAuxiliaryStructure(s,{document});QVERIFY(plan.ready);QCOMPARE(plan.report["auxiliaryAnalysis"].toObject()["placedEquipment"].toInt(),1);QCOMPARE(plan.projection.points.size(),0);QVERIFY(!plan.projection.directory.equipment[0].areaId.isEmpty());
        QString error;QVERIFY2(screens::validateScreenSceneRecord(plan.projection.screens[0],&error),qPrintable(error));
        int provisional=0;for(const auto &value:QJsonDocument::fromJson(plan.projection.screens[0].sceneJson).object()["elements"].toArray()){const auto element=value.toObject();if(!element["equipmentId"].toString().isEmpty()){QCOMPARE(element["placementStatus"].toString(),QString("provisional"));++provisional;}}QCOMPARE(provisional,2);
        auto tableLabel=label;tableLabel["anchorEligible"]=false;page["words"]=QJsonArray{tableLabel};document["pages"]=QJsonArray{page};
        QCOMPARE(planAuxiliaryStructure(s,{document}).report["auxiliaryAnalysis"].toObject()["placedEquipment"].toInt(),0);
        page["words"]=QJsonArray{label,label};document["pages"]=QJsonArray{page};const auto ambiguous=planAuxiliaryStructure(s,{document});QVERIFY(ambiguous.ready);QCOMPARE(ambiguous.report["auxiliaryAnalysis"].toObject()["placedEquipment"].toInt(),0);QVERIFY(ambiguous.projection.directory.equipment[0].areaId.isEmpty());
        replaceFiles(s,{upload(QStringLiteral("RTU,名称\n0,紧急报警按钮\n").toUtf8())});
        label["text"]=QStringLiteral("紧急报警按钮");page["words"]=QJsonArray{label};document["pages"]=QJsonArray{page};
        QCOMPARE(planAuxiliaryStructure(s,{document}).report["auxiliaryAnalysis"].toObject()["placedEquipment"].toInt(),0);
    }
    void auxiliaryStructurePreservesRowsWithoutInventingRuntimeBindings() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        auto source=input["sources"].toArray()[0].toObject();source["remoteAddress"]="";source["nodeId"]="";source["commonAddress"]=0;
        source["files"]=QJsonArray{upload(QStringLiteral("RTU,名称\n0,温湿度1#温度\n1,温湿度1#湿度\n2,备用\n").toUtf8())};input["sources"]=QJsonArray{source};s.setup.setupJson=encoded(input);
        const auto plan=planAuxiliaryStructure(s,{});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.channels.size(),0);QCOMPARE(plan.projection.points.size(),0);QCOMPARE(plan.projection.directory.equipment.size(),1);
        QCOMPARE(plan.projection.directory.equipment[0].pointSlots.size(),2);QVERIFY(plan.projection.directory.equipment[0].pointBindings.isEmpty());
        QCOMPARE(plan.report["auxiliaryAnalysis"].toObject()["sourceRows"].toInt(),3);QCOMPARE(plan.report["auxiliaryAnalysis"].toObject()["reservedRows"].toInt(),1);
        QVERIFY(!plan.report["publicationIssues"].toArray().isEmpty());QVERIFY(s.project.activeRevisionId.isEmpty());
        input["generated"]=plan.projection.generated;QJsonObject checked;QString error;QVERIFY2(decodeEngineeringSetup(encoded(input),&checked,&error),qPrintable(error));
        s.setup.setupJson=encoded(input);s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
        auto changed=plan.projection.directory;changed.equipment[0].name="Manual name";s.directory.directoryJson=equipment::encodeEquipmentDirectory(changed);
        const auto repeat=planAuxiliaryStructure(s,{});QVERIFY(repeat.ready);QCOMPARE(repeat.projection.directory.equipment[0].equipmentId,changed.equipment[0].equipmentId);QCOMPARE(repeat.projection.directory.equipment[0].name,QString("Manual name"));
        source["files"]=QJsonArray{upload(QStringLiteral("RTU,名称\n0,Changed\n").toUtf8())};input["sources"]=QJsonArray{source};s.setup.setupJson=encoded(input);
        QVERIFY(has(planAuxiliaryStructure(s,{}),"STRUCTURE_REIMPORT_REVIEW_REQUIRED"));
    }
    void pdfOriginalAndAuxiliaryOptionsSurviveBackupRoundTrip() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed-1"},{"stationName","Test site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        auto f=upload("%PDF-1.7\n untrusted original\n%%EOF\n","pdf-1");f["name"]="plan.pdf";f["format"]="pdf";input["drawings"]=QJsonArray{f};s.setup.setupJson=encoded(input);
        QString error;QVERIFY2(validateEngineeringSetupRecord(s.setup,&error),qPrintable(error));
        const auto bytes=EngineeringSetupPackageCodec::encode(s.setup);EngineeringSetupRecord restored;
        QVERIFY2(EngineeringSetupPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
        QCOMPARE(restored.setupJson,s.setup.setupJson);
        f["contentBase64"]=QString::fromLatin1(QByteArray("not pdf").toBase64());f["sha256"]=QString::fromLatin1(QCryptographicHash::hash("not pdf",QCryptographicHash::Sha256).toHex());input["drawings"]=QJsonArray{f};s.setup.setupJson=encoded(input);QVERIFY(!validateEngineeringSetupRecord(s.setup));
    }
    void onlineMonitoringIsAnExplicitImportCategory() {
        auto source=snapshot();auto csv=goodCsv;csv.replace(",fire\n",",monitoring\n");replaceFiles(source,{upload(csv)});
        const auto plan=planEngineeringSetup(source,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        bool found=false;for(const auto &device:plan.projection.directory.equipment)found|=device.category=="monitoring";QVERIFY(found);
        auto input=QJsonDocument::fromJson(source.setup.setupJson).object();input.insert("generated",plan.projection.generated);
        QString error;QJsonObject restored;QVERIFY2(decodeEngineeringSetup(encoded(input),&restored,&error),qPrintable(error));
    }
    void dwgOriginalBytesSurviveArchiveWithoutActivation() {
        auto s=snapshot();QByteArray bytes("AC1032");bytes.append(QByteArray(128,'\0'));
        auto f=upload(bytes,"drawing-1");f["format"]="dwg";f["name"]="floor.dwg";
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["drawings"]=QJsonArray{f};s.setup.setupJson=encoded(input);
        QString error;QVERIFY2(validateEngineeringSetupRecord(s.setup,&error),qPrintable(error));
        const auto archive=EngineeringSetupPackageCodec::encode(s.setup);QVERIFY(validateProductionPackagePayload(u"project.engineeringSetups",archive));
        EngineeringSetupRecord restored;QVERIFY(EngineeringSetupPackageCodec::decode(archive,ProjectPackageImportMode::BackupRestore,{},&restored,&error));
        QCOMPARE(QJsonDocument::fromJson(restored.setupJson).object()["drawings"],input["drawings"]);
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(plan.ready);QVERIFY(s.project.activeRevisionId.isEmpty());
        f["format"]="dxf";input["drawings"]=QJsonArray{f};s.setup.setupJson=encoded(input);QVERIFY(!validateEngineeringSetupRecord(s.setup));
    }
    void realFilesProduceBoundTypedModelsWithoutCad() {
        const auto s=snapshot();QString error;QVERIFY2(validateEngineeringSetupRecord(s.setup,&error),qPrintable(error));
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.channels.size(),1);QCOMPARE(plan.projection.points.size(),2);
        QCOMPARE(plan.projection.directory.equipment.size(),2);QVERIFY(plan.projection.screens.isEmpty());
        QVERIFY(plan.report.value("siteConnected")==false);QCOMPARE(s.project.activeRevisionId,QString{});

    }
    void filesFromSameAndDifferentManufacturersReserveUniqueSources() {
        auto s=snapshot();replaceFiles(s,{upload(goodCsv),upload(goodCsv,"file-2")});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(!plan.ready);QVERIFY(has(plan,"SOURCE_DUPLICATE"));
        s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();auto sources=input.value("sources").toArray();auto next=sources[0].toObject();
        next["channelId"]="channel-2";next["vendor"]="Other";auto f=upload(goodCsv,"file-2");next["files"]=QJsonArray{f};sources.append(next);input["sources"]=sources;s.setup.setupJson=encoded(input);
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"ADDRESS_DUPLICATE"));
        auto disjoint=goodCsv;disjoint.replace(",100,",",200,");disjoint.replace(",101,",",201,");next["files"]=QJsonArray{upload(disjoint,"file-2")};sources[1]=next;input["sources"]=sources;s.setup.setupJson=encoded(input);
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"CONNECTION_DUPLICATE"));
        next["remoteAddress"]="192.0.2.20";sources[1]=next;input["sources"]=sources;s.setup.setupJson=encoded(input);
        const auto valid=planEngineeringSetup(s,{"node-1"});QVERIFY2(valid.ready,qPrintable(QString::fromUtf8(encoded(valid.report))));QCOMPARE(valid.projection.points.size(),4);
    }
    void reimportRetainsPointAndBindingIdentityAcrossNameAndAddressChanges() {
        auto s=generated();const auto old=s.points;auto updated=goodCsv;updated.replace("Temperature,analog,100","Renamed,analog,200");replaceFiles(s,{upload(updated)});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QCOMPARE(plan.projection.points.size(),old.size());for(int i=0;i<old.size();++i){QCOMPARE(plan.projection.points[i].pointId,old[i].pointId);QCOMPARE(plan.projection.points[i].iec104Inputs[0].bindingId,old[i].iec104Inputs[0].bindingId);}
        QVERIFY(plan.sha256!=planEngineeringSetup(generated(),{"node-1"}).sha256);
    }
    void existingManualObjectsRequireAndHonorAnExplicitChoice_data() {
        QTest::addColumn<QString>("kind");QTest::addColumn<QString>("choice");
        for(const auto &kind:QStringList{"channel","point","equipment"})
            for(const auto &choice:QStringList{"keep_manual","use_source"})
                QTest::newRow(qPrintable(kind+"-"+choice))<<kind<<choice;
    }
    void existingManualObjectsRequireAndHonorAnExplicitChoice() {
        QFETCH(QString,kind);QFETCH(QString,choice);
        auto s=snapshot();const auto initial=planEngineeringSetup(s,{"node-1"});QVERIFY(initial.ready);
        QString id,field;QJsonValue manualValue,sourceValue;
        if(kind=="channel") {
            auto channel=initial.projection.channels.first();id=channel.channelId;field="iec104Client";
            sourceValue=initial.projection.generated["channels"].toObject()[id].toObject()[field];
            channel.iec104Client->port=2504;s.channels.append(channel);
            auto settings=sourceValue.toObject();settings["port"]=2504;manualValue=settings;
        } else if(kind=="point") {
            auto point=initial.projection.points.first();id=point.pointId;field="name";sourceValue=point.name;
            point.name="Manual point label";manualValue=point.name;s.points.append(point);
        } else if(kind=="equipment") {
            auto directory=initial.projection.directory;auto device=directory.equipment.first();id=device.equipmentId;field="name";sourceValue=device.name;
            device.name="Manual equipment label";manualValue=device.name;directory.equipment={device};
            s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(directory)};
        }
        const auto key=kind+"."+id;
        const auto blocked=planEngineeringSetup(s,{"node-1"});QVERIFY(!blocked.ready);QVERIFY(has(blocked,"UNOWNED_COLLISION"));
        bool located=false;for(const auto &v:blocked.report["issues"].toArray())
            located|=v.toObject()["code"]=="UNOWNED_COLLISION"&&v.toObject()["resolutionKey"]==key;
        QVERIFY(located);
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["resolutions"]=QJsonObject{{key,"retain"}};s.setup.setupJson=encoded(input);
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"UNOWNED_COLLISION"));
        input["resolutions"]=QJsonObject{{key,choice}};s.setup.setupJson=encoded(input);
        const auto resolved=planEngineeringSetup(s,{"node-1"});QVERIFY2(resolved.ready,qPrintable(QString::fromUtf8(encoded(resolved.report))));
        const auto expected=choice=="keep_manual"?manualValue:sourceValue;
        auto selected=[&](const EngineeringPlan &plan)->QJsonValue {
            if(kind=="channel")return QJsonDocument::fromJson(encodeIec104ClientSettings(*plan.projection.channels.first().iec104Client)).object();
            if(kind=="point"){for(const auto &point:plan.projection.points)if(point.pointId==id)return point.name;}
            if(kind=="equipment"){for(const auto &device:plan.projection.directory.equipment)if(device.equipmentId==id)return device.name;}
            return {};
        };
        QCOMPARE(selected(resolved),expected);
        const auto collection=kind=="equipment"?QString("equipment"):kind+"s";
        QCOMPARE(resolved.projection.generated[collection].toObject()[id],initial.projection.generated[collection].toObject()[id]);
        s.channels=resolved.projection.channels;s.points=resolved.projection.points;s.screens=resolved.projection.screens;
        s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(resolved.projection.directory)};
        input["generated"]=resolved.projection.generated;input["resolutions"]=QJsonObject{};s.setup.setupJson=encoded(input);++s.revision.rowVersion;
        const auto reimported=planEngineeringSetup(s,{"node-1"});QVERIFY2(reimported.ready,qPrintable(QString::fromUtf8(encoded(reimported.report))));
        QCOMPARE(selected(reimported),expected);QVERIFY(!has(reimported,"UNOWNED_COLLISION"));QVERIFY(s.project.activeRevisionId.isEmpty());
    }
    void keepingManualChannelDoesNotBypassInputValidation() {
        auto s=snapshot();auto channel=planEngineeringSetup(s,{"node-1"}).projection.channels.first();
        channel.enabled=false;s.channels.append(channel);
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["resolutions"]=QJsonObject{{"channel."+channel.channelId,"keep_manual"}};
        s.setup.setupJson=encoded(input);const auto plan=planEngineeringSetup(s,{"node-1"});
        QVERIFY(!plan.ready);QVERIFY(!has(plan,"UNOWNED_COLLISION"));QVERIFY(has(plan,"CHANNEL_DISABLED"));
    }
    void manualOverridesAreKeptAndConcurrentSourceEditsNeedResolution() {
        auto s=generated();auto point=std::find_if(s.points.begin(),s.points.end(),[](const auto&p){return p.name=="Temperature";});QVERIFY(point!=s.points.end());point->name="Operator label";
        auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
        QVERIFY(std::any_of(plan.projection.points.begin(),plan.projection.points.end(),[](const auto&p){return p.name=="Operator label";}));
        auto csv=goodCsv;csv.replace("Temperature","New source label");replaceFiles(s,{upload(csv)});plan=planEngineeringSetup(s,{"node-1"});QVERIFY(!plan.ready);QVERIFY(has(plan,"MANUAL_CONFLICT"));
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();QJsonObject resolutions;
        for(const auto&v:plan.report.value("issues").toArray()){const auto issue=v.toObject();if(issue["code"]=="MANUAL_CONFLICT")resolutions[issue["resolutionKey"].toString()]="keep_manual";}
        input["resolutions"]=resolutions;s.setup.setupJson=encoded(input);plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));
    }
    void removedSourceCannotSilentlyDeleteExistingObjects() {
        auto s=generated();auto csv=goodCsv;csv.replace("s01,Smoke,single_point,101,1,,fire01,Fire,fire\n","");replaceFiles(s,{upload(csv)});
        auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(!plan.ready);QVERIFY(has(plan,"SOURCE_REMOVED"));QCOMPARE(plan.projection.points.size(),2);
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();QJsonObject resolutions;
        for(const auto&v:plan.report["issues"].toArray()){const auto issue=v.toObject();if(issue["code"]=="SOURCE_REMOVED")resolutions[issue["resolutionKey"].toString()]="retain";}
        input["resolutions"]=resolutions;s.setup.setupJson=encoded(input);QVERIFY(planEngineeringSetup(s,{"node-1"}).ready);
    }
    void incompleteSourceDoesNotClaimOldPointsWereRemoved() {
        auto s=generated();
        auto broken=upload("not a workbook");broken["name"]="broken.xlsx";broken["format"]="xlsx";
        const QList<QJsonArray> cases{
            QJsonArray{broken},
            QJsonArray{upload("sourcePointId,name,type,ioa,typeId\n,Point,analog,100,13\n")},
            QJsonArray{upload("sourcePointId,name,type,ioa,typeId\nt01,Point,analog,100,13,extra\n")},
            QJsonArray{upload("sourcePointId,name,type,ioa,typeId\nt01,A,analog,100,13\nt01,B,analog,101,13\n")},
            QJsonArray{}};
        for(const auto &files:cases){replaceFiles(s,files);const auto plan=planEngineeringSetup(s,{"node-1"});
            QVERIFY(!plan.ready);QVERIFY(!has(plan,"SOURCE_REMOVED"));QCOMPARE(plan.projection.points.size(),2);}
        auto empty=upload("sourcePointId,name,type,ioa,typeId\n");replaceFiles(s,{empty});
        const auto complete=planEngineeringSetup(s,{"node-1"});QVERIFY(!complete.ready);QVERIFY(has(complete,"SOURCE_REMOVED"));QCOMPARE(complete.projection.points.size(),2);
    }
    void unknownFormatsUnsupportedSemanticsAndCorruptBytesFailClosed() {
        auto s=snapshot();auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["approved"]=true;QJsonObject decoded;QVERIFY(!decodeEngineeringSetup(encoded(input),&decoded));
        auto f=upload(goodCsv);f["sha256"]=QString(64,'0');replaceFiles(s,{f});QVERIFY(!validateEngineeringSetupRecord(s.setup));
        s=snapshot();auto csv=goodCsv;csv.replace("analog,100,13","enumeration,100,13");replaceFiles(s,{upload(csv)});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(!plan.ready);QVERIFY(has(plan,"POINT_TYPE_UNSUPPORTED"));
        s=snapshot();input=QJsonDocument::fromJson(s.setup.setupJson).object();auto sources=input["sources"].toArray();auto source=sources[0].toObject();source["remoteAddress"]="";sources[0]=source;input["sources"]=sources;s.setup.setupJson=encoded(input);
        QVERIFY(!planEngineeringSetup(s,{"node-1"}).ready);
    }
    void packageRoundTripRewritesCanonicalIdentitiesAndRequiresConnectionReview() {
        auto original=generated();auto withDrawing=QJsonDocument::fromJson(original.setup.setupJson).object();QByteArray dwg("AC1032");dwg.append(QByteArray(128,'\0'));auto drawing=upload(dwg,"cad-1");drawing["format"]="dwg";drawing["name"]="floor.dwg";withDrawing["drawings"]=QJsonArray{drawing};original.setup.setupJson=encoded(withDrawing);auto payload=EngineeringSetupPackageCodec::encode(original.setup);QVERIFY(!payload.isEmpty());
        EngineeringSetupRecord restored;QString error;ReferenceRewriteMap rewrites;
        QVERIFY(EngineeringSetupPackageCodec::decode(payload,ProjectPackageImportMode::BackupRestore,rewrites,&restored,&error));QCOMPARE(restored.setupJson,original.setup.setupJson);
        QVERIFY(validateProductionPackagePayload(u"project.engineeringSetups",payload));
        auto input=QJsonDocument::fromJson(original.setup.setupJson).object();const auto g=input["generated"].toObject();
        auto add=[&](QString type,QString from){const auto to=QString::fromLatin1(engineeringDigest({{"type",type},{"id",from}}).left(40));if(!rewrites.contains(type,from))QVERIFY(rewrites.add(type,from,to));};
        add("project",original.project.projectId);add("projectRevision",original.revision.revisionId);
        for(const auto &c:original.channels)add("channel",c.channelId);
        for(const auto &p:original.points){add("logicalPoint",p.pointId);for(const auto &b:p.iec104Inputs)add("sourceBinding",b.bindingId);}
        equipment::EquipmentDirectory directory;QVERIFY(equipment::decodeEquipmentDirectory(original.directory.directoryJson,&directory));
        for(const auto &station:directory.stations)add("station",station.stationId);
        for(const auto &device:directory.equipment){add("equipment",device.equipmentId);for(const auto &slot:device.pointSlots)add("equipmentSlot",EquipmentDirectoryPackageCodec::scopedLocalId(device.equipmentId,slot.slotId));for(const auto &binding:device.pointBindings)add("equipmentBinding",binding.bindingId);}
        for(const auto &scene:original.screens)add("screen",scene.screenId);
        QVERIFY2(EngineeringSetupPackageCodec::decode(payload,ProjectPackageImportMode::Clone,rewrites,&restored,&error),qPrintable(error));
        const auto cloned=QJsonDocument::fromJson(restored.setupJson).object();QCOMPARE(cloned["sources"].toArray()[0].toObject()["files"],input["sources"].toArray()[0].toObject()["files"]);
        QCOMPARE(cloned["drawings"],input["drawings"]);QCOMPARE(restored.projectId,rewrites.rewrite(u"project",original.project.projectId));QCOMPARE(restored.rowVersion,quint64(1));
        auto fresh=original;fresh.project.projectId=restored.projectId;fresh.revision.projectId=restored.projectId;fresh.revision.revisionId=restored.revisionId;fresh.setup=restored;fresh.channels.clear();fresh.points.clear();fresh.directory={};fresh.screens.clear();
        QVERIFY(has(planEngineeringSetup(fresh,{"node-1"}),"IMPORT_SOURCE_REVIEW"));
        auto edited=cloned;auto sources=edited["sources"].toArray();auto source=sources[0].toObject();source["nodeId"]="node-1";source["remoteAddress"]="192.0.2.10";source["port"]=2404;source["commonAddress"]=1;sources[0]=source;edited["sources"]=sources;edited["resolutions"]=QJsonObject{{QStringLiteral("channel.%1.imported").arg(source["channelId"].toString()),"use_source"}};
        fresh.setup.setupJson=encoded(edited);
        // A clone's live entities must accompany its provenance. Recreate them
        // from rewritten baselines to check the planner preserves rewritten IDs.
        for(auto c:original.channels){c.createdAtUtc=c.updatedAtUtc=QDateTime::currentDateTimeUtc();Channel target;QVERIFY(ChannelPackageCodec::decode(ChannelPackageCodec::encode(c),ProjectPackageImportMode::Clone,rewrites,&target));fresh.channels.append(target);}
        for(auto p:original.points){p.createdAtUtc=p.updatedAtUtc=QDateTime::currentDateTimeUtc();LogicalPoint target;QVERIFY(LogicalPointPackageCodec::decode(LogicalPointPackageCodec::encode(p),ProjectPackageImportMode::Clone,rewrites,&target));fresh.points.append(target);}
        original.directory.sha256=QCryptographicHash::hash(original.directory.directoryJson,QCryptographicHash::Sha256);
        QVERIFY(EquipmentDirectoryPackageCodec::decode(EquipmentDirectoryPackageCodec::encode(original.directory),ProjectPackageImportMode::Clone,rewrites,&fresh.directory));
        for(const auto &s:original.screens){screens::ScreenSceneRecord target;QVERIFY(ScreenScenePackageCodec::decode(ScreenScenePackageCodec::encode(s),ProjectPackageImportMode::Clone,rewrites,&target));fresh.screens.append(target);}
        const auto proposal=planEngineeringSetup(fresh,{"node-1"});QVERIFY2(proposal.ready,qPrintable(QString::fromUtf8(encoded(proposal.report))));QCOMPARE(proposal.projection.points.size(),2);
        const auto oldOrigins=cloned["generated"].toObject()["origins"].toObject();
        for(const auto &point:proposal.projection.points)QVERIFY(oldOrigins.contains(point.pointId));
        auto corrupt=QJsonDocument::fromJson(payload).object();corrupt["contentSha256"]=QString(64,'0');QVERIFY(!EngineeringSetupPackageCodec::decode(encoded(corrupt),ProjectPackageImportMode::BackupRestore,rewrites,&restored));
        QVERIFY(EngineeringSetupPackageCodec::encode(original.setup,PackageCoverage::SanitizedTemplate).isEmpty());
        EngineeringOperationRecord op{"project-1","draft-1","op-1","actor-1","generate",QByteArray(64,'a'),2,3,QDateTime::currentDateTimeUtc()};
        std::optional<EngineeringOperationRecord> archived;const auto opBytes=EngineeringOperationPackageCodec::encode(op);QVERIFY(validateProductionPackagePayload(u"project.engineeringOperations",opBytes));
        QVERIFY(EngineeringOperationPackageCodec::decode(opBytes,ProjectPackageImportMode::BackupRestore,&archived));QVERIFY(archived);QCOMPARE(archived->requestSha256,op.requestSha256);
        QVERIFY(EngineeringOperationPackageCodec::decode(opBytes,ProjectPackageImportMode::Clone,&archived));QVERIFY(!archived);
        op.action = QStringLiteral("historySelect");
        const auto historyReceipt = EngineeringOperationPackageCodec::encode(op);
        QVERIFY(validateProductionPackagePayload(u"project.engineeringOperations",historyReceipt));
        QVERIFY(EngineeringOperationPackageCodec::decode(historyReceipt,ProjectPackageImportMode::BackupRestore,&archived));
        QVERIFY(archived); QCOMPARE(archived->action, QStringLiteral("historySelect"));
    }
    void explicitIgnoredColumnAllowsConfirmedDefaultsWithoutChangingRawBytes() {
        auto s=snapshot();auto csv=goodCsv;csv.replace("environment\n","vendor-private-category\n");auto f=upload(csv);f["mapping"]=QJsonObject{{"category",-1}};f["defaults"]=QJsonObject{{"category","fire"}};replaceFiles(s,{f});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));QVERIFY(plan.projection.screens.isEmpty());
        auto input=QJsonDocument::fromJson(s.setup.setupJson).object();QCOMPARE(input["sources"].toArray()[0].toObject()["files"].toArray()[0].toObject()["contentBase64"],f["contentBase64"]);
    }
    void explicitChannelCorrectionsOverrideFileConnectionColumns() {
        auto s=snapshot();auto csv=goodCsv;csv.replace("category\n","category,remoteAddress,port,commonAddress,nodeId\n");csv.replace("environment\n","environment,invalid-ip,invalid-port,invalid-common,wrong-node\n");csv.replace("fire\n","fire,invalid-ip,invalid-port,invalid-common,wrong-node\n");replaceFiles(s,{upload(csv)});
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(encoded(plan.report))));QCOMPARE(plan.projection.channels[0].nodeId,QString("node-1"));QCOMPARE(plan.projection.channels[0].iec104Client->remoteAddress,QString("192.0.2.10"));QCOMPARE(plan.projection.channels[0].iec104Client->port,quint16(2404));
    }
    void addressAloneCannotBecomeStableBusinessIdentity() {
        auto s=snapshot();auto csv=goodCsv;csv.replace("sourcePointId,","");csv.replace("t01,","");csv.replace("s01,","");replaceFiles(s,{upload(csv)});
        QVERIFY(has(planEngineeringSetup(s,{"node-1"}),"SOURCE_KEY_REQUIRED"));
    }
    void planBindsCurrentVersionsAndSummaryDoesNotExposeBytes() {
        auto s=snapshot();const auto before=planEngineeringSetup(s,{"node-1"});++s.revision.rowVersion;const auto after=planEngineeringSetup(s,{"node-1"});QVERIFY(before.sha256!=after.sha256);
        const auto summary=engineeringSetupSummary(s.setup);QVERIFY(!encoded(summary).contains("contentBase64"));QVERIFY(encoded(summary).contains("sha256"));
    }
};
QTEST_GUILESS_MAIN(EngineeringSetupTest)
#include "test_engineering_setup.moc"
