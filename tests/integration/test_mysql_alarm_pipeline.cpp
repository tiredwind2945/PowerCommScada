#include "powercommscada/app/AlarmPipeline.h"
#include "powercommscada/app/RecoveryObservationComposition.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"

#include <QElapsedTimer>
#include <atomic>
#include "powercommscada/app/ForwardChannelStateMonitor.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QScopeGuard>
#include <QTest>
#include <powercomm/forwardwire/RecoveryObservation.h>

using namespace powercommscada;
using namespace persistence::mysql;

namespace {
realtime::PointPartitionSnapshot snapshot(QString revision = QStringLiteral("revision-1"))
{
    realtime::PointPartitionSnapshot result;
    result.identity = {"pipeline-project", "node-1", "instance-1", revision, "stream-1"};
    result.snapshotId = "snapshot-1";
    result.sessionEpoch = 1;
    result.nextSequence = 1;
    realtime::PointState point;
    point.pointId = "point-1"; point.bindingId = "binding-1"; point.channelId = "channel-1";
    point.sourceGeneration = 1; point.value = false;
    point.quality.validity = realtime::Validity::Good;
    point.quality.freshness = realtime::Freshness::Fresh;
    point.receivedTime = {100, 0};
    result.points.insert(point.pointId, point);
    result.sourceGenerations.insert(point.bindingId, 1);
    return result;
}
realtime::PointPartitionBatch batch(quint64 sequence, QString revision = QStringLiteral("revision-1"))
{
    const auto state = snapshot(revision);
    return {state.identity, state.sessionEpoch, {{sequence, state.points.value("point-1")}}};
}
}

class MySqlAlarmPipelineTest final : public QObject {
    Q_OBJECT
private slots:
    void reusesWorkerConnectionsAndRechecksPublishedRevision();
    void historicalObservationHandoffAndQueuedPublicationRetirement();
};

