#include "powercommscada/project/PointFilePreview.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QTest>
#include "powercommscada/project/PointNameRecognition.h"
#include "powercommscada/project/EngineeringInspection.h"
#include "powercommscada/project/EngineeringStaging.h"
using namespace powercommscada;
using namespace powercommscada::project;
namespace {
QJsonObject upload(const QByteArray &raw,const QString &format="xlsx") {
    return {{"fileId","file-1"},{"name","test."+format},{"format",format},{"contentBase64",QString::fromLatin1(raw.toBase64())},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())},
        {"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}},{"autoRecognize",true},{"ioaStart",1}};
}
EngineeringSnapshot snapshot(const QJsonObject &file,const QString &scheme="auxiliary") {
    EngineeringSnapshot s;s.project.projectId="header-test";s.project.name="Header test";
    s.revision.projectId=s.project.projectId;s.revision.revisionId="draft-1";s.revision.revisionNumber=1;
    auto input=emptyEngineeringSetup(s.project.projectId,scheme);
    input["sources"]=QJsonArray{QJsonObject{{"channelId","channel-1"},{"name","Input"},{"vendor",""},{"protocolId","iec104"},
        {"nodeId","node-1"},{"remoteAddress","192.0.2.10"},{"port",2404},{"commonAddress",1},{"stationTimeZone","Asia/Shanghai"},
        {"stationCode","site"},{"stationName","Station"},{"equipmentCode",""},{"equipmentName",""},{"category","general"},{"files",QJsonArray{file}}}};
    s.setup={s.project.projectId,s.revision.revisionId,1,QJsonDocument(input).toJson(QJsonDocument::Compact)};return s;
}
bool has(const QJsonObject &report,const QString &code,const QString &key="issues") {
    for(const auto &v:report[key].toArray())if(v.toObject()["code"]==code)return true;return false;
}
QByteArray read(const QString &path){QFile f(path);if(!f.open(QIODevice::ReadOnly))return {};return f.readAll();}
QJsonObject pointMap(const EngineeringPlan &plan) {
    QJsonObject result;for(const auto &p:plan.projection.points)result[p.pointId]=QJsonObject{{"name",p.name},{"type",logicalPointTypeName(p.type)},{"unit",p.unit},{"inputs",QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array()}};return result;
}
}
class PointTableHeaderTest:public QObject {
    Q_OBJECT
private slots:
    void previewIncludesAllSheetsAndRows() {
        const auto book=upload(read(QFINDTESTDATA("../fixtures/pointtables/basic-point-number-continuous.xlsx")));
        QJsonObject query{{"sheetName",""},{"offset",0},{"search",""}};
        QString error;
        auto page=engineeringPointFilePreview(book,"channel-1",query,&error);
        QVERIFY2(!page.isEmpty(),qPrintable(error));
        QVERIFY(page["sheets"].toArray().contains(QStringLiteral("遥调（备）")));
        query["sheetName"]=QStringLiteral("遥信");
        page=engineeringPointFilePreview(book,"channel-1",query,&error);
        QCOMPARE(page["headerRow"].toInt(),2);
        QCOMPARE(page["rows"].toArray().first().toObject()["row"].toInt(),3);
        query["sheetName"]=QStringLiteral("遥调（备）");
        page=engineeringPointFilePreview(book,"channel-1",query,&error);
        QCOMPARE(page["sheetName"],query["sheetName"]);
        QByteArray csv("no,name,comment\n");
        for(int i=1;i<=115;++i)csv+=QByteArray::number(i)+",name,Note-"+QByteArray::number(i)+"\n";
        auto file=upload(csv,"csv");
        file["dataEndRow"]=10;
        query["sheetName"]="";
        page=engineeringPointFilePreview(file,"channel-1",query,&error);
        QCOMPARE(page["total"].toInt(),115);
        QCOMPARE(page["rows"].toArray().size(),50);
        QCOMPARE(page["nextOffset"].toInt(),50);
        query["offset"]=100;
        page=engineeringPointFilePreview(file,"channel-1",query,&error);
        QCOMPARE(page["rows"].toArray().size(),15);
        QVERIFY(page["nextOffset"].isNull());
        query["offset"]=0;
        query["search"]="nOTE-115";
        page=engineeringPointFilePreview(file,"channel-1",query,&error);
        QCOMPARE(page["matched"].toInt(),1);
        QCOMPARE(page["rows"].toArray().first().toObject()["row"].toInt(),116);
        query["offset"]=-1;
        QVERIFY(engineeringPointFilePreview(file,"channel-1",query,&error).isEmpty());
        query["offset"]=0;
        file["sha256"]="wrong";
        QVERIFY(engineeringPointFilePreview(file,"channel-1",query,&error).isEmpty());
    }
    void basicWorkbookAcrossThreeSchemes() {
        const auto raw=read(QFINDTESTDATA("../fixtures/pointtables/basic-point-number-continuous.xlsx"));QVERIFY(!raw.isEmpty());const auto file=upload(raw);QJsonObject first;
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
            auto s=snapshot(file,scheme);auto plan=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);
            QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));QCOMPARE(plan.projection.points.size(),6);
            int single=0,analog=0;for(const auto &p:plan.projection.points){single+=p.type==LogicalPointType::SinglePoint;analog+=p.type==LogicalPointType::Analog;QCOMPARE(p.iec104Inputs.size(),1);}
            QCOMPARE(single,3);QCOMPARE(analog,3);QVERIFY(has(plan.report,"SHEET_SKIPPED","warnings"));
            QCOMPARE(has(plan.report,"CONTROL_SHEET_SKIPPED","warnings"),scheme!="auxiliary");
            if(scheme=="auxiliary") {
                QCOMPARE(plan.projection.importedControls.size(),1);
                const auto &t=plan.projection.importedControls.first();
                QVERIFY(!t.enabled && t.approvalRequired && !t.protocolControl && !t.feedback && t.sourceGeneration.isEmpty());
                QCOMPARE(t.action,control::ControlAction::Start);
                QVERIFY(control::validateControlTarget(t));
                int sensors=0,level=0;
                for(const auto &d:plan.projection.directory.equipment){
                    if(d.category=="aux.sensor.v2") ++sensors;
                    if(d.category=="aux.levelMm.v2") ++level;
                    if(d.equipmentId==t.equipmentId) QCOMPARE(d.pointBindings.first().pointId,t.pointId);
                }
                QCOMPARE(sensors,1);QCOMPARE(level,1);
            } else QVERIFY(plan.projection.importedControls.isEmpty());
            QVERIFY(!has(plan.report,"POINT_NUMBER_SEQUENCE_DIFFERENCE","warnings"));
            const auto files=plan.report["files"].toArray();QCOMPARE(files.size(),2);QCOMPARE(files[0].toObject()["mapping"].toObject()["name"].toInt(),1);
            QCOMPARE(files[1].toObject()["mapping"].toObject()["unit"].toInt(),2);QVERIFY(!files[0].toObject()["mapping"].toObject().contains("ioa"));
            for(const auto &p:plan.projection.points){if(p.name.endsWith(QStringLiteral("_温度")))QCOMPARE(p.unit,QStringLiteral("℃"));if(p.name.endsWith(QStringLiteral("_水位值")))QCOMPARE(p.unit,QStringLiteral("mm"));if(p.name.startsWith(QStringLiteral("风机")))QCOMPARE(p.iec104Inputs[0].ioa,quint32(2));}
            if(first.isEmpty())first=pointMap(plan);else QCOMPARE(pointMap(plan),first);
            s.points=plan.projection.points;s.channels=plan.projection.channels;s.screens=plan.projection.screens;
            s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
            auto input=QJsonDocument::fromJson(s.setup.setupJson).object();input["generated"]=plan.projection.generated;s.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
            auto repeated=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);QVERIFY(repeated.ready);QCOMPARE(pointMap(repeated),first);
            QVERIFY(repeated.projection.importedControls.isEmpty());
            QCOMPARE(equipment::encodeEquipmentDirectory(repeated.projection.directory),s.directory.directoryJson);
        }
        auto checked=planEngineeringSetup(snapshot(file,"forward"),{"node-1"},EngineeringPlanDetail::PointFileCheck);
        const auto report=engineeringPointFileCheck(checked,file,u"channel-1");QVERIFY2(report["valid"].toBool(),qPrintable(QString::fromUtf8(QJsonDocument(report).toJson())));
        QVERIFY(!has(report,"POINT_NUMBER_SEQUENCE_DIFFERENCE","warnings"));
    }
    void workbookGapsBlockCheckingAndGenerationAcrossBusinesses() {
        const auto file=upload(read(QFINDTESTDATA("../fixtures/pointtables/basic-point-number-headers.xlsx")));
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
            for(const auto detail:{EngineeringPlanDetail::Full,EngineeringPlanDetail::Automatic,EngineeringPlanDetail::Generation,EngineeringPlanDetail::PointFileCheck}) {
                const auto plan=planEngineeringSetup(snapshot(file,scheme),{"node-1"},detail);
                QVERIFY(!plan.ready);QVERIFY(has(plan.report,"POINT_NUMBER_SEQUENCE_GAP"));
                bool found=false;for(const auto &v:plan.report["issues"].toArray()) {
                    const auto issue=v.toObject();if(issue["code"]!="POINT_NUMBER_SEQUENCE_GAP")continue;
                    QCOMPARE(issue["fileId"],"file-1");QCOMPARE(issue["row"],4);
                    QVERIFY(issue["message"].toString().contains(QStringLiteral("遥信")));
                    QVERIFY(issue["message"].toString().contains(QStringLiteral("缺少 2")));
                    QVERIFY(issue["message"].toString().contains(QStringLiteral("补全顺序后重新导入")));found=true;
                }QVERIFY(found);
                const auto report=engineeringPointFileCheck(plan,file,u"channel-1");
                QVERIFY(!report["valid"].toBool());QVERIFY(!report["generationEligible"].toBool());
            }
        }
    }
    void zeroBasedExcelNumbersUseOneBasedSystemSequence() {
        const auto file=upload(read(QFINDTESTDATA("../fixtures/pointtables/basic-point-number-zero.xlsx")));
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
            const auto plan=planEngineeringSetup(snapshot(file,scheme),{"node-1"});
            QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
            QSet<quint32> single,analog;
            for(const auto &point:plan.projection.points) {
                const auto ioa=point.iec104Inputs.first().ioa;
                if(point.type==LogicalPointType::SinglePoint)single.insert(ioa);else analog.insert(ioa);
            }
            QCOMPARE(single,(QSet<quint32>{1,2,3}));QCOMPARE(analog,(QSet<quint32>{16385,16386}));
            QVERIFY(!has(plan.report,"POINT_NUMBER_SEQUENCE_DIFFERENCE","warnings"));
            const auto checked=planEngineeringSetup(snapshot(file,scheme),{"node-1"},EngineeringPlanDetail::PointFileCheck);
            QVERIFY(checked.ready);const auto evidence=checked.report["files"].toArray().first().toObject();
            QCOMPARE(evidence["sampleRows"].toArray().first().toObject()["cells"].toArray().first(),QJsonValue("0"));
            QCOMPARE(evidence["sampleRows"].toArray().first().toObject()["plannedIoa"],1);
        }
        auto gap=upload(QStringLiteral("序号,点号,sourcePointId,name,typeId\n0,0,p0,First,1\n2,2,p2,Second,1\n").toUtf8(),"csv");
        const auto invalid=planEngineeringSetup(snapshot(gap),{"node-1"});
        QVERIFY(!invalid.ready);QVERIFY(has(invalid.report,"POINT_NUMBER_SEQUENCE_GAP"));
        QVERIFY(invalid.report["issues"].toArray().first().toObject()["message"].toString().contains(QStringLiteral("缺少 1")));
    }
    void gapsCannotBeBypassedByMappingOrAddressReview() {
        for(const auto heading:{QStringLiteral("序号"),QStringLiteral("\" 点\n号 \"")})for(const bool automatic:{true,false}) {
            auto file=upload((heading+QStringLiteral(",sourcePointId,name,address,typeId\n7,p7,First,107,1\n9,p9,Second,109,1\n")).toUtf8(),"csv");
            file["autoRecognize"]=automatic;
            for(int mode=0;mode<5;++mode) {
                auto selected=file;
                if(mode==1)selected["mapping"]=QJsonObject{{"ioa",3}};
                if(mode==2)selected["defaults"]=QJsonObject{{"ioa","200"}};
                if(mode>=3)selected["sheetReviews"]=QJsonArray{QJsonObject{{"sheetName",""},{"ruleVersion",pointNameRuleVersion()},{"units",QJsonArray{}},
                    {"address",mode==3?QJsonObject{{"mode","column"},{"column",3},{"offset",0}}:QJsonObject{{"mode","sequence"},{"start",1}}}}};
                for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
                    const auto plan=planEngineeringSetup(snapshot(selected,scheme),{"node-1"});
                    QVERIFY(!plan.ready);QVERIFY2(has(plan.report,"POINT_NUMBER_SEQUENCE_GAP"),qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
                    const auto first=plan.report["issues"].toArray().first().toObject();
                    QCOMPARE(first["code"],"POINT_NUMBER_SEQUENCE_GAP");QCOMPARE(first["row"],3);
                    QVERIFY(first["message"].toString().contains(QStringLiteral("缺少 8")));
                }
            }
        }
    }
    void sequenceChecksAllRowsAndBothColumns() {
        const auto file=upload(QStringLiteral("序号,点号,sourcePointId,name,typeId\n1,7,p1,One,1\n2,8,p2,Two,1\n3,9,p3,Three,1\n4,10,p4,Four,1\n5,11,p5,Five,1\n6,13,p6,Six,1\n").toUtf8(),"csv");
        const auto plan=planEngineeringSetup(snapshot(file),{"node-1"},EngineeringPlanDetail::PointFileCheck);
        QVERIFY(!plan.ready);QVERIFY(has(plan.report,"POINT_NUMBER_SEQUENCE_GAP"));
        QCOMPARE(plan.report["issues"].toArray().first().toObject()["row"],7);
        for(const auto value:{QString("7"),QString("6"),QString(""),QString("bad")}) {
            auto input=upload(QStringLiteral("点号,sourcePointId,name,typeId\n7,p1,First,1\n%1,p2,Second,1\n").arg(value).toUtf8(),"csv");
            const auto invalid=planEngineeringSetup(snapshot(input),{"node-1"});QVERIFY(!invalid.ready);
            QVERIFY(has(invalid.report,value.isEmpty()||value=="bad"?"POINT_NUMBER_INVALID":"POINT_NUMBER_SEQUENCE_GAP"));
        }
        const auto duplicate=upload(QStringLiteral("点号,点号,name,typeId\n1,1,First,1\n").toUtf8(),"csv");
        QVERIFY(has(planEngineeringSetup(snapshot(duplicate),{"node-1"}).report,"HEADER_AMBIGUOUS"));
        const auto fixed=upload(QStringLiteral("序号,点号,sourcePointId,name,ioa,typeId\n1,7,p1,First,107,1\n\n2,8,p2,Second,109,1\n").toUtf8(),"csv");
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
            const auto valid=planEngineeringSetup(snapshot(fixed,scheme),{"node-1"});
            QVERIFY2(valid.ready,qPrintable(QString::fromUtf8(QJsonDocument(valid.report).toJson())));
            QCOMPARE(valid.projection.points.size(),2);
        }
    }
    void auxiliaryStructureAndBatchedInspectionBlockGaps() {
        auto file=upload(QStringLiteral("序号,点号,sourcePointId,name,ioa,typeId\n1,7,p7,First,107,1\n2,9,p9,Second,109,1\n").toUtf8(),"csv");
        auto state=snapshot(file);auto input=QJsonDocument::fromJson(state.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed"},{"stationName","Site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};state.setup.setupJson=QJsonDocument(input).toJson();
        const auto structure=business::auxiliary::planAuxiliaryStructure(state,{});
        QVERIFY(!structure.ready);QVERIFY(has(structure.report,"POINT_NUMBER_SEQUENCE_GAP"));
        file["autoRecognize"]=false;state=snapshot(file,"central");state.project.rowVersion=state.revision.rowVersion=1;
        auto task=createEngineeringInspection(state,u"inspect-gap",u"actor");QVERIFY(task);
        while(task->state=="pending") {task=advanceEngineeringInspection(*task,state);QVERIFY(task);}
        const auto report=task->reports.first().toObject();QVERIFY(report["errorCount"].toInt()>0);
        QVERIFY(has(report,"POINT_NUMBER_SEQUENCE_GAP"));QCOMPARE(report["issues"].toArray().first().toObject()["row"],3);
        // Re-read an earlier successful inspection as well: an old report must
        // not let the staging path bypass the current source sequence rule.
        auto earlier=*task;auto earlierReport=earlier.reports.first().toObject();earlierReport["issues"]=QJsonArray{};earlierReport["errorCount"]=0;earlier.reports[0]=earlierReport;
        QVERIFY(!parseEngineeringStagingChunk(state,earlier,0,0,[]{return false;}));
        auto zero=upload(QStringLiteral("序号,sourcePointId,name,typeId\n0,p0,First,1\n1,p1,Second,1\n").toUtf8(),"csv");zero["autoRecognize"]=false;
        state=snapshot(zero,"central");state.project.rowVersion=state.revision.rowVersion=1;
        task=createEngineeringInspection(state,u"inspect-zero",u"actor");QVERIFY(task);
        while(task->state=="pending"){task=advanceEngineeringInspection(*task,state);QVERIFY(task);}
        QCOMPARE(task->reports.first().toObject()["errorCount"],0);
        const auto chunk=parseEngineeringStagingChunk(state,*task,0,0,[]{return false;});QVERIFY(chunk);QCOMPARE(chunk->rows.size(),2);
        QCOMPARE(chunk->rows[0].toObject()["ioa"],1);QCOMPARE(chunk->rows[1].toObject()["ioa"],2);
    }
    void headersNeedNoOrdinalAndExplicitAddressStillWins() {
        const auto file=upload(read(QFINDTESTDATA("../fixtures/pointtables/basic-no-ordinal-headers.xlsx")));
        auto plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));QCOMPARE(plan.projection.points.size(),2);
        for(const auto &p:plan.projection.points)if(p.type==LogicalPointType::Analog){QCOMPARE(p.iec104Inputs[0].ioa,quint32(30000));QCOMPARE(p.unit,QStringLiteral("℃"));}
        const auto onlyName=upload(read(QFINDTESTDATA("../fixtures/pointtables/basic-name-only.xlsx")));plan=planEngineeringSetup(snapshot(onlyName),{"node-1"});QVERIFY(plan.ready);QCOMPARE(plan.projection.points.size(),2);
    }
    void monitoringHeadersKeepPointNamesAndExplicitAddresses() {
        const auto raw=read(QFINDTESTDATA("../fixtures/pointtables/monitor-point-headers.xlsx"));
        QVERIFY(!raw.isEmpty());
        const auto file=upload(raw);
        QJsonObject reference;
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
            const auto plan=planEngineeringSetup(snapshot(file,scheme),{"node-1"},EngineeringPlanDetail::Generation);
            QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
            const QMap<quint32,QString> expected{{7,QStringLiteral("进线门磁状态")},{9,QStringLiteral("风机运行状态")},
                {16385,QStringLiteral("东侧温度")},{16387,QStringLiteral("东侧湿度")}};
            QMap<quint32,QString> actual;
            for(const auto &point:plan.projection.points) {
                QCOMPARE(point.iec104Inputs.size(),1);
                actual.insert(point.iec104Inputs.first().ioa,point.name);
            }
            QCOMPARE(actual,expected);
            QCOMPARE(plan.projection.directory.equipment.size(),scheme=="forward"?0:2);
            QSet<QString> reportedNames;
            for(const auto &device:plan.projection.directory.equipment)
                for(const auto &binding:device.pointBindings)
                    if(!binding.reportedName.isEmpty())reportedNames.insert(binding.reportedName);
            if(scheme=="forward")QVERIFY(reportedNames.isEmpty());
            else QCOMPARE(reportedNames,(QSet<QString>{QStringLiteral("温度"),QStringLiteral("湿度")}));
            if(reference.isEmpty())reference=pointMap(plan);else QCOMPARE(pointMap(plan),reference);
        }
        QString error;
        const auto plan=planEngineeringPointFile(file,u"channel-1",&error);
        QVERIFY2(plan.ready,qPrintable(error));
        QCOMPARE(plan.report.value("files").toArray().size(),2);
    }
    void sameSensorCommunicationPointUsesFullSourcePrefix() {
        const auto raw=QStringLiteral("转发点名称,typeId\n温湿度1#温湿度-东室#温度,13\n温湿度1#温湿度-东室#COMSTATE,1\n"
            "温湿度1#温湿度-西室#comstate,1\n").toUtf8();
        auto file=upload(raw,"csv");
        file["sheetReviews"]=QJsonArray{QJsonObject{{"sheetName",""},{"ruleVersion","2026-11-27.3"},
            {"units",QJsonArray{QJsonObject{{"signalId","temperature"},{"unit","℃"}}}}}};
        const auto plan=planEngineeringSetup(snapshot(file),{"node-1"},EngineeringPlanDetail::Generation);
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
        QCOMPARE(plan.projection.points.size(),3);
        QCOMPARE(plan.projection.directory.equipment.size(),2);
        for(const auto &device:plan.projection.directory.equipment)
            QCOMPARE(device.pointBindings.size(),device.name.endsWith(QStringLiteral("东室"))?2:1);
        for(const auto &point:plan.projection.points) {
            if (point.type==LogicalPointType::Analog) QCOMPARE(point.unit,QStringLiteral("℃"));
            else QVERIFY(!point.stateSemantics.has_value());
        }
    }
    void reportedNameRefreshPreservesManualBinding() {
        const auto file=upload(read(QFINDTESTDATA("../fixtures/pointtables/monitor-point-headers.xlsx")));
        auto state=snapshot(file);
        const auto original=planEngineeringSetup(state,{"node-1"},EngineeringPlanDetail::Generation);
        QVERIFY(original.ready);
        auto oldDirectory=original.projection.directory;
        auto generated=original.projection.generated;
        auto equipment=generated.value("equipment").toObject();
        for(auto &device:oldDirectory.equipment){
            for(auto &binding:device.pointBindings)binding.reportedName.clear();
            auto item=equipment.value(device.equipmentId).toObject();
            auto bindings=item.value("pointBindings").toArray();
            for(qsizetype i=0;i<bindings.size();++i){
                auto binding=bindings.at(i).toObject();
                binding.remove("reportedName");
                bindings[i]=binding;
            }
            item["pointBindings"]=bindings;
            equipment[device.equipmentId]=item;
        }
        generated["equipment"]=equipment;
        QString manuallyBoundPoint,manuallyEditedBinding;
        for(auto &device:oldDirectory.equipment)if(device.name==QStringLiteral("东侧温湿度")){
            QVERIFY(device.pointBindings.size()==2);
            manuallyBoundPoint=device.pointBindings[1].pointId;
            manuallyEditedBinding=device.pointBindings[0].bindingId;
            device.pointBindings[0].pointId=manuallyBoundPoint;
        }
        QVERIFY(!manuallyEditedBinding.isEmpty());
        state.points=original.projection.points;
        state.channels=original.projection.channels;
        state.screens=original.projection.screens;
        state.directory={state.project.projectId,state.revision.revisionId,1,equipment::encodeEquipmentDirectory(oldDirectory)};
        auto input=QJsonDocument::fromJson(state.setup.setupJson).object();
        input["generated"]=generated;
        state.setup.setupJson=QJsonDocument(input).toJson();
        const auto refreshed=planEngineeringSetup(state,{"node-1"},EngineeringPlanDetail::Generation);
        QVERIFY2(refreshed.ready,qPrintable(QString::fromUtf8(QJsonDocument(refreshed.report).toJson())));
        for(const auto &device:refreshed.projection.directory.equipment)if(device.name==QStringLiteral("东侧温湿度")){
            for(const auto &binding:device.pointBindings)if(binding.bindingId==manuallyEditedBinding) {
                QCOMPARE(binding.pointId,manuallyBoundPoint);
                QVERIFY(binding.reportedName.isEmpty());
            } else QCOMPARE(binding.reportedName,QStringLiteral("湿度"));
        }
    }
    void explicitProtocolAddressColumnRejectsBlankAndDuplicateHeadings() {
        const auto blank=upload(QStringLiteral("监控量名称,104信息对象地址,typeId\n样本温度,,13\n").toUtf8(),"csv");
        const auto invalid=planEngineeringSetup(snapshot(blank),{"node-1"});
        QVERIFY(!invalid.ready);
        QVERIFY(has(invalid.report,"IOA_INVALID"));
        const auto duplicate=upload(QStringLiteral("监控量名称,信息体地址,104信息对象地址,typeId\n样本温度,41,42,13\n").toUtf8(),"csv");
        const auto ambiguous=planEngineeringSetup(snapshot(duplicate),{"node-1"});
        QVERIFY(!ambiguous.ready);
        QVERIFY(has(ambiguous.report,"HEADER_AMBIGUOUS"));
        auto selected=duplicate;
        selected["mapping"]=QJsonObject{{"ioa",2}};
        const auto explicitAddress=planEngineeringSetup(snapshot(selected),{"node-1"});
        QVERIFY(explicitAddress.ready);
        QCOMPARE(explicitAddress.projection.points.first().iec104Inputs.first().ioa,quint32(42));
    }
    void commonAliasesKeepAmbiguityAndExplicitMapping() {
        for(const auto name:{QStringLiteral("遥信描述"),QStringLiteral("遥测描述"),QStringLiteral("测点描述"),QStringLiteral("点位名称"),QStringLiteral("点位描述")})for(const auto unit:{QStringLiteral("备注(单位)"),QStringLiteral("备注（单位）"),QStringLiteral(" 工程单位 "),QString("UNIT")}) {
            const auto raw=(QStringLiteral("点号,")+name+","+unit+",typeId\n9,Temperature,mm,13\n").toUtf8();auto file=upload(raw,"csv");auto plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY(plan.ready);QCOMPARE(plan.projection.points[0].unit,QString("mm"));QCOMPARE(plan.projection.points[0].iec104Inputs[0].ioa,quint32(16385));
            QVERIFY(!plan.report["files"].toArray()[0].toObject()["mapping"].toObject().contains("ioa"));
        }
        auto file=upload(QStringLiteral("点号,遥测描述,测点描述,单位,备注（单位）,typeId\n9,Temperature,Other,℃,mm,13\n").toUtf8(),"csv");
        auto plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY(!plan.ready);QVERIFY(has(plan.report,"HEADER_AMBIGUOUS"));
        file["mapping"]=QJsonObject{{"name",2},{"unit",4},{"ioa",0}};plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY(plan.ready);
        QCOMPARE(plan.projection.points[0].name,QString("Other"));QCOMPARE(plan.projection.points[0].unit,QString("mm"));QCOMPARE(plan.projection.points[0].iec104Inputs[0].ioa,quint32(9));QVERIFY(!has(plan.report,"POINT_NUMBER_SEQUENCE_DIFFERENCE","warnings"));
        file["mapping"]=QJsonObject{{"name",1},{"unit",-1}};file["defaults"]=QJsonObject{{"unit","m"}};plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY(plan.ready);QCOMPARE(plan.projection.points[0].unit,QString("m"));
        file=upload(QStringLiteral("名称,备注,typeId\nTemperature,℃,13\n").toUtf8(),"csv");plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY(plan.ready);QVERIFY(plan.projection.points[0].unit.isEmpty());
    }
    void auxiliaryStructureUsesTheSameBasicNameHeadings() {
        auto s=snapshot(upload(read(QFINDTESTDATA("../fixtures/pointtables/basic-point-number-continuous.xlsx"))));auto input=QJsonDocument::fromJson(s.setup.setupJson).object();
        input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","seed"},{"stationName","Site"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};s.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
        const auto plan=business::auxiliary::planAuxiliaryStructure(s,{});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
        QCOMPARE(plan.report["auxiliaryAnalysis"].toObject()["records"].toArray().size(),6);QVERIFY(plan.projection.points.isEmpty());
    }
    void groupingKeepsWholeRolesAndSourceScopeAcrossBusinesses() {
        const QStringList names{QStringLiteral("双鉴1_消防泵房北_入侵报警"),QStringLiteral("双鉴1_消防泵房北_防拆报警"),QStringLiteral("双鉴1_消防泵房北_故障状态"),QStringLiteral("双鉴1_消防泵房北_电源状态"),QStringLiteral("双鉴1_消防泵房北_屏蔽"),QStringLiteral("双鉴1_南门_入侵报警"),QStringLiteral("双鉴2_消防泵房北_入侵报警")};
        QByteArray csv="sourcePointId,name,ioa,typeId\n";for(int i=0;i<names.size();++i)csv+=QString("s%1,%2,%3,1\n").arg(i).arg(names[i]).arg(i+1).toUtf8();
        QJsonObject first;
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
            auto s=snapshot(upload(csv,"csv"),scheme);auto input=QJsonDocument::fromJson(s.setup.setupJson).object();auto sources=input["sources"].toArray();auto second=sources[0].toObject();
            second["channelId"]="channel-2";second["remoteAddress"]="192.0.2.11";auto file=upload(csv,"csv");file["fileId"]="file-2";second["files"]=QJsonArray{file};sources.append(second);input["sources"]=sources;s.setup.setupJson=QJsonDocument(input).toJson(QJsonDocument::Compact);
            const auto plan=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));QCOMPARE(plan.projection.points.size(),14);
            if(first.isEmpty())first=pointMap(plan);else QCOMPARE(pointMap(plan),first);
            if(scheme=="forward")QVERIFY(plan.projection.directory.equipment.isEmpty());
            else {
                QCOMPARE(plan.projection.directory.equipment.size(),6);int combined=0;
                for(const auto &d:plan.projection.directory.equipment)if(d.name==QStringLiteral("双鉴1_消防泵房北")){QCOMPARE(d.pointBindings.size(),5);++combined;}
                QCOMPARE(combined,2);
            }
            // Compare to a previously saved, deliberately split directory. New
            // grouping rules must not merge those existing assignments on import.
            QByteArray legacy="sourcePointId,name,ioa,typeId,equipmentCode,equipmentName,category\n";
            for(int i=0;i<names.size();++i)legacy+=QString("s%1,%2,%3,1,legacy%1,Manual %1,security\n").arg(i).arg(names[i]).arg(i+1).toUtf8();
            auto old=snapshot(upload(legacy,"csv"),scheme);const auto previous=planEngineeringSetup(old,{"node-1"},EngineeringPlanDetail::Generation);QVERIFY(previous.ready);
            old.points=previous.projection.points;old.channels=previous.projection.channels;old.directory={old.project.projectId,old.revision.revisionId,1,equipment::encodeEquipmentDirectory(previous.projection.directory)};
            auto oldInput=QJsonDocument::fromJson(old.setup.setupJson).object();oldInput["generated"]=previous.projection.generated;auto oldSources=oldInput["sources"].toArray();auto oldSource=oldSources[0].toObject();oldSource["files"]=QJsonArray{upload(csv,"csv")};oldSources[0]=oldSource;oldInput["sources"]=oldSources;old.setup.setupJson=QJsonDocument(oldInput).toJson(QJsonDocument::Compact);
            const auto repeated=planEngineeringSetup(old,{"node-1"},EngineeringPlanDetail::Generation);QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(QJsonDocument(repeated.report).toJson())));
            QCOMPARE(pointMap(repeated),pointMap(previous));QCOMPARE(equipment::encodeEquipmentDirectory(repeated.projection.directory),equipment::encodeEquipmentDirectory(previous.projection.directory));
        }
    }
    void batchUnitsAndAddressesAreExplicitAndShared() {
        const auto raw=QStringLiteral("RTU地址,描述,typeId,单位\n0,气室1:温度,13,\n4,气室2:温度,13,F\n9,气室3:温度(℃),13,\n").toUtf8();
        auto file=upload(raw,"csv");const auto original=file;
        const QJsonObject review{{"sheetName",""},{"ruleVersion",pointNameRuleVersion()},{"units",QJsonArray{QJsonObject{{"signalId","temperature"},{"unit","℃"}}}},
            {"address",QJsonObject{{"mode","column"},{"column",0},{"offset",16385}}}};
        file["sheetReviews"]=QJsonArray{review};QJsonObject reference;
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}) {
            const auto before=planEngineeringSetup(snapshot(original,scheme),{"node-1"},EngineeringPlanDetail::Generation);
            auto state=snapshot(file,scheme);QString error;QVERIFY2(validateEngineeringSetupRecord(state.setup,&error),qPrintable(error));
            const auto plan=planEngineeringSetup(state,{"node-1"},EngineeringPlanDetail::Generation);QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
            QCOMPARE(plan.projection.points.size(),3);if(reference.isEmpty())reference=pointMap(plan);else QCOMPARE(pointMap(plan),reference);
            QSet<quint32> addresses;for(const auto &point:plan.projection.points) {
                QVERIFY(pointMap(before).contains(point.pointId));addresses.insert(point.iec104Inputs[0].ioa);
                QCOMPARE(point.name,pointMap(before)[point.pointId].toObject()["name"].toString());
                QCOMPARE(point.unit,point.name.contains("气室2")?QString("F"):QStringLiteral("℃"));
            }
            QCOMPARE(addresses,(QSet<quint32>{16385,16389,16394}));
            const auto evidence=plan.report["files"].toArray()[0].toObject();QCOMPARE(evidence["sampleRows"].toArray()[0].toObject()["ioaSource"].toString(),QString("column_offset"));
            QCOMPARE(evidence["review"].toObject()["units"].toArray()[0].toObject()["missing"].toInt(),1);
            state.points=plan.projection.points;state.channels=plan.projection.channels;state.directory={state.project.projectId,state.revision.revisionId,1,equipment::encodeEquipmentDirectory(plan.projection.directory)};
            for(auto &point:state.points)if(point.name.contains("气室1"))point.unit="manual-unit";
            auto input=QJsonDocument::fromJson(state.setup.setupJson).object();input["generated"]=plan.projection.generated;state.setup.setupJson=QJsonDocument(input).toJson();
            const auto repeated=planEngineeringSetup(state,{"node-1"},EngineeringPlanDetail::Generation);QVERIFY(repeated.ready);
            for(const auto &point:repeated.projection.points)if(point.name.contains("气室1"))QCOMPARE(point.unit,QString("manual-unit"));
            auto changed=review;changed["address"]=QJsonObject{{"mode","column"},{"column",0},{"offset",20000}};auto next=file;next["sheetReviews"]=QJsonArray{changed};auto sources=input["sources"].toArray();auto source=sources[0].toObject();source["files"]=QJsonArray{next};sources[0]=source;input["sources"]=sources;state.setup.setupJson=QJsonDocument(input).toJson();
            const auto conflict=planEngineeringSetup(state,{"node-1"},EngineeringPlanDetail::Generation);QVERIFY(!conflict.ready);QVERIFY(has(conflict.report,"IOA_SEQUENCE_CHANGED"));
        }
        QString error;const auto checked=planEngineeringPointFile(file,u"channel-1",&error);QVERIFY2(checked.ready,qPrintable(error));
        QCOMPARE(original["contentBase64"],file["contentBase64"]);QCOMPARE(original["sha256"],file["sha256"]);
    }
    void emptyReviewSettingsStayAnEmptyObject() {
        const auto file=upload(read(QFINDTESTDATA("../fixtures/pointtables/basic-name-only.xlsx")));
        QString error;const auto plan=planEngineeringPointFile(file,u"channel-1",&error);QVERIFY(error.isEmpty());QVERIFY(plan.ready);QVERIFY(!plan.report.value("files").toArray().isEmpty());
        for(const auto &v:plan.report.value("files").toArray()) {
            const auto settings=v.toObject().value("review").toObject().value("settings");
            QVERIFY(settings.isObject());QVERIFY(settings.toObject().isEmpty());
        }
    }
    void invalidBatchReviewNeverFallsBackToGeneratedAddresses() {
        const QJsonObject review{{"sheetName",""},{"ruleVersion",pointNameRuleVersion()},{"units",QJsonArray{}},{"address",QJsonObject{{"mode","column"},{"column",0},{"offset",1}}}};
        for(const auto &address:{QString(""),QString("bad"),QString("16777215")}) {
            auto file=upload(QString("RTU地址,描述,typeId\n%1,气室1:温度,13\n").arg(address).toUtf8(),"csv");file["sheetReviews"]=QJsonArray{review};
            const auto plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY(!plan.ready);QVERIFY(has(plan.report,"IOA_INVALID"));
        }
        auto file=upload(QStringLiteral("RTU地址,描述,typeId\n0,气室1:温度,13\n0,气室2:温度,13\n").toUtf8(),"csv");file["sheetReviews"]=QJsonArray{review};QVERIFY(!planEngineeringSetup(snapshot(file),{"node-1"}).ready);
        auto stale=review;stale["ruleVersion"]="old";file["sheetReviews"]=QJsonArray{stale};const auto plan=planEngineeringSetup(snapshot(file),{"node-1"});QVERIFY(!plan.ready);QVERIFY(has(plan.report,"POINT_REVIEW_STALE"));
        auto outside=review;outside["address"]=QJsonObject{{"mode","column"},{"column",7},{"offset",0}};file["sheetReviews"]=QJsonArray{outside};QVERIFY(has(planEngineeringSetup(snapshot(file),{"node-1"}).report,"MAPPING_OUTSIDE"));
        auto invalid=review;invalid["units"]=QJsonArray{QJsonObject{{"signalId","temperature"},{"unit","℃"}},QJsonObject{{"signalId","temperature"},{"unit","F"}}};file["sheetReviews"]=QJsonArray{invalid};QString error;QVERIFY(!validateEngineeringSetupRecord(snapshot(file).setup,&error));
    }
    void optionalRealYurenWorkbook() {
        const auto path=qEnvironmentVariable("POWERCOMM_YUREN_SAMPLE_XLSX");if(path.isEmpty())QSKIP("Set POWERCOMM_YUREN_SAMPLE_XLSX to the read-only original workbook");
        const auto raw=read(path);QVERIFY(!raw.isEmpty());QCOMPARE(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex(),QByteArray("ee6b56b81ad4c50c3c1c5d08b824e851060a0960dec2de69614648df405928d7"));
        for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}){
            const auto plan=planEngineeringSetup(snapshot(upload(raw),scheme),{"node-1"},EngineeringPlanDetail::Generation);
            QVERIFY(!plan.ready);QVERIFY(has(plan.report,"POINT_NUMBER_SEQUENCE_GAP"));QVERIFY(!has(plan.report,"AUTO_HEADER_REQUIRED"));
            const auto checked=planEngineeringPointFile(upload(raw),u"channel-1");
            QVERIFY(!engineeringPointFileCheck(checked,upload(raw),u"channel-1")["valid"].toBool());
            bool found=false;for(const auto &v:plan.report["issues"].toArray())if(v.toObject()["code"]=="POINT_NUMBER_SEQUENCE_GAP") {
                const auto message=v.toObject()["message"].toString();
                QVERIFY(message.contains(QStringLiteral("补全顺序后重新导入")));found=true;
            }QVERIFY(found);
        }
        QCOMPARE(read(path),raw);
    }
};
QTEST_GUILESS_MAIN(PointTableHeaderTest)
#include "test_engineering_pointtable_headers.moc"
