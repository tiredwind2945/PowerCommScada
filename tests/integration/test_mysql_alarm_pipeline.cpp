#include "powercommscada/app/AlarmPipeline.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QElapsedTimer>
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