void MySqlAlarmPipelineTest::historicalObservationHandoffAndQueuedPublicationRetirement()
{
    namespace R=PowerComm::ForwardWire::Recovery;
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_alarm_pipeline_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable alarm-pipeline MySQL database is required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="observation-handoff-test";options.backupConfirmed=true;
    const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    const QString project="observation-handoff-project",node="observation-node",first="observation-v1",second="observation-v2",third="observation-v3";
    const auto rawBatch=[&](QString envelopeRevision,QString originalRevision,QString stream,quint64 sequence=1){
        QJsonObject context{{"projectId",project},{"nodeId",node},{"configRevision",originalRevision},{"captureId",stream+"-capture"},{"monotonicEpoch",stream+"-epoch"}};
        QJsonObject record{{"schemaVersion",2},{"streamId",stream},{"sequence",QString::number(sequence)},{"context",context},{"kind","gap"},
            {"storeSequence","0"},{"monotonicNanos","0"},{"point",QJsonValue::Null},{"reason",sequence==1?"captureStarted":"captureStopped"},{"fence",QJsonValue::Null}};
        return QJsonObject{{"protocolVersion","1"},{"schemaVersion",2},{"messageType","RecoveryObservationBatch"},{"projectId",project},{"nodeId",node},
            {"instanceId","current-forward-session"},{"configRevision",envelopeRevision},{"sessionEpoch","9"},{"streamId",stream},{"records",QJsonArray{record}}};
    };
    const QString connectionName="observation-handoff-fixture";
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName);fixture.setHostName(config.host);fixture.setPort(config.port);fixture.setDatabaseName(database);QVERIFY(fixture.open("root",{}));QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES('observation-handoff-project','观测历史交接','active','observation-v1',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('observation-v1','observation-handoff-project',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('observation-v2','observation-handoff-project','observation-v1',2,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('observation-v3','observation-handoff-project','observation-v2',3,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        powercommscada::project::Iec104ClientSettings channel;channel.remoteAddress="127.0.0.1";channel.stationTimeZone="UTC";
        alarm::AlarmRule currentRule;currentRule.projectId=project;currentRule.nodeId=node;currentRule.ruleId="handoff-alarm";currentRule.ruleVersion="v1";
        currentRule.pointId="point-1";currentRule.bindingId="binding-1";currentRule.channelId="channel-1";currentRule.severity="warning";
        // Published JSON carries an empty string, not a null QString. Match
        // that exact rule identity when asking the live fingerprint gate.
        currentRule.guidance=QStringLiteral("");
        for(const auto &revision:{first,second,third}){
            sql.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES(?,'channel-1',?,'acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");
            sql.addBindValue(revision);sql.addBindValue(node);sql.addBindValue(QString::fromUtf8(powercommscada::project::encodeIec104ClientSettings(channel)));QVERIFY(sql.exec());
            sql.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES(?,'point-1','single_point','handoff source','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");
            sql.addBindValue(revision);sql.addBindValue(QString::fromUtf8(powercommscada::project::encodeIec104InputBindings({{"binding-1","channel-1",1,1,true}})));QVERIFY(sql.exec());
            currentRule.configRevision=revision;const auto encodedRule=alarm::encodeAlarmRule(currentRule);alarm::AlarmRule decodedRule;
            QVERIFY(alarm::decodeAlarmRule(encodedRule,&decodedRule));QCOMPARE(alarm::alarmRuleFingerprint(currentRule),alarm::alarmRuleFingerprint(decodedRule));
            auto conditions=QJsonDocument::fromJson(encodedRule).object();
            for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})conditions.remove(key);
            sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES(?,'handoff-alarm',?,'v1','point-1','binding-1','channel-1',1,1,?)");
            sql.addBindValue(revision);sql.addBindValue(node);sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        }
        const auto count=[&](const QString &table){QSqlQuery query(fixture);return query.exec("SELECT COUNT(*) FROM "+table+" WHERE project_id='observation-handoff-project'")&&query.next()?query.value(0).toLongLong():qint64(-1);};
        app::AppConfig::IdentitySettings settings;settings.enabled=true;settings.mysql.host=config.host;settings.mysql.port=config.port;settings.mysql.databaseName=database;settings.mysql.username="root";settings.mysql.allowEmptyPassword=true;
        auto secrets=std::make_shared<app::EnvironmentSecretProvider>();int failures=0;std::atomic_int notifications{0};
        // Reused worker sessions must still recheck publication and resolve
        // credentials on every call. A failed call discards both sessions.
        struct RotatingSecrets final : app::ISecretProvider {
            QByteArray password;
            app::SecretResolution resolve(QStringView) const override {
                return {app::SecretResolveError::None,app::SecretValue(password),{}};
            }
        };
        auto rotating=std::make_shared<RotatingSecrets>();auto cachedSettings=settings;
        cachedSettings.mysql.allowEmptyPassword=false;cachedSettings.mysql.passwordSecretRef="test:rotation";
        const auto cacheProbe=app::createMySqlRecoveryObservationPersister(cachedSettings,rotating);
        const auto cachedBatch=R::encode(rawBatch(first,first,"handoff-session-cache"));
        QVERIFY(cacheProbe(cachedBatch));QVERIFY(cacheProbe(cachedBatch));
        // A projection-cache hit never substitutes a fresh actual-byte digest
        // or successful schema decode. Exercise the artifact path, rather than
        // only the legacy logical-point fallback used by the rest of this test.
        integration::forward_::RuntimeModelSource source;
        integration::forward_::RuntimeIec104ChannelSource inputChannel;
        inputChannel.channelId="channel-1";inputChannel.nodeId=node;inputChannel.name="Input";
        inputChannel.protocolId="iec104";inputChannel.acquisitionRole=true;inputChannel.enabled=true;
        inputChannel.configured=true;inputChannel.remoteAddress="127.0.0.1";inputChannel.stationTimeZone="UTC";
        source.channels.append(inputChannel);
        integration::forward_::RuntimePointSource inputPoint;inputPoint.pointId="point-1";inputPoint.name="Input";
        inputPoint.type=integration::forward_::RuntimePointType::SinglePoint;
        inputPoint.inputs.append({"binding-1","channel-1",1,1,true});source.points.append(inputPoint);
        const auto model=integration::forward_::FrameworkAppRuntimeModelBuilder{}.build(source);QVERIFY(model.valid());
        sql.prepare("INSERT INTO project_node_runtime_artifacts VALUES(?,?,1,?,?,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");
        sql.addBindValue(first);sql.addBindValue(node);sql.addBindValue(model.modelJson);
        sql.addBindValue(QCryptographicHash::hash(model.modelJson,QCryptographicHash::Sha256).toHex());QVERIFY(sql.exec());
        QVERIFY(cacheProbe(cachedBatch));QVERIFY(cacheProbe(cachedBatch));
        const auto replaceArtifact=[&](const QByteArray &bytes,const QByteArray &digest){
            sql.prepare("UPDATE project_node_runtime_artifacts SET model_json=?,model_sha256=? WHERE revision_id=? AND node_id=?");
            sql.addBindValue(bytes);sql.addBindValue(digest);sql.addBindValue(first);sql.addBindValue(node);return sql.exec();};
        const auto goodDigest=QCryptographicHash::hash(model.modelJson,QCryptographicHash::Sha256).toHex();
        QVERIFY(replaceArtifact("{",goodDigest));QVERIFY(!cacheProbe(cachedBatch));
        auto wrongSchema=QJsonDocument::fromJson(model.modelJson).object();wrongSchema["schemaVersion"]=5;
        const auto wrongBytes=R::encode(wrongSchema);
        QVERIFY(replaceArtifact(wrongBytes,QCryptographicHash::hash(wrongBytes,QCryptographicHash::Sha256).toHex()));
        QVERIFY(!cacheProbe(cachedBatch));
        QVERIFY(replaceArtifact(model.modelJson,goodDigest));QVERIFY(cacheProbe(cachedBatch));
        sql.prepare("DELETE FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=?");
        sql.addBindValue(first);sql.addBindValue(node);QVERIFY(sql.exec());
        QVERIFY(sql.exec("UPDATE projects SET project_status='disabled' WHERE project_id='observation-handoff-project'"));
        const auto disabledInput=cacheProbe(cachedBatch);QVERIFY(!disabledInput);QVERIFY(disabledInput.publishedSourceUnavailable);
        QVERIFY(sql.exec("UPDATE projects SET project_status='active' WHERE project_id='observation-handoff-project'"));
        QVERIFY(cacheProbe(cachedBatch));
        QVERIFY(sql.exec("UPDATE project_revisions SET revision_status='draft' WHERE revision_id='observation-v1'"));
        const auto unpublishedBatch=R::encode(rawBatch(first,first,"handoff-unpublished-source"));const auto unpublished=cacheProbe(unpublishedBatch);QVERIFY(!unpublished);QVERIFY(unpublished.publishedSourceUnavailable);
        auto unpublishedInbox=persistence::mysql::MySqlRecoveryObservationRepository::connect(config,{});QVERIFY(unpublishedInbox);const auto absent=unpublishedInbox.value()->stream(u"handoff-unpublished-source");QVERIFY(absent);QVERIFY(!absent.value());
        QVERIFY(sql.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='observation-v1'"));QVERIFY(cacheProbe(unpublishedBatch));
        rotating->password="invalid-rotated-test-password";
        QVERIFY(!cacheProbe(cachedBatch));
        rotating->password.clear();QVERIFY(cacheProbe(cachedBatch));
        qInfo("Verified worker sessions recheck publication/credentials and reconnect only on a later explicit call");
        app::AlarmPipeline pipeline(settings,secrets,[&](const QString &p,const QString &n){QCOMPARE(p,project);QCOMPARE(n,node);++failures;},nullptr,[&](const alarm::AlarmTransition &,quint64){++notifications;});
        const auto persister=app::createMySqlRecoveryObservationPersister(settings,secrets,[&](const QJsonObject &batch){return pipeline.observeObservationBatch(batch);});
        auto inboxResult=MySqlRecoveryObservationRepository::connect(config,{});QVERIFY(inboxResult);auto inbox=inboxResult.takeValue();
        const auto initial=rawBatch(first,first,"handoff-old");QVERIFY(R::batch(initial));const auto initialReceipt=persister(R::encode(initial));QVERIFY(initialReceipt);QCOMPARE(initialReceipt->nextSequence,quint64(2));
        QTRY_COMPARE(pipeline.pendingJobs(),0);QCOMPARE(pipeline.committedCount(),quint64(1));QCOMPARE(pipeline.cancelledCount(),quint64(0));QCOMPARE(failures,0);

        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='observation-v2' WHERE project_id='observation-handoff-project'"));
        auto historical=rawBatch(second,first,"handoff-old",2);auto oldObservation=historical["records"].toArray()[0].toObject();
        oldObservation["kind"]="observation";oldObservation["reason"]="";oldObservation["storeSequence"]="1";oldObservation["monotonicNanos"]="1";
        oldObservation["point"]=QJsonObject{{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"sequence","1"},{"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},
            {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonObject{{"protocol","iec104"},{"bits","0"}}}}},{"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","100"},{"nanos",0}}}};
        auto stopped=historical["records"].toArray()[0].toObject();stopped["sequence"]="3";stopped["storeSequence"]="1";stopped["monotonicNanos"]="1";
        historical["records"]=QJsonArray{oldObservation,stopped};QVERIFY(R::batch(historical));
        const auto historicalReceipt=persister(R::encode(historical));QVERIFY(historicalReceipt);QCOMPARE(historicalReceipt->streamId,QString("handoff-old"));QCOMPARE(historicalReceipt->nextSequence,quint64(4));QVERIFY(!historicalReceipt->checkpointId.isEmpty());
        QCOMPARE(pipeline.pendingJobs(),0);QCOMPARE(pipeline.committedCount(),quint64(1));QCOMPARE(pipeline.cancelledCount(),quint64(0));QCOMPARE(pipeline.failureCount(),quint64(0));
        const auto historicalHead=inbox->stream(u"handoff-old");QVERIFY(historicalHead&&historicalHead.value());QCOMPARE(historicalHead.value()->context,historical["records"].toArray()[0].toObject()["context"].toObject());QVERIFY(historicalHead.value()->captureClosed);QCOMPARE(historicalHead.value()->consumerNextSequence,quint64(0));QCOMPARE(historicalHead.value()->consumerRowVersion,quint64(0));
        const auto historicalRows=inbox->read(u"handoff-old",0,10);QVERIFY(historicalRows);QCOMPARE(historicalRows.value().size(),3);QCOMPARE(R::encode(historicalRows.value()[1].toObject()),R::encode(oldObservation));QCOMPARE(R::encode(historicalRows.value().last().toObject()),R::encode(stopped));
        QCOMPARE(count("alarm_transitions"),qint64(0));QCOMPARE(count("observation_mono_heads"),qint64(0));QCOMPARE(count("control_commands"),qint64(0));QCOMPARE(notifications.load(),0);
        qInfo("Verified historical raw prefix persisted under original context with exact durable receipt and no live job");

        // Persist first, then hold the actual worker's project SELECT until a
        // different active revision is committed. No scheduler timing guess.
        const auto queued=rawBatch(second,second,"handoff-queued");const auto archiveOnly=app::createMySqlRecoveryObservationPersister(settings,secrets);const auto queuedReceipt=archiveOnly(R::encode(queued));QVERIFY(queuedReceipt);
        bool locked=false;const auto unlock=qScopeGuard([&]{if(locked){QSqlQuery release(fixture);(void)release.exec("UNLOCK TABLES");}});
        QVERIFY(sql.exec("LOCK TABLES projects WRITE"));locked=true;
        QVERIFY(pipeline.observeObservationBatch(queued));
        const auto waitingForProject=[&]{QSqlQuery probe(fixture);probe.prepare("SELECT COUNT(*) FROM information_schema.processlist WHERE DB=? AND STATE LIKE '%lock%' AND INFO LIKE '%projects%'");probe.addBindValue(database);return probe.exec()&&probe.next()&&probe.value(0).toInt()>0;};
        QTRY_VERIFY_WITH_TIMEOUT(waitingForProject(),3000);QCOMPARE(pipeline.pendingJobs(),1);
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='observation-v3' WHERE project_id='observation-handoff-project'"));QVERIFY(sql.exec("UNLOCK TABLES"));locked=false;
        QTRY_COMPARE(pipeline.pendingJobs(),0);QCOMPARE(pipeline.cancelledCount(),quint64(1));QCOMPARE(pipeline.committedCount(),quint64(1));QCOMPARE(pipeline.failureCount(),quint64(0));QCOMPARE(failures,0);QCOMPARE(notifications.load(),0);
        const auto queuedHead=inbox->stream(u"handoff-queued");QVERIFY(queuedHead&&queuedHead.value());QCOMPARE(queuedHead.value()->nextSequence,queuedReceipt->nextSequence);QCOMPARE(queuedHead.value()->consumerNextSequence,quint64(0));QCOMPARE(queuedHead.value()->consumerRowVersion,quint64(0));
        QCOMPARE(count("alarm_transitions"),qint64(0));QCOMPARE(count("observation_mono_heads"),qint64(0));QCOMPARE(count("control_commands"),qint64(0));
        qInfo("Verified queued raw work retired after an observed publication change without live checkpoint or node failure");

        const auto current=rawBatch(third,third,"handoff-current");QVERIFY(persister(R::encode(current)));QTRY_COMPARE(pipeline.pendingJobs(),0);QCOMPARE(pipeline.committedCount(),quint64(2));QCOMPARE(pipeline.cancelledCount(),quint64(1));
        // Current trusted point processing still runs the real published rule.
        // The historical true value above could not produce this activation.
        auto currentSnapshot=snapshot(third);currentSnapshot.identity.projectId=project;currentSnapshot.identity.nodeId=node;
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(currentSnapshot)));QTRY_COMPARE(pipeline.pendingJobs(),0);QCOMPARE(pipeline.committedCount(),quint64(3));
        auto currentLive=batch(1,third);currentLive.identity.projectId=project;currentLive.identity.nodeId=node;currentLive.updates[0].point.value=true;
        QVERIFY(pipeline.live(currentLive));QTRY_COMPARE(pipeline.pendingJobs(),0);QTRY_COMPARE(notifications.load(),1);QCOMPARE(pipeline.committedCount(),quint64(4));QVERIFY(pipeline.current(currentRule));
        QCOMPARE(count("alarm_transitions"),qint64(1));QCOMPARE(count("control_commands"),qint64(0));
        QVERIFY(sql.exec("RENAME TABLE project_alarm_rules TO handoff_unavailable_rules"));
        const auto unavailable=rawBatch(third,third,"handoff-db-error");QVERIFY(pipeline.observeObservationBatch(unavailable));QTRY_COMPARE(pipeline.pendingJobs(),0);QVERIFY(sql.exec("RENAME TABLE handoff_unavailable_rules TO project_alarm_rules"));QTRY_COMPARE(failures,1);QCOMPARE(pipeline.cancelledCount(),quint64(1));
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id=NULL,project_status='pending_activation' WHERE project_id='observation-handoff-project'"));
        QVERIFY(pipeline.observeObservationBatch(rawBatch(third,third,"handoff-no-active")));QTRY_COMPARE(pipeline.pendingJobs(),0);QTRY_COMPARE(failures,2);QCOMPARE(pipeline.cancelledCount(),quint64(1));
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='observation-v2',project_status='disabled' WHERE project_id='observation-handoff-project'"));
        QVERIFY(pipeline.observeObservationBatch(rawBatch(third,third,"handoff-disabled-project")));QTRY_COMPARE(pipeline.pendingJobs(),0);QTRY_COMPARE(failures,3);QCOMPARE(pipeline.cancelledCount(),quint64(1));
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='observation-v3',project_status='active' WHERE project_id='observation-handoff-project'"));
        auto invalidSource=rawBatch(third,third,"handoff-wrong-source");auto invalidRecord=invalidSource["records"].toArray()[0].toObject();invalidRecord["sequence"]="2";invalidRecord["kind"]="observation";invalidRecord["reason"]="";invalidRecord["storeSequence"]="1";invalidRecord["monotonicNanos"]="1";
        invalidRecord["point"]=QJsonObject{{"pointId","not-published"},{"bindingId","not-published-binding"},{"channelId","not-published-channel"},{"sourceGeneration","1"},{"sequence","1"},{"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},
            {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonObject{{"protocol","IEC104"},{"bits","0"}}}}},{"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","100"},{"nanos",0}}}};
        invalidSource["records"]=QJsonArray{invalidRecord};QVERIFY(R::batch(invalidSource));QVERIFY(!persister(R::encode(invalidSource)));QCOMPARE(pipeline.pendingJobs(),0);QCOMPARE(pipeline.cancelledCount(),quint64(1));
        auto disabledSettings=settings;disabledSettings.enabled=false;app::AlarmPipeline disabled(disabledSettings,secrets,{});QVERIFY(!disabled.observeObservationBatch(historical));QCOMPARE(disabled.pendingJobs(),0);
        QCOMPARE(count("alarm_transitions"),qint64(1));QCOMPARE(count("observation_mono_heads"),qint64(0));QCOMPARE(count("control_commands"),qint64(0));QCOMPARE(notifications.load(),1);
        QCOMPARE(pipeline.committedCount(),quint64(4));QCOMPARE(pipeline.failureCount(),quint64(3));pipeline.stop();QVERIFY(!pipeline.observeObservationBatch(historical));inbox.reset();
        qInfo("Verified current raw path still executes while SQL, no-active, disabled-project and source failures remain closed");
    }
    QSqlDatabase::removeDatabase(connectionName);
}

