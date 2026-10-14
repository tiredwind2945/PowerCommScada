#include "powercommscada/app/Application.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/transport/QtHttpTransport.h"

#include <QJsonArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPromise>
#include <QProcess>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrl>
#include <QtEndian>

#include <memory>
#include <algorithm>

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
                        QByteArray *contentSecurityPolicy = nullptr,
                        QHash<QByteArray, QByteArray> *responseHeaders = nullptr)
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
    if (responseHeaders) {
        responseHeaders->clear();
        for (const QByteArray &name : reply->rawHeaderList())
            responseHeaders->insert(name.toLower(), reply->rawHeader(name));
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

bool makeCertificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("openssl"), {
        QStringLiteral("req"), QStringLiteral("-x509"),
        QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
        QStringLiteral("-nodes"), QStringLiteral("-days"), QStringLiteral("1"),
        QStringLiteral("-keyout"), name + QStringLiteral(".key"),
        QStringLiteral("-out"), name + QStringLiteral(".crt"),
        QStringLiteral("-subj"), QStringLiteral("/CN=") + name,
        QStringLiteral("-addext"), QStringLiteral("subjectAltName=DNS:localhost"),
    });
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QSslCertificate testCertificate(const QString &directory, const QString &name)
{
    const auto certificates = QSslCertificate::fromPath(
        directory + u"/" + name + u".crt", QSsl::Pem);
    return certificates.isEmpty() ? QSslCertificate{} : certificates.first();
}

QSslConfiguration clientTls(const QString &directory, const QString &name)
{
    QFile keyFile(directory + u"/" + name + u".key");
    if (!keyFile.open(QIODevice::ReadOnly)) return {};
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setProtocol(QSsl::TlsV1_3OrLater);
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls.setLocalCertificate(testCertificate(directory, name));
    tls.setPrivateKey(QSslKey(keyFile.readAll(), QSsl::Rsa, QSsl::Pem));
    tls.setCaCertificates({testCertificate(directory, QStringLiteral("localhost"))});
    return tls;
}

QByteArray frame(QByteArrayView payload)
{
    QByteArray result(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),
                          reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(), payload.end(), result.data() + 4);
    return result;
}

QByteArray takeFrame(QSslSocket *socket)
{
    QByteArray buffer;
    for (int i = 0; i < 500; ++i) {
        buffer += socket->readAll();
        if (buffer.size() >= 4) {
            const quint32 size = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(buffer.constData()));
            if (buffer.size() >= qsizetype(size) + 4)
                return buffer.mid(4, size);
        }
        QTest::qWait(10);
    }
    return {};
}

}  // namespace

class TestApplication : public QObject
{
    Q_OBJECT

private slots:
    void servesHealthAndStopsCleanly();
    void servesEmbeddedWebLoginPage();
    void servesOnlyRegisteredWorkspaceHomeAssets();
    void servesStableErrorPayloads();
    void exposesActualTcpPeerToApplicationRoutes();
    void servesAsynchronousRoutesWithoutBlocking();
    void admitsOnlyRegisteredForwardAndRevokesPreviousSession();
    void rejectsForwardListenerWithoutCredentials();
};

