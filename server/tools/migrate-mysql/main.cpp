#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QTextStream>

using namespace powercommscada::persistence::mysql;

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption portOption(QStringLiteral("port"),
                                         QStringLiteral("MySQL TCP port"),
                                         QStringLiteral("port"));
    const QCommandLineOption backupOption(
        QStringLiteral("backup-confirmed"),
        QStringLiteral("A verified pre-migration backup exists"));
    parser.addOption(portOption);
    parser.addOption(backupOption);
    parser.process(application);

    bool validPort = false;
    const int port = parser.value(portOption).toInt(&validPort);
    if (!validPort || port < 1 || port > 65535) {
        QTextStream(stderr) << "MySQL migration requires --port 1..65535\n";
        return 2;
    }
    const QByteArray password = qgetenv("POWERCOMMSCADA_MYSQL_PASSWORD");
    if (password.isEmpty()) {
        QTextStream(stderr) << "MySQL password environment variable is missing\n";
        return 2;
    }

    const auto catalog = loadMySqlMigrations();
    if (!catalog) {
        QTextStream(stderr) << catalog.error().userMessage << " ("
                            << catalog.error().diagnosticCode << ")\n";
        return 2;
    }
    MySqlMigrationOptions options;
    options.connection.host = QStringLiteral("127.0.0.1");
    options.connection.port = static_cast<quint16>(port);
    options.connection.databaseName = QStringLiteral("powercommscada");
    options.connection.username = QStringLiteral("powercommscada_app");
    // Offline schema work may wait for durable DDL longer than an interactive
    // business query. Keep it bounded and never reconnect/replay implicitly.
    options.connection.connectOptions = QStringLiteral(
        "MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=30;MYSQL_OPT_WRITE_TIMEOUT=30;MYSQL_OPT_RECONNECT=0");
    options.actor = QStringLiteral("local-start-server");
    options.backupConfirmed = parser.isSet(backupOption);

    const auto result = MySqlMigrationRunner::apply(
        options, QString::fromUtf8(password), catalog.value());
    if (!result) {
        if (result.error().diagnosticCode
            == QStringLiteral("MYSQL_MIGRATION_BACKUP_REQUIRED")) {
            return 20;
        }
        QTextStream(stderr) << result.error().userMessage << " ("
                            << result.error().diagnosticCode << ")\n";
        return 2;
    }
    QTextStream(stdout) << "MySQL schema version " << result.value().versionAfter
                        << ", applied " << result.value().appliedCount
                        << " migration(s)\n";
    return 0;
}
