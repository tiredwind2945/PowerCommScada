#include "powercommscada/app/Application.h"
#include "powercommscada/transport/QtHttpTransport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPromise>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>
#include <QUrl>

#include <memory>

using powercommscada::app::AppConfig;
using powercommscada::app::Application;

namespace {

QJsonObject requestJson(QNetworkAccessManager *client, const QByteArray &method,
                        const QUrl &url, int *statusCode,
                        QByteArray *asyncTestHeader = nullptr)
{
    QNetworkReply *reply = client->sendCustomRequest(QNetworkRequest(url), method);
    QSignalSpy finished(reply, &QNetworkReply::finished);

    if (!reply->isFinished() && !finished.wait(5000)) {
        QTest::qFail("等待 HTTP 响应超时", __FILE__, __LINE__);
        reply->deleteLater();
        return {};
    }

    *statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (asyncTestHeader)
        *asyncTestHeader = reply->rawHeader(QByteArrayLiteral("X-Async-Test"));
    const QByteArray body = reply->readAll();
    const QNetworkReply::NetworkError networkError = reply->error();
    reply->deleteLater();

    // Qt 会把 HTTP 4xx/5xx 同时表示为 networkError；只在没有 HTTP 状态时视为传输失败。
    if (networkError != QNetworkReply::NoError && *statusCode == 0) {
        QTest::qFail("HTTP 请求发生网络错误", __FILE__, __LINE__);
        return {};
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        QTest::qFail("HTTP 响应不是有效的 JSON 对象", __FILE__, __LINE__);
        return {};
    }

    return document.object();
}

QByteArray requestBytes(QNetworkAccessManager *client, const QUrl &url,
                        int *statusCode, QByteArray *contentType = nullptr,
                        QByteArray *contentSecurityPolicy = nullptr)
{
    QNetworkReply *reply = client->get(QNetworkRequest(url));
    QSignalSpy finished(reply, &QNetworkReply::finished);
    if (!reply->isFinished() && !finished.wait(5000)) {
        QTest::qFail("等待 Web 资源响应超时", __FILE__, __LINE__);
        reply->deleteLater();
        return {};
    }
    *statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (contentType)
        *contentType = reply->header(QNetworkRequest::ContentTypeHeader).toByteArray();
    if (contentSecurityPolicy) {
        *contentSecurityPolicy = reply->rawHeader(
            QByteArrayLiteral("Content-Security-Policy"));
    }
    const QByteArray body = reply->readAll();
    reply->deleteLater();
    return body;
}

bool containsHealthyCheck(const QJsonArray &checks, const QString &name)
{
    for (const QJsonValue &value : checks) {
        const QJsonObject check = value.toObject();
        if (check.value(QStringLiteral("name")).toString() == name
            && check.value(QStringLiteral("status")).toString() == QStringLiteral("ok")) {
            return true;
        }
    }
    return false;
}

}  // namespace

class TestApplication : public QObject
{
    Q_OBJECT

private slots:
    void servesHealthAndStopsCleanly();
    void servesEmbeddedWebLoginPage();
    void servesStableErrorPayloads();
    void exposesActualTcpPeerToApplicationRoutes();
    void servesAsynchronousRoutesWithoutBlocking();
};

void TestApplication::servesHealthAndStopsCleanly()
{
    AppConfig config;
    config.http.listenAddress = QStringLiteral("127.0.0.1");
    config.http.port = 0;  // 由操作系统分配空闲端口，避免测试并行时互相冲突。

    Application application(config);
    QString error;
    QVERIFY2(application.start(&error), qPrintable(error));

    const quint16 port = application.listeningPort();
    QVERIFY(port != 0);

    QNetworkAccessManager client;
    int statusCode = 0;
    const QJsonObject report =
        requestJson(&client, QByteArrayLiteral("GET"),
                    QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1/health").arg(port)),
                    &statusCode);

    QCOMPARE(statusCode, 200);
    QCOMPARE(report.value(QStringLiteral("status")).toString(), QStringLiteral("ok"));
    QCOMPARE(report.value(QStringLiteral("service")).toString(),
             QStringLiteral("powercommscada_integration_application"));

    const QJsonArray checks = report.value(QStringLiteral("checks")).toArray();
    QVERIFY(containsHealthyCheck(checks, QStringLiteral("module-lifecycle")));
    QVERIFY(containsHealthyCheck(checks, QStringLiteral("transport")));

    application.stop();
    QCOMPARE(application.listeningPort(), quint16{0});

    // stop() 必须幂等，便于信号处理与析构清理安全地汇合。
    application.stop();
    QCOMPARE(application.listeningPort(), quint16{0});
}

