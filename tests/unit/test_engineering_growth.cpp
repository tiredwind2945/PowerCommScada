#include "../support/central_engineering_input.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada;
using namespace powercommscada::project;
namespace {
void compareFiles(const EngineeringPlan &a,const EngineeringPlan &b) { QCOMPARE(a.report["files"],b.report["files"]); }
QByteArray encoded(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
void comparePlans(const EngineeringPlan &full,const EngineeringPlan &generation) {
    QCOMPARE(full.ready,generation.ready);QCOMPARE(full.sha256,generation.sha256);
    auto a=full.report,b=generation.report;a.remove("candidates");b.remove("candidates");a.remove("files");b.remove("files");QCOMPARE(a,b);
    QCOMPARE(full.projection.generated,generation.projection.generated);
    QCOMPARE(equipment::encodeEquipmentDirectory(full.projection.directory),equipment::encodeEquipmentDirectory(generation.projection.directory));
    QCOMPARE(full.projection.channels.size(),generation.projection.channels.size());
    for(qsizetype i=0;i<full.projection.channels.size();++i)QCOMPARE(ChannelPackageCodec::encode(full.projection.channels[i]),ChannelPackageCodec::encode(generation.projection.channels[i]));
    QCOMPARE(full.projection.points.size(),generation.projection.points.size());
    for(qsizetype i=0;i<full.projection.points.size();++i)QCOMPARE(LogicalPointPackageCodec::encode(full.projection.points[i]),LogicalPointPackageCodec::encode(generation.projection.points[i]));
    QCOMPARE(full.projection.screens.size(),generation.projection.screens.size());
    for(qsizetype i=0;i<full.projection.screens.size();++i)QCOMPARE(ScreenScenePackageCodec::encode(full.projection.screens[i]),ScreenScenePackageCodec::encode(generation.projection.screens[i]));
}
QJsonObject growthInput(int channels,int count) {
    auto input=test::centralEngineeringInput(u"growth-project",1);input["scheme"]="forward";auto sources=input["sources"].toArray();while(sources.size()>channels)sources.removeLast();
    QByteArray csv="sourcePointId,name,type,ioa,typeId,unit\n";
    for(int n=1;n<=count;++n)csv+=QString("p%1,PLANT_C_DI_%1,single_point,%1,1,\n").arg(n).toUtf8();
    for(int i=0;i<sources.size();++i){auto source=sources[i].toObject();source["equipmentCode"]="rtu";source["equipmentName"]="Acquisition unit";auto files=source["files"].toArray();auto file=files[0].toObject();file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());files[0]=file;source["files"]=files;sources[i]=source;}
    input["sources"]=sources;return input;
}
}
class EngineeringGrowthTest:public QObject {
    Q_OBJECT
private slots:
    void changedConnectionValuesStillReportPerRowErrors() {
        EngineeringSnapshot s;s.project.projectId="growth-project";s.project.name="Growth";s.project.activeRevisionId="published-base";
        s.revision.projectId=s.project.projectId;s.revision.revisionId="draft-growth";s.revision.basedOnRevisionId=s.project.activeRevisionId;
        auto input=growthInput(1,3);auto sources=input["sources"].toArray();auto source=sources[0].toObject();source["remoteAddress"]="";
        auto files=source["files"].toArray();auto file=files[0].toObject();
        const QByteArray csv="sourcePointId,name,type,ioa,typeId,remoteAddress\np1,First,single_point,1,1,192.0.2.1\np2,Second,single_point,2,1,192.0.2.2\np3,Third,single_point,3,1,bad-address\n";
        file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());
        file["mapping"]=QJsonObject{{"sourcePointId",0},{"name",1},{"type",2},{"ioa",3},{"typeId",4},{"remoteAddress",5}};
        files[0]=file;source["files"]=files;sources[0]=source;input["sources"]=sources;
        s.setup={s.project.projectId,s.revision.revisionId,1,encoded(input)};
        const auto plan=planEngineeringSetup(s,{"node-1"});QVERIFY(!plan.ready);
        bool conflict=false,invalid=false;for(const auto &item:plan.report["issues"].toArray()) {
            const auto issue=item.toObject();
            conflict|=issue["code"]=="CHANNEL_CONFLICT" && issue["row"].toInt()==3;
            invalid|=issue["code"]=="REMOTE_ADDRESS_REQUIRED" && issue["row"].toInt()==4;
        }
        QVERIFY(conflict);QVERIFY(invalid);
    }
    void automaticFileChecksEveryHistoricalFingerprint() {
        EngineeringSnapshot s;s.project.projectId="growth-project";s.project.name="Mixed hashes";s.project.activeRevisionId="published-base";s.revision.projectId=s.project.projectId;s.revision.revisionId="draft-growth";s.revision.basedOnRevisionId=s.project.activeRevisionId;
        auto input=growthInput(1,2);auto sources=input["sources"].toArray();auto source=sources[0].toObject();auto files=source["files"].toArray();auto file=files[0].toObject();const QByteArray csv="name,typeId,ioa\nFirst,1,1\nSecond,1,2\n";file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());file["autoRecognize"]=true;files[0]=file;source["files"]=files;sources[0]=source;input["sources"]=sources;
        s.setup={s.project.projectId,s.revision.revisionId,1,encoded(input)};
        const auto first=planEngineeringSetup(s,{"node-1"});QVERIFY2(first.ready,qPrintable(QString::fromUtf8(encoded(first.report)).left(2000)));
        s.channels=first.projection.channels;s.points=first.projection.points;s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        ++s.revision.rowVersion;++s.setup.rowVersion;auto generated=first.projection.generated;const auto original=generated["origins"].toObject();QCOMPARE(original.size(),2);auto priorPoints=generated["points"].toObject();for(const auto &id:priorPoints.keys()){auto point=priorPoints[id].toObject();point["name"]="Old name";priorPoints[id]=point;}generated["points"]=priorPoints;
        const auto check=[&](int change){auto origins=original;if(change>=0){const auto id=origins.keys().at(change);auto origin=origins[id].toObject();origin["autoSourceSha256"]=QString(64,'a');origins[id]=origin;}auto g=generated;g["origins"]=origins;auto testInput=input;testInput["generated"]=g;s.setup.setupJson=encoded(testInput);const auto plan=planEngineeringSetup(s,{"node-1"});comparePlans(plan,planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation));comparePlans(plan,planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic));if(change<0)QVERIFY(plan.ready);else {QVERIFY(!plan.ready);bool found=false;for(const auto &item:plan.report["issues"].toArray())found|=item.toObject()["code"]=="AUTO_IDENTITY_REVIEW";QVERIFY(found);}};
        check(-1);check(0);check(1);
        const auto changedFile=[&](const QByteArray &bytes,const QString &expected){
            auto changed=input;auto sources=changed["sources"].toArray();auto source=sources[0].toObject();auto files=source["files"].toArray();auto file=files[0].toObject();
            file["contentBase64"]=QString::fromLatin1(bytes.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
            files[0]=file;source["files"]=files;sources[0]=source;changed["sources"]=sources;changed["generated"]=first.projection.generated;s.setup.setupJson=encoded(changed);
            const auto full=planEngineeringSetup(s,{"node-1"});comparePlans(full,planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation));comparePlans(full,planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic));
            QVERIFY(!full.ready);bool found=false;for(const auto &item:full.report["issues"].toArray())found|=item.toObject()["code"]==expected;QVERIFY(found);
        };
        changedFile("name,typeId,ioa\nRenamed,1,1\nSecond,1,2\n","AUTO_IDENTITY_REVIEW");
        changedFile("name,typeId,ioa\nFirst,1,1\n","AUTO_IDENTITY_SOURCE_CHANGED");
        changedFile("name,typeId,ioa\nFirst,1,1\nSecond,1,3\n","AUTO_IDENTITY_SOURCE_CHANGED");
    }
    void generationDetailPreservesErrorsAndConflictChecks() {
        EngineeringSnapshot s;s.project.projectId="growth-project";s.project.name="Growth";s.project.activeRevisionId="published-base";s.revision.projectId=s.project.projectId;s.revision.revisionId="draft-growth";s.revision.basedOnRevisionId=s.project.activeRevisionId;
        auto input=growthInput(1,4);s.setup={s.project.projectId,s.revision.revisionId,1,encoded(input)};
        auto check=[&](){const auto full=planEngineeringSetup(s,{"node-1"});comparePlans(full,planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation));const auto automatic=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic);comparePlans(full,automatic);compareFiles(full,automatic);return full;};
        for(const auto *scheme:{"forward","central","auxiliary"}){input["scheme"]=scheme;s.setup.setupJson=encoded(input);QVERIFY(check().ready);}input["scheme"]="forward";s.setup.setupJson=encoded(input);
        const auto first=check();QVERIFY(first.ready);s.channels=first.projection.channels;s.points=first.projection.points;s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        input["generated"]=first.projection.generated;++s.revision.rowVersion;++s.setup.rowVersion;s.setup.setupJson=encoded(input);QVERIFY(check().ready);
        s.points[0].name="Manually changed";auto sources=input["sources"].toArray();auto source=sources[0].toObject();auto files=source["files"].toArray();auto file=files[0].toObject();
        auto replace=[&](const QByteArray &csv){file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());files[0]=file;source["files"]=files;sources[0]=source;input["sources"]=sources;s.setup.setupJson=encoded(input);};
        replace("sourcePointId,name,type,ioa,typeId,unit\np1,Changed,single_point,1,1,\np2,Another,single_point,1,1,\n");QVERIFY(!check().ready);
        replace("sourcePointId,name,type,ioa,typeId,unit\np1,Changed,single_point,1,1,\np1,Duplicate,single_point,2,1,\n");QVERIFY(!check().ready);
    }
    void manySourceGrowthBenchmark() {
        const int rows=qEnvironmentVariableIntValue("POWERCOMM_MANY_SOURCE_ROWS")>0?qEnvironmentVariableIntValue("POWERCOMM_MANY_SOURCE_ROWS"):250;
        EngineeringSnapshot s;s.project.projectId="many-source-project";s.project.name="Many sources";s.project.activeRevisionId="published-base";s.revision.projectId=s.project.projectId;s.revision.revisionId="draft-growth";s.revision.basedOnRevisionId=s.project.activeRevisionId;
        auto input=test::centralEngineeringInput(s.project.projectId,rows);input["scheme"]="forward";s.setup={s.project.projectId,s.revision.revisionId,1,encoded(input)};
        const auto first=planEngineeringSetup(s,{"node-1"});QVERIFY2(first.ready,qPrintable(QString::fromUtf8(encoded(first.report)).left(2000)));
        s.channels=first.projection.channels;s.points=first.projection.points;s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        ++s.revision.rowVersion;++s.setup.rowVersion;input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        QElapsedTimer timer;timer.start();const auto next=planEngineeringSetup(s,{"node-1"});const auto ms=timer.elapsed();
        QVERIFY2(next.ready,qPrintable(QString::fromUtf8(encoded(next.report)).left(2000)));QCOMPARE(next.projection.points.size(),80*rows);
        qInfo().nospace()<<"manySources=80 points="<<next.projection.points.size()<<" elapsedMs="<<ms<<" planSha="<<next.sha256<<" reportSha="<<engineeringDigest(next.report)<<" generatedSha="<<engineeringDigest(next.projection.generated);
    }
    void addingThirdTenThousandPointChannelPreservesPublishedSources() {
        const int perChannel=qEnvironmentVariableIntValue("POWERCOMM_ENGINEERING_GROWTH_ROWS")>0?qEnvironmentVariableIntValue("POWERCOMM_ENGINEERING_GROWTH_ROWS"):10000;
        EngineeringSnapshot s;s.project.projectId="growth-project";s.project.name="Growth";s.project.activeRevisionId="published-base";s.revision.projectId=s.project.projectId;s.revision.revisionId="draft-growth";s.revision.basedOnRevisionId=s.project.activeRevisionId;
        auto input=growthInput(2,perChannel);s.setup={s.project.projectId,s.revision.revisionId,1,encoded(input)};
        QElapsedTimer timer;timer.start();const auto first=planEngineeringSetup(s,{"node-1"});const auto initialMs=timer.elapsed();
        QVERIFY2(first.ready,qPrintable(QString::fromUtf8(encoded(first.report)).left(2000)));QCOMPARE(first.projection.points.size(),2*perChannel);
        s.channels=first.projection.channels;s.points=first.projection.points;s.directory={s.project.projectId,s.revision.revisionId,1,equipment::encodeEquipmentDirectory(first.projection.directory)};
        // Preserve a manually edited name, empty unit and disabled history.
        s.points[0].name="Manual name";s.points[0].unit="";s.points[0].historyPolicy.reset();
        ++s.revision.rowVersion;++s.setup.rowVersion;input=growthInput(3,perChannel);input["generated"]=first.projection.generated;s.setup.setupJson=encoded(input);
        timer.restart();const auto next=planEngineeringSetup(s,{"node-1"});const auto expandedMs=timer.elapsed();
        timer.restart();const auto generation=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);const auto generationMs=timer.elapsed();comparePlans(next,generation);
        timer.restart();const auto automatic=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic);const auto automaticMs=timer.elapsed();comparePlans(next,automatic);QCOMPARE(next.report["files"],automatic.report["files"]);
        timer.restart();const auto fullAgain=planEngineeringSetup(s,{"node-1"});const auto fullAgainMs=timer.elapsed();comparePlans(fullAgain,generation);
        QVERIFY2(next.ready,qPrintable(QString::fromUtf8(encoded(next.report)).left(2000)));QCOMPARE(next.projection.points.size(),3*perChannel);QCOMPARE(next.projection.channels.size(),3);QVERIFY(next.projection.directory.equipment.isEmpty());
        QHash<QString,const LogicalPoint*> points;for(const auto &point:next.projection.points)points.insert(point.pointId,&point);
        for(const auto &point:s.points){QVERIFY(points.contains(point.pointId));const auto &retained=*points.value(point.pointId);QCOMPARE(retained.name,point.name);QCOMPARE(retained.unit,point.unit);QCOMPARE(retained.iec104Inputs,point.iec104Inputs);QCOMPARE(bool(retained.historyPolicy),bool(point.historyPolicy));}
        QString error;auto output=input;output["generated"]=next.projection.generated;QJsonObject checked;QVERIFY2(decodeEngineeringSetup(encoded(output),&checked,&error),qPrintable(error));
        qInfo().nospace()<<"points="<<next.projection.points.size()<<" initialMs="<<initialMs<<" fullMs="<<expandedMs<<" generationMs="<<generationMs<<" automaticMs="<<automaticMs<<" fullAgainMs="<<fullAgainMs<<" planSha="<<next.sha256<<" reportSha="<<engineeringDigest(next.report)<<" generatedSha="<<engineeringDigest(next.projection.generated);
    }
};
QTEST_GUILESS_MAIN(EngineeringGrowthTest)
#include "test_engineering_growth.moc"
