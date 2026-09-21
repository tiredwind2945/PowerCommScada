#include "powercommscada/app/Application.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QTest>
#include <QUrl>

using powercommscada::app::AppConfig;
using powercommscada::app::Application;

namespace {

QJsonObject requestJson(QNetworkAccessManager *client, const QByteArray &method,
                        const QUrl &url, int *statusCode)
{
    QNetworkReply *reply = client->sendCustomRequest(QNetworkRequest(url), method);
    QSignalSpy finished(reply, &QNetworkReply::finished);

    if (!reply->isFinished() && !finished.wait(5000)) {
        QTest::qFail("等待 HTTP 响应超时", __FILE__, __LINE__);
        reply->deleteLater();
        return {};
    }

    *statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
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
    void servesStableErrorPayloads();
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

QTEST_GUILESS_MAIN(TestApplication)

#include "test_application.moc"