void TestApplication::servesEmbeddedWebLoginPage()
{
    AppConfig config;
    config.http.listenAddress = QStringLiteral("127.0.0.1");
    config.http.port = 0;

    Application application(config);
    QString error;
    QVERIFY2(application.start(&error), qPrintable(error));

    const QString baseUrl = QStringLiteral("http://127.0.0.1:%1")
                                .arg(application.listeningPort());
    QNetworkAccessManager client;
    int statusCode = 0;
    QByteArray contentType;
    QByteArray contentSecurityPolicy;
    const QByteArray html = requestBytes(
        &client, QUrl(baseUrl + QStringLiteral("/login")), &statusCode,
        &contentType, &contentSecurityPolicy);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith(QByteArrayLiteral("text/html")));
    QVERIFY(html.contains(QByteArrayLiteral("id=\"login-form\"")));
    QVERIFY(html.contains(QByteArrayLiteral("id=\"engineering-panel\"")));
    QVERIFY(html.contains(QByteArrayLiteral("/assets/login.js")));
    QVERIFY(contentSecurityPolicy.contains(QByteArrayLiteral("default-src 'self'")));
    QVERIFY(contentSecurityPolicy.contains(QByteArrayLiteral("frame-ancestors 'none'")));

    const QByteArray script = requestBytes(
        &client, QUrl(baseUrl + QStringLiteral("/assets/login.js")),
        &statusCode, &contentType);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith(QByteArrayLiteral("text/javascript")));
    QVERIFY(script.contains(QByteArrayLiteral("/api/v1/auth/login")));
    QVERIFY(script.contains(QByteArrayLiteral("/api/v1/projects")));
    QVERIFY(script.contains(QByteArrayLiteral("/api/v1/iam/users")));

    application.stop();
}

void TestApplication::servesStableErrorPayloads()
{
    AppConfig config;
    config.http.listenAddress = QStringLiteral("127.0.0.1");
    config.http.port = 0;

    Application application(config);
    QString error;
    QVERIFY2(application.start(&error), qPrintable(error));

    const QString baseUrl =
        QStringLiteral("http://127.0.0.1:%1").arg(application.listeningPort());
    QNetworkAccessManager client;

    int statusCode = 0;
    const QJsonObject notFound =
        requestJson(&client, QByteArrayLiteral("GET"),
                    QUrl(baseUrl + QStringLiteral("/api/v1/unknown")), &statusCode);
    QCOMPARE(statusCode, 404);
    QCOMPARE(notFound.value(QStringLiteral("code")).toString(), QStringLiteral("NOT_FOUND"));
    QCOMPARE(notFound.value(QStringLiteral("resource")).toString(),
             QStringLiteral("/api/v1/unknown"));
    QVERIFY(!notFound.value(QStringLiteral("message")).toString().isEmpty());
    QVERIFY(!notFound.value(QStringLiteral("requestId")).toString().isEmpty());

    const QJsonObject methodNotAllowed =
        requestJson(&client, QByteArrayLiteral("POST"),
                    QUrl(baseUrl + QStringLiteral("/api/v1/health")), &statusCode);
    QCOMPARE(statusCode, 405);
    QCOMPARE(methodNotAllowed.value(QStringLiteral("code")).toString(),
             QStringLiteral("METHOD_NOT_ALLOWED"));
    QCOMPARE(methodNotAllowed.value(QStringLiteral("resource")).toString(),
             QStringLiteral("/api/v1/health"));
    QVERIFY(!methodNotAllowed.value(QStringLiteral("requestId")).toString().isEmpty());

    application.stop();
}

void TestApplication::exposesActualTcpPeerToApplicationRoutes()
{
    powercommscada::transport::QtHttpTransport transport;
    transport.addRoute(
        QStringLiteral("GET"), QStringLiteral("/peer"),
        [](const powercommscada::transport::HttpRequest &request) {
            return powercommscada::transport::HttpResponse::json(
                QJsonObject{{QStringLiteral("peerAddress"), request.peerAddress}});
        });
    QString error;
    QVERIFY2(transport.listen(QStringLiteral("127.0.0.1"), 0, &error),
             qPrintable(error));

    QNetworkAccessManager client;
    int statusCode = 0;
    const QJsonObject response = requestJson(
        &client, QByteArrayLiteral("GET"),
        QUrl(QStringLiteral("http://127.0.0.1:%1/peer")
                 .arg(transport.boundPort())),
        &statusCode);
    QCOMPARE(statusCode, 200);
    QCOMPARE(response.value(QStringLiteral("peerAddress")).toString(),
             QStringLiteral("127.0.0.1"));
    transport.stop();
}

void TestApplication::servesAsynchronousRoutesWithoutBlocking()
{
    powercommscada::transport::QtHttpTransport transport;
    transport.addAsyncRoute(
        QStringLiteral("POST"), QStringLiteral("/async"),
        [](const powercommscada::transport::HttpRequest &request) {
            auto promise = std::make_shared<
                QPromise<powercommscada::transport::HttpResponse>>();
            promise->start();
            auto future = promise->future();
            QTimer::singleShot(10, [promise, requestId = request.requestId] {
                auto response = powercommscada::transport::HttpResponse::json(
                    QJsonObject{{QStringLiteral("requestId"), requestId}});
                response.headers.push_back(
                    {QByteArrayLiteral("X-Async-Test"), QByteArrayLiteral("ok")});
                promise->addResult(std::move(response));
                promise->finish();
            });
            return future;
        });
    QString error;
    QVERIFY2(transport.listen(QStringLiteral("127.0.0.1"), 0, &error),
             qPrintable(error));

    QNetworkAccessManager client;
    int statusCode = 0;
    QByteArray asyncHeader;
    const QJsonObject response = requestJson(
        &client, QByteArrayLiteral("POST"),
        QUrl(QStringLiteral("http://127.0.0.1:%1/async")
                 .arg(transport.boundPort())),
        &statusCode, &asyncHeader);
    QCOMPARE(statusCode, 200);
    QVERIFY(!response.value(QStringLiteral("requestId")).toString().isEmpty());
    QCOMPARE(asyncHeader, QByteArrayLiteral("ok"));
    transport.stop();
}

QTEST_GUILESS_MAIN(TestApplication)

#include "test_application.moc"
