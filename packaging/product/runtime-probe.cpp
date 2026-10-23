#include <QCoreApplication>
#include <QDir>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSslSocket>
#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setLibraryPaths({QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../plugins")});
    const auto args = app.arguments();
    const QString component = args.size() == 3 && args[1] == "--component" ? args[2] : QString{};
    if (component != "Forward" && component != "Scada") {
        std::fprintf(stderr, "Usage: powercomm-product-runtime-probe --component Forward|Scada\n");
        return 2;
    }
    if (!QSslSocket::setActiveBackend("openssl") || !QSslSocket::supportsSsl()) {
        std::fprintf(stderr, "Packaged OpenSSL TLS backend is unavailable\n");
        return 1;
    }
    const QString driver = component == "Forward" ? QStringLiteral("QSQLITE") : QStringLiteral("QMYSQL");
    auto database = QSqlDatabase::addDatabase(driver);
    if (!database.isValid()) {
        std::fprintf(stderr, "Packaged SQL driver is unavailable\n");
        return 1;
    }
    if (component == "Forward") {
        database.setDatabaseName(":memory:");
        if (!database.open() || !QSqlQuery(database).exec("SELECT 1")) {
            std::fprintf(stderr, "Packaged SQLite probe failed\n");
            return 1;
        }
    }
    // The Scada probe loads QMYSQL without connecting or changing a database.
    std::printf("Qt %s; %s driver ready; TLS backend %s\n", qVersion(), qPrintable(driver),
                 qPrintable(QSslSocket::activeBackend()));
    return 0;
}
