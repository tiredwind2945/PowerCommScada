#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "../support/central_engineering_input.h"
#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlScreenSceneRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include <QFile>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QTest>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QElapsedTimer>
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/EngineeringPointBaseline.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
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
    void centralQuickGeneration100kPersistsAndReloads() {
        if(qEnvironmentVariableIntValue("POWERCOMMSCADA_ENGINEERING_COMMIT_SCALE")!=1)QSKIP("Set POWERCOMMSCADA_ENGINEERING_COMMIT_SCALE=1 for the 100k capacity test");
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="engineering-test";options.backupConfirmed=true;
        auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="central-quick-100k";p.name="Central quick capacity";QVERIFY(projects.value()->create(p));
        auto connection=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(connection);auto repository=connection.takeValue();
        QVERIFY(repository->initialize(p.projectId,u"central-quick-draft",1,p.name,u"central",context("central-quick-init")));
        auto snapshot=repository->snapshot(p.projectId,u"central-quick-draft");QVERIFY(snapshot);
        auto input=test::centralEngineeringInput(p.projectId);
        auto sources=input["sources"].toArray();
        for(qsizetype i=0;i<sources.size();++i){auto source=sources[i].toObject();source["equipmentCode"]="";source["equipmentName"]="";auto files=source["files"].toArray();auto file=files[0].toObject();file["autoRecognize"]=true;files[0]=file;source["files"]=files;sources[i]=source;}
        input["sources"]=sources;
        const auto saved=repository->save(snapshot.value(),snapshot.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("central-quick-save"));QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
        snapshot=repository->snapshot(p.projectId,u"central-quick-draft");QVERIFY(snapshot);
        QElapsedTimer timer;timer.start();auto plan=planEngineeringSetup(snapshot.value(),{"node-1"});qInfo()<<"central quick 100k plan ms"<<timer.elapsed();
        QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report.value("issues").toArray()).toJson(QJsonDocument::Compact)).left(4000)));QCOMPARE(plan.projection.points.size(),100000);
        timer.restart();const auto generated=repository->generate(snapshot.value(),plan,context("central-quick-generate"));qInfo()<<"central quick 100k generate ms"<<timer.elapsed();
        QVERIFY2(generated,generated?"":qPrintable(generated.error().diagnosticCode));
        timer.restart();const auto readback=repository->snapshot(p.projectId,u"central-quick-draft");qInfo()<<"central quick 100k reload ms"<<timer.elapsed();
        QVERIFY2(readback,readback?"":qPrintable(readback.error().diagnosticCode));QCOMPARE(readback.value().points.size(),100000);QVERIFY(readback.value().project.activeRevisionId.isEmpty());
        timer.restart();const auto again=planEngineeringSetup(readback.value(),{"node-1"});qInfo()<<"central quick 100k replan ms"<<timer.elapsed();
        QVERIFY2(again.ready,qPrintable(QString::fromUtf8(QJsonDocument(again.report.value("issues").toArray()).toJson(QJsonDocument::Compact)).left(4000)));QCOMPARE(again.projection.points.size(),100000);
    }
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
        QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(captured.value().sourceSchemaVersion,migrations.value().last().logicalVersion);QCOMPARE(captured.value().tableCounts.size(),95);QCOMPARE(setups,quint64(1));QCOMPARE(receipts,quint64(3));
        PackageRecoveryCatalog catalog;QVERIFY2(projector.finish(captured.value().sourceSchemaVersion,true,&catalog,&catalogError),qPrintable(catalogError));QCOMPARE(catalog.participants.size(),project::productionPackageParticipantDescriptors().size());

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
    void durableInspectionResumesWithoutMutatingDraftAndIsCaptured() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="inspection-project";p.name="Inspection fixture";QVERIFY(projects.value()->create(p));
        auto repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);QVERIFY(repo.value()->initialize(p.projectId,u"inspection-revision",1,p.name,u"central",context("inspection-init")));
        auto input=repo.value()->inputState(p.projectId,u"inspection-revision");QVERIFY(input);
        const auto raw=QJsonDocument(test::centralEngineeringInput(p.projectId)).toJson(QJsonDocument::Compact);
        QVERIFY(repo.value()->save(input.value(),input.value().setup.rowVersion,raw,context("inspection-input")));input=repo.value()->inputState(p.projectId,u"inspection-revision");QVERIFY(input);
        auto task=repo.value()->startInspection(input.value(),context("inspection-task"));QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));
        auto replay=repo.value()->startInspection(input.value(),context("inspection-task"));QVERIFY(replay);QCOMPARE(replay.value().rowVersion,task.value().rowVersion);
        auto wrong=context("inspection-task");wrong.actorUserId="another-actor";auto denied=repo.value()->stepInspection(p.projectId,u"inspection-task",1,false,wrong);QVERIFY(!denied);QCOMPARE(denied.error().code,DbErrorCode::PermissionDenied);
        for(int i=0;i<80;++i){
            const auto old=task.value().rowVersion;
            task=repo.value()->stepInspection(p.projectId,u"inspection-task",old,false,context("inspection-task"));QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));
            if(i==39){repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);auto read=repo.value()->inspection(p.projectId,u"inspection-task");QVERIFY(read);QVERIFY(read.value());QCOMPARE(read.value()->reports.size(),40);
                auto stale=repo.value()->stepInspection(p.projectId,u"inspection-task",old,false,context("inspection-task"));QVERIFY(!stale);QCOMPARE(stale.error().code,DbErrorCode::Conflict);}
        }
        QCOMPARE(task.value().state,QString("pending"));QVERIFY(!task.value().semanticCompleted);
        repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);
        auto interrupted=context("inspection-task");int semanticChecks=0;interrupted.authorize=[&]{return ++semanticChecks<3;};
        auto interruptedResult=repo.value()->stepInspection(p.projectId,u"inspection-task",task.value().rowVersion,false,interrupted);QVERIFY(!interruptedResult);
        auto checkpoint=repo.value()->inspection(p.projectId,u"inspection-task");QVERIFY(checkpoint);QVERIFY(checkpoint.value());QCOMPARE(checkpoint.value()->rowVersion,quint64(81));QVERIFY(!checkpoint.value()->semanticCompleted);
        auto semanticContext=context("inspection-task");semanticChecks=0;semanticContext.authorize=[&]{++semanticChecks;return true;};
        task=repo.value()->stepInspection(p.projectId,u"inspection-task",task.value().rowVersion,false,semanticContext);QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));
        QVERIFY(semanticChecks>1);QVERIFY(semanticChecks<10000);
        QCOMPARE(task.value().state,QString("completed"));QVERIFY(task.value().semanticCompleted);QCOMPARE(task.value().rowVersion,quint64(82));
        QCOMPARE(engineeringInspectionJson(task.value())["errorCount"].toInt(),0);QCOMPARE(engineeringInspectionJson(task.value())["rowCount"].toInt(),100000);
        auto staged=repo.value()->startStaging(p.projectId,u"inspection-task",context("staging-task"));QVERIFY2(staged,staged?"":qPrintable(staged.error().diagnosticCode+":"+staged.error().userMessage));
        auto invalidOwner=context("staging-task");invalidOwner.actorUserId="another-actor";
        QVERIFY(!repo.value()->stepStaging(p.projectId,u"staging-task",1,u"step",invalidOwner));
        auto revokedStage=context("staging-task");int stageChecks=0;revokedStage.authorize=[&]{return ++stageChecks<3;};
        QVERIFY(!repo.value()->stepStaging(p.projectId,u"staging-task",1,u"step",revokedStage));
        auto checkpointStage=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(checkpointStage&&checkpointStage.value());QCOMPARE(checkpointStage.value()->rowCount,0);
        int stageSteps=0;QElapsedTimer stageClock;stageClock.start();
        while(staged.value().state!="completed"){
            QVERIFY(++stageSteps<300);const auto old=staged.value().rowVersion;
            staged=repo.value()->stepStaging(p.projectId,u"staging-task",old,u"step",context("staging-task"));QVERIFY2(staged,staged?"":qPrintable(staged.error().diagnosticCode+":"+staged.error().userMessage));
            if(stageSteps==2){repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);checkpointStage=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(checkpointStage&&checkpointStage.value());QCOMPARE(checkpointStage.value()->fileIndex,0);QCOMPARE(checkpointStage.value()->rowCount,1000);QCOMPARE(checkpointStage.value()->afterSourceRow,1001);
                QVERIFY(!repo.value()->stepStaging(p.projectId,u"staging-task",old,u"step",context("staging-task")));}
        }
        qInfo()<<"100k staging elapsed ms"<<stageClock.elapsed()<<"steps"<<stageSteps;
        QCOMPARE(staged.value().rowCount,100000);QCOMPARE(staged.value().counts["added"].toInt(),100000);
        EngineeringStagingPageQuery decisionPage;decisionPage.expectedVersion=staged.value().rowVersion;decisionPage.limit=1;auto chosen=repo.value()->stagingPage(p.projectId,u"staging-task",decisionPage);QVERIFY(chosen);staged=repo.value()->decideStaging(p.projectId,u"staging-task",staged.value().rowVersion,chosen.value().rows[0].toObject()["pointId"].toString(),u"use_source",{},context("staging-task"));QVERIFY(staged);
        QElapsedTimer reviewClock;reviewClock.start();staged=repo.value()->reviewStaging(p.projectId,u"staging-task",staged.value().rowVersion,context("staging-task"));QVERIFY2(staged,staged?"":qPrintable(staged.error().diagnosticCode+":"+staged.error().userMessage));qInfo()<<"100k review elapsed ms"<<reviewClock.elapsed();QCOMPARE(staged.value().reviewPlan["pointCount"].toInt(),100000);QCOMPARE(staged.value().reviewPlan["readyForGeneration"],QJsonValue(true));QCOMPARE(staged.value().reviewPlan["generationEligible"],QJsonValue(false));
        repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);checkpointStage=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(checkpointStage&&checkpointStage.value());QCOMPARE(checkpointStage.value()->reviewPlan,staged.value().reviewPlan);
        const auto beforePrepare=staged.value().rowVersion;
        auto deniedPrepare=context("staging-task");deniedPrepare.actorUserId="another-actor";QVERIFY(!repo.value()->prepareStaging(p.projectId,u"staging-task",beforePrepare,deniedPrepare));
        int prepareChecks=0;auto revokedPrepare=context("staging-task");revokedPrepare.authorize=[&]{return ++prepareChecks<4;};auto prepareDenied=repo.value()->prepareStaging(p.projectId,u"staging-task",beforePrepare,revokedPrepare);QVERIFY(!prepareDenied);QCOMPARE(prepareDenied.error().code,DbErrorCode::PermissionDenied);
        checkpointStage=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(checkpointStage&&checkpointStage.value());QCOMPARE(checkpointStage.value()->rowVersion,beforePrepare);QVERIFY(checkpointStage.value()->preparation.isEmpty());
        QElapsedTimer prepareClock;prepareClock.start();int prepareSteps=0;
        do{const auto old=staged.value().rowVersion;staged=repo.value()->prepareStaging(p.projectId,u"staging-task",old,context("staging-task"));QVERIFY2(staged,staged?"":qPrintable(staged.error().diagnosticCode+":"+staged.error().userMessage));++prepareSteps;QCOMPARE(staged.value().preparation["afterRow"].toInt(),qMin(prepareSteps*500,100000));
            if(prepareSteps==1){QVERIFY(!repo.value()->prepareStaging(p.projectId,u"staging-task",old,context("staging-task")));QVERIFY(!repo.value()->reviewStaging(p.projectId,u"staging-task",staged.value().rowVersion,context("staging-task")));QVERIFY(!repo.value()->decideStaging(p.projectId,u"staging-task",staged.value().rowVersion,chosen.value().rows[0].toObject()["pointId"].toString(),u"keep_current",{},context("staging-task")));repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);checkpointStage=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(checkpointStage&&checkpointStage.value());QCOMPARE(checkpointStage.value()->preparation,staged.value().preparation);}
        }while(staged.value().preparation["state"]=="preparing");
        QCOMPARE(prepareSteps,200);QCOMPARE(staged.value().preparation["pointCount"].toInt(),100000);QCOMPARE(staged.value().preparation["sourceSha256"],staged.value().reviewPlan["contentSha256"]);qInfo()<<"100k preparation steps"<<prepareSteps<<"elapsed ms"<<prepareClock.elapsed();QVERIFY(!repo.value()->prepareStaging(p.projectId,u"staging-task",staged.value().rowVersion,context("staging-task")));
        auto stagedReplay=repo.value()->startStaging(p.projectId,u"inspection-task",context("staging-task"));QVERIFY(stagedReplay);QCOMPARE(stagedReplay.value().rowVersion,staged.value().rowVersion);
        const auto beforeVerify=staged.value().rowVersion;auto revokedVerify=context("staging-task");int verifyChecks=0;revokedVerify.authorize=[&]{return ++verifyChecks<30;};auto deniedVerify=repo.value()->verifyStaging(p.projectId,u"staging-task",beforeVerify,revokedVerify);QVERIFY(!deniedVerify);QCOMPARE(deniedVerify.error().code,DbErrorCode::PermissionDenied);auto originalVerify=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(originalVerify&&originalVerify.value());QCOMPARE(originalVerify.value()->rowVersion,beforeVerify);QVERIFY(originalVerify.value()->verification.isEmpty());
        QElapsedTimer verifyClock;verifyClock.start();staged=repo.value()->verifyStaging(p.projectId,u"staging-task",beforeVerify,context("staging-task"));QVERIFY2(staged,staged?"":qPrintable(staged.error().diagnosticCode));QCOMPARE(staged.value().verification["pointCount"].toInt(),100000);QCOMPARE(staged.value().verification["draftCommitted"],QJsonValue(false));qInfo()<<"100k whole preparation verification elapsed ms"<<verifyClock.elapsed();QVERIFY(!repo.value()->verifyStaging(p.projectId,u"staging-task",beforeVerify,context("staging-task")));repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);originalVerify=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(originalVerify&&originalVerify.value());QCOMPARE(originalVerify.value()->verification,staged.value().verification);
        if(qEnvironmentVariableIntValue("POWERCOMMSCADA_ENGINEERING_COMMIT_SCALE")==1) {
            const auto firstId=chosen.value().rows.first().toObject()["pointId"].toString();
            const auto expected=staged.value().rowVersion;
            auto revokedCommit=context("staging-task");int authCalls=0;revokedCommit.authorize=[&]{return ++authCalls<30;};
            QVERIFY(!repo.value()->commitStaging(p.projectId,u"staging-task",expected,revokedCommit));
            const QString sqlName="central-large-commit";auto db=QSqlDatabase::addDatabase("QMYSQL",sqlName);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());
            {
                QSqlQuery sql(db);
                // Fail only after point and baseline batches have all been written.
                QVERIFY(sql.exec("CREATE TRIGGER reject_large_commit BEFORE UPDATE ON project_engineering_staging_tasks FOR EACH ROW BEGIN IF JSON_CONTAINS_PATH(CONVERT(NEW.record_json USING utf8mb4),'one','$.commit') THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated final receipt failure'; END IF; END"));
                QElapsedTimer timer;timer.start();auto measured=context("staging-task");int checkpoints=0;
                measured.authorize=[&]{if(++checkpoints%500==0)qInfo()<<"100k commit checkpoint"<<checkpoints<<"ms"<<timer.elapsed();return true;};
                auto failed=repo.value()->commitStaging(p.projectId,u"staging-task",expected,measured);
                QVERIFY(!failed);qInfo()<<"100k late rollback ms"<<timer.elapsed()<<"diagnostic"<<failed.error().diagnosticCode;QCOMPARE(failed.error().diagnosticCode,QString("QMYSQL:1644"));QVERIFY(sql.exec("DROP TRIGGER reject_large_commit"));
                QVERIFY(sql.exec("SELECT row_version FROM projects WHERE project_id='inspection-project' FOR UPDATE"));QVERIFY(sql.next());sql.finish();
                // Rollback can invalidate a timed-out connection; query the original
                // task and draft through a fresh repository, as the HTTP path does.
                repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);
                auto unchanged=repo.value()->inputState(p.projectId,u"inspection-revision");QVERIFY2(unchanged,unchanged?"":qPrintable(unchanged.error().diagnosticCode));QCOMPARE(unchanged.value().pointCount,0);QCOMPARE(unchanged.value().revision.rowVersion,input.value().revision.rowVersion);
                QVERIFY(sql.exec("SELECT COUNT(*) FROM project_engineering_point_baselines WHERE revision_id='inspection-revision'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
                timer.restart();checkpoints=0;measured.authorize=[&]{if(++checkpoints%500==0)qInfo()<<"100k commit checkpoint"<<checkpoints<<"ms"<<timer.elapsed();return timer.elapsed()<240000;};staged=repo.value()->commitStaging(p.projectId,u"staging-task",expected,measured);
                QVERIFY2(staged,staged?"":qPrintable(staged.error().diagnosticCode+":"+staged.error().userMessage));qInfo()<<"100k atomic commit ms"<<timer.elapsed();
                QVERIFY(!repo.value()->commitStaging(p.projectId,u"staging-task",expected,context("staging-task")));
                repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);auto receipt=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(receipt&&receipt.value());QCOMPARE(receipt.value()->commit,staged.value().commit);
                auto committed=repo.value()->inputState(p.projectId,u"inspection-revision");QVERIFY(committed);QCOMPARE(committed.value().pointCount,100000);QCOMPARE(committed.value().channelCount,80);QCOMPARE(committed.value().revision.rowVersion,input.value().revision.rowVersion+1);QVERIFY(committed.value().project.activeRevisionId.isEmpty());
                const auto generated=QJsonDocument::fromJson(committed.value().setup.setupJson).object()["generated"].toObject();QCOMPARE(generated["pointStorage"].toObject()["count"].toInt(),100000);QVERIFY(generated["points"].toObject().isEmpty());QVERIFY(!repo.value()->snapshot(p.projectId,u"inspection-revision"));
                auto captureRepo=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(captureRepo);
                // Capture is streaming; full restore catalog capacity is a separate
                // gate (64 MiB default, 256 MiB hard maximum), not raised here.
                int baselineRows=0,assignmentSegments=0;QSet<QString> capturedPoints,baselinePoints,assignmentPoints;QHash<QString,QString> baselineOwners;QString sinkDiagnostic;
                PackageSnapshotOptions options;options.timeoutMilliseconds=600000;
                timer.restart();auto captured=captureRepo.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString *error){
                    if(!validateProductionPackagePayload(participant,bytes)){sinkDiagnostic=participant.toString();return false;}
                    if(participant==u"project.logicalPoints") {const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();if(o["revisionId"]=="inspection-revision")capturedPoints.insert(o["pointId"].toString());}
                    if(participant==u"project.engineeringPointBaselines") {
                        ++baselineRows;EngineeringPointBaseline decoded;
                        if(!EngineeringPointBaselinePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&decoded,error)){sinkDiagnostic=*error;return false;}
                        const auto origin=decoded.origin;const auto devices=generated["equipment"].toObject();
                        if(decoded.revisionId!="inspection-revision"||baselinePoints.contains(decoded.pointId)||baselineRows>100000
                            ||!generated["channels"].toObject().contains(origin["channelId"].toString())
                            ||!devices.contains(origin["equipmentId"].toString())||devices[origin["equipmentId"].toString()].toObject()["stationId"]!=origin["stationId"]) {sinkDiagnostic="BASELINE_REFERENCE_MISMATCH";return false;}
                        baselinePoints.insert(decoded.pointId);baselineOwners[decoded.pointId]=origin["equipmentId"].toString();
                    }
                    if(participant==u"equipment.pointAssignments"&&QJsonDocument::fromJson(bytes.toByteArray()).object()["recordType"]=="pointAssignmentsSegment") {
                        PointAssignmentSegment segment;if(!PointAssignmentSegmentPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&segment,error)){sinkDiagnostic=*error;return false;}
                        if(segment.record.revisionId!="inspection-revision"||segment.totalCount!=100000||segment.index!=assignmentSegments++){sinkDiagnostic="ASSIGNMENT_SEGMENT_MISMATCH";return false;}
                        for(const auto &row:segment.record.assignments) {if(assignmentPoints.contains(row.pointId)||row.ownerType!="equipment"||baselineOwners.value(row.pointId)!=row.ownerId){sinkDiagnostic="ASSIGNMENT_OWNER_MISMATCH";return false;}assignmentPoints.insert(row.pointId);}
                    }
                    return true;
                },options);
                QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode+":"+sinkDiagnostic));QCOMPARE(baselineRows,100000);QCOMPARE(baselinePoints,capturedPoints);QCOMPARE(assignmentPoints,capturedPoints);QCOMPARE(assignmentSegments,200);
                qInfo()<<"100k streaming backup ms"<<timer.elapsed()<<"baseline records"<<baselineRows;
                // A fresh inspection/parse must find the persisted source baseline,
                // independently of the old staged rows. Preserve a manual value.
                sql.prepare("UPDATE logical_points SET point_name='manual preserved',row_version=row_version+1 WHERE revision_id='inspection-revision' AND point_id=?");sql.addBindValue(firstId);QVERIFY(sql.exec());
                auto inspection=repo.value()->startInspection(committed.value(),context("large-repeat-inspect"));QVERIFY(inspection);
                while(inspection.value().state!="completed"){inspection=repo.value()->stepInspection(p.projectId,u"large-repeat-inspect",inspection.value().rowVersion,false,context("large-repeat-inspect"));QVERIFY(inspection);}
                auto repeated=repo.value()->startStaging(p.projectId,u"large-repeat-inspect",context("large-repeat-stage"));QVERIFY(repeated);
                repeated=repo.value()->stepStaging(p.projectId,u"large-repeat-stage",repeated.value().rowVersion,u"step",context("large-repeat-stage"));QVERIFY2(repeated,repeated?"":qPrintable(repeated.error().diagnosticCode));
                QCOMPARE(repeated.value().counts["unchanged"].toInt(),500);QCOMPARE(repeated.value().counts["conflict"].toInt(),0);
                // Draft inheritance copies per-point evidence, not staging tasks.
                QVERIFY(sql.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='inspection-revision'"));
                QVERIFY(sql.exec("UPDATE projects SET active_revision_id='inspection-revision',row_version=row_version+1 WHERE project_id='inspection-project'"));
                auto revisions=MySqlProjectRevisionRepository::connect(config,{});QVERIFY(revisions);auto currentProject=projects.value()->findById(p.projectId);QVERIFY(currentProject&&currentProject.value());
                ProjectRevision draft;draft.projectId=p.projectId;draft.revisionId="large-inherited-draft";draft.basedOnRevisionId="inspection-revision";
                auto inherited=revisions.value()->createDraft(draft,currentProject.value()->rowVersion,committed.value().revision.rowVersion);QVERIFY2(inherited,inherited?"":qPrintable(inherited.error().diagnosticCode));
                QVERIFY(sql.exec("SELECT COUNT(*) FROM project_engineering_point_baselines WHERE revision_id='large-inherited-draft'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),100000);
            }
            db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase(sqlName);return;
        }
        EngineeringStagingPageQuery filter;filter.expectedVersion=staged.value().rowVersion;filter.limit=100;
        auto page=repo.value()->stagingPage(p.projectId,u"staging-task",filter);QVERIFY2(page,page?"":qPrintable(page.error().diagnosticCode));QCOMPARE(page.value().total,100000);QCOMPARE(page.value().rows.size(),100);QCOMPARE(page.value().nextAfterRow,100);QVERIFY(page.value().rows[0].toObject().contains("prepared"));
        const auto firstId=page.value().rows[0].toObject()["pointId"].toString();filter.afterRow=99900;page=repo.value()->stagingPage(p.projectId,u"staging-task",filter);QVERIFY(page);QCOMPARE(page.value().rows.size(),100);QCOMPARE(page.value().nextAfterRow,0);
        filter.afterRow=0;filter.text="Signal 1249";filter.status="added";filter.limit=17;QSet<QString> found;
        do{page=repo.value()->stagingPage(p.projectId,u"staging-task",filter);QVERIFY(page);QCOMPARE(page.value().total,80);for(const auto &v:page.value().rows){const auto id=v.toObject()["pointId"].toString();QVERIFY(!found.contains(id));found.insert(id);}filter.afterRow=page.value().nextAfterRow;}while(filter.afterRow);QCOMPARE(found.size(),80);
        auto partial=repo.value()->startStaging(p.projectId,u"inspection-task",context("staging-partial"));QVERIFY(partial);
        partial=repo.value()->stepStaging(p.projectId,u"staging-partial",partial.value().rowVersion,u"step",context("staging-partial"));QVERIFY(partial);
        partial=repo.value()->stepStaging(p.projectId,u"staging-partial",partial.value().rowVersion,u"cancel",context("staging-partial"));QVERIFY(partial);QCOMPARE(partial.value().rowCount,500);
        EngineeringStagingPageQuery partialQuery;partialQuery.expectedVersion=partial.value().rowVersion;
        auto partialPage=repo.value()->stagingPage(p.projectId,u"staging-partial",partialQuery);QVERIFY(partialPage);QCOMPARE(partialPage.value().rows[0].toObject()["pointId"].toString(),firstId);
        partial=repo.value()->stepStaging(p.projectId,u"staging-partial",partial.value().rowVersion,u"purge",context("staging-partial"));QVERIFY(partial);QCOMPARE(partial.value().state,QString("purged"));QCOMPARE(partial.value().rowCount,0);
        auto unchanged=repo.value()->inputState(p.projectId,u"inspection-revision");QVERIFY2(unchanged,unchanged?"":qPrintable(unchanged.error().diagnosticCode));QCOMPARE(unchanged.value().revision.rowVersion,input.value().revision.rowVersion);QCOMPARE(unchanged.value().pointCount,0);QVERIFY(unchanged.value().project.activeRevisionId.isEmpty());
        auto pending=repo.value()->startInspection(input.value(),context("inspection-stale-task"));QVERIFY(pending);
        auto revoked=context("inspection-stale-task");int checks=0;revoked.authorize=[&]{return ++checks<3;};
        auto refused=repo.value()->stepInspection(p.projectId,u"inspection-stale-task",1,false,revoked);QVERIFY(!refused);QCOMPARE(refused.error().code,DbErrorCode::PermissionDenied);
        auto retained=repo.value()->inspection(p.projectId,u"inspection-stale-task");QVERIFY(retained);QVERIFY(retained.value());QCOMPARE(retained.value()->reports.size(),0);
        QVERIFY(repo.value()->save(input.value(),input.value().setup.rowVersion,raw,context("inspection-resave")));
        QVERIFY(!repo.value()->stagingPage(p.projectId,u"staging-task",filter));
        checkpointStage=repo.value()->staging(p.projectId,u"staging-task");QVERIFY(checkpointStage&&checkpointStage.value());QVERIFY(!checkpointStage.value()->reviewPlan.isEmpty());QCOMPARE(checkpointStage.value()->preparation["state"],QJsonValue("completed"));QVERIFY(!repo.value()->prepareStaging(p.projectId,u"staging-task",checkpointStage.value()->rowVersion,context("staging-task")));
        refused=repo.value()->stepInspection(p.projectId,u"inspection-stale-task",1,false,context("inspection-stale-task"));QVERIFY(!refused);QCOMPARE(refused.error().code,DbErrorCode::Conflict);
        auto cancelled=repo.value()->stepInspection(p.projectId,u"inspection-stale-task",1,true,context("inspection-stale-task"));QVERIFY(cancelled);QCOMPARE(cancelled.value().state,QString("cancelled"));
        auto captureRepo=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(captureRepo);int capturedTasks=0,capturedRows=0,capturedStaging=0;project::PackageParticipantRegistry registry;QVERIFY(registerProductionPackageParticipants(&registry));PackageRecoveryCatalogProjector projector(registry),missingRowProjector(registry);
        auto capture=captureRepo.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString *error){if(participant==u"project.engineeringStagedRows")++capturedRows;if(!(participant==u"project.engineeringStagedRows"&&capturedRows==1)&&!missingRowProjector.appendValidatedRecord(participant,bytes,error))return false;if(participant==u"project.engineeringStagingTasks")++capturedStaging;if(participant==u"project.engineeringInspections"){++capturedTasks;std::optional<EngineeringInspectionTask> t;if(!EngineeringInspectionPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&t,error)||!t)return false;}return projector.appendValidatedRecord(participant,bytes,error);});
        QVERIFY2(capture,capture?"":qPrintable(capture.error().diagnosticCode));QCOMPARE(capturedTasks,2);QCOMPARE(capturedRows,100000);QCOMPARE(capturedStaging,2);PackageRecoveryCatalog catalog;QString error;QVERIFY2(projector.finish(capture.value().sourceSchemaVersion,true,&catalog,&error),qPrintable(error));QVERIFY(!missingRowProjector.finish(49,true,&catalog,&error));QCOMPARE(error,QString("RECOVERY_STAGING_ROWS_MISSING"));
    }
    void externalBaselinePreservesManualChangesAndExplicitRemoval() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        const QString project="external-baseline-project",revision="external-baseline-revision";
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId=project;p.name="External baseline regression";QVERIFY(projects.value()->create(p));
        auto repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);QVERIFY(repo.value()->initialize(project,revision,1,p.name,u"central",context("external-init")));
        auto input=test::centralEngineeringInput(project,2);input["sources"]=QJsonArray{input["sources"].toArray().first()};
        auto state=repo.value()->inputState(project,revision);QVERIFY(state);QVERIFY(repo.value()->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("external-save")));
        auto stage=[&](const QString &tag)->DbResult<EngineeringStagingTask>{
            auto state=repo.value()->inputState(project,revision);if(!state)return DbResult<EngineeringStagingTask>::failure(state.error());
            const auto inspectId=tag+"-inspect";auto inspection=repo.value()->startInspection(state.value(),context(inspectId));if(!inspection)return DbResult<EngineeringStagingTask>::failure(inspection.error());
            while(inspection.value().state!="completed"){inspection=repo.value()->stepInspection(project,inspectId,inspection.value().rowVersion,false,context(inspectId));if(!inspection)return DbResult<EngineeringStagingTask>::failure(inspection.error());}
            auto t=repo.value()->startStaging(project,inspectId,context(tag));if(!t)return t;
            while(t.value().state!="completed"){t=repo.value()->stepStaging(project,tag,t.value().rowVersion,u"step",context(tag));if(!t)return t;}return t;
        };
        auto commit=[&](EngineeringStagingTask task)->DbResult<EngineeringStagingTask>{
            auto t=repo.value()->reviewStaging(project,task.taskId,task.rowVersion,context(task.taskId));if(!t)return t;
            do{t=repo.value()->prepareStaging(project,task.taskId,t.value().rowVersion,context(task.taskId));if(!t)return t;}while(t.value().preparation["state"]!="completed");
            t=repo.value()->verifyStaging(project,task.taskId,t.value().rowVersion,context(task.taskId));if(!t)return t;
            return repo.value()->commitStaging(project,task.taskId,t.value().rowVersion,context(task.taskId));
        };
        auto legacy=stage("external-legacy");QVERIFY(legacy);legacy=commit(legacy.value());QVERIFY2(legacy,legacy?"":qPrintable(legacy.error().diagnosticCode));
        state=repo.value()->inputState(project,revision);QVERIFY(state);
        const auto legacyGenerated=QJsonDocument::fromJson(state.value().setup.setupJson).object()["generated"].toObject();
        QCOMPARE(legacyGenerated["points"].toObject().size(),2);QVERIFY(!legacyGenerated.contains("pointStorage"));
        input=test::centralEngineeringInput(project,2100);input["sources"]=QJsonArray{input["sources"].toArray().first()};input["generated"]=legacyGenerated;
        QVERIFY(repo.value()->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("external-expand")));
        auto first=stage("external-first");QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));first=commit(first.value());QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));
        do{first=repo.value()->stepStaging(project,u"external-first",first.value().rowVersion,u"purge",context("external-first"));QVERIFY(first);}while(first.value().state!="purged");QVERIFY(!first.value().commit.isEmpty());
        const QString connection="external-baseline-test";auto db=QSqlDatabase::addDatabase("QMYSQL",connection);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());
        {
            QSqlQuery sql(db);QVERIFY(sql.exec("UPDATE logical_points SET point_name='Manual signal',row_version=row_version+1 WHERE revision_id='external-baseline-revision' AND point_name='Signal 0'"));
            state=repo.value()->inputState(project,revision);QVERIFY(state);input=QJsonDocument::fromJson(state.value().setup.setupJson).object();auto source=input["sources"].toArray().first().toObject(),file=source["files"].toArray().first().toObject();
            auto csv=QByteArray::fromBase64(file["contentBase64"].toString().toLatin1());csv.replace("p1,Signal 1,","p1,Changed signal,");csv.replace("p2099,Signal 2099,single_point,2099,1\n","");file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());source["files"]=QJsonArray{file};input["sources"]=QJsonArray{source};QVERIFY(repo.value()->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("external-resave")));
            auto second=stage("external-second");QVERIFY2(second,second?"":qPrintable(second.error().diagnosticCode));QCOMPARE(second.value().counts["conflict"].toInt(),0);QCOMPARE(second.value().counts["modified"].toInt(),1);QCOMPARE(second.value().counts["source_removed"].toInt(),1);
            second=commit(second.value());QVERIFY2(second,second?"":qPrintable(second.error().diagnosticCode+":"+second.error().userMessage));
            QVERIFY(sql.exec("SELECT COUNT(*) FROM logical_points WHERE revision_id='external-baseline-revision' AND point_name IN ('Manual signal','Changed signal','Signal 2099')"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),3);sql.finish();
            auto third=stage("external-third");QVERIFY(third);EngineeringStagingPageQuery filter;filter.expectedVersion=third.value().rowVersion;filter.status="source_removed";auto page=repo.value()->stagingPage(project,u"external-third",filter);QVERIFY(page);QCOMPARE(page.value().rows.size(),1);
            third=repo.value()->decideStaging(project,u"external-third",third.value().rowVersion,page.value().rows.first().toObject()["pointId"].toString(),u"delete",{},context("external-third"));QVERIFY(third);third=commit(third.value());QVERIFY2(third,third?"":qPrintable(third.error().diagnosticCode));
            state=repo.value()->inputState(project,revision);QVERIFY(state);QCOMPARE(state.value().pointCount,2099);QVERIFY(state.value().project.activeRevisionId.isEmpty());
            QVERIFY(sql.exec("SELECT COUNT(*) FROM project_engineering_point_baselines WHERE revision_id='external-baseline-revision'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),2099);sql.finish();
            auto captureRepo=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(captureRepo);PackageParticipantRegistry registry;QVERIFY(registerProductionPackageParticipants(&registry));PackageRecoveryCatalogProjector projector(registry),missing(registry);int records=0;
            auto captured=captureRepo.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString *why){
                if(participant==u"project.engineeringPointBaselines")++records;
                if(!(participant==u"project.engineeringPointBaselines"&&records==1)&&!missing.appendValidatedRecord(participant,bytes,why))return false;
                return projector.appendValidatedRecord(participant,bytes,why);
            });QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(records,2099);PackageRecoveryCatalog catalog;QString why;QVERIFY2(projector.finish(53,true,&catalog,&why),qPrintable(why));qInfo()<<"backup catalog entities"<<catalog.entities.size()<<"references"<<catalog.references.size()<<"metadata estimate"<<packageRecoveryCatalogMetadataSizeEstimate(catalog);QVERIFY(!missing.finish(53,true,&catalog,&why));QCOMPARE(why,QString("RECOVERY_BASELINE_ROWS_MISSING"));
        }
        db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase(connection);
    }
    void stagedFirstDraftCommitsTwoStations() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="staged-first-project";p.name="Two station first commit";QVERIFY(projects.value()->create(p));auto repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);QVERIFY(repo.value()->initialize(p.projectId,u"staged-first-draft",1,p.name,u"central",context("first-init")));
        auto input=test::centralEngineeringInput(p.projectId,2);auto all=input["sources"].toArray();input["sources"]=QJsonArray{all[0],all[40]};auto state=repo.value()->inputState(p.projectId,u"staged-first-draft");QVERIFY(state);QVERIFY(repo.value()->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("first-input")));state=repo.value()->inputState(p.projectId,u"staged-first-draft");QVERIFY(state);
        auto inspect=repo.value()->startInspection(state.value(),context("first-inspection"));QVERIFY(inspect);for(int i=0;i<3;++i){inspect=repo.value()->stepInspection(p.projectId,u"first-inspection",inspect.value().rowVersion,false,context("first-inspection"));QVERIFY(inspect);}
        auto t=repo.value()->startStaging(p.projectId,u"first-inspection",context("first-stage"));QVERIFY(t);for(int i=0;i<3;++i){t=repo.value()->stepStaging(p.projectId,u"first-stage",t.value().rowVersion,u"step",context("first-stage"));QVERIFY(t);}
        t=repo.value()->reviewStaging(p.projectId,u"first-stage",t.value().rowVersion,context("first-stage"));QVERIFY(t);QVERIFY(t.value().reviewPlan["readyForGeneration"].toBool());
        t=repo.value()->prepareStaging(p.projectId,u"first-stage",t.value().rowVersion,context("first-stage"));QVERIFY(t);t=repo.value()->verifyStaging(p.projectId,u"first-stage",t.value().rowVersion,context("first-stage"));QVERIFY(t);
        t=repo.value()->commitStaging(p.projectId,u"first-stage",t.value().rowVersion,context("first-stage"));QVERIFY2(t,t?"":qPrintable(t.error().diagnosticCode+":"+t.error().userMessage));
        auto draft=repo.value()->snapshot(p.projectId,u"staged-first-draft");QVERIFY(draft);QCOMPARE(draft.value().points.size(),4);for(const auto &point:draft.value().points)QVERIFY(!point.historyPolicy);QCOMPARE(draft.value().channels.size(),2);for(const auto &channel:draft.value().channels)QVERIFY(channel.enabled);equipment::EquipmentDirectory directory;QVERIFY(equipment::decodeEquipmentDirectory(draft.value().directory.directoryJson,&directory));QCOMPARE(directory.stations.size(),2);QCOMPARE(directory.equipment.size(),2);QVERIFY(draft.value().project.activeRevisionId.isEmpty());
        auto captureRepo=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(captureRepo);bool capturedCommit=false;auto capture=captureRepo.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString*){if(participant==u"project.engineeringStagingTasks"){EngineeringStagingTask task;if(!decodeEngineeringStaging(bytes,&task))return false;capturedCommit|=task.projectId==p.projectId&&!task.commit.isEmpty();}return validateProductionPackagePayload(participant,bytes);});QVERIFY2(capture,capture?"":qPrintable(capture.error().diagnosticCode));QVERIFY(capturedCommit);
    }
    void stagingDiffReadsExistingDraftAndPreservesManualAndRemovedPoints() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project project;project.projectId="staging-diff-project";project.name="Difference fixture";QVERIFY(projects.value()->create(project));
        auto repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);QVERIFY(repo.value()->initialize(project.projectId,u"staging-diff-revision",1,project.name,u"central",context("diff-init")));
        auto input=QJsonDocument::fromJson(inputs(project.projectId)).object();input["scheme"]="central";input["drawings"]=QJsonArray{};
        auto replace=[&](const QByteArray &csv){auto source=input["sources"].toArray()[0].toObject();auto file=source["files"].toArray()[0].toObject();file["contentBase64"]=QString::fromLatin1(csv.toBase64());file["sha256"]=QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex());source["files"]=QJsonArray{file};input["sources"]=QJsonArray{source};};
        const QByteArray header="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,category\n";
        replace(header+"a,A,analog,100,13,C,env,environment\nb,B,analog,101,13,C,env,environment\nc,C,analog,102,13,C,env,environment\nd,D,analog,103,13,C,env,environment\ne,E,analog,104,13,C,env,environment\n");
        auto state=repo.value()->snapshot(project.projectId,u"staging-diff-revision");QVERIFY(state);QVERIFY(repo.value()->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("diff-save")));
        state=repo.value()->snapshot(project.projectId,u"staging-diff-revision");QVERIFY(state);auto plan=planEngineeringSetup(state.value(),{"node-1"});QVERIFY2(plan.ready,qPrintable(QString::fromUtf8(QJsonDocument(plan.report).toJson())));const auto originalPlan=plan;QVERIFY(repo.value()->generate(state.value(),plan,context("diff-generate")));
        auto points=MySqlLogicalPointRepository::connect(config,{});QVERIFY(points);
        for(const auto name:{"B","C"}){state=repo.value()->snapshot(project.projectId,u"staging-diff-revision");QVERIFY(state);auto found=std::find_if(state.value().points.begin(),state.value().points.end(),[&](const auto &point){return point.name==name;});QVERIFY(found!=state.value().points.end());QVERIFY(!found->historyPolicy);auto point=*found;point.name+=" manual";if(point.name=="B manual"){history::HistoryRecordPolicy policy;policy.periodicMillis=30000;point.historyPolicy=policy;}QVERIFY(points.value()->updateInDraft(point,state.value().revision.rowVersion,point.rowVersion));}
        state=repo.value()->snapshot(project.projectId,u"staging-diff-revision");QVERIFY(state);input=QJsonDocument::fromJson(state.value().setup.setupJson).object();
        replace(header+"a,A,analog,100,13,C,env,environment\nb,B,analog,101,13,C,env,environment\nc,C source,analog,102,13,C,env,environment\nd,D source,analog,103,13,C,env,environment\nf,F,analog,105,13,C,env,environment\n");
        QVERIFY(repo.value()->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("diff-resave")));
        auto saved=repo.value()->inputState(project.projectId,u"staging-diff-revision");QVERIFY(saved);auto inspect=repo.value()->startInspection(saved.value(),context("diff-inspect"));QVERIFY(inspect);
        for(int i=0;i<2;++i){inspect=repo.value()->stepInspection(project.projectId,u"diff-inspect",inspect.value().rowVersion,false,context("diff-inspect"));QVERIFY(inspect);}QCOMPARE(engineeringInspectionJson(inspect.value())["errorCount"].toInt(),0);
        auto task=repo.value()->startStaging(project.projectId,u"diff-inspect",context("diff-stage"));QVERIFY(task);
        for(int i=0;i<2;++i){task=repo.value()->stepStaging(project.projectId,u"diff-stage",task.value().rowVersion,u"step",context("diff-stage"));QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));}
        QCOMPARE(task.value().state,QString("completed"));QCOMPARE(task.value().rowCount,6);QCOMPARE(task.value().counts,QJsonObject({{"added",1},{"modified",1},{"unchanged",2},{"conflict",1},{"source_removed",1}}));
        EngineeringStagingPageQuery q;q.expectedVersion=task.value().rowVersion;auto page=repo.value()->stagingPage(project.projectId,u"diff-stage",q);QVERIFY(page);QSet<QString> reasons;for(const auto &v:page.value().rows)reasons.insert(v.toObject()["reason"].toString());QCOMPARE(reasons,QSet<QString>({"NEW","SAME","SOURCE_CHANGED","MANUAL_PRESERVED","BOTH_CHANGED","SOURCE_REMOVED"}));
        QMap<QString,QString> ids;for(const auto &v:page.value().rows)ids[v.toObject()["reason"].toString()]=v.toObject()["pointId"].toString();
        auto owners=repo.value()->stagingOwners(project.projectId,u"diff-stage",task.value().rowVersion);QVERIFY(owners);QVERIFY(!owners.value().isEmpty());
        auto review=[&](){return repo.value()->reviewStaging(project.projectId,u"diff-stage",task.value().rowVersion,context("diff-stage"));};
        task=review();QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));QVERIFY(!task.value().reviewPlan["readyForGeneration"].toBool());QCOMPARE(task.value().reviewPlan["counts"].toObject()["unresolved"].toInt(),1);
        const auto before=task.value().rowVersion;auto revoked=context("diff-stage");revoked.authorize=[] {return false;};QVERIFY(!repo.value()->decideStaging(project.projectId,u"diff-stage",before,ids["BOTH_CHANGED"],u"keep_current",{},revoked));
        auto wrong=context("diff-stage");wrong.actorUserId="other";QVERIFY(!repo.value()->reviewStaging(project.projectId,u"diff-stage",before,wrong));
        QVERIFY(!repo.value()->decideStaging(project.projectId,u"diff-stage",before,ids["NEW"],u"delete",{},context("diff-stage")));
        task=repo.value()->decideStaging(project.projectId,u"diff-stage",before,ids["BOTH_CHANGED"],u"keep_current",{},context("diff-stage"));QVERIFY(task);QVERIFY(task.value().reviewPlan.isEmpty());
        QVERIFY(!repo.value()->decideStaging(project.projectId,u"diff-stage",before,ids["BOTH_CHANGED"],u"use_source",{},context("diff-stage")));
        repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);q.expectedVersion=task.value().rowVersion;page=repo.value()->stagingPage(project.projectId,u"diff-stage",q);QVERIFY(page);bool persisted=false;for(const auto &v:page.value().rows)if(v.toObject()["reason"]=="BOTH_CHANGED")persisted=v.toObject()["decision"].toObject()["choice"]=="keep_current";QVERIFY(persisted);
        task=review();QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));QVERIFY2(task.value().reviewPlan["readyForGeneration"].toBool(),qPrintable(QString::fromUtf8(QJsonDocument(task.value().reviewPlan).toJson())));QCOMPARE(task.value().reviewPlan["pointCount"].toInt(),6);
        task=repo.value()->decideStaging(project.projectId,u"diff-stage",task.value().rowVersion,ids["SOURCE_REMOVED"],u"delete",{},context("diff-stage"));QVERIFY(task);task=review();QVERIFY(task);QVERIFY(!task.value().reviewPlan["readyForGeneration"].toBool());bool referenced=false;for(const auto &v:task.value().reviewPlan["blockers"].toArray())referenced|=v.toObject()["code"]=="POINT_REFERENCED";QVERIFY(referenced);
        task=repo.value()->decideStaging(project.projectId,u"diff-stage",task.value().rowVersion,ids["SOURCE_REMOVED"],u"keep_current",{},context("diff-stage"));QVERIFY(task);task=review();QVERIFY(task);QVERIFY(task.value().reviewPlan["readyForGeneration"].toBool());
        state=repo.value()->snapshot(project.projectId,u"staging-diff-revision");QVERIFY(state);auto bypass=repo.value()->generate(state.value(),originalPlan,context("diff-bypass"));QVERIFY(!bypass);QCOMPARE(bypass.error().diagnosticCode,QString("ENGINEERING_REVIEW_GENERATION_NOT_IMPLEMENTED"));
        task=repo.value()->prepareStaging(project.projectId,u"diff-stage",task.value().rowVersion,context("diff-stage"));QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode+":"+task.error().userMessage));QCOMPARE(task.value().preparation["state"],QJsonValue("completed"));QCOMPARE(task.value().preparation["pointCount"].toInt(),6);
        q.expectedVersion=task.value().rowVersion;page=repo.value()->stagingPage(project.projectId,u"diff-stage",q);QVERIFY(page);for(const auto &v:page.value().rows){const auto row=v.toObject(),prepared=row["prepared"].toObject();QVERIFY(!prepared.isEmpty());if(row["reason"]=="BOTH_CHANGED")QCOMPARE(prepared["point"].toObject()["name"],QJsonValue("C manual"));if(row["reason"]=="SOURCE_REMOVED")QCOMPARE(prepared["choice"],QJsonValue("keep_current"));for(const auto &point:state.value().points)if(point.pointId==row["pointId"]){const auto expected=point.historyPolicy?QJsonValue(QJsonDocument::fromJson(encodeHistoryRecordPolicy(*point.historyPolicy)).object()):QJsonValue(QJsonValue::Null);QCOMPARE(prepared["point"].toObject()["historyPolicy"],expected);}}
        task=repo.value()->verifyStaging(project.projectId,u"diff-stage",task.value().rowVersion,context("diff-stage"));QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));QCOMPARE(task.value().verification["pointCount"].toInt(),6);QCOMPARE(task.value().verification["draftCommitted"],QJsonValue(false));
        auto unchanged=repo.value()->inputState(project.projectId,u"staging-diff-revision");QVERIFY(unchanged);QCOMPARE(unchanged.value().revision.rowVersion,saved.value().revision.rowVersion);QCOMPARE(unchanged.value().pointCount,5);QVERIFY(unchanged.value().project.activeRevisionId.isEmpty());
        const auto commitVersion=task.value().rowVersion;
        auto unauthorized=context("diff-stage");unauthorized.authorize=[] {return false;};QVERIFY(!repo.value()->commitStaging(project.projectId,u"diff-stage",commitVersion,unauthorized));
        {
            const QString connectionName="central-commit-fault";auto db=QSqlDatabase::addDatabase("QMYSQL",connectionName);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());
            {QSqlQuery fault(db);QVERIFY(fault.exec("CREATE TRIGGER reject_staged_commit BEFORE UPDATE ON project_engineering_setups FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='isolated late commit failure'"));
            const auto failedCommit=repo.value()->commitStaging(project.projectId,u"diff-stage",commitVersion,context("diff-stage"));QVERIFY(!failedCommit);QVERIFY(fault.exec("DROP TRIGGER reject_staged_commit"));}
            db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase(connectionName);
            const auto rolledBack=repo.value()->snapshot(project.projectId,u"staging-diff-revision");QVERIFY(rolledBack);QCOMPARE(rolledBack.value().points.size(),5);QCOMPARE(rolledBack.value().revision.rowVersion,saved.value().revision.rowVersion);
            const auto pending=repo.value()->staging(project.projectId,u"diff-stage");QVERIFY(pending&&pending.value());QCOMPARE(pending.value()->rowVersion,commitVersion);QVERIFY(pending.value()->commit.isEmpty());
        }
        task=repo.value()->commitStaging(project.projectId,u"diff-stage",commitVersion,context("diff-stage"));QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode+":"+task.error().userMessage));
        QVERIFY(!task.value().commit.isEmpty());QVERIFY(!repo.value()->commitStaging(project.projectId,u"diff-stage",commitVersion,context("diff-stage")));
        repo=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repo);auto receipt=repo.value()->staging(project.projectId,u"diff-stage");QVERIFY(receipt&&receipt.value());QCOMPARE(receipt.value()->commit,task.value().commit);
        auto committed=repo.value()->snapshot(project.projectId,u"staging-diff-revision");QVERIFY(committed);QCOMPARE(committed.value().points.size(),6);QCOMPARE(committed.value().revision.rowVersion,saved.value().revision.rowVersion+1);QVERIFY(committed.value().project.activeRevisionId.isEmpty());
        QSet<QString> names;for(const auto &point:committed.value().points)names.insert(point.name);QCOMPARE(names,QSet<QString>({"A","B manual","C manual","D source","E","F"}));
        EngineeringSetupRecord baseline;QVERIFY(EngineeringSetupPackageCodec::decode(EngineeringSetupPackageCodec::encode(committed.value().setup),ProjectPackageImportMode::BackupRestore,{},&baseline));QCOMPARE(baseline.setupJson,committed.value().setup.setupJson);
        task=repo.value()->stepStaging(project.projectId,u"diff-stage",task.value().rowVersion,u"purge",context("diff-stage"));QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));QCOMPARE(task.value().state,QString("purged"));QVERIFY(!task.value().commit.isEmpty());

    }
    void publishedDirectoryPagesHandle100kPointsWithoutSetupSnapshot() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);
        Project project;project.projectId="central-page-project";project.name="Two station directory fixture";QVERIFY(projects.value()->create(project));
        auto repository=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repository);
        QVERIFY(repository.value()->initialize(project.projectId,u"central-page-revision",1,project.name,u"central",context("central-page-init")));
        struct Fixture {
            QString name="central-page-fixture";QSqlDatabase db=QSqlDatabase::addDatabase("QMYSQL",name);
            ~Fixture(){db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase(name);}
        } fixture;
        fixture.db.setHostName(config.host);fixture.db.setPort(config.port);fixture.db.setDatabaseName(database);fixture.db.setUserName("root");QVERIFY(fixture.db.open());
        QSqlQuery sql(fixture.db);
        // Isolated directory fixture only: no publication/activation claim.
        // Bulk seed bypasses the still-bounded import and runtime model path.
        QVERIFY(sql.exec("CREATE TABLE central_digits(n INT NOT NULL PRIMARY KEY)"));
        QVERIFY(sql.exec("INSERT INTO central_digits VALUES(0),(1),(2),(3),(4),(5),(6),(7),(8),(9)"));
        QVERIFY(sql.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) SELECT 'central-page-revision',CONCAT('p-',LPAD(n,6,'0')),'single_point',CONCAT('Signal_',n),'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),JSON_ARRAY(JSON_OBJECT('bindingId',CONCAT('b-',n),'channelId',CONCAT('channel-',MOD(n,80)),'ioa',n,'typeId',1,'enabled',JSON_EXTRACT('true','$'))) FROM (SELECT a.n+10*b.n+100*c.n+1000*d.n+10000*e.n AS n FROM central_digits a CROSS JOIN central_digits b CROSS JOIN central_digits c CROSS JOIN central_digits d CROSS JOIN central_digits e) numbers"));
        Iec104ClientSettings settings;settings.remoteAddress="192.0.2.10";settings.port=2404;settings.commonAddress=1;settings.stationTimeZone="UTC";
        for(int i=0;i<80;++i){
            sql.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES('central-page-revision',?,'node-1','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");
            sql.addBindValue("channel-"+QString::number(i));sql.addBindValue(QString::fromUtf8(encodeIec104ClientSettings(settings)));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        }
        // Input persistence must work even when the old whole-model snapshot
        // refuses the 100k model. Save raw input without creating any model rows.
        auto inputState=repository.value()->inputState(project.projectId,u"central-page-revision");QVERIFY(inputState);
        QCOMPARE(inputState.value().pointCount,100000);QCOMPARE(inputState.value().channelCount,80);
        auto blockedSnapshot=repository.value()->snapshot(project.projectId,u"central-page-revision");
        QVERIFY(!blockedSnapshot);QCOMPARE(blockedSnapshot.error().diagnosticCode,QString("ENGINEERING_SNAPSHOT_BUDGET"));
        const auto raw=QJsonDocument(test::centralEngineeringInput(project.projectId)).toJson(QJsonDocument::Compact);
        auto savedInput=repository.value()->save(inputState.value(),inputState.value().setup.rowVersion,raw,context("central-input-save"));
        QVERIFY2(savedInput,savedInput?"":qPrintable(savedInput.error().diagnosticCode));
        auto staleInput=repository.value()->save(inputState.value(),inputState.value().setup.rowVersion,raw,context("central-input-stale"));
        QVERIFY(!staleInput);QCOMPARE(staleInput.error().code,DbErrorCode::Conflict);
        // New connection reconstructs all files from storage and can look up the
        // original operation. This is reconnect evidence, not service restart.
        repository=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(repository);
        auto recovered=repository.value()->inputState(project.projectId,u"central-page-revision");QVERIFY(recovered);
        QCOMPARE(recovered.value().setup.setupJson,raw);QCOMPARE(recovered.value().pointCount,100000);
        QCOMPARE(recovered.value().project.activeRevisionId,QString());
        auto receipt=repository.value()->operation(project.projectId,u"central-input-save");QVERIFY(receipt);QVERIFY(receipt.value());
        auto replay=repository.value()->save(inputState.value(),inputState.value().setup.rowVersion,raw,context("central-input-save"));
        QVERIFY(replay);QVERIFY(replay.value().replayed);
        auto revoked=context("central-input-revoked");int authorizationCalls=0;
        revoked.authorize=[&]{return ++authorizationCalls==1;};
        auto denied=repository.value()->save(recovered.value(),recovered.value().setup.rowVersion,raw,revoked);
        QVERIFY(!denied);QCOMPARE(denied.error().code,DbErrorCode::PermissionDenied);
        auto unchanged=repository.value()->inputState(project.projectId,u"central-page-revision");QVERIFY(unchanged);
        QCOMPARE(unchanged.value().setup.rowVersion,recovered.value().setup.rowVersion);
        auto noReceipt=repository.value()->operation(project.projectId,u"central-input-revoked");QVERIFY(noReceipt);QVERIFY(!noReceipt.value());
        const auto archive=EngineeringSetupPackageCodec::encode(recovered.value().setup);QVERIFY(!archive.isEmpty());
        EngineeringSetupRecord restored;QVERIFY(EngineeringSetupPackageCodec::decode(archive,ProjectPackageImportMode::BackupRestore,{},&restored));
        QCOMPARE(restored.setupJson,raw);
        equipment::EquipmentDirectory directory;directory.projectId=project.projectId;
        directory.stations={{"station-a","Station A","A",{}},{"station-b","Station B","B",{}}};
        equipment::Equipment device;device.equipmentId="device-a";device.stationId="station-a";device.name="Device A";device.category="general";
        device.pointSlots={{"slot-1","Status",{equipment::PointSemantic::SinglePoint},{},false}};
        device.pointBindings={{"binding-1","slot-1","p-099999"}};directory.equipment={device};
        sql.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) VALUES('central-page-revision',1,?)");
        sql.addBindValue(equipment::encodeEquipmentDirectory(directory));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        QVERIFY(sql.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='central-page-revision'"));
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='central-page-revision',project_status='active' WHERE project_id='central-page-project'"));
        // A poisoned editable setup must never enter this read-only code path.
        QVERIFY(sql.exec("UPDATE project_engineering_setups SET setup_json='{}' WHERE revision_id='central-page-revision'"));
        PublishedConfigurationQuery query;query.limit=100;
        auto first=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);
        QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));QCOMPARE(first.value().pointCount,100000);QCOMPARE(first.value().channels.size(),80);
        QCOMPARE(first.value().points.size(),100);QCOMPARE(first.value().nextAfterPointId,QString("p-000099"));
        query.expectedRevisionRowVersion=first.value().revision.rowVersion;
        QElapsedTimer timer;timer.start();int seen=0;QString previous;
        for(int pageNumber=0;pageNumber<1000;++pageNumber){
            auto page=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);QVERIFY(page);
            for(const auto &point:page.value().points){QVERIFY(point.pointId>previous);previous=point.pointId;++seen;}
            QCOMPARE(page.value().pointCount,100000);query.afterPointId=page.value().nextAfterPointId;
            if(query.afterPointId.isEmpty())break;
        }
        QCOMPARE(seen,100000);QCOMPARE(previous,QString("p-099999"));QVERIFY(query.afterPointId.isEmpty());
        qInfo()<<"100k published directory traversed in ms"<<timer.elapsed();
        query.channelId="channel-79";query.text="sIGNAL_99999";
        auto filtered=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);QVERIFY2(filtered,filtered?"":qPrintable(filtered.error().diagnosticCode));QCOMPARE(filtered.value().points.size(),1);
        QCOMPARE(filtered.value().points[0].pointId,QString("p-099999"));
        query.text="%";filtered=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);QVERIFY(filtered);QVERIFY(filtered.value().points.isEmpty());
        QVERIFY(sql.exec(QStringLiteral("UPDATE logical_points SET point_name='特殊%_测点' WHERE revision_id='central-page-revision' AND point_id='p-099999'")));
        query.text=QStringLiteral("%_测");filtered=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);QVERIFY2(filtered,filtered?"":qPrintable(filtered.error().diagnosticCode));QCOMPARE(filtered.value().points.size(),1);
        query.text="";query.equipmentId="device-a";filtered=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);QVERIFY2(filtered,filtered?"":qPrintable(filtered.error().diagnosticCode));QCOMPARE(filtered.value().points.size(),1);
        query.equipmentId="missing";QVERIFY(!repository.value()->publishedPage(project.projectId,u"central-page-revision",query));
        query.equipmentId="";query.channelId="missing";QVERIFY(!repository.value()->publishedPage(project.projectId,u"central-page-revision",query));
        query.channelId="";++query.expectedRevisionRowVersion;
        auto changed=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);QVERIFY(!changed);QCOMPARE(changed.error().code,DbErrorCode::Conflict);
        --query.expectedRevisionRowVersion;
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id=NULL,project_status='pending_activation' WHERE project_id='central-page-project'"));
        changed=repository.value()->publishedPage(project.projectId,u"central-page-revision",query);QVERIFY(!changed);QCOMPARE(changed.error().code,DbErrorCode::Conflict);
    }

    void setupReadProjectionTracksContentAcrossConnections() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="engineering-read-test";options.backupConfirmed=true;
        QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="setup-read-project";p.name="Setup read projection";QVERIFY(projects.value()->create(p));
        auto connected=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(connected);auto repo=connected.takeValue();
        QVERIFY(repo->initialize(p.projectId,u"setup-read-draft",1,p.name,u"auxiliary",context("setup-read-init")));
        auto state=repo->inputState(p.projectId,u"setup-read-draft");QVERIFY(state);
        auto input=QJsonDocument::fromJson(inputs(p.projectId)).object();
        QVERIFY(repo->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("setup-read-save")));
        state=repo->inputState(p.projectId,u"setup-read-draft");QVERIFY(state);const auto first=engineeringSetupReadProjection(state.value().setup);QVERIFY(first);
        const auto rowVersion=state.value().setup.rowVersion;repo.reset();
        const auto connectionName=QStringLiteral("setup-read-fixture");
        {
            auto db=QSqlDatabase::addDatabase("QMYSQL",connectionName);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());
            QSqlQuery q(db);auto write=[&](){q.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='setup-read-draft'");q.addBindValue(QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact)));return q.exec();};
            input["historyRecordingEnabled"]=false;QVERIFY(write());
            connected=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(connected);repo=connected.takeValue();state=repo->inputState(p.projectId,u"setup-read-draft");QVERIFY(state);QCOMPARE(state.value().setup.rowVersion,rowVersion);
            const auto changed=engineeringSetupReadProjection(state.value().setup);QVERIFY(changed);QCOMPARE(changed->summary["historyRecordingEnabled"],QJsonValue(false));
            QVERIFY(!first->summary.contains("historyRecordingEnabled"));
            input["historyRecordingEnabled"]="invalid";QVERIFY(write());state=repo->inputState(p.projectId,u"setup-read-draft");QVERIFY(!state);QCOMPARE(state.error().diagnosticCode,QString("ENGINEERING_SETUP_INVALID"));
            input["historyRecordingEnabled"]=false;QVERIFY(write());state=repo->inputState(p.projectId,u"setup-read-draft");QVERIFY(state);
            QVERIFY(q.exec("UPDATE project_revisions SET row_version=row_version+1 WHERE revision_id='setup-read-draft'"));const auto previousVersion=state.value().revision.rowVersion;
            state=repo->inputState(p.projectId,u"setup-read-draft");QVERIFY(state);QCOMPARE(state.value().revision.rowVersion,previousVersion+1);repo.reset();q.finish();db.close();
        }
        QSqlDatabase::removeDatabase(connectionName);
    }

    void pointGenerationBatchesRollbackAndKeepVersions() {
        const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        if(!database.startsWith("powercommscada_engineering_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable engineering MySQL required");
        MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
        const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="engineering-batch-test";options.backupConfirmed=true;QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
        auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);Project p;p.projectId="batch-project";p.name="Batch rollback";QVERIFY(projects.value()->create(p));
        auto connected=MySqlEngineeringSetupRepository::connect(config,{});QVERIFY(connected);auto repo=connected.takeValue();
        QVERIFY(repo->initialize(p.projectId,u"batch-draft",1,p.name,u"forward",context("batch-init")));
        auto input=test::centralEngineeringInput(p.projectId,300);input["scheme"]="forward";auto sources=input["sources"].toArray();while(sources.size()>3)sources.removeLast();input["sources"]=sources;
        auto state=repo->inputState(p.projectId,u"batch-draft");QVERIFY(state);QVERIFY(repo->save(state.value(),state.value().setup.rowVersion,QJsonDocument(input).toJson(QJsonDocument::Compact),context("batch-save")));
        auto before=repo->snapshot(p.projectId,u"batch-draft");QVERIFY(before);const auto plan=planEngineeringSetup(before.value(),{"node-1"});QVERIFY(plan.ready);QCOMPARE(plan.projection.points.size(),900);
        const auto connectionName=QStringLiteral("engineering-batch-fixture");
        {
            auto db=QSqlDatabase::addDatabase("QMYSQL",connectionName);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName("root");QVERIFY(db.open());QSqlQuery q(db);
            // The stable sorted ID is reached in the third 128-row statement,
            // after earlier statements have successfully changed this transaction.
            QVERIFY(q.exec("CREATE TRIGGER engineering_batch_reject BEFORE INSERT ON logical_points FOR EACH ROW BEGIN IF NEW.revision_id='batch-draft' AND NEW.point_id='"+plan.projection.points[260].pointId+"' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected later batch failure'; END IF; END"));
            QVERIFY(!repo->generate(before.value(),plan,context("batch-fail")));
            auto rolledBack=repo->snapshot(p.projectId,u"batch-draft");QVERIFY(rolledBack);QVERIFY(rolledBack.value().points.isEmpty());QCOMPARE(rolledBack.value().setup.rowVersion,before.value().setup.rowVersion);QCOMPARE(rolledBack.value().revision.rowVersion,before.value().revision.rowVersion);
            auto missing=repo->operation(p.projectId,u"batch-fail");QVERIFY(missing);QVERIFY(!missing.value());
            QVERIFY(q.exec("DROP TRIGGER engineering_batch_reject"));
            QElapsedTimer timer;timer.start();auto saved=repo->generate(before.value(),plan,context("batch-success"));QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));qInfo()<<"900-point batched generate ms"<<timer.elapsed();
            auto replay=repo->generate(before.value(),plan,context("batch-success"));QVERIFY(replay);QVERIFY(replay.value().replayed);
            auto after=repo->snapshot(p.projectId,u"batch-draft");QVERIFY(after);QCOMPARE(after.value().points.size(),900);for(const auto &point:after.value().points)QCOMPARE(point.rowVersion,quint64(1));
            const auto next=planEngineeringSetup(after.value(),{"node-1"});QVERIFY(next.ready);QVERIFY(repo->generate(after.value(),next,context("batch-update")));
            after=repo->snapshot(p.projectId,u"batch-draft");QVERIFY(after);QCOMPARE(after.value().points.size(),900);for(const auto &point:after.value().points)QCOMPARE(point.rowVersion,quint64(2));
            repo.reset();q.finish();db.close();
        }
        QSqlDatabase::removeDatabase(connectionName);
    }
};
QTEST_GUILESS_MAIN(MySqlEngineeringTest)
#include "test_mysql_engineering.moc"
