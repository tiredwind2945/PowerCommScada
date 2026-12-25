#include "powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/screens/ScreenScene.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "../../server/persistence/adapters/mysql/src/infrastructure/ForwardingArtifactPrivate.h"
#include "../support/ExperimentalGenerationLedger.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTest>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
class MySqlRuntimeCatalogTest final : public QObject {
    Q_OBJECT
private slots:
    void publishedCurrentArchivedUnknownAndBaseline();
    void sourceOrderAcrossPagesForLegacyAndPartitioned();
    void readOnlySourceOrderExistingProject();
    void readOnlyDraftNumberedPages();
    void centralDiscretePointWriteRoundTrip();
    void largeHistorySettingsFollowContentAcrossConnections();
};
void MySqlRuntimeCatalogTest::largeHistorySettingsFollowContentAcrossConnections()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_runtime_catalog_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable runtime-catalog MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const auto name=QStringLiteral("catalog-settings-fixture");
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);QVERIFY(db.open(config.username,password));QSqlQuery q(db);
        QVERIFY(q.exec("INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) VALUES('settings-project','Settings','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('settings-live','settings-project',NULL,1,'published','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("UPDATE projects SET project_status='active',active_revision_id='settings-live' WHERE project_id='settings-project'"));
        q.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,iec104_inputs,history_policy,row_version,created_at,updated_at) VALUES('settings-live','settings-point','analog','Point','','[]',?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        q.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(q.exec());
        QJsonObject setup{{"scheme","auxiliary"},{"historyRecordingEnabled",true},{"originalPointTable",QString(20*1024*1024,QLatin1Char('x'))}};
        auto write=[&]{q.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('settings-live',1,?) ON DUPLICATE KEY UPDATE setup_json=VALUES(setup_json)");q.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));return q.exec();};
        QVERIFY(write());auto connected=MySqlRuntimeCatalogRepository::connect(config,password);QVERIFY(connected);auto repository=connected.takeValue();
        QElapsedTimer timer;timer.start();auto first=repository->snapshot(u"settings-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));const auto cold=timer.elapsed();
        QCOMPARE(first.value().points.size(),1);QCOMPARE(first.value().points.first().historyRecording,QString("realtime"));
        timer.restart();auto warm=repository->snapshot(u"settings-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(warm);const auto cached=timer.elapsed();
        QCOMPARE(warm.value().points.first().historyRecording,QString("realtime"));qInfo()<<"20MiB settings cold/warm ms"<<cold<<cached;
        // Deliberately retain row_version to prove the key is exact content,
        // including when a different repository connection reads the next call.
        setup["historyRecordingEnabled"]=false;QVERIFY(write());repository.reset();connected=MySqlRuntimeCatalogRepository::connect(config,password);QVERIFY(connected);repository=connected.takeValue();
        auto changed=repository->snapshot(u"settings-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(changed);QCOMPARE(changed.value().points.first().historyRecording,QString("disabled"));
        setup["historyRecordingEnabled"]="invalid";QVERIFY(write());changed=repository->snapshot(u"settings-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(!changed);QCOMPARE(changed.error().diagnosticCode,QString("HISTORY_SWITCH_INVALID"));
        setup["scheme"]="forward";QVERIFY(write());changed=repository->snapshot(u"settings-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(changed);QCOMPARE(changed.value().points.first().historyRecording,QString("unsupported"));
        setup.remove("originalPointTable");setup.remove("historyRecordingEnabled");setup["scheme"]="central";QVERIFY(write());changed=repository->snapshot(u"settings-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(changed);QCOMPARE(changed.value().points.first().historyRecording,QString("realtime"));
        QVERIFY(q.exec("UPDATE projects SET active_revision_id=NULL,project_status='pending_activation',row_version=row_version+1 WHERE project_id='settings-project'"));
        QVERIFY(!repository->verifyBaseline(first.value().project));changed=repository->snapshot(u"settings-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(changed);QVERIFY(changed.value().points.isEmpty());
        repository.reset();q.finish();db.close();
    }
    QSqlDatabase::removeDatabase(name);
}
void MySqlRuntimeCatalogTest::readOnlyDraftNumberedPages()
{
    if (qEnvironmentVariableIntValue("POWERCOMM_READONLY_POINT_PAGING") != 1) QSKIP("Explicit read-only draft paging fixture required");
    MySqlProbeConfig config;config.host=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_HOST");config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");config.username=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_USERNAME");
    const auto revision=qEnvironmentVariable("POWERCOMM_READONLY_DRAFT_REVISION");QVERIFY(!revision.isEmpty());
    auto connected=MySqlLogicalPointRepository::connect(config,qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));QVERIFY(connected);auto repository=connected.takeValue();
    const auto first=repository->pageInChannel(revision,{}, {},1,50);QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));QVERIFY(first.value().totalCount>100);QCOMPARE(first.value().totalCount,quint64(qEnvironmentVariableIntValue("POWERCOMM_READONLY_POINT_COUNT")));QVERIFY(first.value().afterPointId.isEmpty());
    const auto name=first.value().points.first().name;
    const auto search=repository->pageInChannel(revision,{},name.toLower(),1,10);QVERIFY(search);QVERIFY(search.value().totalCount>=1);for(const auto &point:search.value().points)QVERIFY(point.name.contains(name,Qt::CaseInsensitive)||point.pointId.contains(name,Qt::CaseInsensitive));
    const auto noMatch=repository->pageInChannel(revision,{},u"point-pagination-no-such-name%_!",999,50);QVERIFY(noMatch);QCOMPARE(noMatch.value().totalCount,quint64(0));QCOMPARE(noMatch.value().pageNumber,1);QCOMPARE(noMatch.value().totalPages,1);QVERIFY(noMatch.value().points.isEmpty());
    const auto noChannel=repository->pageInChannel(revision,u"point-pagination-no-such-channel",{},1,50);QVERIFY(noChannel);QCOMPARE(noChannel.value().totalCount,quint64(0));
    for(const int size:{10,20,50,100}){
        const auto start=repository->pageInChannel(revision,{}, {},1,size);QVERIFY(start);QCOMPARE(start.value().points.size(),size);
        const auto second=repository->pageInChannel(revision,{}, {},2,size);QVERIFY(second);QCOMPARE(second.value().afterPointId,start.value().points.last().pointId);QVERIFY(second.value().points.first().pointId>second.value().afterPointId);
        const auto last=repository->pageInChannel(revision,{}, {},1,size,true);QVERIFY(last);QCOMPARE(last.value().pageNumber,last.value().totalPages);QVERIFY(!last.value().afterPointId.isEmpty());QVERIFY(last.value().points.size()>0);QVERIFY(last.value().points.size()<=size);QCOMPARE(last.value().totalCount,first.value().totalCount);
        const auto clamped=repository->pageInChannel(revision,{}, {},2147483647,size);QVERIFY(clamped);QCOMPARE(clamped.value().pageNumber,last.value().pageNumber);QCOMPARE(clamped.value().points.first().pointId,last.value().points.first().pointId);
    }
    QVERIFY(!repository->pageInChannel(revision,{}, {},0,50));QVERIFY(!repository->pageInChannel(revision,{}, {},1,101));
}

void MySqlRuntimeCatalogTest::centralDiscretePointWriteRoundTrip()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_runtime_catalog_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable runtime-catalog MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    auto connected=MySqlLogicalPointRepository::connect(config,password);QVERIFY(connected);auto points=connected.takeValue();
    const auto name=QStringLiteral("discrete-draft-fixture");{
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName(config.username);db.setPassword(password);QVERIFY(db.open());QSqlQuery query(db);
        QVERIFY(query.exec("INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) VALUES('state-project','State','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(query.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('state-draft','state-project',NULL,1,'draft','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));query.finish();db.close();
    }QSqlDatabase::removeDatabase(name);
    project::LogicalPoint point;point.projectId="state-project";point.revisionId="state-draft";point.pointId="double-point";point.name="双点";point.unit="";point.type=project::LogicalPointType::DoublePoint;
    auto created=points->createInDraft(point,1);QVERIFY2(created,created?"":qPrintable(created.error().diagnosticCode));point=created.value();project::SinglePointStateSemantics semantics;semantics.openValue="on";semantics.closedValue="off";point.stateSemantics=semantics;
    const auto updated=points->updateInDraft(point,2,1);QVERIFY2(updated,updated?"":qPrintable(updated.error().diagnosticCode));QVERIFY(updated.value().stateSemantics==point.stateSemantics);
    auto stored=points->find(u"state-draft",u"double-point");QVERIFY(stored&&stored.value());QCOMPARE(stored.value()->stateSemantics->openValue,QString("on"));
    point.pointId="enum-point";point.name="枚举";point.type=project::LogicalPointType::Enumeration;point.stateSemantics.reset();created=points->createInDraft(point,3);QVERIFY2(created,created?"":qPrintable(created.error().diagnosticCode));point=created.value();semantics.openValue="A";semantics.closedValue="B";point.stateSemantics=semantics;
    const auto enumUpdated=points->updateInDraft(point,4,1);QVERIFY2(enumUpdated,enumUpdated?"":qPrintable(enumUpdated.error().diagnosticCode));stored=points->find(u"state-draft",u"enum-point");QVERIFY(stored&&stored.value());QCOMPARE(stored.value()->stateSemantics->closedValue,QString("B"));
}
void MySqlRuntimeCatalogTest::readOnlySourceOrderExistingProject()
{
    const auto projectId=qEnvironmentVariable("POWERCOMM_READONLY_CATALOG_PROJECT");
    if(projectId.isEmpty())QSKIP("No read-only project supplied");
    MySqlProbeConfig config;config.host=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_HOST");config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");config.username=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_USERNAME");
    auto connected=MySqlRuntimeCatalogRepository::connect(config,qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));QVERIFY(connected);auto repository=connected.takeValue();
    const auto first=repository->sourcePage(projectId,u"");QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));QVERIFY(!first.value().points.isEmpty());
    const auto expected=qEnvironmentVariable("POWERCOMM_READONLY_FIRST_POINT_NAME");if(!expected.isEmpty())QCOMPARE(first.value().points.first().name,expected);
    QSet<QString> seen;for(const auto &point:first.value().points){QVERIFY(!seen.contains(point.pointId));seen.insert(point.pointId);}
    const auto index=repository->sourceIndexPage(projectId,u"");QVERIFY2(index,index?"":qPrintable(index.error().diagnosticCode));
    QCOMPARE(index.value().points.size(),first.value().points.size());QCOMPARE(index.value().nextAfterPointId,first.value().nextAfterPointId);
    for(qsizetype i=0;i<first.value().points.size();++i){const auto &a=first.value().points[i];const auto &b=index.value().points[i];QCOMPARE(b.pointId,a.pointId);QCOMPARE(b.name,a.name);QCOMPARE(b.channelKeys,a.channelKeys);QCOMPARE(b.calculationDependencies,a.calculationDependencies);}

    if(!first.value().nextAfterPointId.isEmpty()){
        const auto next=repository->sourcePage(projectId,first.value().nextAfterPointId);QVERIFY2(next,next?"":qPrintable(next.error().diagnosticCode));QVERIFY(!next.value().points.isEmpty());
        for(const auto &point:next.value().points){QVERIFY(!seen.contains(point.pointId));seen.insert(point.pointId);}
        const auto name=qEnvironmentVariable("POWERCOMM_READONLY_NEXT_POINT_NAME");if(!name.isEmpty())QCOMPARE(next.value().points.first().name,name);
    }
    const auto measurement=qEnvironmentVariable("POWERCOMM_READONLY_FIRST_MEASUREMENT");
    if(!measurement.isEmpty()){
        const auto filtered=repository->sourcePage(projectId,u"",u"",u"measurement");QVERIFY2(filtered,filtered?"":qPrintable(filtered.error().diagnosticCode));QVERIFY(!filtered.value().points.isEmpty());QCOMPARE(filtered.value().points.first().name,measurement);
        const auto searched=repository->sourcePage(projectId,u"",measurement,u"measurement");QVERIFY(searched);QCOMPARE(searched.value().points.size(),1);QCOMPARE(searched.value().points.first().name,measurement);
    }
}
void MySqlRuntimeCatalogTest::sourceOrderAcrossPagesForLegacyAndPartitioned()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_runtime_catalog_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable runtime-catalog MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto password=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const auto connection=QStringLiteral("source-order-fixture");
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",connection);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName(config.username);db.setPassword(password);QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) VALUES('source-project','Source','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('source-revision','source-project',NULL,1,'published','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(q.exec("UPDATE projects SET project_status='active',active_revision_id='source-revision' WHERE project_id='source-project'"));
        QVERIFY(q.exec("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at) VALUES('source-revision','source-channel','node-1','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QJsonObject origins;
        QVERIFY(db.transaction());
        for(int i=1;i<=505;++i){const auto id=QString("p-%1").arg(i,4,10,QLatin1Char('0'));
            const QJsonArray bindings=i<=503?QJsonArray{QJsonObject{{"bindingId",QString("binding-%1").arg(i)},{"channelId","source-channel"},{"ioa",i},{"typeId",13},{"enabled",true}}}:QJsonArray{};
            q.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,iec104_inputs,row_version,created_at,updated_at) VALUES('source-revision',?,'analog',?,'',?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");q.addBindValue(id);q.addBindValue(id);q.addBindValue(QString::fromUtf8(QJsonDocument(bindings).toJson(QJsonDocument::Compact)));QVERIFY2(q.exec(),qPrintable(q.lastError().text()));
            origins.insert(id,QJsonObject{{"fileId","file-1"},{"row",506-i}});
        }
        const QJsonObject setup{{"scheme","forward"},{"sources",QJsonArray{QJsonObject{{"files",QJsonArray{QJsonObject{{"fileId","file-1"},{"format","csv"},{"sheetName",""}}}}}}},{"generated",QJsonObject{{"origins",origins}}}};
        q.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('source-revision',1,?)");q.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(q.exec());QVERIFY(db.commit());
        const QJsonObject destination{{"destinationId","out-1"},{"name","上级"},{"nodeId","node-1"},{"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},{"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},{"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",2404},{"commonAddress",1},{"maximumConnections",4},{"independentSessions",true},{"interrogationEnabled",true},{"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
        const QJsonObject mapping{{"mappingId","m-1"},{"destinationId","out-1"},{"sourcePointId","p-0505"},{"expectedPointType","analog"},{"enabled",true},{"operation","direct"},{"scale",1},{"offset",0},{"iec104Address",QJsonObject{{"ioa",2000},{"typeId",13}}}};
        const QJsonObject range{{"rangeId","r-1"},{"destinationId","out-1"},{"sourceChannelId","source-channel"},{"sourceTypeId",13},{"firstInputIoa",1},{"lastInputIoa",503},{"firstOutputIoa",1},{"outputTypeId",13},{"enabled",true}};
        const QJsonObject forwarding{{"schemaVersion",2},{"projectId","source-project"},{"destinations",QJsonArray{destination}},{"mappings",QJsonArray{mapping}},{"iec104Ranges",QJsonArray{range}}};
        const auto forwardingJson=QJsonDocument(forwarding).toJson(QJsonDocument::Compact);project::ForwardingConfiguration decoded;QVERIFY(project::decodeForwardingConfiguration(forwardingJson,&decoded));
        q.prepare("INSERT INTO project_forwarding_configs(revision_id,row_version,configuration_json) VALUES('source-revision',1,?)");q.addBindValue(forwardingJson);QVERIFY(q.exec());
        auto connected=MySqlRuntimeCatalogRepository::connect(config,password);QVERIFY(connected);auto repository=connected.takeValue();
        for(int partitioned=0;partitioned<2;++partitioned){
            if(partitioned)QVERIFY(q.exec("INSERT INTO project_runtime_bundles(revision_id,node_id,project_id,source_row_version,row_version,plan_bytes,plan_sha256,manifest_bytes,manifest_sha256,updated_at) VALUES('source-revision','node-1','source-project',1,1,'x',REPEAT('0',64),'x',REPEAT('0',64),UTC_TIMESTAMP(6))"));
            const auto first=repository->sourcePage(u"source-project",u"");QVERIFY2(first,first?"":qPrintable(first.error().diagnosticCode));QCOMPARE(first.value().points.size(),500);QCOMPARE(first.value().points.first().pointId,QString("p-0505"));QCOMPARE(first.value().points.last().pointId,QString("p-0006"));QCOMPARE(first.value().nextAfterPointId,QString("p-0006"));
            const auto index=repository->sourceIndexPage(u"source-project",u"");QVERIFY(index);QCOMPARE(index.value().points.size(),first.value().points.size());QCOMPARE(index.value().nextAfterPointId,first.value().nextAfterPointId);
            for(qsizetype i=0;i<first.value().points.size();++i){QCOMPARE(index.value().points[i].pointId,first.value().points[i].pointId);QCOMPARE(index.value().points[i].channelKeys,first.value().points[i].channelKeys);}
            const auto next=repository->sourcePage(u"source-project",first.value().nextAfterPointId);QVERIFY2(next,next?"":qPrintable(next.error().diagnosticCode));QCOMPARE(next.value().points.size(),5);QCOMPARE(next.value().points.first().pointId,QString("p-0005"));QCOMPARE(next.value().points.last().pointId,QString("p-0001"));QVERIFY(next.value().nextAfterPointId.isEmpty());
            const auto filtered=repository->sourcePage(u"source-project",u"",u"p-0003",u"measurement");QVERIFY(filtered);QCOMPARE(filtered.value().points.size(),1);QCOMPARE(filtered.value().points.first().pointId,QString("p-0003"));
            const auto absent=repository->sourcePage(u"source-project",u"",u"",u"signal");QVERIFY(absent);QVERIFY(absent.value().points.isEmpty());
            QVERIFY(!repository->sourcePage(u"source-project",u"not-a-point"));
            const auto mapped=repository->sourcePage(u"source-project",u"",u"",u"",u"",u"out-1");QVERIFY2(mapped,mapped?"":qPrintable(mapped.error().diagnosticCode));QCOMPARE(mapped.value().points.size(),500);QCOMPARE(mapped.value().points.first().pointId,QString("p-0505"));
            const auto mappedNext=repository->sourcePage(u"source-project",mapped.value().nextAfterPointId,u"",u"",u"",u"out-1");QVERIFY(mappedNext);QCOMPARE(mappedNext.value().points.size(),4);QCOMPARE(mappedNext.value().points.last().pointId,QString("p-0001"));
            const auto missing=repository->sourcePage(u"source-project",u"",u"",u"",u"",u"other");QVERIFY(!missing);
        }
        if(integration::forward_::FrameworkAppRuntimeModelValidator{}.available()) {
            QVERIFY(q.exec("DELETE FROM project_runtime_bundles WHERE revision_id='source-revision'"));
            // The builder intentionally omits disabled bindings; disabled
            // configuration intent is retained in logical_points instead.
            q.prepare("UPDATE logical_points SET iec104_inputs=? WHERE revision_id='source-revision' AND point_id='p-0503'");
            q.addBindValue(QString::fromUtf8(QJsonDocument(QJsonArray{QJsonObject{{"bindingId","binding-503"},{"channelId","source-channel"},{"ioa",503},{"typeId",13},{"enabled",false}}}).toJson(QJsonDocument::Compact)));QVERIFY(q.exec());
            using namespace integration::forward_;
            RuntimeModelSource source;RuntimeIec104ChannelSource channel;
            channel.channelId="source-channel";channel.nodeId="node-1";channel.name="已发布通道";channel.protocolId="iec104";
            channel.enabled=true;channel.configured=true;channel.acquisitionRole=true;channel.remoteAddress="127.0.0.1";channel.stationTimeZone="UTC";source.channels.append(channel);
            for(int i=1;i<=503;++i){RuntimePointSource point;point.pointId=QString("p-%1").arg(i,4,10,QLatin1Char('0'));point.name="Native "+point.pointId;point.type=RuntimePointType::Analog;
                point.inputs.append({QString("published-binding-%1").arg(i),channel.channelId,quint32(i),13,i!=503});source.points.append(point);}
            const auto built=FrameworkAppRuntimeModelBuilder{}.build(source);QVERIFY2(built.valid(),qPrintable(built.diagnosticCode));
            q.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) VALUES('source-revision','node-1',1,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
            q.addBindValue(built.modelJson);q.addBindValue(QString::fromLatin1(QCryptographicHash::hash(built.modelJson,QCryptographicHash::Sha256).toHex()));QVERIFY(q.exec());
            project::CalculationConfiguration config;config.projectId="source-project";config.revisionId="source-revision";
            rules::CalculationDefinition definition;definition.pointId="p-0505";definition.unit="V";definition.maxSkewMillis=1000;
            definition.inputs.append({"p-0001","node-1",rules::CalculationValueType::Float64,"V",1000});definition.expression={{"op","ref"},{"pointId","p-0001"}};config.definitions.append(definition);
            const auto bytes=project::encodeCalculationConfiguration(config);project::CalculationConfiguration decoded;QVERIFY2(project::decodeCalculationConfiguration(bytes,&decoded),bytes.constData());
            q.prepare("INSERT INTO project_calculation_configs(revision_id,row_version,configuration_json) VALUES('source-revision',1,?)");q.addBindValue(bytes);QVERIFY2(q.exec(),qPrintable(q.lastError().text()));
            const auto full=repository->snapshot(u"source-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(full);QCOMPARE(full.value().points.size(),505);
            QHash<QString,project::RuntimeCatalogPoint> expected;for(const auto &point:full.value().points)expected.insert(point.pointId,point);
            QString after;int count=0;
            do {
                const auto page=repository->sourcePage(u"source-project",after);QVERIFY2(page,page?"":qPrintable(page.error().diagnosticCode));
                const auto index=repository->sourceIndexPage(u"source-project",after);QVERIFY(index);QCOMPARE(index.value().points.size(),page.value().points.size());
                for(qsizetype i=0;i<page.value().points.size();++i){const auto &point=page.value().points[i];const auto original=expected.value(point.pointId);++count;
                    QCOMPARE(point.name,original.name);QCOMPARE(point.unit,original.unit);QCOMPARE(point.valueKind,original.valueKind);QCOMPARE(point.sourceStatus,original.sourceStatus);QCOMPARE(point.historyRecording,original.historyRecording);
                    QCOMPARE(point.channelKeys,original.channelKeys);QCOMPARE(point.calculated,original.calculated);QCOMPARE(point.calculationDependencies,original.calculationDependencies);QCOMPARE(index.value().points[i].calculationDependencies,point.calculationDependencies);QCOMPARE(point.sources.size(),original.sources.size());
                    for(qsizetype j=0;j<point.sources.size();++j){QCOMPARE(point.sources[j].bindingId,original.sources[j].bindingId);QCOMPARE(point.sources[j].enabled,original.sources[j].enabled);}
                }
                after=page.value().nextAfterPointId;
            }while(!after.isEmpty());
            QCOMPARE(count,505);QVERIFY(expected["p-0505"].calculated);QVERIFY(expected["p-0505"].calculationDependencies.contains("p-0001"));QCOMPARE(expected["p-0503"].sourceStatus,QString("disabled"));
            QVERIFY(q.exec("UPDATE project_node_runtime_artifacts SET model_json=CONCAT(model_json,' ') WHERE revision_id='source-revision'"));
            const auto corrupt=repository->sourcePage(u"source-project",u"");QVERIFY(!corrupt);QCOMPARE(corrupt.error().diagnosticCode,QString("RUNTIME_CATALOG_ARTIFACT_INVALID"));
            // A correct digest must not make malformed or wrong-version content valid.
            const auto rejectArtifact=[&](const QByteArray &content) {
                QSqlQuery update(db);
                update.prepare("UPDATE project_node_runtime_artifacts SET model_json=?,model_sha256=? WHERE revision_id='source-revision'");
                update.addBindValue(content);update.addBindValue(QString::fromLatin1(QCryptographicHash::hash(content,QCryptographicHash::Sha256).toHex()));
                if (!update.exec()) return false;
                const auto result=repository->sourcePage(u"source-project",u"");
                return !result && result.error().diagnosticCode==u"RUNTIME_CATALOG_ARTIFACT_INVALID";
            };
            QVERIFY(rejectArtifact(QByteArrayLiteral("{invalid")));
            auto wrongVersion=QJsonDocument::fromJson(built.modelJson).object();wrongVersion["schemaVersion"]=5;
            QVERIFY(rejectArtifact(QJsonDocument(wrongVersion).toJson(QJsonDocument::Compact)));
        }
        repository.reset();q.finish();db.close();
    }
    QSqlDatabase::removeDatabase(connection);
}
void MySqlRuntimeCatalogTest::publishedCurrentArchivedUnknownAndBaseline()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith(QStringLiteral("powercommscada_runtime_catalog_"))
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable runtime-catalog MySQL database is required");
    MySqlProbeConfig config;
    config.host = QStringLiteral("127.0.0.1"); config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = QStringLiteral("root");
    const auto password = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options;
    options.connection = config; options.actor = QStringLiteral("runtime-catalog-test"); options.backupConfirmed = true;
    const auto migrated = MySqlMigrationRunner::apply(options, password, migrations.value());
    QVERIFY2(migrated, migrated ? "" : qPrintable(migrated.error().diagnosticCode));
    auto connected = MySqlRuntimeCatalogRepository::connect(config, password); QVERIFY(connected);
    auto repository = connected.takeValue();
    const auto fixtureName = QStringLiteral("runtime-catalog-fixture");
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, password));
        QSqlQuery query(fixture);
        // Repository fixtures deliberately bypass publication: this verifies read projections,
        // not field activation or protocol acceptance.
        QVERIFY(query.exec("INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) "
            "VALUES('catalog-project','目录回归','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(query.exec("INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) "
            "VALUES('catalog-project-2','分页回归','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        for (const auto &revision : {QStringLiteral("revision-old"), QStringLiteral("revision-live")}) {
            query.prepare("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) "
                "VALUES(?,'catalog-project',NULL,?,'published','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
            query.addBindValue(revision); query.addBindValue(revision == u"revision-old" ? 1 : 2); QVERIFY(query.exec());
        }
        QVERIFY(query.exec("UPDATE projects SET project_status='active',active_revision_id='revision-live' WHERE project_id='catalog-project'"));
        for (const auto &row : {QStringList{QStringLiteral("revision-old"), QStringLiteral("old-channel"), QStringLiteral("node-1")},
             QStringList{QStringLiteral("revision-live"), QStringLiteral("new-channel"), QStringLiteral("node-1")},
             QStringList{QStringLiteral("revision-live"), QStringLiteral("other-channel"), QStringLiteral("node-2")}}) {
            query.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at) "
                "VALUES(?,?,?,'acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
            for (const auto &value : row) query.addBindValue(value); QVERIFY(query.exec());
        }
        const auto insertPoint = [&](QString revision, QString id, QString name, QJsonArray inputs) {
            query.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,iec104_inputs,row_version,created_at,updated_at) "
                "VALUES(?,?,'analog',?,'V',?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
            query.addBindValue(revision); query.addBindValue(id); query.addBindValue(name);
            query.addBindValue(QString::fromUtf8(QJsonDocument(inputs).toJson(QJsonDocument::Compact))); return query.exec();
        };
        const auto input = [](QString id, QString channel, bool enabled) {
            return QJsonObject{{QStringLiteral("bindingId"), id}, {QStringLiteral("channelId"), channel},
                {QStringLiteral("ioa"), 100}, {QStringLiteral("typeId"), 13}, {QStringLiteral("enabled"), enabled}};
        };
        QVERIFY(insertPoint(QStringLiteral("revision-old"), QStringLiteral("point-1"), QStringLiteral("旧电压"),
            {input(QStringLiteral("old-binding"), QStringLiteral("old-channel"), true)}));
        QVERIFY(insertPoint(QStringLiteral("revision-old"), QStringLiteral("point-removed"), QStringLiteral("退役量测"),
            {input(QStringLiteral("removed-binding"), QStringLiteral("old-channel"), true)}));
        QVERIFY(insertPoint(QStringLiteral("revision-live"), QStringLiteral("point-1"), QStringLiteral("新电压"),
            {input(QStringLiteral("new-binding"), QStringLiteral("new-channel"), true)}));
        QVERIFY(insertPoint(QStringLiteral("revision-live"), QStringLiteral("point-disabled"), QStringLiteral("停用量测"),
            {input(QStringLiteral("disabled-binding"), QStringLiteral("new-channel"), false)}));
        QVERIFY(insertPoint(QStringLiteral("revision-live"), QStringLiteral("point-unbound"), QStringLiteral("未绑定量测"), {}));
        query.prepare("UPDATE logical_points SET point_type='single_point',unit='',state_semantics=? WHERE revision_id='revision-live' AND point_id='point-unbound'");
        query.addBindValue(QString::fromUtf8(project::encodeSinglePointStateSemantics(
            {QStringLiteral("正常"), QStringLiteral("故障"), QStringLiteral("default"), QStringLiteral("rules-v1"), QStringLiteral("fault")})));
        QVERIFY(query.exec());
        QVERIFY(insertPoint(QStringLiteral("revision-live"), QStringLiteral("point-multiple"), QStringLiteral("来源冲突"),
            {input(QStringLiteral("source-a"), QStringLiteral("new-channel"), true), input(QStringLiteral("source-b"), QStringLiteral("other-channel"), true)}));
        QVERIFY(query.exec("INSERT INTO history_samples(project_id,node_id,instance_id,stream_id,session_epoch,sequence,config_revision,point_id,received_seconds,received_nanos,sample_bytes) "
            "VALUES('catalog-project','node-1','instance-1','stream-1',1,1,'revision-old','point-missing',1,0,X'00')"));
        QVERIFY(query.exec("INSERT INTO history_event_samples(project_id,node_id,stream_id,sequence,event_id,point_id,config_revision,received_seconds,received_nanos,sample_bytes) "
            "VALUES('catalog-project','node-1','stream-2',1,'event-1','point-removed','revision-old',1,0,X'00')"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    const auto firstPage = repository->projects(QStringView{}, 1);
    QVERIFY2(firstPage, firstPage ? "" : qPrintable(firstPage.error().diagnosticCode));
    QCOMPARE(firstPage.value().size(), 1); QCOMPARE(firstPage.value()[0].projectId, QStringLiteral("catalog-project"));
    const auto explicitEmpty = repository->projects(u"", 10);
    QVERIFY(explicitEmpty); QCOMPARE(explicitEmpty.value().size(), 2);
    const auto secondPage = repository->projects(firstPage.value()[0].projectId, 1);
    QVERIFY(secondPage); QCOMPARE(secondPage.value().size(), 1);
    QCOMPARE(secondPage.value()[0].projectId, QStringLiteral("catalog-project-2"));
    const auto exhausted = repository->projects(secondPage.value()[0].projectId, 1);
    QVERIFY(exhausted); QVERIFY(exhausted.value().isEmpty());
    const auto current = repository->snapshot(u"catalog-project", project::RuntimeCatalogPurpose::Realtime);
    QVERIFY2(current, current ? "" : qPrintable(current.error().diagnosticCode)); QCOMPARE(current.value().points.size(), 4);
    QHash<QString, project::RuntimeCatalogPoint> byId;
    for (const auto &point : current.value().points) byId.insert(point.pointId, point);
    QCOMPARE(byId.value(QStringLiteral("point-1")).name, QStringLiteral("新电压"));
    QCOMPARE(byId.value(QStringLiteral("point-1")).sourceStatus, QStringLiteral("active"));
    QCOMPARE(byId.value(QStringLiteral("point-1")).historyRecording, QStringLiteral("disabled"));
    QCOMPARE(byId.value(QStringLiteral("point-disabled")).sourceStatus, QStringLiteral("disabled"));
    QCOMPARE(byId.value(QStringLiteral("point-unbound")).sourceStatus, QStringLiteral("unbound"));
    QVERIFY(byId.value(QStringLiteral("point-unbound")).stateSemantics.has_value());
    QCOMPARE(byId.value(QStringLiteral("point-unbound")).stateSemantics->trueText, QStringLiteral("故障"));
    QCOMPARE(byId.value(QStringLiteral("point-unbound")).stateSemantics->origin, QStringLiteral("default"));
    {
        const auto name=QStringLiteral("runtime-discrete-semantics-fixture");auto db=QSqlDatabase::addDatabase("QMYSQL",name);
        db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);db.setUserName(config.username);db.setPassword(password);QVERIFY(db.open());
        QSqlQuery query(db);project::SinglePointStateSemantics codes;codes.openValue="on";codes.closedValue="off";
        auto update=[&](const QString &type,const project::SinglePointStateSemantics &mapping){query.prepare("UPDATE logical_points SET point_type=?,state_semantics=? WHERE revision_id='revision-live' AND point_id='point-unbound'");query.addBindValue(type);query.addBindValue(QString::fromUtf8(project::encodeSinglePointStateSemantics(mapping)));return query.exec();};
        const QJsonObject slot{{"key","sw"},{"label","刀闸"},{"property","state"},{"unit",""},{"decimals",0}};
        const QJsonObject style{{"id","sw"},{"kind","breaker"},{"x",0},{"y",0},{"width",40},{"height",60},{"rotation",0},{"layer",1},{"templateVersion",1},{"stroke","#334155"},{"fill","none"},{"strokeWidth",1},{"text",""},{"groupId","g"},{"bindingSlot",slot},{"binding",QJsonObject{{"pointId","point-unbound"},{"nodeId","node-1"},{"property","state"},{"unit",""},{"decimals",0},{"states",QJsonArray{QJsonObject{{"value","off"},{"label","分"},{"color","#16803c"},{"meaning","open"}},QJsonObject{{"value","on"},{"label","合"},{"color","#c62828"},{"meaning","closed"}}}}}}};
        auto anchor=style;anchor["id"]="anchor";anchor["kind"]="transformer";anchor.remove("binding");anchor.remove("bindingSlot");anchor["equipmentId"]="equipment-1";
        QJsonObject scene{{"schemaVersion",1},{"projectId","catalog-project"},{"screenId","state-test"},{"name","测试"},{"width",1000},{"height",700},{"background","#ffffff"},{"gridSize",10},{"elements",QJsonArray{style,anchor}},{"resources",QJsonArray{}},{"collector",QJsonObject{{"schemaVersion",1},{"stationName","站"},{"source","configured"},{"requiredElementIds",QJsonArray{"sw"}},{"devices",QJsonArray{QJsonObject{{"key","d"},{"code","D"},{"line","L"},{"branchBox",""},{"groupId","g"},{"anchorId","anchor"},{"detailElementIds",QJsonArray{}}}}}}}};
        const auto encodedScene=QJsonDocument(scene).toJson(QJsonDocument::Compact);QJsonObject decoded;QString sceneError;QVERIFY2(screens::decodeScreenScene(encodedScene,&decoded,&sceneError),qPrintable(sceneError));
        // Publication requires a real collector anchor and matching point sources.
        equipment::EquipmentDirectory directory;
        directory.projectId="catalog-project";
        directory.stations.append({"station-1","测试站",{},{}});
        equipment::Equipment device;
        device.equipmentId="equipment-1"; device.name="开关";
        device.stationId="station-1"; device.category="breaker";
        device.pointSlots.append({"state","位置",{equipment::PointSemantic::SinglePoint,
            equipment::PointSemantic::DoublePoint,equipment::PointSemantic::Enumeration}});
        device.pointBindings.append({"switch-state","state","point-unbound"});
        directory.equipment.append(device);
        const auto directoryBytes = equipment::encodeEquipmentDirectory(directory);
        QVERIFY(!directoryBytes.isEmpty());
        query.prepare("INSERT INTO project_equipment_directories(revision_id,row_version,directory_json) "
                      "VALUES('revision-live',1,?)");
        query.addBindValue(directoryBytes);
        QVERIFY(query.exec());
        auto unboundStyle=style;unboundStyle.remove("binding");auto unboundScene=scene;unboundScene["elements"]=QJsonArray{unboundStyle,anchor};
        query.prepare("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES('revision-live','state-test',1,?)");query.addBindValue(QJsonDocument(unboundScene).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        auto readiness=validateForwardingArtifact(db,u"catalog-project",u"revision-live",u"node-1",QByteArrayView{});QVERIFY(!readiness);QCOMPARE(readiness.error().diagnosticCode,QString("FORWARDING_ARTIFACT_INPUT_INVALID"));
        QVERIFY(query.exec("DELETE FROM project_screen_scenes WHERE revision_id='revision-live' AND screen_id='state-test'"));
        query.prepare("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES('revision-live','state-test',1,?)");query.addBindValue(encodedScene);QVERIFY(query.exec());
        QVERIFY(query.exec("UPDATE logical_points SET point_type='double_point',state_semantics=NULL WHERE revision_id='revision-live' AND point_id='point-unbound'"));
        readiness=validateScreenPublication(db,u"catalog-project",u"revision-live");
        QVERIFY(!readiness);
        QCOMPARE(readiness.error().diagnosticCode,QString("SCREEN_PUBLICATION_POINT_REFERENCE_INVALID"));
        query.prepare("UPDATE logical_points SET iec104_inputs=? "
                      "WHERE revision_id='revision-live' AND point_id='point-unbound'");
        query.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({{"state-input","new-channel",901,3,true}})));
        QVERIFY(query.exec());
        readiness=validateForwardingArtifact(db,u"catalog-project",u"revision-live",u"node-1",QByteArrayView{});QVERIFY(!readiness);QCOMPARE(readiness.error().diagnosticCode,QString("SCREEN_PUBLICATION_NOT_READY"));
        QVERIFY(update("double_point",codes));auto snapshot=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(snapshot);
        readiness=validateForwardingArtifact(db,u"catalog-project",u"revision-live",u"node-1",QByteArrayView{});QVERIFY(!readiness);QCOMPARE(readiness.error().diagnosticCode,QString("FORWARDING_ARTIFACT_INPUT_INVALID"));
        auto point=std::find_if(snapshot.value().points.cbegin(),snapshot.value().points.cend(),[](const auto &item){return item.pointId=="point-unbound";});QVERIFY(point!=snapshot.value().points.cend());QVERIFY(point->stateSemantics);QCOMPARE(point->stateSemantics->openValue,QString("on"));
        QVERIFY(query.exec("UPDATE logical_points SET iec104_inputs='[]' WHERE revision_id='revision-live' AND point_id='point-unbound'"));
        codes.openValue="A";codes.closedValue="B";QVERIFY(update("enumeration",codes));snapshot=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(snapshot);
        // The enum codes remain meaningful but do not establish a source.
        const auto enumScene = screens::resolveCollectorPointSemantics(scene,u"point-unbound",
            QJsonDocument::fromJson(project::encodeSinglePointStateSemantics(codes)).object());
        QVERIFY(screens::collectorPublishReady(enumScene));
        readiness=validateForwardingArtifact(db,u"catalog-project",u"revision-live",u"node-1",QByteArrayView{});
        QVERIFY(!readiness);
        QCOMPARE(readiness.error().diagnosticCode,QString("SCREEN_PUBLICATION_POINT_REFERENCE_INVALID"));
        QVERIFY(query.exec("DELETE FROM project_equipment_directories WHERE revision_id='revision-live'"));
        point=std::find_if(snapshot.value().points.cbegin(),snapshot.value().points.cend(),[](const auto &item){return item.pointId=="point-unbound";});QVERIFY(point!=snapshot.value().points.cend());QVERIFY(point->stateSemantics);QCOMPARE(point->stateSemantics->closedValue,QString("B"));
        const project::SinglePointStateSemantics original{QStringLiteral("正常"),QStringLiteral("故障"),QStringLiteral("default"),QStringLiteral("rules-v1"),QStringLiteral("fault")};QVERIFY(update("single_point",original));QVERIFY(query.exec("DELETE FROM project_screen_scenes WHERE revision_id='revision-live' AND screen_id='state-test'"));query.finish();db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("runtime-discrete-semantics-fixture"));
    QCOMPARE(byId.value(QStringLiteral("point-multiple")).sourceStatus, QStringLiteral("ambiguous"));
    QVERIFY(!byId.contains(QStringLiteral("point-missing")));
    const auto history = repository->snapshot(u"catalog-project", project::RuntimeCatalogPurpose::History);
    QVERIFY2(history, history ? "" : qPrintable(history.error().diagnosticCode)); QCOMPARE(history.value().points.size(), 6);
    byId.clear(); for (const auto &point : history.value().points) byId.insert(point.pointId, point);
    QVERIFY(byId.value(QStringLiteral("point-1")).channelKeys.contains(project::runtimeCatalogChannelKey(u"node-1", u"old-channel")));
    QCOMPARE(byId.value(QStringLiteral("point-removed")).sourceStatus, QStringLiteral("archived"));
    QVERIFY(byId.value(QStringLiteral("point-removed")).historySources.contains(QStringLiteral("events")));
    QVERIFY(byId.value(QStringLiteral("point-missing")).metadataUnavailable);
    QCOMPARE(byId.value(QStringLiteral("point-missing")).valueKind, QStringLiteral("unknown"));
    QVERIFY(byId.value(QStringLiteral("point-missing")).metadataRevisionId.isEmpty());
    QVERIFY(byId.value(QStringLiteral("point-missing")).historySources.contains(QStringLiteral("realtime")));
    QVERIFY(repository->verifyBaseline(history.value().project));
    // A screen reference annotates a selection but never selects by itself.
    {
        const QString name = QStringLiteral("runtime-history-selection-fixture");
        auto fixture = QSqlDatabase::addDatabase("QMYSQL", name);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, password));
        QSqlQuery query(fixture);
        const QJsonObject binding{{"pointId", "point-1"}, {"nodeId", "node-1"},
            {"property", "value"}, {"unit", "V"}, {"decimals", 2}, {"states", QJsonArray{}}};
        const QJsonObject element{{"id", "value-1"}, {"kind", "value"}, {"x", 10}, {"y", 10},
            {"width", 80}, {"height", 30}, {"rotation", 0}, {"layer", 1},
            {"templateVersion", 1}, {"stroke", "#00cc88"}, {"fill", "none"},
            {"strokeWidth", 2}, {"text", "Voltage"}, {"binding", binding}};
        const QJsonObject scene{{"schemaVersion", 1}, {"projectId", "catalog-project"},
            {"screenId", "main"}, {"name", "Main"}, {"width", 1200}, {"height", 800},
            {"background", "#101827"}, {"gridSize", 10}, {"elements", QJsonArray{element}},
            {"resources", QJsonArray{}}};
        query.prepare("INSERT INTO project_screen_scenes(revision_id,screen_id,row_version,scene_json) VALUES('revision-live','main',1,?)");
        query.addBindValue(QJsonDocument(scene).toJson(QJsonDocument::Compact)); QVERIFY(query.exec());
        auto points = MySqlLogicalPointRepository::connect(config, password); QVERIFY(points);
        const auto gate = [&] { return validateScreenPublication(fixture,u"catalog-project",u"revision-live"); };
        const auto replace = [&](QJsonObject candidate) {
            query.prepare("UPDATE project_screen_scenes SET scene_json=? WHERE revision_id='revision-live' AND screen_id='main'");
            query.addBindValue(QJsonDocument(candidate).toJson(QJsonDocument::Compact));
            return query.exec();
        };
        QVERIFY(gate());
        const auto verifyFailure = [&](const QJsonObject &item, const QString &code) {
            auto changed=scene;changed["elements"]=QJsonArray{item};
            QVERIFY(replace(changed));
            const auto result=gate();
            QVERIFY(!result);
            QCOMPARE(result.error().diagnosticCode,code);
        };
        auto item=element;
        item["equipmentId"]="nonexistent";
        verifyFailure(item,"SCREEN_PUBLICATION_EQUIPMENT_INVALID");
        item=element;item["linkScreenId"]="retired";
        verifyFailure(item,"SCREEN_PUBLICATION_LINK_INVALID");
        item["linkScreenId"]="main";
        auto linked=scene;linked["elements"]=QJsonArray{item};
        QVERIFY(replace(linked));QVERIFY(gate());
        auto other=binding;
        other["nodeId"]="node-2";item=element;item["binding"]=other;
        verifyFailure(item,"SCREEN_PUBLICATION_POINT_REFERENCE_INVALID");
        other["pointId"]="point-removed";other["nodeId"]="node-1";item["binding"]=other;
        verifyFailure(item,"SCREEN_PUBLICATION_POINT_REFERENCE_INVALID");
        other["pointId"]="point-1";other["property"]="state";item=element;
        item["statusBindings"]=QJsonObject{{"alarm",other}};
        verifyFailure(item,"SCREEN_PUBLICATION_POINT_TYPE_INVALID");
        other["pointId"]="point-unbound";item["statusBindings"]=QJsonObject{{"alarm",other}};
        verifyFailure(item,"SCREEN_PUBLICATION_POINT_REFERENCE_INVALID");
        auto mismatch=scene;mismatch["screenId"]="other";
        QVERIFY(replace(mismatch));QVERIFY(!gate());
        mismatch=scene;mismatch["projectId"]="another-project";
        QVERIFY(replace(mismatch));QVERIFY(!gate());
        QVERIFY(replace(scene));QVERIFY(gate());
        const auto searched = points.value()->searchInChannel(u"revision-live", {}, u"new-channel", u"新电", 100);
        QVERIFY(searched); QCOMPARE(searched.value().size(), 1); QCOMPARE(searched.value().first().pointId, QStringLiteral("point-1"));
        const auto wrongChannel = points.value()->searchInChannel(u"revision-live", {}, u"other-channel", u"新电", 100);
        QVERIFY(wrongChannel); QVERIFY(wrongChannel.value().isEmpty());
        QMap<QString, history::HistoryRecordPolicy> manual;
        manual.insert("point-unbound", {});
        const auto preview = points.value()->previewHistorySelection(u"catalog-project", u"revision-live", manual);
        QVERIFY2(preview, preview ? "" : qPrintable(preview.error().userMessage));
        QCOMPARE(preview.value().projectId, QStringLiteral("catalog-project"));
        QCOMPARE(preview.value().revisionId, QStringLiteral("revision-live"));
        QCOMPARE(preview.value().revisionRowVersion, quint64(1));
        QCOMPARE(preview.value().points.size(), 1);
        QVERIFY(!preview.value().points.contains("point-1"));
        QCOMPARE(preview.value().screenReferences.value("point-1"), (QStringList{"main"}));
        QCOMPARE(preview.value().pointTypes.value("point-1"),project::LogicalPointType::Analog);
        QCOMPARE(preview.value().selectedPointNames.value("point-unbound"),QStringLiteral("未绑定量测"));
        QVERIFY(preview.value().points["point-unbound"].manuallySelected);
        QVERIFY(query.exec("UPDATE project_channels SET node_id='node-2' WHERE revision_id='revision-live' AND channel_id='new-channel'"));
        const auto mismatched=points.value()->previewHistorySelection(u"catalog-project",u"revision-live",manual);
        QVERIFY(!mismatched);QCOMPARE(mismatched.error().diagnosticCode,QStringLiteral("HISTORY_SELECTION_BINDING_INVALID"));
        QVERIFY(query.exec("UPDATE project_channels SET node_id='node-1' WHERE revision_id='revision-live' AND channel_id='new-channel'"));
        QVERIFY(!points.value()->previewHistorySelection(u"catalog-project-2", u"revision-live", manual));
        manual.insert("unknown-point", {});
        QVERIFY(!points.value()->previewHistorySelection(u"catalog-project", u"revision-live", manual));
        manual.remove("unknown-point");
        query.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='revision-live' AND point_id='point-unbound'");
        query.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{}))); QVERIFY(query.exec());
        const auto storedPreview=points.value()->previewStoredHistorySelection(u"catalog-project",u"revision-live");
        QVERIFY2(storedPreview,storedPreview?"":qPrintable(storedPreview.error().userMessage));
        QCOMPARE(storedPreview.value().points.size(),1);
        QVERIFY(storedPreview.value().points["point-unbound"].manuallySelected);
        QVERIFY(!storedPreview.value().points.contains("point-1"));
        QVERIFY(query.exec("UPDATE logical_points SET history_policy=NULL WHERE revision_id='revision-live' AND point_id='point-unbound'"));
        QVERIFY(query.exec("UPDATE project_screen_scenes SET scene_json='{}' WHERE revision_id='revision-live' AND screen_id='main'"));
        QVERIFY(!points.value()->previewHistorySelection(u"catalog-project", u"revision-live", manual));
        QVERIFY(query.exec("DELETE FROM project_screen_scenes WHERE revision_id='revision-live' AND screen_id='main'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("runtime-history-selection-fixture"));
    // The receipt, audit and changes share one transaction. A failed
    // point or a revoked authorization must not leave a partial draft.
    {
        const QString name = QStringLiteral("runtime-history-write-fixture");
        auto fixture = QSqlDatabase::addDatabase("QMYSQL", name);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, password));
        QSqlQuery query(fixture);
        QVERIFY(query.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) "
            "VALUES('history-draft','catalog-project',NULL,3,'draft','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(query.exec("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,iec104_inputs,row_version,created_at,updated_at) "
            "SELECT 'history-draft',point_id,point_type,point_name,unit,'[]',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6) FROM logical_points "
            "WHERE revision_id='revision-live' AND point_id IN ('point-1','point-unbound')"));
        const auto setup = project::emptyEngineeringSetup(u"catalog-project", u"central");
        query.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('history-draft',1,?)");
        query.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact)); QVERIFY(query.exec());
        auto points = MySqlLogicalPointRepository::connect(config, password); QVERIFY(points);
        // The production-private ledger is exercised against a disposable table.
        // Freshness and the cross-process recovery fence remain simulated.
        QVERIFY(query.exec("CREATE TABLE project_engineering_generation_intents (project_id VARCHAR(64) NOT NULL, revision_id VARCHAR(64) NOT NULL, operation_id VARCHAR(64) NOT NULL, actor_user_id VARCHAR(64) NOT NULL, session_id VARCHAR(64) NOT NULL, request_sha256 CHAR(64) NOT NULL, recovery_epoch BINARY(32) NOT NULL, expected_setup_version BIGINT UNSIGNED NOT NULL, expected_revision_version BIGINT UNSIGNED NOT NULL, state VARCHAR(20) NOT NULL, setup_version BIGINT UNSIGNED NOT NULL, revision_version BIGINT UNSIGNED NOT NULL, rejection_code VARCHAR(64) NOT NULL, PRIMARY KEY(project_id,operation_id)) ENGINE=InnoDB"));
        QVERIFY(query.exec("CREATE TABLE test_generation_effect (id INT PRIMARY KEY) ENGINE=InnoDB"));
        using namespace generation_fixture;
        project::EngineeringGenerationBinding binding{"catalog-project", "history-draft", "race-commit", "test-actor", "test-session", QByteArray(64,'a'), QByteArray(32,'e'), 1, 1};
        const auto auth = [] { return true; };
        const auto epoch = [&binding] { return binding.recoveryEpoch; };
        auto wrongProject = binding; wrongProject.projectId="catalog-project-2"; wrongProject.operationId="cross-project-revision";
        QCOMPARE(change(fixture, wrongProject, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Conflict);
        // A missing row is never proof that an earlier dispatch cannot arrive.
        // Registration requires a separately authenticated fresh-ID capability.
        QCOMPARE(powercommscada::persistence::mysql::generation_ledger::change(
            fixture, binding, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Conflict);
        auto legacyBinding = binding; legacyBinding.operationId = "legacy-receipt";
        query.prepare("INSERT INTO project_engineering_operations(project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at) VALUES(?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))");
        for (const auto &v : QList<QVariant>{legacyBinding.projectId,legacyBinding.revisionId,legacyBinding.operationId,legacyBinding.actorUserId,QStringLiteral("save"),legacyBinding.requestSha256,qulonglong(2),qulonglong(2)}) query.addBindValue(v);
        QVERIFY(query.exec());
        QCOMPARE(change(fixture, legacyBinding, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Conflict);
        QVERIFY(query.exec("DELETE FROM project_engineering_operations WHERE operation_id='legacy-receipt'"));
        auto deniedBinding = binding; deniedBinding.operationId = "revoked-registration";
        int authCalls = 0;
        QCOMPARE(change(fixture, deniedBinding, [&] { return ++authCalls < 3; }, epoch, true,
                        project::EngineeringGenerationState::Registered), Result::Forbidden);
        QVERIFY(query.exec("SELECT COUNT(*) FROM project_engineering_generation_intents WHERE operation_id='revoked-registration'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 0); query.finish();
        auto lateBinding = binding; lateBinding.operationId = "late-registration";
        QCOMPARE(powercommscada::persistence::mysql::generation_ledger::change(
            fixture, lateBinding, auth, epoch, false, project::EngineeringGenerationState::Sealed), Result::Conflict);
        QCOMPARE(change(fixture, lateBinding, auth, epoch, false, project::EngineeringGenerationState::Sealed), Result::Applied);
        // A delayed register sees the sealed record. It must never dispatch.
        QCOMPARE(change(fixture, lateBinding, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Terminal);
        QVERIFY(query.exec("SELECT state FROM project_engineering_generation_intents WHERE operation_id='late-registration'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toString(), QStringLiteral("sealed")); query.finish();
        QCOMPARE(change(fixture, binding, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Applied);
        QCOMPARE(change(fixture, binding, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Replay);
        auto differentBinding = binding; differentBinding.sessionId = "other-session";
        QCOMPARE(change(fixture, differentBinding, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Conflict);
        auto rollbackBinding = binding; rollbackBinding.operationId = "rollback-generation";
        QCOMPARE(change(fixture, rollbackBinding, auth, epoch, true, project::EngineeringGenerationState::Registered), Result::Applied);
        const project::EngineeringGenerationTerminal terminal{2, 2, {}};
        const auto rollbackBody = [&](QSqlDatabase &db) {
            QSqlQuery q(db); if (!q.exec("INSERT INTO test_generation_effect VALUES(99)")) return false;
            q.prepare("INSERT INTO project_engineering_operations(project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at) VALUES(?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))");
            for (const auto &v : QList<QVariant>{rollbackBinding.projectId,rollbackBinding.revisionId,rollbackBinding.operationId,rollbackBinding.actorUserId,QStringLiteral("generate"),rollbackBinding.requestSha256,QVariant::fromValue(terminal.setupRowVersion),QVariant::fromValue(terminal.revisionRowVersion)}) q.addBindValue(v);
            if (!q.exec()) return false;
            return false; // injected failure after both writes
        };
        QCOMPARE(change(fixture, rollbackBinding, auth, epoch, false, project::EngineeringGenerationState::Committed, terminal, rollbackBody), Result::StorageFailure);
        QVERIFY(query.exec("SELECT COUNT(*) FROM test_generation_effect")); QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 0); query.finish();
        QVERIFY(query.exec("SELECT COUNT(*) FROM project_engineering_operations WHERE operation_id='rollback-generation'")); QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 0); query.finish();
        QCOMPARE(change(fixture, rollbackBinding, auth, epoch, false, project::EngineeringGenerationState::Sealed), Result::Applied);
        QCOMPARE(change(fixture, rollbackBinding, auth, epoch, false, project::EngineeringGenerationState::Committed, terminal, rollbackBody), Result::Conflict);
        // Model the legacy transaction's required order: lock project, honor
        // an exact existing receipt, then consult the new reservation table.
        enum class LegacyOutcome { Applied, Replay, Reserved, Failure };
        const auto legacyWrite = [](QSqlDatabase &db, const project::EngineeringGenerationBinding &b,
                                    const std::function<void()> &afterLock = {}) {
            if (!db.transaction()) return LegacyOutcome::Failure;
            struct Rollback { QSqlDatabase &db; bool active=true; ~Rollback(){if(active) db.rollback();} } rollback{db};
            QSqlQuery q(db);
            q.prepare("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"); q.addBindValue(b.projectId);
            if (!q.exec() || !q.next()) return LegacyOutcome::Failure;
            q.finish(); if (afterLock) afterLock();
            q.prepare("SELECT actor_user_id,action,request_sha256 FROM project_engineering_operations WHERE project_id=? AND operation_id=?");
            q.addBindValue(b.projectId); q.addBindValue(b.operationId);
            if (!q.exec()) return LegacyOutcome::Failure;
            if (q.next()) {
                if (q.value(0).toString()!=b.actorUserId || q.value(1).toString()!=u"save"
                    || q.value(2).toByteArray()!=b.requestSha256) return LegacyOutcome::Failure;
                return LegacyOutcome::Replay;
            }
            if (q.lastError().isValid()) return LegacyOutcome::Failure;
            q.finish();
            const auto guard=powercommscada::persistence::mysql::generation_ledger::guardLegacyWrite(db,b.projectId,b.operationId);
            if (guard==powercommscada::persistence::mysql::generation_ledger::LegacyWriteDecision::Reserved) return LegacyOutcome::Reserved;
            if (guard!=powercommscada::persistence::mysql::generation_ledger::LegacyWriteDecision::Allowed) return LegacyOutcome::Failure;
            q.prepare("INSERT INTO project_engineering_operations(project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at) VALUES(?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))");
            for(const auto &v:QList<QVariant>{b.projectId,b.revisionId,b.operationId,b.actorUserId,QStringLiteral("save"),b.requestSha256,qulonglong(2),qulonglong(2)}) q.addBindValue(v);
            if(!q.exec() || !db.commit()) return LegacyOutcome::Failure;
            rollback.active=false; return LegacyOutcome::Applied;
        };
        QCOMPARE(legacyWrite(fixture,binding), LegacyOutcome::Reserved);
        QCOMPARE(legacyWrite(fixture,lateBinding), LegacyOutcome::Reserved);
        auto oldBinding=binding; oldBinding.operationId="legacy-normal";
        QCOMPARE(legacyWrite(fixture,oldBinding), LegacyOutcome::Applied);
        QCOMPARE(legacyWrite(fixture,oldBinding), LegacyOutcome::Replay);
        QCOMPARE(change(fixture,oldBinding,auth,epoch,true,project::EngineeringGenerationState::Registered), Result::Conflict);
        // A pre-existing, exactly matching old receipt retains replay priority
        // even if an inconsistent imported reservation also has this ID.
        QVERIFY(query.exec("INSERT INTO project_engineering_generation_intents SELECT project_id,revision_id,'legacy-normal',actor_user_id,session_id,request_sha256,recovery_epoch,expected_setup_version,expected_revision_version,state,setup_version,revision_version,rejection_code FROM project_engineering_generation_intents WHERE operation_id='race-commit'"));
        QCOMPARE(legacyWrite(fixture,oldBinding), LegacyOutcome::Replay);
        QVERIFY(query.exec("DELETE FROM project_engineering_generation_intents WHERE operation_id='legacy-normal'"));

        // Registration holds the project lock: a concurrent legacy write may
        // enter only after it commits, and must then see the reservation.
        for (const auto target : {project::EngineeringGenerationState::Registered, project::EngineeringGenerationState::Sealed}) {
        auto raceBinding=binding; raceBinding.operationId=target==project::EngineeringGenerationState::Registered ? "registration-wins" : "sealing-wins";
        std::promise<void> registrationLocked, releaseRegistration;
        auto registrationLockedFuture=registrationLocked.get_future();
        auto releaseRegistrationFuture=releaseRegistration.get_future().share();
        auto registering=std::async(std::launch::async,[config,password,raceBinding,target,&registrationLocked,releaseRegistrationFuture] {
            const auto name=QStringLiteral("test-registration-race-connection");
            auto db=QSqlDatabase::addDatabase("QMYSQL",name); db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(config.databaseName);
            if(!db.open(config.username,password)) return Result::StorageFailure;
            const auto result=powercommscada::persistence::mysql::generation_ledger::change(db,raceBinding,[]{return true;},[&]{return raceBinding.recoveryEpoch;},target==project::EngineeringGenerationState::Registered,target,{}, {}, [&]{registrationLocked.set_value();return releaseRegistrationFuture.wait_for(std::chrono::seconds(10))==std::future_status::ready;});
            db.close();db={};QSqlDatabase::removeDatabase(name);return result;
        });
        const bool registrationEntered=registrationLockedFuture.wait_for(std::chrono::seconds(5))==std::future_status::ready;
        auto concurrentLegacy=std::async(std::launch::async,[config,password,raceBinding,&legacyWrite] {
            const auto name=QStringLiteral("test-legacy-race-connection");
            auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
            if(!db.open(config.username,password)) return LegacyOutcome::Failure;
            const auto result=legacyWrite(db,raceBinding);db.close();db={};QSqlDatabase::removeDatabase(name);return result;
        });
        const bool legacyWaited=concurrentLegacy.wait_for(std::chrono::milliseconds(250))==std::future_status::timeout;
        releaseRegistration.set_value(); const auto registrationResult=registering.get();const auto legacyResult=concurrentLegacy.get();
        QVERIFY(registrationEntered);QVERIFY(legacyWaited);QCOMPARE(registrationResult,Result::Applied);QCOMPARE(legacyResult,LegacyOutcome::Reserved);
        }
        // Reverse winner: while the legacy write holds the project lock, a
        // registration waits and must detect the newly committed old receipt.
        auto legacyWins=binding; legacyWins.operationId="legacy-wins";
        std::promise<void> oldLocked, releaseOld;
        auto oldLockedFuture=oldLocked.get_future();auto releaseOldFuture=releaseOld.get_future().share();
        auto oldWriting=std::async(std::launch::async,[config,password,legacyWins,&legacyWrite,&oldLocked,releaseOldFuture] {
            const auto name=QStringLiteral("test-legacy-wins-connection");
            auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
            if(!db.open(config.username,password)) return LegacyOutcome::Failure;
            const auto result=legacyWrite(db,legacyWins,[&]{oldLocked.set_value();releaseOldFuture.wait_for(std::chrono::seconds(10));});
            db.close();db={};QSqlDatabase::removeDatabase(name);return result;
        });
        const bool oldEntered=oldLockedFuture.wait_for(std::chrono::seconds(5))==std::future_status::ready;
        auto newRegistering=std::async(std::launch::async,[config,password,legacyWins] {
            const auto name=QStringLiteral("test-register-waits-connection");
            auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
            if(!db.open(config.username,password)) return Result::StorageFailure;
            const auto result=change(db,legacyWins,[]{return true;},[&]{return legacyWins.recoveryEpoch;},true,project::EngineeringGenerationState::Registered);
            db.close();db={};QSqlDatabase::removeDatabase(name);return result;
        });
        const bool newWaited=newRegistering.wait_for(std::chrono::milliseconds(250))==std::future_status::timeout;
        releaseOld.set_value();const auto oldResult=oldWriting.get();const auto newResult=newRegistering.get();
        QVERIFY(oldEntered);QVERIFY(newWaited);QCOMPARE(oldResult,LegacyOutcome::Applied);QCOMPARE(newResult,Result::Conflict);
        QVERIFY(query.exec("DELETE FROM project_engineering_operations WHERE operation_id IN ('legacy-normal','legacy-wins')"));
        std::promise<void> inBody, releaseBody;
        auto inBodyFuture = inBody.get_future(); auto releaseFuture = releaseBody.get_future().share();
        auto committing = std::async(std::launch::async, [config, password, binding, &inBody, releaseFuture, terminal] {
            const auto name = QStringLiteral("test-generation-commit-connection");
            auto db = QSqlDatabase::addDatabase("QMYSQL", name);
            db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(config.databaseName);
            if (!db.open(config.username, password)) return Result::StorageFailure;
            const auto result = change(db, binding, [] { return true; }, [&] { return binding.recoveryEpoch; }, false,
                project::EngineeringGenerationState::Committed, terminal, [&](QSqlDatabase &sameConnection) {
                    QSqlQuery q(sameConnection); if (!q.exec("INSERT INTO test_generation_effect VALUES(1)")) return false;
                    q.prepare("INSERT INTO project_engineering_operations(project_id,revision_id,operation_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version,created_at) VALUES(?,?,?,?,?,?,?,?,UTC_TIMESTAMP(6))");
                    for (const auto &v : QList<QVariant>{binding.projectId,binding.revisionId,binding.operationId,binding.actorUserId,QStringLiteral("generate"),binding.requestSha256,QVariant::fromValue(terminal.setupRowVersion),QVariant::fromValue(terminal.revisionRowVersion)}) q.addBindValue(v);
                    if (!q.exec()) return false;
                    inBody.set_value(); return releaseFuture.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
                });
            db.close(); db = {}; QSqlDatabase::removeDatabase(name); return result;
        });
        const bool bodyEntered = inBodyFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        auto sealing = std::async(std::launch::async, [config, password, binding] {
            const auto name = QStringLiteral("test-generation-seal-connection");
            auto db = QSqlDatabase::addDatabase("QMYSQL", name);
            db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(config.databaseName);
            if (!db.open(config.username, password)) return Result::StorageFailure;
            const auto result = change(db, binding, [] { return true; }, [&] { return binding.recoveryEpoch; }, false, project::EngineeringGenerationState::Sealed);
            db.close(); db = {}; QSqlDatabase::removeDatabase(name); return result;
        });
        const bool sealWaited = sealing.wait_for(std::chrono::milliseconds(250)) == std::future_status::timeout;
        releaseBody.set_value(); const auto committed = committing.get(); const auto sealed = sealing.get();
        QVERIFY(bodyEntered); QVERIFY(sealWaited); QCOMPARE(committed, Result::Applied); QCOMPARE(sealed, Result::Conflict);
        QVERIFY(query.exec("SELECT COUNT(*) FROM test_generation_effect WHERE id=1")); QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 1); query.finish();
        QCOMPARE(change(fixture, binding, auth, epoch, false, project::EngineeringGenerationState::Committed, terminal, rollbackBody), Result::Replay);
        differentBinding = binding; differentBinding.requestSha256 = QByteArray(64, 'b');
        QCOMPARE(change(fixture, differentBinding, auth, epoch, false, project::EngineeringGenerationState::Committed, terminal, rollbackBody), Result::Conflict);
        QVERIFY(query.exec("DELETE FROM project_engineering_operations WHERE project_id='catalog-project' AND operation_id='race-commit'"));
        QVERIFY(query.exec("DROP TABLE test_generation_effect")); QVERIFY(query.exec("DROP TABLE project_engineering_generation_intents"));
        QCOMPARE(powercommscada::persistence::mysql::generation_ledger::guardLegacyWrite(
            fixture,binding.projectId,binding.operationId),
            powercommscada::persistence::mysql::generation_ledger::LegacyWriteDecision::StorageFailure);
        int operationNumber = 0;
        const auto write = [&](quint64 version, const auto &policies, std::function<bool()> authorize, QString operationId = {}) {
            project::EngineeringWriteContext context;
            context.operationId = operationId.isEmpty() ? QStringLiteral("history-operation-%1").arg(++operationNumber) : operationId;
            context.actorUserId = QStringLiteral("test-actor"); context.authorize = std::move(authorize);
            return points.value()->updateHistoryPoliciesInDraft(u"catalog-project", u"history-draft", version, policies, context);
        };
        QMap<QString, std::optional<history::HistoryRecordPolicy>> changes;
        changes.insert("point-1", history::HistoryRecordPolicy{});
        changes.insert("point-unbound", history::HistoryRecordPolicy{});
        // A history write must wait for the same project lock as generation,
        // then recheck authorization before changing a point or its receipt.
        QVERIFY(fixture.transaction());
        QVERIFY(query.exec("SELECT project_id FROM projects WHERE project_id='catalog-project' FOR UPDATE"));
        QVERIFY(query.next()); query.finish();
        std::promise<void> entered;
        auto enteredFuture = entered.get_future();
        std::atomic_bool authorized{true};
        auto blockedWrite = std::async(std::launch::async, [config, password, changes, &entered, &authorized] {
            auto connection = MySqlLogicalPointRepository::connect(config, password);
            if (!connection) return DbResult<project::EngineeringWriteResult>::failure(connection.error());
            project::EngineeringWriteContext context;
            context.operationId = QStringLiteral("history-project-lock"); context.actorUserId = QStringLiteral("test-actor");
            int calls = 0;
            context.authorize = [&] { if (++calls == 1) entered.set_value(); return authorized.load(); };
            return connection.value()->updateHistoryPoliciesInDraft(u"catalog-project", u"history-draft", 1, changes, context);
        });
        const bool enteredInTime = enteredFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        const bool waitedForProject = blockedWrite.wait_for(std::chrono::milliseconds(250)) == std::future_status::timeout;
        authorized = false;
        const bool released = fixture.commit();
        const auto afterRelease = blockedWrite.get();
        QVERIFY(enteredInTime); QVERIFY(waitedForProject); QVERIFY(released);
        QVERIFY(!afterRelease); QCOMPARE(afterRelease.error().code, DbErrorCode::PermissionDenied);
        QVERIFY(!points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        QVERIFY(query.exec("SELECT COUNT(*) FROM project_engineering_operations WHERE operation_id='history-project-lock'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 0); query.finish();
        int checks = 0;
        const auto revoked = write(1, changes,
            [&] { return ++checks < 4; });
        QVERIFY(!revoked); QCOMPARE(revoked.error().code, DbErrorCode::PermissionDenied);
        QVERIFY(!points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        QVERIFY(query.exec("SELECT COUNT(*) FROM project_engineering_operations WHERE operation_id='history-operation-1'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 0); query.finish();
        QVERIFY(query.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE task_id='history-operation-1'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 0); query.finish();
        changes.insert("zz-missing", history::HistoryRecordPolicy{});
        QVERIFY(!write(1, changes, [] { return true; }));
        QVERIFY(!points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        changes.remove("zz-missing");
        const auto saved = write(1, changes, [] { return true; }, "history-replay");
        QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode)); QCOMPARE(saved.value().operation.revisionRowVersion, quint64(2));
        QVERIFY(points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        QVERIFY(points.value()->find(u"history-draft", u"point-unbound").value()->historyPolicy);
        const auto replay = write(1, changes, [] { return true; }, "history-replay");
        QVERIFY(replay); QVERIFY(replay.value().replayed); QCOMPARE(replay.value().operation.revisionRowVersion, quint64(2));
        const auto revokedReplay = write(1, changes, [] { return false; }, "history-replay");
        QVERIFY(!revokedReplay); QCOMPARE(revokedReplay.error().code, DbErrorCode::PermissionDenied);
        project::EngineeringWriteContext otherActor;
        otherActor.operationId = QStringLiteral("history-replay"); otherActor.actorUserId = QStringLiteral("other-actor");
        otherActor.authorize = [] { return true; };
        const auto wrongActor = points.value()->updateHistoryPoliciesInDraft(u"catalog-project", u"history-draft", 1, changes, otherActor);
        QVERIFY(!wrongActor); QCOMPARE(wrongActor.error().code, DbErrorCode::Conflict);
        auto receipts = MySqlEngineeringSetupRepository::connect(config, password); QVERIFY(receipts);
        const auto receipt = receipts.value()->operation(u"catalog-project", u"history-replay");
        QVERIFY(receipt); QVERIFY(receipt.value()); QCOMPARE(receipt.value()->action, QStringLiteral("historySelect"));
        QCOMPARE(receipt.value()->requestSha256, saved.value().operation.requestSha256);
        auto different = changes; different.remove("point-1");
        const auto reused = write(1, different, [] { return true; }, "history-replay");
        QVERIFY(!reused); QCOMPARE(reused.error().code, DbErrorCode::Conflict);
        QVERIFY(query.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE action='project.engineering.historySelect' AND task_id='history-replay'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 1); query.finish();
        QVERIFY(!write(1, changes, [] { return true; }));
        changes.clear(); changes.insert("point-1", std::nullopt);
        QVERIFY(query.exec("CREATE TRIGGER history_selection_audit_failure BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='audit unavailable'"));
        const auto auditFailure = write(2, changes, [] { return true; });
        QVERIFY(query.exec("DROP TRIGGER history_selection_audit_failure"));
        QVERIFY(!auditFailure);
        QVERIFY(points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        QVERIFY(query.exec("SELECT row_version FROM project_revisions WHERE revision_id='history-draft'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toULongLong(), quint64(2)); query.finish();
        const auto disabled = write(2, changes, [] { return true; });
        QVERIFY(disabled); QCOMPARE(disabled.value().operation.revisionRowVersion, quint64(3));
        QVERIFY(!points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        const QString digits = QStringLiteral("(SELECT 0 n UNION ALL SELECT 1 UNION ALL SELECT 2 UNION ALL SELECT 3 UNION ALL SELECT 4 UNION ALL SELECT 5 UNION ALL SELECT 6 UNION ALL SELECT 7 UNION ALL SELECT 8 UNION ALL SELECT 9)");
        const QString fill = QStringLiteral("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,iec104_inputs,history_policy,row_version,created_at,updated_at) "
            "SELECT 'history-draft',CONCAT('capacity-',a.n,b.n,c.n,d.n,e.n),'single_point','容量点','','[]',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6) "
            "FROM %1 a CROSS JOIN %1 b CROSS JOIN %1 c CROSS JOIN %1 d CROSS JOIN %1 e CROSS JOIN logical_points p "
            "WHERE p.revision_id='history-draft' AND p.point_id='point-unbound' LIMIT 49999").arg(digits);
        QVERIFY2(query.exec(fill), qPrintable(query.lastError().text()));
        changes.clear();
        QVERIFY(query.exec("SELECT point_id FROM logical_points WHERE revision_id='history-draft' AND point_id LIKE 'capacity-%'"));
        while(query.next()) changes.insert(query.value(0).toString(),history::HistoryRecordPolicy{});
        QCOMPARE(changes.size(),49999); query.finish();
        changes.insert("point-unbound",history::HistoryRecordPolicy{});
        QElapsedTimer fullEdit;fullEdit.start();
        const auto full=write(3,changes,[]{return true;},"history-full-50000");
        QVERIFY2(full,full?"":qPrintable(full.error().diagnosticCode));
        QCOMPARE(full.value().operation.revisionRowVersion,quint64(4));
        qInfo("50000-point atomic selection: %lld ms",fullEdit.elapsed());
        const auto fullReplay=write(3,changes,[]{return true;},"history-full-50000");
        QVERIFY(fullReplay&&fullReplay.value().replayed);
        const auto fullRead=points.value()->previewStoredHistorySelection(u"catalog-project",u"history-draft");
        QVERIFY2(fullRead,fullRead?"":qPrintable(fullRead.error().diagnosticCode));
        QCOMPARE(fullRead.value().points.size(),50000);
        changes.clear(); changes.insert("point-1", history::HistoryRecordPolicy{});
        const auto overflow = write(4, changes, [] { return true; });
        QVERIFY(!overflow); QCOMPARE(overflow.error().code, DbErrorCode::CapacityExceeded);
        QVERIFY(!points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        QVERIFY(query.exec("SELECT row_version FROM project_revisions WHERE revision_id='history-draft'"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toULongLong(), quint64(4)); query.finish();
        // Even an independently edited draft cannot bypass the publication
        // gate by using the old per-point editing API.
        QVERIFY(query.exec("UPDATE logical_points a JOIN logical_points b ON b.revision_id=a.revision_id AND b.point_id='point-unbound' SET a.history_policy=b.history_policy WHERE a.revision_id='history-draft' AND a.point_id='point-1'"));
        auto revisions=MySqlProjectRevisionRepository::connect(config,password);QVERIFY(revisions);
        auto invalidBundle=revisions.value()->loadDraftRealtimeBundleSource(u"history-draft");QVERIFY(!invalidBundle);QCOMPARE(invalidBundle.error().diagnosticCode,QString("HISTORY_SELECTION_POINT_LIMIT"));
        auto invalidLegacy=revisions.value()->loadDraftRuntimeModelSource(u"history-draft");QVERIFY(!invalidLegacy);QCOMPARE(invalidLegacy.error().diagnosticCode,QString("HISTORY_SELECTION_POINT_LIMIT"));
        QVERIFY(query.exec("UPDATE logical_points SET history_policy=NULL WHERE revision_id='history-draft' AND point_id='point-1'"));
        changes.insert("point-unbound", std::nullopt);
        const auto replacement = write(4, changes, [] { return true; });
        QVERIFY2(replacement, replacement ? "" : qPrintable(replacement.error().diagnosticCode));
        QCOMPARE(replacement.value().operation.revisionRowVersion, quint64(5));
        QVERIFY(points.value()->find(u"history-draft", u"point-1").value()->historyPolicy);
        QVERIFY(!points.value()->find(u"history-draft", u"point-unbound").value()->historyPolicy);
        changes.clear();
        QVERIFY(query.exec("SELECT point_id FROM logical_points WHERE revision_id='history-draft' AND point_id LIKE 'capacity-%' ORDER BY point_id LIMIT 3000"));
        while (query.next()) changes.insert(query.value(0).toString(), std::nullopt);
        QCOMPARE(changes.size(), 3000); query.finish();
        QElapsedTimer writeTimer; writeTimer.start();
        const auto bulk = write(5, changes, [] { return true; });
        QVERIFY2(bulk, bulk ? "" : qPrintable(bulk.error().diagnosticCode)); QCOMPARE(bulk.value().operation.revisionRowVersion, quint64(6));
        qInfo("3000-point atomic history policy update: %lld ms", writeTimer.elapsed());
        QVERIFY(query.exec("SELECT COUNT(*) FROM logical_points WHERE revision_id='history-draft' AND history_policy IS NOT NULL"));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(), 47000); query.finish();
        auto auxiliarySetup=setup;auxiliarySetup["scheme"]="auxiliary";
        query.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='history-draft'");
        query.addBindValue(QJsonDocument(auxiliarySetup).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        changes={{"point-unbound",history::HistoryRecordPolicy{}}};
        QVERIFY(!write(6,changes,[]{return false;}));
        const auto auxiliaryWrite=write(6,changes,[]{return true;},"auxiliary-history-select");
        QVERIFY2(auxiliaryWrite,auxiliaryWrite?"":qPrintable(auxiliaryWrite.error().diagnosticCode));
        QCOMPARE(auxiliaryWrite.value().operation.revisionRowVersion,quint64(7));
        QVERIFY(points.value()->find(u"history-draft",u"point-unbound").value()->historyPolicy);
        QVERIFY(points.value()->find(u"history-draft",u"point-1").value()->historyPolicy);
        const auto auxiliaryReplay=write(6,changes,[]{return true;},"auxiliary-history-select");
        QVERIFY(auxiliaryReplay);QCOMPARE(auxiliaryReplay.value().operation.revisionRowVersion,quint64(7));
        QVERIFY(query.exec("DELETE FROM project_engineering_operations WHERE revision_id='history-draft'"));
        QVERIFY(query.exec("DELETE FROM project_engineering_setups WHERE revision_id='history-draft'"));
        QVERIFY(query.exec("DELETE FROM logical_points WHERE revision_id='history-draft'"));
        QVERIFY(query.exec("DELETE FROM project_revisions WHERE revision_id='history-draft'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("runtime-history-write-fixture"));
    // Disposable SQL fixtures model successive immutable revision settings;
    // production writes remain draft-only and go through publication.
    {
        const QString name=QStringLiteral("runtime-history-switch-fixture");
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",name);
        fixture.setHostName(config.host);fixture.setPort(config.port);fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username,password));QSqlQuery query(fixture);
        auto points=MySqlLogicalPointRepository::connect(config,password);QVERIFY(points);
        auto unconfigured=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(unconfigured&&!unconfigured.value());
        query.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='revision-live' AND point_id='point-1'");
        query.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(query.exec());
        auto setup=project::emptyEngineeringSetup(u"catalog-project",u"auxiliary");
        setup["historyRecordingEnabled"]=true;
        for(const auto &scheme:{QString("forward"),QString("auxiliary"),QString("central")}) {
            auto missing=project::emptyEngineeringSetup(u"catalog-project",scheme);missing.remove("historyRecordingEnabled");
            query.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('revision-live',1,?) ON DUPLICATE KEY UPDATE setup_json=VALUES(setup_json)");
            query.addBindValue(QJsonDocument(missing).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
            const auto setting=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(setting);QCOMPARE(setting.value(),scheme=="central");
            const auto projected=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(projected);
            for(const auto &point:projected.value().points)if(point.pointId==u"point-1")
                QCOMPARE(point.historyRecording,scheme=="forward"?QString("unsupported"):scheme=="central"?QString("realtime"):QString("disabled"));
        }
        // Central selected points feed both the realtime and SOE consumers,
        // regardless of the legacy inputSource marker in the saved policy.
        history::HistoryRecordPolicy eventPolicy;eventPolicy.inputSource=history::HistoryInputSource::Events;
        query.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='revision-live' AND point_id='point-1'");query.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(eventPolicy)));QVERIFY(query.exec());
        auto centralRealtime=points.value()->publishedHistoryPolicies(u"catalog-project",u"revision-live",u"node-1");QVERIFY(centralRealtime);QVERIFY(centralRealtime.value().contains("point-1"));QCOMPARE(centralRealtime.value()["point-1"].inputSource,history::HistoryInputSource::Realtime);
        auto centralEvents=points.value()->publishedHistoryPolicies(u"catalog-project",u"revision-live",u"node-1",false,{},true);QVERIFY(centralEvents);QCOMPARE(centralEvents.value()["point-1"].inputSource,history::HistoryInputSource::Events);
        const auto centralProjection=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(centralProjection);for(const auto &p:centralProjection.value().points)if(p.pointId==u"point-1")QCOMPARE(p.historyRecording,QString("realtime"));
        query.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='revision-live'");
        query.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        const auto auxiliaryPolicies=points.value()->publishedHistoryPolicies(u"catalog-project",u"revision-live",u"node-1");
        QVERIFY(auxiliaryPolicies);QCOMPARE(auxiliaryPolicies.value()["point-1"].inputSource,history::HistoryInputSource::Events);
        const auto auxiliaryProjection=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(auxiliaryProjection);
        for(const auto &p:auxiliaryProjection.value().points)if(p.pointId==u"point-1")QCOMPARE(p.historyRecording,QString("events"));
        query.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='revision-live' AND point_id='point-1'");query.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(query.exec());
        // The forwarding business is realtime only even with an explicit true.
        auto forwarding=project::emptyEngineeringSetup(u"catalog-project",u"forward");forwarding["historyRecordingEnabled"]=true;
        query.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('revision-live',1,?) ON DUPLICATE KEY UPDATE setup_json=VALUES(setup_json)");
        query.addBindValue(QJsonDocument(forwarding).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        const auto forwardGate=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(forwardGate&&!forwardGate.value());
        const auto forwardPolicies=points.value()->publishedHistoryPolicies(u"catalog-project",u"revision-live",u"node-1");
        QVERIFY(forwardPolicies&&forwardPolicies.value().isEmpty());
        const auto forwardCatalog=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(forwardCatalog);
        bool forwardUnsupported=false;for(const auto &point:forwardCatalog.value().points)if(point.pointId==u"point-1")
            forwardUnsupported=point.historyRecording==u"unsupported";QVERIFY(forwardUnsupported);
        for(const auto &value:QList<QJsonValue>{false,true,QJsonValue("false"),QJsonValue::Null}) {
            setup["historyRecordingEnabled"]=value;
            query.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('revision-live',1,?) ON DUPLICATE KEY UPDATE setup_json=VALUES(setup_json)");
            query.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
            auto enabled=points.value()->historyRecordingEnabled(u"revision-live");
            const auto projected=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);
            if(!value.isBool()){QVERIFY(!enabled);QVERIFY(!projected);continue;}
            QVERIFY(enabled);QCOMPARE(enabled.value(),value.toBool());QVERIFY(projected);
            bool found=false;for(const auto &point:projected.value().points)if(point.pointId==u"point-1") {
                found=true;QCOMPARE(point.historyRecording,value.toBool()?QString("realtime"):QString("disabled"));
                QCOMPARE(point.sourceStatus,QString("active"));
            }QVERIFY(found);
            const auto policies=points.value()->publishedHistoryPolicies(u"catalog-project",u"revision-live",u"node-1");
            QVERIFY2(policies,policies?"":qPrintable(policies.error().diagnosticCode));
            QCOMPARE(policies.value().contains("point-1"),value.toBool());
            const auto metadata=points.value()->find(u"revision-live",u"point-1");QVERIFY(metadata&&metadata.value()&&metadata.value()->historyPolicy);
            const auto retained=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::History);QVERIFY(retained);
            bool existingHistory=false;for(const auto &point:retained.value().points)if(point.pointId==u"point-missing")existingHistory=point.historySources.contains("realtime");QVERIFY(existingHistory);
            auto restarted=MySqlLogicalPointRepository::connect(config,password);QVERIFY(restarted);
            const auto reloaded=restarted.value()->historyRecordingEnabled(u"revision-live");QVERIFY(reloaded);QCOMPARE(reloaded.value(),value.toBool());
        }
        QVERIFY(query.exec("DELETE FROM project_engineering_setups WHERE revision_id='revision-live'"));
        auto restored=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(restored&&!restored.value());
        query.finish();fixture.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("runtime-history-switch-fixture"));
    // History budget counts selected policies, not total published points.
    {
        const QString name=QStringLiteral("runtime-history-limit-fixture");
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",name);
        fixture.setHostName(config.host);fixture.setPort(config.port);fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username,password));QSqlQuery query(fixture);
        auto points=MySqlLogicalPointRepository::connect(config,password);QVERIFY(points);
        auto setup=project::emptyEngineeringSetup(u"catalog-project",u"auxiliary");setup["historyRecordingEnabled"]=true;
        query.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('revision-live',1,?) ON DUPLICATE KEY UPDATE setup_json=VALUES(setup_json)");
        query.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        QVERIFY(query.exec("SELECT COUNT(*) FROM logical_points WHERE revision_id='revision-live'"));QVERIFY(query.next());
        const int existing=query.value(0).toInt();query.finish();
        QVERIFY(existing>0&&existing<10001);
        const int inserted=10001-existing;
        for(int start=0;start<inserted;start+=1000) {
            QString statement=QStringLiteral("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) VALUES");
            const int end=qMin(inserted,start+1000);
            for(int i=start;i<end;++i)statement+=QStringLiteral("%1('revision-live','limit-point-%2','analog','limit','V',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))").arg(i==start?"":",").arg(i);
            QVERIFY2(query.exec(statement),qPrintable(query.lastError().text()));
        }
        const auto oversized=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(oversized);QVERIFY(oversized.value());
        const auto projected=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(projected);
        bool found=false;for(const auto &point:projected.value().points)if(point.pointId==u"point-1"){found=true;QVERIFY(point.historyRecording!=QString("unsupported"));}QVERIFY(found);
        // Preview reads a large revision independently of the existing capture gate.
        // This is a repository-only capacity check, not a publication or write test.
        for (int start=0; start<50000; start+=1000) {
            QString statement=QStringLiteral("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) VALUES");
            const int end=qMin(50000,start+1000);
            for(int i=start;i<end;++i)statement+=QStringLiteral("%1('revision-live','scale-point-%2','analog','scale','V',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))").arg(i==start?"":",").arg(i,5,10,QChar('0'));
            QVERIFY2(query.exec(statement),qPrintable(query.lastError().text()));
        }
        QMap<QString, history::HistoryRecordPolicy> chosen;
        for (int i=0;i<3000;++i) chosen.insert(QStringLiteral("scale-point-%1").arg(i,5,10,QChar('0')),{});
        QElapsedTimer timer;timer.start();
        const auto preview=points.value()->previewHistorySelection(u"catalog-project",u"revision-live",chosen);
        QVERIFY2(preview,preview?"":qPrintable(preview.error().userMessage));
        QCOMPARE(preview.value().points.size(),3000);
        QVERIFY(preview.value().points.contains(QStringLiteral("scale-point-02999")));
        qInfo("60000-point history selection preview: %lld ms", timer.elapsed());
        query.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='revision-live' AND point_id>='scale-point-00000' AND point_id<='scale-point-02999'");
        query.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(query.exec());
        const auto stored=points.value()->previewStoredHistorySelection(u"catalog-project",u"revision-live");
        QVERIFY2(stored,stored?"":qPrintable(stored.error().userMessage));
        // The fixture already has one separately configured point from the earlier switch test.
        QCOMPARE(stored.value().points.size(),3001);
        QVERIFY(stored.value().points["scale-point-02999"].manuallySelected);
        // Central uses selected history policies, independently of the 60000
        // connected points. Auxiliary shares that selected-policy gate.
        auto central=project::emptyEngineeringSetup(u"catalog-project",u"central");central["historyRecordingEnabled"]=true;
        query.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='revision-live'");
        query.addBindValue(QJsonDocument(central).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        const auto selectedGate=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(selectedGate&&selectedGate.value());
        central["scheme"]="auxiliary";
        query.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='revision-live'");
        query.addBindValue(QJsonDocument(central).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        const auto auxiliaryGate=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(auxiliaryGate&&auxiliaryGate.value());
        QElapsedTimer historyTimer;historyTimer.start();const auto historyCatalog=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::History);
        QVERIFY2(historyCatalog,historyCatalog?"":qPrintable(historyCatalog.error().diagnosticCode));
        QVERIFY(historyCatalog.value().points.size()>=60000);
        qInfo("60000-point history metadata snapshot: %lld ms",historyTimer.elapsed());
        query.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='revision-live' AND point_id>='scale-point-03000' AND point_id<='scale-point-49998'");
        query.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(query.exec());
        const auto selectedLimit=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(selectedLimit&&selectedLimit.value());
        query.prepare("UPDATE logical_points SET history_policy=? WHERE revision_id='revision-live' AND point_id='scale-point-49999'");
        query.addBindValue(QString::fromUtf8(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})));QVERIFY(query.exec());
        const auto selectedOver=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(selectedOver&&!selectedOver.value());
        QVERIFY(query.exec("UPDATE logical_points SET history_policy=NULL WHERE revision_id='revision-live' AND point_id>='scale-point-03000' AND point_id<='scale-point-49999'"));
        query.prepare("UPDATE project_engineering_setups SET setup_json=? WHERE revision_id='revision-live'");
        query.addBindValue(QJsonDocument(setup).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
        const auto tail=points.value()->searchInChannel(u"revision-live",{}, {},u"scale-point-49998",100);
        QVERIFY(tail);QCOMPARE(tail.value().size(),1);QCOMPARE(tail.value().first().pointId,QStringLiteral("scale-point-49998"));
        const auto literal=points.value()->searchInChannel(u"revision-live",{}, {},u"scale-point-%",100);
        QVERIFY(literal);QVERIFY(literal.value().isEmpty());
        for (int i=3000;i<50000;++i) chosen.insert(QStringLiteral("scale-point-%1").arg(i,5,10,QChar('0')),{});
        const auto atLimit=points.value()->previewHistorySelection(u"catalog-project",u"revision-live",chosen);
        QVERIFY2(atLimit,atLimit?"":qPrintable(atLimit.error().userMessage));
        QCOMPARE(atLimit.value().points.size(),50000);
        chosen.insert(QStringLiteral("point-1"),{});
        QVERIFY(!points.value()->previewHistorySelection(u"catalog-project",u"revision-live",chosen));
        QVERIFY(query.exec("DELETE FROM logical_points WHERE revision_id='revision-live' AND point_id LIKE 'scale-point-%'"));
        QVERIFY(query.exec(QStringLiteral("DELETE FROM logical_points WHERE revision_id='revision-live' AND point_id='limit-point-%1'").arg(inserted-1)));
        const auto withinLimit=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(withinLimit&&withinLimit.value());
        const auto reopened=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(reopened);
        found=false;for(const auto &point:reopened.value().points)if(point.pointId==u"point-1"){found=true;QCOMPARE(point.historyRecording,QString("realtime"));}QVERIFY(found);
        QVERIFY(query.exec("DELETE FROM logical_points WHERE revision_id='revision-live' AND point_id LIKE 'limit-point-%'"));
        QVERIFY(query.exec("DELETE FROM project_engineering_setups WHERE revision_id='revision-live'"));
        query.finish();fixture.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("runtime-history-limit-fixture"));
    if (integration::forward_::FrameworkAppRuntimeModelValidator{}.available()) {
        using namespace integration::forward_;
        RuntimeModelSource source; RuntimeIec104ChannelSource channel;
        channel.channelId = QStringLiteral("new-channel"); channel.nodeId = QStringLiteral("node-1");
        channel.name = QStringLiteral("工件通道名称"); channel.protocolId = QStringLiteral("iec104");
        channel.enabled = true; channel.configured = true; channel.acquisitionRole = true;
        channel.remoteAddress = QStringLiteral("127.0.0.1"); source.channels.append(channel);
        RuntimePointSource point; point.pointId = QStringLiteral("point-artifact"); point.name = QStringLiteral("工件双点");
        point.type = RuntimePointType::DoublePoint; point.inputs.append({QStringLiteral("artifact-binding"), channel.channelId, 200, 3, true});
        source.points.append(point); const auto built = FrameworkAppRuntimeModelBuilder{}.build(source); QVERIFY(built.valid());
        const auto name = QStringLiteral("runtime-catalog-artifact-fixture");
        {
            auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), name);
            fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database); QVERIFY(fixture.open(config.username, password));
            QSqlQuery query(fixture);
            query.prepare("INSERT INTO project_node_runtime_artifacts(revision_id,node_id,source_row_version,model_json,model_sha256,row_version,created_at,updated_at) "
                "VALUES('revision-live','node-1',1,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
            query.addBindValue(built.modelJson); query.addBindValue(QString::fromLatin1(QCryptographicHash::hash(built.modelJson, QCryptographicHash::Sha256).toHex()));
            QVERIFY(query.exec()); query.finish(); fixture.close();
        }
        QSqlDatabase::removeDatabase(name);
        const auto artifact = repository->snapshot(u"catalog-project", project::RuntimeCatalogPurpose::Realtime); QVERIFY(artifact);
        byId.clear(); for (const auto &row : artifact.value().points) byId.insert(row.pointId, row);
        QCOMPARE(byId.value(QStringLiteral("point-artifact")).name, QStringLiteral("工件双点"));
        QCOMPARE(byId.value(QStringLiteral("point-artifact")).valueKind, QStringLiteral("double_point"));
        QCOMPARE(byId.value(QStringLiteral("point-artifact")).sourceStatus, QStringLiteral("active"));
        // The artifact supersedes row inputs on this node instead of resurrecting their writers.
        QCOMPARE(byId.value(QStringLiteral("point-1")).sourceStatus, QStringLiteral("unbound"));
        const auto disabledPoint = byId.value(QStringLiteral("point-disabled"));
        QCOMPARE(disabledPoint.sourceStatus, QStringLiteral("disabled"));
        QCOMPARE(disabledPoint.sources.size(), 1);
        QVERIFY(!disabledPoint.sources[0].enabled);
        QCOMPARE(disabledPoint.sources[0].channelId, QStringLiteral("new-channel"));
        QVERIFY(disabledPoint.channelKeys.contains(project::runtimeCatalogChannelKey(u"node-1", u"new-channel")));
        bool named = false; for (const auto &row : artifact.value().channels) named = named || row.name == QStringLiteral("工件通道名称"); QVERIFY(named);
    }
    const auto updateName = QStringLiteral("runtime-catalog-baseline-change");
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), updateName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database); QVERIFY(fixture.open(config.username, password));
        QSqlQuery query(fixture); QVERIFY(query.exec("UPDATE projects SET project_status='disabled',row_version=row_version+1 WHERE project_id='catalog-project'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(updateName);
    const auto changed = repository->verifyBaseline(history.value().project); QVERIFY(!changed); QCOMPARE(changed.error().code, DbErrorCode::Conflict);
    const auto disabled = repository->snapshot(u"catalog-project", project::RuntimeCatalogPurpose::History); QVERIFY(disabled);
    for (const auto &point : disabled.value().points) QCOMPARE(point.sourceStatus, QStringLiteral("archived"));
    const auto noRealtime = repository->snapshot(u"catalog-project", project::RuntimeCatalogPurpose::Realtime); QVERIFY(noRealtime); QVERIFY(noRealtime.value().points.isEmpty());
}
QTEST_GUILESS_MAIN(MySqlRuntimeCatalogTest)
#include "test_mysql_runtime_catalog.moc"
