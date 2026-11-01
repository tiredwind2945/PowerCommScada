#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlScreenSceneRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include <QFile>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QTest>
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
using powercommscada::business::auxiliary::planAuxiliaryStructure;
using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
using namespace project;
namespace {
EngineeringWriteContext context(QString id) {
    EngineeringWriteContext c;c.operationId=id;c.actorUserId="engineer";
    c.requestSha256=QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256).toHex();c.authorize=[] {return true;};return c;
}
QByteArray inputs(QString projectId) {
    const QByteArray csv=QStringLiteral("sourcePointId,name,type,ioa,typeId,unit,equipmentCode,category\nt01,Temperature,analog,100,13,degC,env01,environment\ns01,风机故障,single_point,101,1,,fire01,fire\n").toUtf8();
    QJsonObject f{{"fileId","file-1"},{"name","points.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(csv.toBase64())},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
    QJsonObject source{{"channelId","channel-1"},{"name","Environment collection"},{"vendor","Vendor A"},{"protocolId","iec104"},
        {"nodeId","node-1"},{"remoteAddress","192.0.2.10"},{"port",2404},{"commonAddress",1},{"stationTimeZone","UTC"},
        {"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","site"},{"stationName","Station"},{"files",QJsonArray{f}}};
    auto setup=emptyEngineeringSetup(projectId,u"auxiliary");setup["sources"]=QJsonArray{source};
    QFile dwg(QFINDTESTDATA("../fixtures/cad/simple-floor-2018.dwg"));if(!dwg.open(QIODevice::ReadOnly))qFatal("DWG fixture missing");const auto raw=dwg.readAll();
    auto drawing=f;drawing["fileId"]="drawing-1";drawing["name"]="floor.dwg";drawing["format"]="dwg";drawing["contentBase64"]=QString::fromLatin1(raw.toBase64());drawing["sha256"]=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());setup["drawings"]=QJsonArray{drawing};
    return QJsonDocument(setup).toJson(QJsonDocument::Compact);
}
}
class MySqlEngineeringTest:public QObject {
    Q_OBJECT
private slots:
    void initializationImportGenerationAreAtomicVersionedAndQueryable() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="engineering-test";options.backupConfirmed=true;
        auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="engineering-project";p.name="Reserved";QVERIFY(projects.value()->create(p));
        auto connection=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(connection);auto repository=connection.takeValue();
        const auto init=context("initialize-1");auto created=repository->initialize(p.projectId,u"draft-1",1,u"Actual auxiliary project",u"auxiliary",init);
        QVERIFY2(created,created?"":qPrintable(created.error().diagnosticCode));QCOMPARE(created.value().operation.revisionRowVersion,quint64(1));
        auto replay=repository->initialize(p.projectId,u"draft-1",1,u"Actual auxiliary project",u"auxiliary",init);QVERIFY(replay&&replay.value().replayed);
        auto project=projects.value()->findById(p.projectId);QVERIFY(project&&project.value());QCOMPARE(project.value()->name,QString("Actual auxiliary project"));QVERIFY(project.value()->activeRevisionId.isEmpty());
        auto initial=repository->snapshot(p.projectId,u"draft-1");QVERIFY2(initial,initial?"":qPrintable(initial.error().diagnosticCode));QVERIFY(initial.value().channels.isEmpty());
        auto scheme=repository->projectScheme(p.projectId,u"draft-1");QVERIFY(scheme);QCOMPARE(scheme.value(),QString("auxiliary"));
        QVERIFY(!repository->projectScheme(u"other-project",u"draft-1"));
        auto changedScheme=QJsonDocument::fromJson(inputs(p.projectId)).object();changedScheme["scheme"]="forward";
        auto schemeChange=repository->save(initial.value(),1,QJsonDocument(changedScheme).toJson(QJsonDocument::Compact),context("change-scheme"));
        QVERIFY(!schemeChange);QCOMPARE(schemeChange.error().code,DbErrorCode::Conflict);QCOMPARE(schemeChange.error().diagnosticCode,QString("ENGINEERING_SCHEME_IMMUTABLE"));
        auto beforeSave=repository->snapshot(p.projectId,u"draft-1");QVERIFY(beforeSave);QCOMPARE(beforeSave.value().revision.rowVersion,quint64(1));
        auto saved=repository->save(initial.value(),1,inputs(p.projectId),context("save-1"));QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
        auto stale=repository->save(initial.value(),1,inputs(p.projectId),context("stale-save"));QVERIFY(!stale);QCOMPARE(stale.error().code,DbErrorCode::Conflict);
        auto source=repository->snapshot(p.projectId,u"draft-1");QVERIFY(source);QCOMPARE(source.value().revision.rowVersion,quint64(2));
        const auto plan=planEngineeringSetup(source.value(),{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
        int authorizations=0;auto revoked=context("revoked-generate");revoked.authorize=[&]{return ++authorizations==1;};
        auto denied=repository->generate(source.value(),plan,revoked);QVERIFY(!denied);QCOMPARE(denied.error().code,DbErrorCode::PermissionDenied);
        auto unchanged=repository->snapshot(p.projectId,u"draft-1");QVERIFY(unchanged);QVERIFY(unchanged.value().points.isEmpty());QCOMPARE(unchanged.value().revision.rowVersion,quint64(2));
        auto absent=repository->operation(p.projectId,revoked.operationId);QVERIFY(absent&&!absent.value());
        auto generated=repository->generate(source.value(),plan,context("generate-1"));QVERIFY2(generated,generated?"":qPrintable(generated.error().diagnosticCode));
        auto repeated=repository->generate(source.value(),plan,context("generate-1"));QVERIFY(repeated&&repeated.value().replayed);
        auto readback=repository->snapshot(p.projectId,u"draft-1");QVERIFY2(readback,readback?"":qPrintable(readback.error().diagnosticCode));
        QCOMPARE(readback.value().channels.size(),1);QCOMPARE(readback.value().points.size(),2);QCOMPARE(readback.value().screens.size(),2);
        for (const auto &point:readback.value().points) {
            QVERIFY(point.historyPolicy);QVERIFY(point.historyPolicy->onQualityChange);
            if(point.type==LogicalPointType::Analog){QVERIFY(!point.historyPolicy->onValueChange);QCOMPARE(point.historyPolicy->periodicMillis,std::optional<quint64>(60000));}
            else {QVERIFY(point.historyPolicy->onValueChange);QVERIFY(point.stateSemantics);
                QCOMPARE(point.stateSemantics->origin,QStringLiteral("default"));
                QCOMPARE(point.stateSemantics->falseText,QStringLiteral("正常"));
                QCOMPARE(point.stateSemantics->trueText,QStringLiteral("故障"));}
        }
        QCOMPARE(readback.value().setup.rowVersion,quint64(3));QCOMPARE(readback.value().revision.rowVersion,quint64(3));
        const QJsonValue originalDrawings=QJsonDocument::fromJson(inputs(p.projectId)).object().value("drawings");
        QCOMPARE(QJsonDocument::fromJson(readback.value().setup.setupJson).object()["drawings"],originalDrawings);
        QCOMPARE(readback.value().project.status,ProjectStatus::PendingActivation);QVERIFY(readback.value().project.activeRevisionId.isEmpty());
        const auto again=planEngineeringSetup(readback.value(),{"node-1"});QVERIFY2(again.ready,qPrintable(QString::fromUtf8(QJsonDocument(again.report).toJson())));
        auto receipt=repository->operation(p.projectId,u"generate-1");QVERIFY(receipt&&receipt.value());QCOMPARE(receipt.value()->actorUserId,QString("engineer"));
        auto changed=context("generate-1");changed.requestSha256=QByteArray(64,'a');auto conflict=repository->generate(source.value(),plan,changed);QVERIFY(!conflict);QCOMPARE(conflict.error().code,DbErrorCode::Conflict);
        QFile cadExample(QFINDTESTDATA("../../contracts/screens/v1/examples/cad-floor.scene.json"));QVERIFY(cadExample.open(QIODevice::ReadOnly));
        auto cad=QJsonDocument::fromJson(cadExample.readAll()).object();cad["projectId"]=p.projectId;cad["screenId"]="cad-native";
        equipment::EquipmentDirectory directory;QVERIFY(equipment::decodeEquipmentDirectory(readback.value().directory.directoryJson,&directory));
        const auto device=directory.equipment.first();const auto pointId=device.pointBindings.first().pointId;
        auto background=cad["cadBackground"].toObject();background["stationId"]=device.stationId;background["areaId"]="";cad["cadBackground"]=background;
        auto elements=cad["elements"].toArray();for(qsizetype i=0;i<elements.size();++i){auto element=elements[i].toObject();element["equipmentId"]=device.equipmentId;if(element.contains("binding")){auto binding=element["binding"].toObject();binding["pointId"]=pointId;binding["nodeId"]="node-1";element["binding"]=binding;}elements[i]=element;}cad["elements"]=elements;
        auto screenRepository=MySqlScreenSceneRepository::connect(config,{});QVERIFY(screenRepository);
        screens::ScreenSceneRecord floor{p.projectId,QStringLiteral("draft-1"),"cad-native",1,QJsonDocument(cad).toJson(QJsonDocument::Compact)};
        auto floorSaved=screenRepository.value()->saveDraft(floor,0,readback.value().revision.rowVersion);QVERIFY2(floorSaved,floorSaved?"":qPrintable(floorSaved.error().diagnosticCode));
        auto floorRead=screenRepository.value()->find(p.projectId,u"draft-1",u"cad-native");QVERIFY(floorRead&&floorRead.value());QCOMPARE(QJsonDocument::fromJson(floorRead.value()->sceneJson).object(),cad);
        auto invalid=cad;auto invalidElements=elements;auto element=invalidElements[0].toObject();element["equipmentId"]="foreign-device";invalidElements[0]=element;invalid["elements"]=invalidElements;auto badFloor=floor;badFloor.sceneJson=QJsonDocument(invalid).toJson(QJsonDocument::Compact);
        auto rejected=screenRepository.value()->saveDraft(badFloor,1,floorSaved.value().revisionRowVersion);QVERIFY(!rejected);QCOMPARE(rejected.error().code,DbErrorCode::InvalidData);
        auto revokedScreen=screenRepository.value()->saveDraft(floor,1,floorSaved.value().revisionRowVersion,[]{return false;});QVERIFY(!revokedScreen);QCOMPARE(revokedScreen.error().code,DbErrorCode::PermissionDenied);
        floorRead=screenRepository.value()->find(p.projectId,u"draft-1",u"cad-native");QVERIFY(floorRead&&floorRead.value());QCOMPARE(floorRead.value()->rowVersion,quint64(1));
        readback=repository->snapshot(p.projectId,u"draft-1");QVERIFY(readback);QVERIFY(planEngineeringSetup(readback.value(),{"node-1"}).ready);QVERIFY(readback.value().project.activeRevisionId.isEmpty());
        auto directoryRepository=MySqlEquipmentRepository::connect(config,{});QVERIFY(directoryRepository);auto badDirectory=readback.value().directory;directory.equipment.removeFirst();badDirectory.directoryJson=equipment::encodeEquipmentDirectory(directory);badDirectory.sha256=QCryptographicHash::hash(badDirectory.directoryJson,QCryptographicHash::Sha256);
        auto removal=directoryRepository.value()->saveDraft(badDirectory,badDirectory.rowVersion,readback.value().revision.rowVersion,u"remove-located-device",u"engineer",[]{return true;});QVERIFY(!removal);QCOMPARE(removal.error().diagnosticCode,QString("EQUIPMENT_SCREEN_REFERENCED"));
        auto capture=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(capture);quint64 setups=0,receipts=0;
        PackageParticipantRegistry registry;QVERIFY(registerProductionPackageParticipants(&registry));PackageRecoveryCatalogProjector projector(registry);QString catalogError;
        auto captured=capture.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString*){
            if(!validateProductionPackagePayload(participant,bytes)||!projector.appendValidatedRecord(participant,bytes,&catalogError))return false;
            if(participant==u"project.engineeringSetups")++setups;
            if(participant==u"project.engineeringOperations")++receipts;
            return true;
        });
        QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(captured.value().sourceSchemaVersion,quint64(46));QCOMPARE(captured.value().tableCounts.size(),81);QCOMPARE(setups,quint64(1));QCOMPARE(receipts,quint64(3));
        PackageRecoveryCatalog catalog;QVERIFY2(projector.finish(46,true,&catalog,&catalogError),qPrintable(catalogError));QCOMPARE(catalog.participants.size(),project::productionPackageParticipantDescriptors().size());

    }
    void manualScreenCollisionResolutionPersists_data() {
        QTest::addColumn<QString>("choice");
        QTest::newRow("keep_manual")<<QString("keep_manual");
        QTest::newRow("use_source")<<QString("use_source");
    }
    void sceneCapacityRejectsUnreadableProjectsAndAllowsSmallerReplacements() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="capacity-project";p.name="Bounded CAD scenes";QVERIFY(projects.value()->create(p));
        auto engineering=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(engineering);QVERIFY(engineering.value()->initialize(p.projectId,u"capacity-draft",1,p.name,u"auxiliary",context("capacity-initialize")));
        auto screens=MySqlScreenSceneRepository::connect(config,{});QVERIFY(screens);
        QJsonArray elements;for(int n=0;n<2000;++n)elements.append(QJsonObject{{"id","t-"+QString::number(n)},{"kind","text"},{"x",0},{"y",0},{"width",100},{"height",20},{"rotation",0},{"layer",0},{"templateVersion",1},{"stroke","#33465f"},{"fill","none"},{"strokeWidth",0},{"text",QString(512,'A')}});
        QJsonObject scene{{"schemaVersion",1},{"projectId",p.projectId},{"screenId","cap-0"},{"name","Capacity"},{"width",1000},{"height",800},{"background","#ffffff"},{"gridSize",10},{"elements",elements},{"resources",QJsonArray{}}};
        quint64 version=1;int saved=0;bool refused=false;
        for(int n=0;n<20;++n){scene["screenId"]="cap-"+QString::number(n);screens::ScreenSceneRecord candidate{p.projectId,"capacity-draft",scene["screenId"].toString(),1,QJsonDocument(scene).toJson(QJsonDocument::Compact)};
            QVERIFY(screens::validateScreenSceneRecord(candidate));auto result=screens.value()->saveDraft(candidate,0,version);
            if(!result){QCOMPARE(result.error().code,DbErrorCode::CapacityExceeded);refused=true;break;}version=result.value().revisionRowVersion;++saved;}
        QVERIFY(refused);QVERIFY(saved>1);auto readable=screens.value()->list(p.projectId,u"capacity-draft");QVERIFY(readable);QCOMPARE(readable.value().size(),saved);
        auto snapshot=engineering.value()->snapshot(p.projectId,u"capacity-draft");QVERIFY(snapshot);QCOMPARE(snapshot.value().revision.rowVersion,version);QVERIFY(snapshot.value().project.activeRevisionId.isEmpty());
        scene["screenId"]="cap-0";scene["elements"]=QJsonArray{};screens::ScreenSceneRecord smaller{p.projectId,"capacity-draft","cap-0",1,QJsonDocument(scene).toJson(QJsonDocument::Compact)};
        QVERIFY(screens.value()->saveDraft(smaller,1,version));
    }
    void manualScreenCollisionResolutionPersists() {
        QFETCH(QString,choice);
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="engineering-test";options.backupConfirmed=true;
        QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="collision-"+choice;p.name="Manual scene project";QVERIFY(projects.value()->create(p));
        const auto revisionId=p.projectId+"-draft";
        auto connection=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(connection);auto repository=connection.takeValue();
        QVERIFY(repository->initialize(p.projectId,revisionId,1,p.name,u"auxiliary",context("collision-initialize-"+choice)));
        auto initial=repository->snapshot(p.projectId,revisionId);QVERIFY(initial);
        QVERIFY(repository->save(initial.value(),1,inputs(p.projectId),context("collision-input-"+choice)));
        auto source=repository->snapshot(p.projectId,revisionId);QVERIFY(source);const auto candidate=planEngineeringSetup(source.value(),{"node-1"});QVERIFY(candidate.ready);
        auto manual=candidate.projection.screens.first();auto scene=QJsonDocument::fromJson(manual.sceneJson).object();const QJsonValue sourceName=scene["name"];
        scene["name"]="Manual screen";scene["elements"]=QJsonArray{scene["elements"].toArray().first()};manual.sceneJson=QJsonDocument(scene).toJson(QJsonDocument::Compact);
        auto screens=MySqlScreenSceneRepository::connect(config,{});QVERIFY(screens);
        QVERIFY(screens.value()->saveDraft(manual,0,source.value().revision.rowVersion));
        source=repository->snapshot(p.projectId,revisionId);QVERIFY(source);const auto conflict=planEngineeringSetup(source.value(),{"node-1"});QVERIFY(!conflict.ready);
        auto input=QJsonDocument::fromJson(source.value().setup.setupJson).object();input["resolutions"]=QJsonObject{{"screen."+manual.screenId,choice}};
        QVERIFY(repository->save(source.value(),source.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("collision-choice-"+choice)));
        source=repository->snapshot(p.projectId,revisionId);QVERIFY(source);const auto resolved=planEngineeringSetup(source.value(),{"node-1"});QVERIFY2(resolved.ready,qPrintable(QString::fromUtf8(QJsonDocument(resolved.report).toJson())));
        QVERIFY(repository->generate(source.value(),resolved,context("collision-generate-"+choice)));
        const auto persisted=screens.value()->find(p.projectId,revisionId,manual.screenId);QVERIFY(persisted&&persisted.value());
        const auto expected=choice=="keep_manual"?scene["name"]:sourceName;
        QCOMPARE(QJsonDocument::fromJson(persisted.value()->sceneJson).object()["name"],expected);
        auto readback=repository->snapshot(p.projectId,revisionId);QVERIFY(readback);QCOMPARE(readback.value().screens.size(),2);QVERIFY(readback.value().project.activeRevisionId.isEmpty());
        input=QJsonDocument::fromJson(readback.value().setup.setupJson).object();input["resolutions"]=QJsonObject{};
        QVERIFY(repository->save(readback.value(),readback.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("collision-reimport-"+choice)));
        readback=repository->snapshot(p.projectId,revisionId);QVERIFY(readback);const auto again=planEngineeringSetup(readback.value(),{"node-1"});QVERIFY(again.ready);
        QVERIFY(repository->generate(readback.value(),again,context("collision-regenerate-"+choice)));
        const auto reimported=screens.value()->find(p.projectId,revisionId,manual.screenId);QVERIFY(reimported&&reimported.value());
        QCOMPARE(QJsonDocument::fromJson(reimported.value()->sceneJson).object()["name"],expected);
    }
    void defaultNameGroupingPersistsThroughRealRepositoryGeneration() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);auto connection=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(connection);auto repository=connection.takeValue();
        for(const bool structureOnly:{true,false}){
            const QString suffix=structureOnly?"name-structure":"name-typed";Project project;project.projectId=suffix;project.name=suffix;QVERIFY(projects.value()->create(project));
            const auto revision=suffix+"-draft";QVERIFY(repository->initialize(project.projectId,revision,1,project.name,u"auxiliary",context(suffix+"-init")));
            auto initial=repository->snapshot(project.projectId,revision);QVERIFY(initial);
            auto input=QJsonDocument::fromJson(inputs(project.projectId)).object();input["drawings"]=QJsonArray{};
            auto source=input["sources"].toArray()[0].toObject();auto file=source["files"].toArray()[0].toObject();
            const auto csv=structureOnly?QStringLiteral("RTU,名称\n1,空调适配器1#温度\n2,空调控制器1#湿度\n").toUtf8():QStringLiteral("sourcePointId,name,ioa,typeId,unit\na,空调适配器1#温度,100,36,C\nb,空调控制器1#湿度,101,36,percent\n").toUtf8();
            file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());source["files"]=QJsonArray{file};input["sources"]=QJsonArray{source};
            if(structureOnly)input["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed",suffix},{"stationName",suffix},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
            QVERIFY(repository->save(initial.value(),initial.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context(suffix+"-save")));
            auto saved=repository->snapshot(project.projectId,revision);QVERIFY(saved);
            const auto plan=structureOnly?planAuxiliaryStructure(saved.value(),{}):planEngineeringSetup(saved.value(),{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));
            QCOMPARE(plan.projection.directory.equipment.size(),1);QCOMPARE(plan.projection.directory.equipment[0].pointSlots.size(),2);
            QVERIFY(repository->generate(saved.value(),plan,context(suffix+"-generate")));
            auto readback=repository->snapshot(project.projectId,revision);QVERIFY(readback);QVERIFY(readback.value().project.activeRevisionId.isEmpty());QCOMPARE(readback.value().points.size(),structureOnly?0:2);
            equipment::EquipmentDirectory directory;QVERIFY(equipment::decodeEquipmentDirectory(readback.value().directory.directoryJson,&directory));QCOMPARE(directory.equipment.size(),1);QCOMPARE(directory.equipment[0].category,QString("environment"));
            QCOMPARE(directory.equipment[0].equipmentId,plan.projection.directory.equipment[0].equipmentId);QCOMPARE(directory.equipment[0].pointSlots[1].slotId,plan.projection.directory.equipment[0].pointSlots[1].slotId);
            const auto repeated=structureOnly?planAuxiliaryStructure(readback.value(),{}):planEngineeringSetup(readback.value(),{"node-1"});QVERIFY2(repeated.ready,qPrintable(QString::fromUtf8(QJsonDocument(repeated.report).toJson())));
            QVERIFY(repository->generate(readback.value(),repeated,context(suffix+"-regenerate")));
        }
    }

};
QTEST_GUILESS_MAIN(MySqlEngineeringTest)
#include "test_mysql_engineering.moc"