void TestApplication::rejectsForwardListenerWithoutCredentials()
{
    AppConfig config;
    config.http.port = 0;
    config.forwardIngress.enabled = true;
    config.forwardIngress.port = 0;
    config.forwardIngress.serverCertificatePath = QStringLiteral("/missing/server.crt");
    config.forwardIngress.serverPrivateKeyPath = QStringLiteral("/missing/server.key");
    config.forwardIngress.caCertificatePath = QStringLiteral("/missing/ca.crt");
    config.forwardIngress.registrations.append(
        {QByteArray(64, 'a'), QStringLiteral("node-1"),
         QStringLiteral("machine-1"), {QStringLiteral("project-a")}});
    Application application(config);
    QString error;
    QVERIFY(!application.start(&error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(application.listeningPort(), quint16(0));
    QCOMPARE(application.forwardListeningPort(), quint16(0));
}

void TestApplication::admitsOnlyRegisteredForwardAndRevokesPreviousSession()
{
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(makeCertificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(makeCertificate(directory.path(), QStringLiteral("client")));
    QVERIFY(makeCertificate(directory.path(), QStringLiteral("unknown")));
    QFile caBundle(directory.filePath(QStringLiteral("clients.pem")));
    QVERIFY(caBundle.open(QIODevice::WriteOnly));
    QVERIFY(caBundle.write(testCertificate(directory.path(), QStringLiteral("client"))
                               .toPem()) > 0);
    QVERIFY(caBundle.write(testCertificate(directory.path(), QStringLiteral("unknown"))
                               .toPem()) > 0);
    caBundle.close();
    const QByteArray fingerprint = QCryptographicHash::hash(
        testCertificate(directory.path(), QStringLiteral("client")).toDer(),
        QCryptographicHash::Sha256).toHex();

    AppConfig config;
    config.http.port = 0;
    config.forwardIngress.enabled = true;
    config.forwardIngress.port = 0;
    config.forwardIngress.serverCertificatePath =
        directory.filePath(QStringLiteral("localhost.crt"));
    config.forwardIngress.serverPrivateKeyPath =
        directory.filePath(QStringLiteral("localhost.key"));
    config.forwardIngress.caCertificatePath =
        caBundle.fileName();
    config.forwardIngress.registrations.append(
        {fingerprint, QStringLiteral("node-1"), QStringLiteral("machine-1"),
         {QStringLiteral("project-a")}});
    Application application(config);
    QString error;
    QVERIFY2(application.start(&error), qPrintable(error));
    QVERIFY(application.forwardListeningPort() != 0);

    QFile helloFile(QStringLiteral(FORWARD_CONTRACT_DIR "/examples/forward-hello.json"));
    QVERIFY(helloFile.open(QIODevice::ReadOnly));
    const QByteArray hello = helloFile.readAll();
    QSslSocket first;
    first.setSslConfiguration(clientTls(directory.path(), QStringLiteral("client")));
    first.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                 application.forwardListeningPort(),
                                 QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(first.isEncrypted(), 5000);
    first.write(frame(hello));
    const QJsonObject welcome = QJsonDocument::fromJson(takeFrame(&first)).object();
    QCOMPARE(welcome.value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ForwardWelcome")));
    QCOMPARE(welcome.value(QStringLiteral("projects")).toArray().first().toObject()
                 .value(QStringLiteral("expectedConfigRevision")),
             QJsonValue(QJsonValue::Null));

    QSslSocket duplicate;
    duplicate.setSslConfiguration(clientTls(directory.path(), QStringLiteral("client")));
    duplicate.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                     application.forwardListeningPort(),
                                     QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(duplicate.isEncrypted(), 5000);
    duplicate.write(frame(hello));
    QVERIFY(!takeFrame(&duplicate).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(first.state(), QAbstractSocket::UnconnectedState, 5000);

    QSslSocket unknown;
    unknown.setSslConfiguration(clientTls(directory.path(), QStringLiteral("unknown")));
    unknown.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                   application.forwardListeningPort(),
                                   QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(unknown.isEncrypted(), 5000);
    unknown.write(frame(hello));
    QTRY_COMPARE_WITH_TIMEOUT(unknown.state(), QAbstractSocket::UnconnectedState, 5000);

    QFile resultFile(QStringLiteral(FORWARD_CONTRACT_DIR "/examples/config-result-prepared.json"));
    QVERIFY(resultFile.open(QIODevice::ReadOnly));
    duplicate.write(frame(resultFile.readAll()));
    QTRY_COMPARE_WITH_TIMEOUT(duplicate.state(), QAbstractSocket::UnconnectedState, 5000);
    application.stop();
    QCOMPARE(application.forwardListeningPort(), quint16(0));

    powercommscada::realtime::PointPartitionSnapshot stored;
    stored.identity = {QStringLiteral("project-a"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"),
                       QStringLiteral("revision-authoritative"),
                       QStringLiteral("stream-1")};
    stored.snapshotId = QStringLiteral("snapshot-1");
    stored.sessionEpoch = 7;
    stored.nextSequence = 42;
    powercommscada::realtime::PointCheckpoint storedCheckpoint;
    QVERIFY(powercommscada::realtime::makePointCheckpoint(
        stored, &storedCheckpoint));
    powercommscada::app::ForwardIngress ingress;
    QVERIFY2(ingress.start(config.forwardIngress,
        {{QStringLiteral("project-a"), QStringLiteral("revision-authoritative")},
         {QStringLiteral("project-b"), QStringLiteral("revision-hidden")}},
        &error,
        [](QStringView, QStringView, QStringView, QString *)
            -> std::optional<QHash<QString,
                powercommscada::integration::forward_::TrustedSnapshotBinding>> {
            return QHash<QString,
                powercommscada::integration::forward_::TrustedSnapshotBinding>{};
        },
        [storedCheckpoint](QStringView, QStringView, QString *) {
            return std::optional{storedCheckpoint};
        }), qPrintable(error));
    const auto restored = ingress.pointSnapshot(u"node-1", u"project-a");
    QVERIFY(restored);
    QCOMPARE(restored->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
    QCOMPARE(restored->nextSequence, quint64{42});
    QSslSocket published;
    published.setSslConfiguration(clientTls(directory.path(), QStringLiteral("client")));
    published.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                     ingress.listeningPort(),
                                     QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(published.isEncrypted(), 5000);
    published.write(frame(hello));
    const QJsonArray projects = QJsonDocument::fromJson(takeFrame(&published))
        .object().value(QStringLiteral("projects")).toArray();
    QCOMPARE(projects.size(), 1);
    QCOMPARE(projects.first().toObject()
                 .value(QStringLiteral("expectedConfigRevision")),
             QJsonValue(QStringLiteral("revision-authoritative")));
    powercommscada::project::PublicationTask committed;
    committed.publicationId = QStringLiteral("publication-1");
    committed.projectId = QStringLiteral("project-a");
    committed.revisionId = QStringLiteral("revision-next");
    committed.nodeId = QStringLiteral("node-1");
    committed.initiatedBy = QStringLiteral("user-1");
    committed.sourceRowVersion = 1;
    committed.artifactRowVersion = 1;
    committed.modelSha256 = QByteArray(64, 'a');
    committed.status = powercommscada::project::PublicationTaskStatus::Completed;
    committed.createdAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    committed.updatedAtUtc = QDateTime::currentDateTimeUtc();
    auto uncommitted = committed;
    uncommitted.status =
        powercommscada::project::PublicationTaskStatus::NodeAppliedPendingCommit;
    QVERIFY(!ingress.adoptCommittedSingleNode(uncommitted));
    auto wrongNode = committed;
    wrongNode.nodeId = QStringLiteral("node-other");
    QVERIFY(!ingress.adoptCommittedSingleNode(wrongNode));
    QSignalSpy pointChanges(&ingress,
        &powercommscada::app::ForwardIngress::pointStateChanged);
    QVERIFY(ingress.adoptCommittedSingleNode(committed));
    QVERIFY(pointChanges.size() >= 1);
    QCOMPARE(pointChanges.first().at(0).toString(), QStringLiteral("node-1"));
    QCOMPARE(pointChanges.first().at(1).toString(), QStringLiteral("project-a"));
    QTRY_COMPARE_WITH_TIMEOUT(published.state(),
                              QAbstractSocket::UnconnectedState, 5000);
    QSslSocket refreshed;
    refreshed.setSslConfiguration(clientTls(directory.path(), QStringLiteral("client")));
    refreshed.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                     ingress.listeningPort(),
                                     QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(refreshed.isEncrypted(), 5000);
    refreshed.write(frame(hello));
    const QJsonArray refreshedProjects = QJsonDocument::fromJson(takeFrame(&refreshed))
        .object().value(QStringLiteral("projects")).toArray();
    QCOMPARE(refreshedProjects.size(), 1);
    QCOMPARE(refreshedProjects.first().toObject()
                 .value(QStringLiteral("expectedConfigRevision")),
             QJsonValue(QStringLiteral("revision-next")));
    ingress.stop();

    powercommscada::app::ForwardIngress invalidPolicyIngress;
    QVERIFY(!invalidPolicyIngress.start(config.forwardIngress,
        {{QStringLiteral("project-a"), QStringLiteral("revision-authoritative")}},
        &error,
        [](QStringView, QStringView, QStringView, QString *)
            -> std::optional<QHash<QString,
                powercommscada::integration::forward_::TrustedSnapshotBinding>> {
            return QHash<QString,
                powercommscada::integration::forward_::TrustedSnapshotBinding>{};
        }, {}, nullptr,
        [](QStringView, QStringView, QStringView, QString *)
            -> std::optional<QHash<QString,
                powercommscada::history::HistoryRecordPolicy>> {
            return QHash<QString, powercommscada::history::HistoryRecordPolicy>{
                {QStringLiteral("point-unknown"), {}}};
        }));
    QVERIFY(error.contains(QStringLiteral("历史策略")));
    invalidPolicyIngress.stop();

    auto untrustedImage = stored;
    untrustedImage.sourceGenerations.insert(QStringLiteral("binding-unknown"), 1);
    powercommscada::realtime::PointState untrustedPoint;
    untrustedPoint.pointId = QStringLiteral("point-unknown");
    untrustedPoint.bindingId = QStringLiteral("binding-unknown");
    untrustedPoint.channelId = QStringLiteral("channel-unknown");
    untrustedPoint.sourceGeneration = 1;
    untrustedImage.points.insert(untrustedPoint.pointId, untrustedPoint);
    powercommscada::realtime::PointCheckpoint untrustedCheckpoint;
    QVERIFY(powercommscada::realtime::makePointCheckpoint(
        untrustedImage, &untrustedCheckpoint));
    powercommscada::app::ForwardIngress invalidIngress;
    QVERIFY(!invalidIngress.start(config.forwardIngress,
        {{QStringLiteral("project-a"), QStringLiteral("revision-authoritative")}},
        &error,
        [](QStringView, QStringView, QStringView, QString *)
            -> std::optional<QHash<QString,
                powercommscada::integration::forward_::TrustedSnapshotBinding>> {
            return QHash<QString,
                powercommscada::integration::forward_::TrustedSnapshotBinding>{};
        },
        [untrustedCheckpoint](QStringView, QStringView, QString *) {
            return std::optional{untrustedCheckpoint};
        }));
    QVERIFY(error.contains(QStringLiteral("绑定")));
    invalidIngress.stop();
}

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
    QVERIFY(html.contains(QByteArrayLiteral("id=\"ops-panel\"")));
    QVERIFY(html.contains(QByteArrayLiteral("id=\"ops-point-form\"")));
    QVERIFY(html.contains(QByteArrayLiteral("/assets/login.js")));
    QVERIFY(contentSecurityPolicy.contains(QByteArrayLiteral("default-src 'self'")));
    QVERIFY(contentSecurityPolicy.contains(QByteArrayLiteral("worker-src 'self';")));
    QVERIFY(!contentSecurityPolicy.contains(QByteArrayLiteral("blob:")));
    QVERIFY(contentSecurityPolicy.contains(QByteArrayLiteral("frame-ancestors 'none'")));
    QVERIFY(contentSecurityPolicy.contains(QByteArrayLiteral("connect-src 'self' ws: wss:")));

    const QByteArray passwordHtml = requestBytes(
        &client, QUrl(baseUrl + QStringLiteral("/password")), &statusCode,
        &contentType, &contentSecurityPolicy);
    QCOMPARE(statusCode, 200);
    QCOMPARE(passwordHtml, html);
    QVERIFY(contentSecurityPolicy.contains(QByteArrayLiteral("frame-ancestors 'none'")));

    const QByteArray script = requestBytes(
        &client, QUrl(baseUrl + QStringLiteral("/assets/login.js")),
        &statusCode, &contentType);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith(QByteArrayLiteral("text/javascript")));
    QVERIFY(script.contains(QByteArrayLiteral("/api/v1/auth/login")));
    QVERIFY(script.contains(QByteArrayLiteral("/api/v1/projects")));
    QVERIFY(script.contains(QByteArrayLiteral("updateIdentity")));
    QVERIFY(script.contains(QByteArrayLiteral("/api/v1/realtime/points/latest")));
    QVERIFY(script.contains(QByteArrayLiteral("/api/v1/realtime/points/subscribe")));
    const auto channelScript = requestBytes(&client,
        QUrl(baseUrl + QStringLiteral("/assets/channel-ui.js")), &statusCode, &contentType);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith(QByteArrayLiteral("text/javascript")));
    QVERIFY(channelScript.contains(QByteArrayLiteral("/api/v1/draft-channels/list")));
    QVERIFY(channelScript.contains(QByteArrayLiteral("/api/v1/iam/administration")));
    QVERIFY(channelScript.contains(QByteArrayLiteral("/assets/cad-layout-worker.js")));
    QHash<QByteArray, QByteArray> workerHeaders;
    const auto cadWorker = requestBytes(&client,
        QUrl(baseUrl + QStringLiteral("/assets/cad-layout-worker.js")),
        &statusCode, &contentType, nullptr, &workerHeaders);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith(QByteArrayLiteral("text/javascript")));
    QVERIFY(cadWorker.contains(QByteArrayLiteral("self.onmessage")));
    QVERIFY(cadWorker.contains(QByteArrayLiteral("postMessage")));
    QVERIFY(cadWorker.contains(QByteArrayLiteral("DXF")));
    QCOMPARE(workerHeaders.value(QByteArrayLiteral("cache-control")), QByteArrayLiteral("no-store"));
    QCOMPARE(workerHeaders.value(QByteArrayLiteral("x-content-type-options")), QByteArrayLiteral("nosniff"));
    QCOMPARE(workerHeaders.value(QByteArrayLiteral("cross-origin-resource-policy")), QByteArrayLiteral("same-origin"));
    QVERIFY(html.contains(QByteArrayLiteral("id=\"identity-management-root\"")));
    const auto channelStyles = requestBytes(&client,
        QUrl(baseUrl + QStringLiteral("/assets/channel-ui.css")), &statusCode, &contentType);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith(QByteArrayLiteral("text/css")));
    QVERIFY(channelStyles.contains(QByteArrayLiteral("pc-channel-table")));

    application.stop();
}

void TestApplication::servesOnlyRegisteredWorkspaceHomeAssets()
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
    QHash<QByteArray, QByteArray> headers;
    const QStringList names = {
        QStringLiteral("home-brand.png"), QStringLiteral("buildings.svg"),
        QStringLiteral("monitor.svg"), QStringLiteral("gear.svg"),
        QStringLiteral("wrench.svg"), QStringLiteral("user.svg"),
        QStringLiteral("arrow-right.svg"), QStringLiteral("arrow-right-white.svg"),
        QStringLiteral("info.svg"),
    };
    for (const QString &name : names) {
        const QByteArray body = requestBytes(
            &client, QUrl(baseUrl + QStringLiteral("/assets/home/") + name),
            &statusCode, &contentType, nullptr, &headers);
        QCOMPARE(statusCode, 200);
        QVERIFY(!body.isEmpty());
        if (name.endsWith(QStringLiteral(".png"))) {
            QCOMPARE(contentType, QByteArrayLiteral("image/png"));
            QVERIFY(body.startsWith(QByteArray::fromHex("89504e470d0a1a0a")));
        } else {
            QCOMPARE(contentType, QByteArrayLiteral("image/svg+xml"));
            QVERIFY(body.contains(QByteArrayLiteral("<svg")));
        }
        QCOMPARE(headers.value(QByteArrayLiteral("cache-control")), QByteArrayLiteral("no-store"));
        QCOMPARE(headers.value(QByteArrayLiteral("x-content-type-options")), QByteArrayLiteral("nosniff"));
        QCOMPARE(headers.value(QByteArrayLiteral("referrer-policy")), QByteArrayLiteral("no-referrer"));
        QCOMPARE(headers.value(QByteArrayLiteral("cross-origin-resource-policy")), QByteArrayLiteral("same-origin"));
    }

    const QByteArray styles = requestBytes(
        &client, QUrl(baseUrl + QStringLiteral("/assets/login.css")),
        &statusCode, &contentType, nullptr, &headers);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith(QByteArrayLiteral("text/css")));
    QFile originalStyles(QStringLiteral(":/powercommscada/web/shell/login.css"));
    QFile homeStyles(QStringLiteral(":/powercommscada/web/shell/workspace-home.css"));
    QVERIFY(originalStyles.open(QIODevice::ReadOnly));
    QVERIFY(homeStyles.open(QIODevice::ReadOnly));
    const QByteArray originalStyleBytes = originalStyles.readAll();
    const QByteArray homeStyleBytes = homeStyles.readAll();
    QVERIFY(!originalStyleBytes.isEmpty());
    QVERIFY(!homeStyleBytes.isEmpty());
    QVERIFY(styles.startsWith(originalStyleBytes));
    QVERIFY(styles.endsWith(homeStyleBytes));
    QCOMPARE(headers.value(QByteArrayLiteral("x-content-type-options")), QByteArrayLiteral("nosniff"));
    QCOMPARE(headers.value(QByteArrayLiteral("cross-origin-resource-policy")), QByteArrayLiteral("same-origin"));

    for (const QString &path : {
             QStringLiteral("/assets/home/unknown.svg"),
             QStringLiteral("/assets/home/index.html"),
             QStringLiteral("/assets/home/home-brand.png/extra"),
             QStringLiteral("/assets/home/%2e%2e%2flogin.js"),
             QStringLiteral("/assets/cad-layout-worker-unregistered.js"),
             QStringLiteral("/assets/cad-layout-worker.js/extra"),
             QStringLiteral("/assets/workspace-home.css")}) {
        requestBytes(&client, QUrl(baseUrl + path), &statusCode, &contentType);
        QCOMPARE(statusCode, 404);
    }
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