void MySqlAlarmPipelineTest::reusesWorkerConnectionsAndRechecksPublishedRevision()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_alarm_pipeline_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable alarm-pipeline MySQL database is required");
    MySqlProbeConfig config; config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options;
    options.connection = config; options.actor = "alarm-pipeline-test"; options.backupConfirmed = true;
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));

    const auto connectionName = QStringLiteral("alarm-pipeline-fixture");
    {
        auto fixture = QSqlDatabase::addDatabase("QMYSQL", connectionName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open("root", {}));
        QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES ('pipeline-project','流水线回归','active','revision-1',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('revision-1','pipeline-project',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('revision-2','pipeline-project','revision-1',2,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        const auto connections = [&fixture, &database] {
            QSqlQuery query(fixture);
            query.prepare("SELECT COUNT(*) FROM information_schema.processlist WHERE DB=?");
            query.addBindValue(database);
            return query.exec() && query.next() ? query.value(0).toInt() : -1;
        };
        QCOMPARE(connections(), 1);
        app::AppConfig::IdentitySettings settings; settings.enabled = true;
        settings.mysql.host = config.host; settings.mysql.port = config.port;
        settings.mysql.databaseName = database; settings.mysql.username = config.username;
        settings.mysql.allowEmptyPassword = true;
        int failures = 0;
        app::AlarmPipeline pipeline(settings, std::make_shared<app::EnvironmentSecretProvider>(),
            [&failures](const QString &, const QString &) { ++failures; });
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(snapshot())));
        QTRY_COMPARE(pipeline.pendingJobs(), 0);
        QCOMPARE(pipeline.committedCount(), quint64(1));
        // Idle must retain only the three worker-owned repositories, rather
        // than repeatedly authenticating for each point batch or drain call.
        QCOMPARE(connections(), 4);
        for (quint64 sequence = 1; sequence <= 512; sequence += 32) {
            for (quint64 offset = 0; offset < 32; ++offset) QVERIFY(pipeline.live(batch(sequence + offset)));
            QTRY_COMPARE(pipeline.pendingJobs(), 0);
            QCOMPARE(connections(), 4);
        }
        QCOMPARE(pipeline.committedCount(), quint64(513));
        QCOMPARE(pipeline.rejectedCount(), quint64(0));
        QCOMPARE(pipeline.failureCount(), quint64(0));
        QCOMPARE(failures, 0);

        // Reuse must not cache the project's active revision or its rules.
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='revision-2' WHERE project_id='pipeline-project'"));
        QVERIFY(pipeline.live(batch(513)));
        QTRY_COMPARE(failures, 1);
        QTRY_COMPARE(pipeline.pendingJobs(), 0);
        QCOMPARE(pipeline.failureCount(), quint64(1));
        QCOMPARE(pipeline.committedCount(), quint64(513));
        QCOMPARE(connections(), 1);
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(snapshot("revision-2"))));
        QTRY_COMPARE(pipeline.pendingJobs(), 0);
        QCOMPARE(pipeline.committedCount(), quint64(514));
        QCOMPARE(connections(), 4);

        // A repository read failure still faults the source; a fresh trusted
        // boundary can reconnect after the database is available again.
        QVERIFY(sql.exec("RENAME TABLE project_alarm_rules TO pipeline_unavailable_rules"));
        const bool accepted = pipeline.live(batch(1, "revision-2"));
        if (accepted) QTRY_COMPARE(pipeline.pendingJobs(), 0);
        QVERIFY(sql.exec("RENAME TABLE pipeline_unavailable_rules TO project_alarm_rules"));
        QVERIFY(accepted);
        QTRY_COMPARE(failures, 2);
        QCOMPARE(connections(), 1);
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(snapshot("revision-2"))));
        QTRY_COMPARE(pipeline.pendingJobs(), 0);
        QCOMPARE(pipeline.committedCount(), quint64(515));
        QCOMPARE(connections(), 4);
        // One live change must mature without a second sample. Published
        // fixture rule uses the same durable runtime repository as production.
        alarm::AlarmRule delayed;delayed.projectId="pipeline-project";delayed.nodeId="node-1";
        delayed.ruleId="delayed";delayed.ruleVersion="v1";delayed.configRevision="revision-2";
        delayed.pointId="point-1";delayed.bindingId="binding-1";delayed.channelId="channel-1";
        delayed.activationDelayMillis=500;delayed.recoveryDelayMillis=500;
        auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(delayed)).object();
        for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})conditions.remove(key);
        sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,row_version) VALUES('revision-2','delayed','node-1','v1','point-1','binding-1','channel-1',1,?,1)");
        sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        auto readerResult=MySqlAlarmRuntimeRepository::connect(config,{});QVERIFY(readerResult);
        auto reader=readerResult.takeValue();
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(snapshot("revision-2"))));
        QTRY_COMPARE(pipeline.pendingJobs(),0);
        const auto active=[&]{auto state=reader->findState(delayed);return state && state.value() && state.value()->state.active;};
        auto abnormal=batch(1,"revision-2");abnormal.updates[0].point.value=true;
        QElapsedTimer duration;duration.start();QVERIFY(pipeline.live(abnormal));
        QTRY_VERIFY_WITH_TIMEOUT(active(),4000);QVERIFY(duration.elapsed()>=500);
        auto saved=reader->findState(delayed);QVERIFY(saved && saved.value());
        QCOMPARE(saved.value()->state.lastSequence,quint64(1));
        QCOMPARE(saved.value()->state.lastPoint->receivedTime.seconds,qint64(100));
        QVERIFY(pipeline.live(batch(2,"revision-2")));
        QTRY_VERIFY_WITH_TIMEOUT(!active(),4000);
        // A queued disconnect revokes the delay immediately, before idle tick.
        abnormal.updates[0].sequence=3;QVERIFY(pipeline.live(abnormal));
        QTRY_COMPARE(pipeline.pendingJobs(),0);QVERIFY(pipeline.stale("pipeline-project","node-1"));
        QTRY_COMPARE(pipeline.pendingJobs(),0);QTest::qWait(900);QVERIFY(!active());
        // An abnormal snapshot alone cannot produce a timer event.
        auto restored=snapshot("revision-2");restored.points["point-1"].value=true;
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(restored)));
        QTRY_COMPARE(pipeline.pendingJobs(),0);QTest::qWait(900);QVERIFY(!active());
        auto heartbeat=delayed;heartbeat.ruleId="heartbeat";heartbeat.kind=alarm::AlarmConditionKind::HeartbeatTimeout;
        heartbeat.severity="warning";heartbeat.recoveryDelayMillis=0;
        conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(heartbeat)).object();
        for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})conditions.remove(key);
        sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,row_version) VALUES('revision-2','heartbeat','node-1','v1','point-1','binding-1','channel-1',1,?,1)");
        sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        restored.nextSequence=4; // Preserve the last accepted live sequence (3).
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(restored)));
        QTRY_COMPARE(pipeline.pendingJobs(),0);QTest::qWait(700);
        auto heartState=reader->findState(heartbeat);QVERIFY(heartState && heartState.value());
        QVERIFY(heartState.value()->state.indeterminate);QVERIFY(!heartState.value()->state.active);
        const auto heartActive=[&]{auto state=reader->findState(heartbeat);return state && state.value() && state.value()->state.active;};
        duration.restart();QVERIFY(pipeline.live(batch(4,"revision-2")));
        QTRY_VERIFY_WITH_TIMEOUT(heartActive(),4000);QVERIFY(duration.elapsed()>=500);
        auto transitions=reader->listTransitions(u"pipeline-project",u"revision-2",u"heartbeat",100);QVERIFY(transitions);
        QCOMPARE(transitions.value().size(),1);QCOMPARE(transitions.value()[0].transition.inputId,QStringLiteral("alarm-heartbeat-timeout"));
        QCOMPARE(transitions.value()[0].transition.sequence,quint64(4));QCOMPARE(transitions.value()[0].transition.point.receivedTime.seconds,qint64(100));
        QVERIFY(pipeline.live(batch(5,"revision-2")));QTRY_VERIFY_WITH_TIMEOUT(!heartActive(),4000);
        transitions=reader->listTransitions(u"pipeline-project",u"revision-2",u"heartbeat",100);QVERIFY(transitions);QCOMPARE(transitions.value().size(),2);
        QCOMPARE(transitions.value()[1].transition.kind,alarm::AlarmTransitionKind::Recovered);
        QVERIFY(pipeline.stale("pipeline-project","node-1"));QTRY_COMPARE(pipeline.pendingJobs(),0);QTest::qWait(700);QVERIFY(!heartActive());
        heartState=reader->findState(heartbeat);QVERIFY(heartState && heartState.value());QVERIFY(heartState.value()->state.indeterminate);
        auto compound=delayed;compound.ruleId="compound";compound.kind=alarm::AlarmConditionKind::Compound;compound.severity="warning";
        compound.pointId="point-2";compound.bindingId="binding-2";compound.recoveryDelayMillis=0;
        compound.combination=alarm::AlarmCombination::Any;compound.conditions={{alarm::AlarmConditionKind::AnalogLow,10,1},{alarm::AlarmConditionKind::AnalogHigh,30,1}};
        conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(compound)).object();
        for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})conditions.remove(key);
        sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,row_version) VALUES('revision-2','compound','node-1','v1','point-2','binding-2','channel-1',1,?,1)");
        sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        restored.nextSequence=6;auto numeric=restored.points["point-1"];numeric.pointId="point-2";numeric.bindingId="binding-2";numeric.value=20.0;
        restored.points.insert("point-2",numeric);restored.sourceGenerations.insert("binding-2",1);
        QVERIFY(pipeline.boundary(std::make_shared<realtime::PointPartitionSnapshot>(restored)));QTRY_COMPARE(pipeline.pendingJobs(),0);
        const auto compoundActive=[&]{auto state=reader->findState(compound);return state&&state.value()&&state.value()->state.active;};
        auto numericBatch=batch(6,"revision-2");numericBatch.updates[0].point=numeric;numericBatch.updates[0].point.value=35.0;
        QVERIFY(pipeline.live(numericBatch));QTRY_VERIFY_WITH_TIMEOUT(compoundActive(),4000);
        numericBatch.updates[0].sequence=7;numericBatch.updates[0].point.value=29.0;
        QVERIFY(pipeline.live(numericBatch));QTRY_VERIFY_WITH_TIMEOUT(!compoundActive(),4000);
        transitions=reader->listTransitions(u"pipeline-project",u"revision-2",u"compound",100);QVERIFY(transitions);QCOMPARE(transitions.value().size(),2);
        QCOMPARE(transitions.value()[0].rule.conditions.size(),2);QCOMPARE(transitions.value()[1].transition.kind,alarm::AlarmTransitionKind::Recovered);
        const auto trigger=transitions.value()[0].transition;
        const auto permit=pipeline.automationPermit(trigger);QVERIFY(!permit.isEmpty());
        saved=reader->findState(compound);QVERIFY(saved&&saved.value());
        const auto now=QDateTime::currentSecsSinceEpoch();
        alarm::AlarmAcknowledgement maintenance;maintenance.shelving=alarm::AlarmShelving{compound.ruleId,"maintenance","operator","检修",{now,0},{now+900,0},{},true};
        auto operation=pipeline.acknowledge(compound,maintenance,saved.value()->state.rowVersion,[]{return true;});operation.waitForFinished();QVERIFY(operation.result());
        QVERIFY(pipeline.automationPermit(trigger).isEmpty());QTRY_COMPARE(pipeline.pendingJobs(),0);
        saved=reader->findState(compound);QVERIFY(saved&&saved.value());QVERIFY(saved.value()->state.shelving->ruleScope);QVERIFY(!saved.value()->state.active);
        maintenance.shelving->operationId="release-maintenance";maintenance.shelving->until=maintenance.shelving->time;
        operation=pipeline.acknowledge(compound,maintenance,saved.value()->state.rowVersion,[]{return true;});operation.waitForFinished();QVERIFY(operation.result());
        QTRY_VERIFY(!pipeline.automationPermit(trigger).isEmpty());QVERIFY(pipeline.automationPermit(trigger)!=permit);
        // Node connection evidence runs independently from point availability.
        auto nodeRule=delayed;nodeRule.ruleId="node-connection";nodeRule.kind=alarm::AlarmConditionKind::NodeConnectionLost;
        nodeRule.severity="warning";nodeRule.recoveryDelayMillis=0;nodeRule.activationDelayMillis=500;
        conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(nodeRule)).object();
        for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})conditions.remove(key);
        sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,row_version) VALUES('revision-2','node-connection','node-1','v1','point-1','binding-1','channel-1',1,?,1)");
        sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        const auto observed=[&](quint64 epoch,bool connected,integration::forward_::ForwardSessionCloseReason reason=integration::forward_::ForwardSessionCloseReason::TransportDisconnected){
            app::ForwardNodeConnectionObservation o;o.sessionEpoch=epoch;o.observedTime=QDateTime::currentDateTimeUtc();
            o.status=connected?app::ForwardNodeConnectionObservation::Status::Connected:app::ForwardNodeConnectionObservation::Status::Disconnected;
            o.disconnectReason=connected?integration::forward_::ForwardSessionCloseReason::None:reason;
            return pipeline.observeConnection("pipeline-project","revision-2","node-1",o);
        };
        const auto nodeActive=[&]{auto r=reader->findState(nodeRule);return r&&r.value()&&r.value()->state.active;};
        QVERIFY(observed(100,true));QTRY_COMPARE(pipeline.pendingJobs(),0);QVERIFY(pipeline.current(nodeRule));
        QVERIFY(observed(100,false));QTRY_COMPARE(pipeline.pendingJobs(),0);
        QVERIFY(pipeline.stale("pipeline-project","node-1"));QTRY_COMPARE(pipeline.pendingJobs(),0);
        QTRY_VERIFY_WITH_TIMEOUT(nodeActive(),4000);QVERIFY(pipeline.current(nodeRule));
        auto nodeState=reader->findState(nodeRule);QVERIFY(nodeState&&nodeState.value());QVERIFY(!nodeState.value()->state.lastPoint);
        alarm::AlarmAcknowledgement nodeAck{nodeState.value()->state.occurrenceId,"operator","node-ack",{QDateTime::currentSecsSinceEpoch(),0}};
        auto nodeOperation=pipeline.acknowledge(nodeRule,nodeAck,nodeState.value()->state.rowVersion,[]{return true;});nodeOperation.waitForFinished();QVERIFY(nodeOperation.result());
        QVERIFY(observed(101,true));QTRY_VERIFY_WITH_TIMEOUT(!nodeActive(),4000);QTRY_COMPARE(pipeline.pendingJobs(),0);
        nodeState=reader->findState(nodeRule);QVERIFY(nodeState&&nodeState.value());QVERIFY(nodeState.value()->state.acknowledged);
        auto nodeEvents=reader->listTransitions(u"pipeline-project",u"revision-2",u"node-connection",100);QVERIFY(nodeEvents);QCOMPARE(nodeEvents.value().size(),3);
        for(const auto &event:nodeEvents.value())QVERIFY(event.transition.connection);
        QVERIFY(observed(101,false,integration::forward_::ForwardSessionCloseReason::ConfigurationChanged));QTRY_COMPARE(pipeline.pendingJobs(),0);QTest::qWait(700);QVERIFY(!nodeActive());
        nodeState=reader->findState(nodeRule);QVERIFY(nodeState&&nodeState.value());QVERIFY(nodeState.value()->state.indeterminate);
        QVERIFY(observed(102,true));QTRY_COMPARE(pipeline.pendingJobs(),0);
        QVERIFY(observed(102,false));QTRY_COMPARE(pipeline.pendingJobs(),0);
        QVERIFY(observed(103,true));QTRY_COMPARE(pipeline.pendingJobs(),0);QTest::qWait(700);QVERIFY(!nodeActive());
        // Audit failure rolls back both the node activation and immutable transition.
        const auto failuresBefore=pipeline.failureCount();
        QVERIFY(sql.exec("CREATE TRIGGER node_alarm_audit_fault BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='node alarm injected audit fault'"));
        QVERIFY(observed(103,false));QTRY_COMPARE(pipeline.pendingJobs(),0);
        QTRY_VERIFY_WITH_TIMEOUT(pipeline.failureCount()>failuresBefore,4000);QVERIFY(!nodeActive());
        nodeState=reader->findState(nodeRule);QVERIFY(nodeState&&nodeState.value());QVERIFY(nodeState.value()->state.pendingActive);
        nodeEvents=reader->listTransitions(u"pipeline-project",u"revision-2",u"node-connection",100);QVERIFY(nodeEvents);QCOMPARE(nodeEvents.value().size(),3);
        QVERIFY(sql.exec("DROP TRIGGER node_alarm_audit_fault"));
        QVERIFY(observed(104,true));QTRY_COMPARE(pipeline.pendingJobs(),0);QVERIFY(!nodeActive());QVERIFY(pipeline.current(nodeRule));
        reader.reset();
        QElapsedTimer stopping; stopping.start();
        pipeline.stop();
        QVERIFY(stopping.elapsed() < 2000);
        QCOMPARE(connections(), 1);
        // New published revision: two actual points, one conditional gate.
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('revision-3','pipeline-project','revision-2',3,'published','inhibition',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='revision-3' WHERE project_id='pipeline-project'"));
        auto target=delayed;target.ruleId="gated";target.configRevision="revision-3";target.activationDelayMillis=0;target.recoveryDelayMillis=0;target.severity="warning";
        auto condition=target;condition.ruleId="condition";condition.pointId="condition-point";condition.bindingId="condition-binding";
        target.inhibition=alarm::AlarmInhibition{condition.ruleId,condition.pointId,condition.bindingId,condition.channelId};
        for(const auto &rule:{condition,target}){
            auto payload=QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object();
            for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})payload.remove(key);
            sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,row_version) VALUES(?,?,?,?,?,?,?,1,?,1)");
            for(const auto &value:{rule.configRevision,rule.ruleId,rule.nodeId,rule.ruleVersion,rule.pointId,rule.bindingId,rule.channelId})sql.addBindValue(value);
            sql.addBindValue(QJsonDocument(payload).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        }
        QVector<QString> permits;QVector<alarm::AlarmTransition> dispatched;std::atomic_int notified{0};app::AlarmPipeline *running=nullptr;
        app::AlarmPipeline conditional(settings,std::make_shared<app::EnvironmentSecretProvider>(),{},nullptr,
            [&](const auto &event,quint64){if(event.kind==alarm::AlarmTransitionKind::Activated&&event.ruleId==target.ruleId){dispatched.append(event);permits.append(running->automationPermit(event));++notified;}});
        running=&conditional;
        auto complete=snapshot("revision-3");auto second=complete.points["point-1"];second.pointId=condition.pointId;second.bindingId=condition.bindingId;
        complete.points.insert(second.pointId,second);complete.sourceGenerations.insert(second.bindingId,1);
        QVERIFY(conditional.boundary(std::make_shared<realtime::PointPartitionSnapshot>(complete)));QTRY_COMPARE(conditional.pendingJobs(),0);
        QCOMPARE(conditional.inhibitionStatus(target),alarm::AlarmInhibitionStatus::Allowed);QCOMPARE(notified.load(),0);
        quint64 seq=0;
        const auto sample=[&](bool source,bool value,bool bad=false){
            auto b=batch(++seq,"revision-3");auto &p=b.updates[0].point;if(source){p.pointId=condition.pointId;p.bindingId=condition.bindingId;}
            p.value=value;p.receivedTime={100+qint64(seq),0};if(bad)p.quality.validity=realtime::Validity::Bad;return b;
        };
        // Target activates before condition in the same job: retain its event,
        // but never publish a candidate using the pre-batch allowed gate.
        auto together=sample(false,true),blocked=sample(true,true);together.updates+=blocked.updates;
        QVERIFY(conditional.live(together));QTRY_COMPARE(conditional.pendingJobs(),0);
        QCOMPARE(conditional.inhibitionStatus(target),alarm::AlarmInhibitionStatus::Suppressed);QCOMPARE(notified.load(),0);
        auto actual=MySqlAlarmRuntimeRepository::connect(config,{});QVERIFY(actual);auto read=actual.takeValue();
        auto retained=read->listTransitions(u"pipeline-project",u"revision-3",u"gated",100);QVERIFY(retained);QCOMPARE(retained.value().size(),1);
        QVERIFY(conditional.live(sample(false,false)));QTRY_COMPARE(conditional.pendingJobs(),0);
        auto suppressedTarget=sample(false,true),releasedLater=sample(true,false);suppressedTarget.updates+=releasedLater.updates;
        QVERIFY(conditional.live(suppressedTarget));QTRY_COMPARE(conditional.pendingJobs(),0);
        // It activated while suppression was still true. A later release in
        // this same batch cannot turn that historical activation into work.
        QCOMPARE(conditional.inhibitionStatus(target),alarm::AlarmInhibitionStatus::Allowed);QCOMPARE(notified.load(),0); // No replay.
        QVERIFY(conditional.live(sample(false,false)));QTRY_COMPARE(conditional.pendingJobs(),0);
        QVERIFY(conditional.live(sample(false,true)));QTRY_COMPARE(conditional.pendingJobs(),0);QTRY_COMPARE(notified.load(),1);QVERIFY(!permits[0].isEmpty());
        const auto oldPermit=permits[0];const auto event=dispatched[0];
        QVERIFY(conditional.live(sample(true,true)));QTRY_COMPARE(conditional.pendingJobs(),0);QVERIFY(conditional.automationPermit(event).isEmpty());
        QVERIFY(conditional.live(sample(true,false)));QTRY_COMPARE(conditional.pendingJobs(),0);
        QVERIFY(!conditional.automationPermit(event).isEmpty());QVERIFY(conditional.automationPermit(event)!=oldPermit);QCOMPARE(notified.load(),1);
        QVERIFY(conditional.live(sample(true,false,true)));QTRY_COMPARE(conditional.pendingJobs(),0);
        QCOMPARE(conditional.inhibitionStatus(target),alarm::AlarmInhibitionStatus::Unknown);QVERIFY(conditional.automationPermit(event).isEmpty());
        QVERIFY(conditional.stale("pipeline-project","node-1"));QCOMPARE(conditional.inhibitionStatus(target),alarm::AlarmInhibitionStatus::Unknown);
        QTRY_COMPARE(conditional.pendingJobs(),0);conditional.stop();read.reset();
        // A two-point combination is independently durable, with actual
        // source checkpoints and no composite automatic-action callback.
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('revision-4','pipeline-project','revision-3',4,'published','cross-point',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='revision-4' WHERE project_id='pipeline-project'"));
        auto a=target;a.inhibition.reset();a.configRevision="revision-4";a.ruleId="cross-a";
        auto b=a;b.ruleId="cross-b";b.pointId="cross-point-b";b.bindingId="cross-binding-b";b.kind=alarm::AlarmConditionKind::IntegerHigh;b.threshold=10;b.hysteresis=2;b.activationDelayMillis=300;
        auto combined=a;combined.ruleId="cross-all";combined.kind=alarm::AlarmConditionKind::CrossPoint;
        combined.inputs={{a.ruleId,a.pointId,a.bindingId,a.channelId},{b.ruleId,b.pointId,b.bindingId,b.channelId}};
        for(const auto &rule:{a,b,combined}){
            auto payload=QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object();
            for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})payload.remove(key);
            sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,row_version) VALUES(?,?,?,?,?,?,?,1,?,1)");
            for(const auto &value:{rule.configRevision,rule.ruleId,rule.nodeId,rule.ruleVersion,rule.pointId,rule.bindingId,rule.channelId})sql.addBindValue(value);
            sql.addBindValue(QJsonDocument(payload).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        }
        std::atomic_int compositeCallbacks{0};app::AlarmPipeline cross(settings,std::make_shared<app::EnvironmentSecretProvider>(),{},nullptr,[&](const auto &event,quint64){if(event.ruleId==combined.ruleId)++compositeCallbacks;});
        auto crossSnapshot=snapshot("revision-4");auto analog=crossSnapshot.points["point-1"];analog.pointId=b.pointId;analog.bindingId=b.bindingId;analog.value=qint64(0);
        crossSnapshot.points[b.pointId]=analog;crossSnapshot.sourceGenerations[b.bindingId]=1;
        QVERIFY(cross.boundary(std::make_shared<realtime::PointPartitionSnapshot>(crossSnapshot)));QTRY_COMPARE(cross.pendingJobs(),0);QVERIFY(cross.current(combined));
        auto crossReaderResult=MySqlAlarmRuntimeRepository::connect(config,{});QVERIFY(crossReaderResult);auto crossReader=crossReaderResult.takeValue();
        quint64 crossSequence=0;const auto crossSample=[&](bool integer,qint64 value,bool bad=false){auto sample=batch(++crossSequence,"revision-4");auto &p=sample.updates[0].point;
            if(integer){p.pointId=b.pointId;p.bindingId=b.bindingId;p.value=value;}else p.value=bool(value);p.receivedTime={100+qint64(crossSequence),0};if(bad)p.quality.validity=realtime::Validity::Bad;return sample;};
        const auto crossState=[&]{auto result=crossReader->findState(combined);return result&&result.value()?result.value():std::optional<alarm::AlarmRuntimeRecord>{};};
        QVERIFY(cross.live(crossSample(false,1)));QTRY_COMPARE(cross.pendingJobs(),0);QVERIFY(crossState()&&!crossState()->state.active);
        QVERIFY(cross.live(crossSample(true,12)));QTRY_COMPARE(cross.pendingJobs(),0);
        QTRY_VERIFY_WITH_TIMEOUT(crossState()&&crossState()->state.active,4000);QCOMPARE(compositeCallbacks.load(),0);QVERIFY(crossState()->state.composite);
        auto crossEvents=crossReader->listTransitions(u"pipeline-project",u"revision-4",u"cross-all",100);QVERIFY(crossEvents);QCOMPARE(crossEvents.value().size(),1);
        QCOMPARE(crossEvents.value()[0].transition.inputId,QString("cross-point-elapsed"));QCOMPARE(crossEvents.value()[0].transition.point.receivedTime.seconds,qint64(101));
        auto beforeAck=*crossState();auto acknowledged=cross.acknowledge(combined,{beforeAck.state.occurrenceId,"operator","cross-ack",{200,0}},beforeAck.state.rowVersion,[]{return true;});
        QTRY_VERIFY(acknowledged.isFinished());QVERIFY(acknowledged.result());QVERIFY(crossState()->state.acknowledged);
        QVERIFY(cross.live(crossSample(true,9)));QTRY_COMPARE(cross.pendingJobs(),0);QVERIFY(crossState()->state.active);
        QVERIFY(cross.live(crossSample(false,1,true)));QTRY_COMPARE(cross.pendingJobs(),0);QVERIFY(crossState()->state.active&&crossState()->state.indeterminate);
        QVERIFY(cross.live(crossSample(false,0)));QTRY_COMPARE(cross.pendingJobs(),0);QVERIFY(!crossState()->state.active&&crossState()->state.acknowledged);
        crossEvents=crossReader->listTransitions(u"pipeline-project",u"revision-4",u"cross-all",100);QVERIFY(crossEvents);QCOMPARE(crossEvents.value().size(),3);
        const auto originalVersion=crossState()->state.rowVersion;
        QVERIFY(sql.exec("CREATE TRIGGER cross_commit_fault BEFORE UPDATE ON alarm_runtime_states FOR EACH ROW BEGIN IF NEW.rule_id='cross-all' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='cross-point injected commit fault'; END IF; END"));
        QVERIFY(cross.live(crossSample(false,1)));QTRY_COMPARE(cross.pendingJobs(),0);QTRY_VERIFY(cross.failureCount()>0);
        QVERIFY(!crossState()->state.active);QCOMPARE(crossState()->state.rowVersion,originalVersion);
        crossEvents=crossReader->listTransitions(u"pipeline-project",u"revision-4",u"cross-all",100);QVERIFY(crossEvents);QCOMPARE(crossEvents.value().size(),3);
        QVERIFY(sql.exec("DROP TRIGGER cross_commit_fault"));QVERIFY(!cross.current(combined));cross.stop();
        app::AlarmPipeline restarted(settings,std::make_shared<app::EnvironmentSecretProvider>(),{});
        crossSnapshot.nextSequence=crossSequence+1;crossSnapshot.points["point-1"].value=true;crossSnapshot.points["point-1"].receivedTime={100+qint64(crossSequence),0};crossSnapshot.points[b.pointId].value=qint64(9);crossSnapshot.points[b.pointId].receivedTime={103,0};
        QVERIFY(restarted.boundary(std::make_shared<realtime::PointPartitionSnapshot>(crossSnapshot)));QTRY_COMPARE(restarted.pendingJobs(),0);QVERIFY(restarted.current(combined));
        QVERIFY(crossState()->state.active);crossEvents=crossReader->listTransitions(u"pipeline-project",u"revision-4",u"cross-all",100);QVERIFY(crossEvents);QCOMPARE(crossEvents.value().size(),3);
        restarted.stop();crossReader.reset();QCOMPARE(compositeCallbacks.load(),0);
        QVERIFY(!pipeline.live(batch(2, "revision-2")));

        // Channel proof -> production worker -> native SQL state/transition/audit.
        qInfo("Channel alarm SQL lifecycle regression");
        QVERIFY(sql.exec("INSERT INTO projects VALUES ('channel-project','通道回归','active','channel-revision',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('channel-revision','channel-project',NULL,1,'published','channel',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        alarm::AlarmRule channelRule;channelRule.projectId="channel-project";channelRule.configRevision="channel-revision";
        channelRule.nodeId="channel-node";channelRule.pointId="anchor";channelRule.bindingId="anchor-binding";channelRule.channelId="channel";
        channelRule.ruleId="channel-loss";channelRule.ruleVersion="v1";channelRule.kind=alarm::AlarmConditionKind::ChannelConnectionLost;
        channelRule.severity="warning";channelRule.activationDelayMillis=500;
        auto channelConditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(channelRule)).object();
        for(const auto &key:{"projectId","nodeId","ruleId","ruleVersion","configRevision","pointId","bindingId","channelId"})channelConditions.remove(key);
        sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,conditions_json,row_version) VALUES('channel-revision','channel-loss','channel-node','v1','anchor','anchor-binding','channel',1,?,1)");
        sql.addBindValue(QJsonDocument(channelConditions).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        auto channelConnected=MySqlAlarmRuntimeRepository::connect(config,{});QVERIFY(channelConnected);auto channelReader=channelConnected.takeValue();
        std::atomic<qint64> channelClock{0};app::ForwardChannelStateMonitor channelMonitor([&]{return channelClock.load();});
        QVERIFY(channelMonitor.reset({"channel-node"}));QVERIFY(channelMonitor.begin("channel-node",7));
        quint64 channelSequence=0;
        const auto channelSample=[&](const QString &state,quint64 generation=1){
            QJsonObject value{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateBatch"},
                {"projectId",channelRule.projectId},{"nodeId",channelRule.nodeId},{"instanceId","channel-forward"},
                {"configRevision",channelRule.configRevision},{"sessionEpoch","7"},{"sequence",QString::number(++channelSequence)},
                {"requestId","50eb1fd8-1334-442f-a228-897852c0898d"},{"sampledTime",QJsonObject{{"seconds","100"},{"nanos",123456789}}},
                {"channels",QJsonArray{QJsonObject{{"channelId","channel"},{"generation",QString::number(generation)},{"state",state}}}}};
            return channelMonitor.accept(value);
        };
        std::atomic_int channelValidityCap{6000};
        const auto channelRead=[&](const alarm::AlarmRule &r){
            auto result=channelMonitor.read(r.nodeId,r.projectId,r.configRevision,r.channelId);
            if(result["status"]=="current")result["validForMillis"]=qMin(result["validForMillis"].toInt(),channelValidityCap.load());
            return result;
        };
        app::AlarmPipeline channels(settings,std::make_shared<app::EnvironmentSecretProvider>(),{},nullptr,{},channelRead);
        const auto channelState=[&]{auto r=channelReader->findState(channelRule);return r&&r.value()?r.value():std::optional<alarm::AlarmRuntimeRecord>{};};
        const auto channelEvents=[&]{auto r=channelReader->listTransitions(u"channel-project",u"channel-revision",u"channel-loss",100);return r?r.value():QVector<alarm::AlarmTransitionRecord>{};};
        const auto channelObserve=[&]{return channels.observeChannels(channelRule.projectId,channelRule.configRevision,channelRule.nodeId);};
        QVERIFY(channelSample("disconnected"));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        QVERIFY(channelState());QVERIFY(channelState()->state.indeterminate);QVERIFY(channelEvents().isEmpty());
        QVERIFY(channelSample("running"));QVERIFY(channelObserve());QTRY_VERIFY(channels.current(channelRule));
        QVERIFY(channelSample("disconnected"));QVERIFY(channelObserve());QTRY_VERIFY_WITH_TIMEOUT(channelState()&&channelState()->state.active,3000);
        QTRY_COMPARE(channels.pendingJobs(),0);QCOMPARE(channelEvents().size(),1);QVERIFY(channelState()->state.connection->channel);
        QVERIFY(channels.automationPermit(channelEvents()[0].transition).isEmpty());
        auto currentChannel=channelState();alarm::AlarmAcknowledgement channelAck{currentChannel->state.occurrenceId,"operator","channel-ack",{QDateTime::currentSecsSinceEpoch()+1,0}};
        auto channelOperation=channels.acknowledge(channelRule,channelAck,currentChannel->state.rowVersion,[]{return true;});channelOperation.waitForFinished();QVERIFY(channelOperation.result());
        QVERIFY(channelSample("running"));QVERIFY(channelObserve());QTRY_VERIFY(channelState()&&!channelState()->state.active);QVERIFY(channelState()->state.acknowledged);QCOMPARE(channelEvents().size(),3);
        QVERIFY(channelSample("disconnected"));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        QVERIFY(channelSample("stopped"));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);QTest::qWait(700);
        QVERIFY(channelState()->state.indeterminate);QVERIFY(!channelState()->state.active);QCOMPARE(channelEvents().size(),3);
        QVERIFY(channelSample("running",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        channelClock=6001;QTRY_VERIFY(!channelState()->state.synchronized);QTest::qWait(700);QCOMPARE(channelEvents().size(),3);
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);QVERIFY(channelState()->state.indeterminate);
        // A new probe must not bridge an expired prior window between timer polls.
        channelValidityCap=400;
        QVERIFY(channelSample("running",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);QVERIFY(channelState()->state.pendingActive);
        QTest::qWait(450);
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        QVERIFY(channelState()->state.indeterminate);QVERIFY(!channelState()->state.pendingActive);QTest::qWait(600);QCOMPARE(channelEvents().size(),3);
        // Multiple fresh windows extend evidence validity without restarting the phase delay.
        QVERIFY(channelSample("running",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);
        for(int probe=0;probe<4;++probe){QTest::qWait(150);QVERIFY(channelSample("disconnected",2));QVERIFY(channelObserve());QTRY_COMPARE(channels.pendingJobs(),0);}
        QTRY_VERIFY_WITH_TIMEOUT(channelState()->state.active,3000);
        QTRY_COMPARE(channels.pendingJobs(),0);QCOMPARE(channelEvents().size(),4);
        channelValidityCap=6000;
        QCOMPARE(channels.failureCount(),quint64(0));
        channels.stop();
        app::AlarmPipeline channelRestart(settings,std::make_shared<app::EnvironmentSecretProvider>(),{},nullptr,{},channelRead);
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelRestart.observeChannels(channelRule.projectId,channelRule.configRevision,channelRule.nodeId));
        QTRY_COMPARE(channelRestart.pendingJobs(),0);QVERIFY(channelState()->state.active);QVERIFY(channelState()->state.indeterminate);QCOMPARE(channelEvents().size(),4);
        QVERIFY(channelSample("running",2));QVERIFY(channelRestart.observeChannels(channelRule.projectId,channelRule.configRevision,channelRule.nodeId));
        QTRY_VERIFY(!channelState()->state.active);QCOMPARE(channelEvents().size(),5);
        // The native adapter must discard SQL writes and audit together if proof expires at commit.
        alarm::AlarmStateMachine direct(channelRule);QVERIFY(direct.restoreStale(channelState()->checkpointBytes));
        auto original=*channelState();auto copyEvidence=*original.state.connection;
        (*copyEvidence.channel)["sequence"]=QString::number(channelSequence+1);copyEvidence.observedTime={QDateTime::currentSecsSinceEpoch(),0};
        auto candidate=direct.prepareConnection(copyEvidence,copyEvidence.observedTime);QCOMPARE(candidate.decision,alarm::AlarmDecision::Prepared);
        const alarm::AlarmRuntimeRecord proposed{channelRule,candidate.state,direct.checkpoint(candidate)};
        bool checked=false;const auto denied=channelReader->replaceStateGuarded(proposed,original.state.rowVersion,{},[&]{checked=true;return false;});
        QVERIFY(checked);QVERIFY(!denied);QCOMPARE(denied.error().diagnosticCode,QString("ALARM_EVIDENCE_EXPIRED"));QCOMPARE(channelState()->state.rowVersion,original.state.rowVersion);QCOMPARE(channelEvents().size(),5);
        // Audit failure cannot leave an active state or immutable occurrence.
        QVERIFY(sql.exec("CREATE TRIGGER channel_audit_fault BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='channel audit injected fault'"));
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelRestart.observeChannels(channelRule.projectId,channelRule.configRevision,channelRule.nodeId));
        QTRY_VERIFY_WITH_TIMEOUT(channelRestart.failureCount()>0,3000);QVERIFY(!channelState()->state.active);QCOMPARE(channelEvents().size(),5);
        QVERIFY(sql.exec("DROP TRIGGER channel_audit_fault"));QTest::qWait(700);QCOMPARE(channelEvents().size(),5);
        QVERIFY(channelSample("disconnected",2));QVERIFY(channelRestart.observeChannels(channelRule.projectId,channelRule.configRevision,channelRule.nodeId));
        QTRY_COMPARE(channelRestart.pendingJobs(),0);QVERIFY(channelState()->state.indeterminate);QVERIFY(!channelState()->state.active);QCOMPARE(channelEvents().size(),5);
        channelRestart.stop();channelReader.reset();

        fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

QTEST_GUILESS_MAIN(MySqlAlarmPipelineTest)
#include "test_mysql_alarm_pipeline.moc"
