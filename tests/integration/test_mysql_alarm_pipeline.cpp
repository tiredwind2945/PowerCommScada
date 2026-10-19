#include "powercommscada/app/AlarmPipeline.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>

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
};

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
        reader.reset();
        QElapsedTimer stopping; stopping.start();
        pipeline.stop();
        QVERIFY(stopping.elapsed() < 2000);
        QCOMPARE(connections(), 1);
        QVERIFY(!pipeline.live(batch(2, "revision-2")));
        fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

QTEST_GUILESS_MAIN(MySqlAlarmPipelineTest)
#include "test_mysql_alarm_pipeline.moc"
