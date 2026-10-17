#include "powercommscada/app/AlarmEventComposition.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTest>

using namespace powercommscada;
using namespace persistence::mysql;

class MySqlEventRecoveryWorkersTest final : public QObject {
    Q_OBJECT
private slots:
    void idlePollsReuseConnectionsAndRecoverAfterReadFailure();
};

void MySqlEventRecoveryWorkersTest::idlePollsReuseConnectionsAndRecoverAfterReadFailure()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_event_workers_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable event-workers MySQL database is required");
    MySqlProbeConfig config; config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options;
    options.connection = config; options.actor = "event-workers-test"; options.backupConfirmed = true;
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    const auto connectionName = QStringLiteral("event-workers-fixture");
    {
        auto fixture = QSqlDatabase::addDatabase("QMYSQL", connectionName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open("root", {}));
        const auto connections = [&fixture, &database] {
            QSqlQuery query(fixture);
            query.prepare("SELECT ID FROM information_schema.processlist WHERE DB=? ORDER BY ID");
            query.addBindValue(database);
            QList<quint64> ids;
            if (query.exec()) while (query.next()) ids.push_back(query.value(0).toULongLong());
            return ids;
        };
        app::AppConfig::IdentitySettings settings; settings.enabled = true;
        settings.mysql.host = config.host; settings.mysql.port = config.port;
        settings.mysql.databaseName = database; settings.mysql.username = config.username;
        settings.mysql.allowEmptyPassword = true;
        auto secrets = std::make_shared<app::EnvironmentSecretProvider>();
        auto history = app::createMySqlEventHistoryRecovery(settings, secrets);
        auto alarms = app::createMySqlAlarmEventRecovery(settings, secrets);
        history->start(); alarms->start();
        QTRY_COMPARE(connections().size(), 8); // fixture + 3 history + 4 alarm repositories
        const auto initial = connections();
        QTest::qWait(800);
        QCOMPARE(connections(), initial);
        QVERIFY(history->healthy()); QVERIFY(alarms->healthy());
        QSqlQuery sql(fixture);
        QVERIFY(sql.exec("RENAME TABLE event_input_streams TO unavailable_event_streams"));
        // Restore before assertions so a test failure cannot strand the table.
        QTest::qWait(400);
        const auto historyFailures = history->failureCount(), alarmFailures = alarms->failureCount();
        QVERIFY(sql.exec("RENAME TABLE unavailable_event_streams TO event_input_streams"));
        QVERIFY(historyFailures > 0); QVERIFY(alarmFailures > 0);
        QTRY_VERIFY(history->healthy()); QTRY_VERIFY(alarms->healthy());
        QTRY_COMPARE(connections().size(), 8);
        QVERIFY(connections() != initial);
        history->stop(); alarms->stop();
        QCOMPARE(connections().size(), 1);
        fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

QTEST_GUILESS_MAIN(MySqlEventRecoveryWorkersTest)
#include "test_mysql_event_recovery_workers.moc"
