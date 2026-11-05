#include "powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTest>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
class MySqlRuntimeCatalogTest final : public QObject {
    Q_OBJECT
private slots:
    void publishedCurrentArchivedUnknownAndBaseline();
};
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
        for(const auto &scheme:{QString("forward"),QString("auxiliary"),QString("central")}) {
            auto missing=project::emptyEngineeringSetup(u"catalog-project",scheme);missing.remove("historyRecordingEnabled");
            query.prepare("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) VALUES('revision-live',1,?) ON DUPLICATE KEY UPDATE setup_json=VALUES(setup_json)");
            query.addBindValue(QJsonDocument(missing).toJson(QJsonDocument::Compact));QVERIFY(query.exec());
            const auto setting=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(setting);QCOMPARE(setting.value(),scheme!="forward");
            const auto projected=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(projected);
            for(const auto &point:projected.value().points)if(point.pointId==u"point-1")
                QCOMPARE(point.historyRecording,scheme=="forward"?QString("unsupported"):QString("realtime"));
        }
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
    // Temporary architecture limit: above 10000 points the revision reports no
    // history capability and capture stays off even with an explicit switch.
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
        const auto oversized=points.value()->historyRecordingEnabled(u"revision-live");QVERIFY(oversized);QVERIFY(!oversized.value());
        const auto projected=repository->snapshot(u"catalog-project",project::RuntimeCatalogPurpose::Realtime);QVERIFY(projected);
        bool found=false;for(const auto &point:projected.value().points)if(point.pointId==u"point-1"){found=true;QCOMPARE(point.historyRecording,QString("unsupported"));}QVERIFY(found);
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
