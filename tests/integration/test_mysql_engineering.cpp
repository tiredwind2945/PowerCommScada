#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlScreenSceneRepository.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QTest>
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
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
    const QByteArray csv="sourcePointId,name,type,ioa,typeId,unit,equipmentCode,category\nt01,Temperature,analog,100,13,degC,env01,environment\ns01,Smoke,single_point,101,1,,fire01,fire\n";
    QJsonObject f{{"fileId","file-1"},{"name","points.csv"},{"format","csv"},{"contentBase64",QString::fromLatin1(csv.toBase64())},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
    QJsonObject source{{"channelId","channel-1"},{"name","Environment collection"},{"vendor","Vendor A"},{"protocolId","iec104"},
        {"nodeId","node-1"},{"remoteAddress","192.0.2.10"},{"port",2404},{"commonAddress",1},{"stationTimeZone","UTC"},
        {"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","site"},{"stationName","Station"},{"files",QJsonArray{f}}};
    auto setup=emptyEngineeringSetup(projectId,u"auxiliary");setup["sources"]=QJsonArray{source};return QJsonDocument(setup).toJson(QJsonDocument::Compact);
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
        QCOMPARE(readback.value().setup.rowVersion,quint64(3));QCOMPARE(readback.value().revision.rowVersion,quint64(3));
        QCOMPARE(readback.value().project.status,ProjectStatus::PendingActivation);QVERIFY(readback.value().project.activeRevisionId.isEmpty());
        const auto again=planEngineeringSetup(readback.value(),{"node-1"});QVERIFY2(again.ready,qPrintable(QString::fromUtf8(QJsonDocument(again.report).toJson())));
        auto receipt=repository->operation(p.projectId,u"generate-1");QVERIFY(receipt&&receipt.value());QCOMPARE(receipt.value()->actorUserId,QString("engineer"));
        auto changed=context("generate-1");changed.requestSha256=QByteArray(64,'a');auto conflict=repository->generate(source.value(),plan,changed);QVERIFY(!conflict);QCOMPARE(conflict.error().code,DbErrorCode::Conflict);
        auto capture=MySqlPackageSnapshotRepository::connect(config,{});QVERIFY(capture);quint64 setups=0,receipts=0;
        PackageParticipantRegistry registry;QVERIFY(registerProductionPackageParticipants(&registry));PackageRecoveryCatalogProjector projector(registry);QString catalogError;
        auto captured=capture.value()->captureInstance([&](QStringView participant,QByteArrayView bytes,QString*){
            if(!validateProductionPackagePayload(participant,bytes)||!projector.appendValidatedRecord(participant,bytes,&catalogError))return false;
            if(participant==u"project.engineeringSetups")++setups;
            if(participant==u"project.engineeringOperations")++receipts;
            return true;
        });
        QVERIFY2(captured,captured?"":qPrintable(captured.error().diagnosticCode));QCOMPARE(captured.value().sourceSchemaVersion,quint64(33));QCOMPARE(captured.value().tableCounts.size(),45);QCOMPARE(setups,quint64(1));QCOMPARE(receipts,quint64(3));
        PackageRecoveryCatalog catalog;QVERIFY2(projector.finish(33,true,&catalog,&catalogError),qPrintable(catalogError));QCOMPARE(catalog.participants.size(),35);

    }
    void manualScreenCollisionResolutionPersists_data() {
        QTest::addColumn<QString>("choice");
        QTest::newRow("keep_manual")<<QString("keep_manual");
        QTest::newRow("use_source")<<QString("use_source");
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
};
QTEST_GUILESS_MAIN(MySqlEngineeringTest)
#include "test_mysql_engineering.moc"
