#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslSocket>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setLibraryPaths({QDir(QCoreApplication::applicationDirPath())
                                          .absoluteFilePath("../plugins")});
    const auto arguments = app.arguments();
    if (arguments.size() == 1) {
        if (!QSslSocket::setActiveBackend(QStringLiteral("openssl"))
            || !QSslSocket::supportsSsl()) {
            std::fprintf(stderr, "Packaged OpenSSL TLS backend is unavailable\n");
            return 1;
        }
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"));
        database.setDatabaseName(QStringLiteral(":memory:"));
        if (!database.open() || !QSqlQuery(database).exec(QStringLiteral("SELECT 1"))) {
            std::fprintf(stderr, "Packaged SQLite driver is unavailable\n");
            return 1;
        }
        std::printf("Qt %s; SQLite ready; TLS backend %s; OpenSSL %s\n", qVersion(),
                    qPrintable(QSslSocket::activeBackend()),
                    qPrintable(QSslSocket::sslLibraryVersionString()));
        return 0;
    }
    if (arguments.size() != 3 || arguments[1] != QStringLiteral("--ready-url")) {
        std::fprintf(stderr, "Usage: powercomm-runtime-probe [--ready-url http://127.0.0.1:8080/api/v1/health/ready]\n");
        return 2;
    }
    const QUrl url(arguments[2]);
    if (url.scheme() != QStringLiteral("http")
        || (url.host() != QStringLiteral("127.0.0.1") && url.host() != QStringLiteral("::1"))
        || !url.userInfo().isEmpty()) {
        std::fprintf(stderr, "Readiness probes require a loopback HTTP URL\n");
        return 2;
    }
    QNetworkAccessManager network;
    QElapsedTimer deadline;
    deadline.start();
    while (deadline.elapsed() < 15000) {
        QNetworkRequest request(url);
        request.setTransferTimeout(1000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::ManualRedirectPolicy);
        auto *reply = network.get(request);
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();
        const bool ready = reply->error() == QNetworkReply::NoError
            && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
        delete reply;
        if (ready) return 0;
        QThread::msleep(200);
    }
    std::fprintf(stderr, "Management service did not become ready within 15 seconds\n");
    return 1;
}
