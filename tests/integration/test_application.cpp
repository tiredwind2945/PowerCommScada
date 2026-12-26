#include "powercommscada/app/Application.h"
#include "powercommscada/project/IPackageRecoveryRuntimeGuard.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/transport/BeastHttpTransport.h"

#include <QJsonArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPromise>
#include <QProcess>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QThread>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrl>
#include <QtEndian>

#include <memory>
#include <algorithm>
#include <thread>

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
    void runtimeProfileReportsConfiguredModules();
    void recoveryStopFencesRestartAndExpiresWithOwner();
    void servesHealthAndStopsCleanly();
    void servesEmbeddedWebLoginPage();
    void servesOnlyRegisteredWorkspaceHomeAssets();
    void servesStableErrorPayloads();
    void exposesActualTcpPeerToApplicationRoutes();
    void servesAsynchronousRoutesWithoutBlocking();
    void finalEnqueueRejectsObsoleteSecurityStamp();
    void preservesHttpWireSemantics();
    void restartInvalidatesOldCompletion();
    void reservesLargeBodiesBeforeContinue();
    void deliversIncrementalBodyToRoute();
    void admitsOnlyRegisteredForwardAndRevokesPreviousSession();
    void rejectsForwardListenerWithoutCredentials();
};

void TestApplication::runtimeProfileReportsConfiguredModules()
{
    for (const auto &business : {QString{}, QString("forward"), QString("auxiliary"), QString("central")}) {
        AppConfig config;config.http.port=0;config.businessPresentation=business;
        Application application(config);QString error;QVERIFY2(application.start(&error),qPrintable(error));
        QNetworkAccessManager client;int status=0;
        const auto report=requestJson(&client,"GET",QUrl(QString("http://127.0.0.1:%1/api/v1/health").arg(application.listeningPort())),&status);
        QCOMPARE(status,200);QCOMPARE(report["status"].toString(),QString("ok"));
        QCOMPARE(report["business"].toString(),business.isEmpty()?QString("unconfigured"):business);
        QString detail;
        for(const auto &item:report["checks"].toArray())if(item.toObject()["name"]==QJsonValue("business-runtime"))detail=item.toObject()["detail"].toString();
        QVERIFY(detail.contains("business="+(business.isEmpty()?QString("unconfigured"):business)+";"));
        const auto modules=detail.section("modules=",1).split(',');
        QVERIFY(modules.contains("identity"));
        QCOMPARE(modules.contains("realtime"),!business.isEmpty());
        QCOMPARE(modules.contains("alarm"),business=="auxiliary"||business=="central");
        QCOMPARE(modules.contains("report"),business=="auxiliary"||business=="central");
        application.stop();
    }
}

void TestApplication::rejectsForwardListenerWithoutCredentials()
{
    AppConfig config;
    config.businessPresentation = "forward";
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
    config.businessPresentation = "forward";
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

    application.stop();
    QVERIFY2(application.start(&error), qPrintable(error));
    QVERIFY(application.forwardListeningPort() != 0);
    QNetworkAccessManager healthClient;
    int healthStatus = 0;
    const auto health = requestJson(&healthClient, "GET",
        QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1/health").arg(application.listeningPort())),
        &healthStatus);
    QCOMPARE(healthStatus, 200);
    const auto checks = health.value("checks").toArray();
    for (const auto &name : {QStringLiteral("input-binding-projections"), QStringLiteral("protocol-events")}) {
        int count = 0;
        for (const auto &check : checks)
            if (check.toObject().value("name") == name) ++count;
        QCOMPARE(count, 1);
    }

    QFile helloFile(QStringLiteral(FORWARD_CONTRACT_DIR "/examples/forward-hello-transport-v2.json"));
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
    QSslSocket maintenanceClient;
    maintenanceClient.setSslConfiguration(clientTls(directory.path(),QStringLiteral("client")));
    maintenanceClient.connectToHostEncrypted(QStringLiteral("127.0.0.1"),application.forwardListeningPort(),QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(maintenanceClient.isEncrypted(),5000);
    maintenanceClient.write(frame(hello));QVERIFY(!takeFrame(&maintenanceClient).isEmpty());
    QCOMPARE(maintenanceClient.state(),QAbstractSocket::ConnectedState);
    const auto runtime=application.stopForRecovery(QDeadlineTimer(30000),&error);
    QVERIFY2(runtime,qPrintable(error));QVERIFY(runtime->check({}));
    QCOMPARE(application.forwardListeningPort(), quint16(0));
    QCOMPARE(application.listeningPort(), quint16(0));QVERIFY(!application.start(&error));
    QTRY_COMPARE_WITH_TIMEOUT(maintenanceClient.state(),QAbstractSocket::UnconnectedState,5000);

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
    // Exercise the ingress disconnect notification using a synthetic committed
    // one-point plan. This is a lifecycle test, not a partition TLS data test.
    using namespace PowerComm::ForwardWire;
    const auto plan = buildRuntimePartitionPlan("project-a", "revision-next", "node-1", 1,
        {{"point-1", "binding-1", "channel-1"}});
    QVERIFY(plan);
    RuntimeBundleManifest manifest;
    manifest.projectId = "project-a"; manifest.nodeId = "node-1"; manifest.revisionId = "revision-next";
    manifest.sourceRowVersion = 1; manifest.planSha256 = runtimePartitionPlanDigest(*plan);
    const auto &definition = plan->partitions.first();
    manifest.partitions.append({definition.partitionId, definition.channelId, 1});
    manifest.blocks.append({definition.partitionId, QByteArray(64, 'a'), 1, 1});
    const auto encodedManifest = encodeRuntimeBundleManifest(manifest);
    QVERIFY(!encodedManifest.isEmpty());
    auto partitionTask = committed;
    partitionTask.artifactFormat = QStringLiteral("bundle_v1");
    partitionTask.modelSha256 = QCryptographicHash::hash(encodedManifest, QCryptographicHash::Sha256).toHex();
    auto partitionStore = std::make_shared<powercommscada::realtime::PartitionedPointStore>(*plan);
    QVERIFY(ingress.installCommittedPartitionStore(partitionTask, manifest, partitionStore));
    QCOMPARE(ingress.partitionStats().routes, 1);
    QCOMPARE(ingress.partitionStats().status.missing, 1);
    const auto *authenticated = ingress.activeSession(u"node-1")->welcome();
    QVERIFY(authenticated);
    QVERIFY(partitionStore->openSession(authenticated->instanceId, authenticated->sessionEpoch));
    powercommscada::realtime::PointPartitionSnapshot partitionSnapshot;
    partitionSnapshot.identity = {"project-a", "node-1", authenticated->instanceId, "revision-next", "stream-1"};
    partitionSnapshot.snapshotId = "snapshot-1"; partitionSnapshot.sessionEpoch = authenticated->sessionEpoch;
    partitionSnapshot.nextSequence = 1;
    powercommscada::realtime::PointState partitionPoint;
    partitionPoint.pointId = "point-1"; partitionPoint.bindingId = "binding-1"; partitionPoint.channelId = "channel-1";
    partitionPoint.sourceGeneration = 1; partitionPoint.value = qint64(1);
    partitionPoint.quality = {powercommscada::realtime::Validity::Good, powercommscada::realtime::Freshness::Fresh, false, false, std::nullopt};
    partitionPoint.receivedTime = {100, 0};
    partitionSnapshot.points.insert("point-1", partitionPoint);
    partitionSnapshot.sourceGenerations.insert("binding-1", 1);
    QVERIFY(partitionStore->installSnapshot(*partitionStore->cursor(definition.partitionId), partitionSnapshot));
    QVERIFY(partitionStore->completeSynchronization(*partitionStore->cursor(definition.partitionId),
        {partitionSnapshot.identity.streamId, partitionSnapshot.snapshotId, partitionSnapshot.nextSequence}));
    QCOMPARE(ingress.partitionStats().status.current, 1);
    QSignalSpy partitionChanges(&ingress, &powercommscada::app::ForwardIngress::pointPartitionChanged);
    refreshed.disconnectFromHost();
    QTRY_COMPARE_WITH_TIMEOUT(refreshed.state(), QAbstractSocket::UnconnectedState, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(partitionStore->status().stale, 1, 5000);
    QCOMPARE(ingress.partitionStats().status.stale, 1);
    QTRY_VERIFY_WITH_TIMEOUT(!partitionChanges.isEmpty(), 5000);
    QCOMPARE(partitionChanges.first().at(0).toString(), QStringLiteral("node-1"));
    QCOMPARE(partitionChanges.first().at(1).toString(), QStringLiteral("project-a"));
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

void TestApplication::recoveryStopFencesRestartAndExpiresWithOwner()
{
    AppConfig config;config.http.port=0;QString error;
    auto application=std::make_unique<Application>(config);
    QVERIFY(!application->stopForRecovery(QDeadlineTimer(30000),&error));
    QVERIFY(application->start(&error));
    QVERIFY(!application->stopForRecovery(QDeadlineTimer(QDeadlineTimer::Forever),&error));
    QVERIFY(application->listeningPort());
    std::shared_ptr<powercommscada::project::IPackageRecoveryRuntimeGuard> wrongThread;
    std::thread worker([&]{QString why;wrongThread=application->stopForRecovery(QDeadlineTimer(30000),&why);});worker.join();
    QVERIFY(!wrongThread);QVERIFY(application->listeningPort());
    auto runtime=application->stopForRecovery(QDeadlineTimer(30000),&error);
    QVERIFY2(runtime,qPrintable(error));QVERIFY(runtime->check({}));
    QVERIFY(!runtime->check(QByteArrayView("different-storage")));
    QCOMPARE(application->listeningPort(),quint16(0));QVERIFY(!application->start(&error));
    application.reset();QVERIFY(!runtime->check({}));

    Application expiring(config);QVERIFY(expiring.start(&error));
    auto shortRuntime=expiring.stopForRecovery(QDeadlineTimer(200),&error);QVERIFY2(shortRuntime,qPrintable(error));
    QTest::qSleep(250);QVERIFY(!shortRuntime->check({}));shortRuntime.reset();
    QVERIFY(!expiring.start(&error)); // Expiry/release never resumes old caches.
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
    const QString baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(application.listeningPort());
    QNetworkAccessManager client;
    int statusCode = 0;
    QByteArray contentType, csp;
    const auto html = requestBytes(&client, QUrl(baseUrl + "/login"), &statusCode, &contentType, &csp);
    QCOMPARE(statusCode, 200);
    QVERIFY(contentType.startsWith("text/html"));
    QVERIFY(html.contains("<html"));
    QVERIFY(csp.contains("default-src 'self'"));
    QVERIFY(csp.contains("worker-src 'self';"));
    QVERIFY(!csp.contains("blob:"));
    QVERIFY(csp.contains("frame-ancestors 'none'"));
    QVERIFY(csp.contains("connect-src 'self' ws: wss:"));
    const auto password = requestBytes(&client, QUrl(baseUrl + "/password"), &statusCode, &contentType, &csp);
    QCOMPARE(statusCode, 200); QCOMPARE(password, html);
    QFile manifestFile(QStringLiteral(":/powercommscada/web/web-build.json"));
    QVERIFY(manifestFile.open(QIODevice::ReadOnly));
    const auto manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    QCOMPARE(manifest.value("hostKind").toString(), QString("scada"));
    QByteArray scripts;
    for (const auto &entry : manifest.value("assets").toArray()) {
        const auto asset = entry.toObject();
        const auto body = requestBytes(&client, QUrl(baseUrl + asset.value("url").toString()), &statusCode, &contentType);
        QCOMPARE(statusCode, 200);
        QCOMPARE(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex(), asset.value("sha256").toString().toLatin1());
        QCOMPARE(contentType, asset.value("mimeType").toString().toUtf8());
        if (contentType.contains("javascript")) scripts.append(body);
    }
    QVERIFY(scripts.contains("/api/v1/auth/login"));
    QVERIFY(scripts.contains("/api/v1/projects"));
    QVERIFY(scripts.contains("/api/v1/realtime/points/latest"));
    QVERIFY(scripts.contains("/api/v1/draft-channels/list"));
    const auto host = requestJson(&client, "GET", QUrl(baseUrl + "/api/v1/web/host"), &statusCode);
    QCOMPARE(statusCode, 200);
    QCOMPARE(host.value("schemaVersion").toString(), QString("1"));
    QCOMPARE(host.value("hostKind").toString(), QString("scada"));
    QCOMPARE(host.value("authKind").toString(), QString("sessionCookie"));
    QVERIFY(!host.contains("user")); QVERIFY(!host.contains("workspaces"));
    requestJson(&client, "GET", QUrl(baseUrl + "/api/v1/web/context"), &statusCode);
    QCOMPARE(statusCode, 401);
    application.stop();
}

void TestApplication::servesOnlyRegisteredWorkspaceHomeAssets()
{
    AppConfig config;
    config.http.listenAddress = QStringLiteral("127.0.0.1"); config.http.port = 0;
    Application application(config);
    QString error;
    QVERIFY2(application.start(&error), qPrintable(error));
    const QString baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(application.listeningPort());
    QNetworkAccessManager client;
    int statusCode = 0;
    QByteArray contentType;
    QHash<QByteArray, QByteArray> headers;
    QFile manifestFile(QStringLiteral(":/powercommscada/web/web-build.json"));
    QVERIFY(manifestFile.open(QIODevice::ReadOnly));
    const auto manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    for (const auto &value : manifest.value("documentRoutes").toArray()) {
        const auto body = requestBytes(&client, QUrl(baseUrl + value.toString()), &statusCode, &contentType);
        QCOMPARE(statusCode, 200); QVERIFY(contentType.startsWith("text/html")); QVERIFY(body.contains("<html"));
    }
    bool checkedStyle = false;
    for (const auto &entry : manifest.value("assets").toArray()) {
        const auto asset = entry.toObject();
        const auto body = requestBytes(&client, QUrl(baseUrl + asset.value("url").toString()), &statusCode, &contentType, nullptr, &headers);
        QCOMPARE(statusCode, 200);
        QCOMPARE(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex(), asset.value("sha256").toString().toLatin1());
        QCOMPARE(headers.value("cache-control"), QByteArray("no-store"));
        QCOMPARE(headers.value("x-content-type-options"), QByteArray("nosniff"));
        QCOMPARE(headers.value("cross-origin-resource-policy"), QByteArray("same-origin"));
        if (contentType.startsWith("text/css")) checkedStyle = true;
    }
    QVERIFY(checkedStyle);
    for (const QString &path : {QStringLiteral("/unregistered-document"), QStringLiteral("/assets/home/unknown.svg"),
             QStringLiteral("/assets/missing.js"), QStringLiteral("/assets/home/home-brand.png/extra"),
             QStringLiteral("/assets/home/%2e%2e%2flogin.js"), QStringLiteral("/api/v1/does-not-exist")}) {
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
    powercommscada::transport::BeastHttpTransport transport;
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
    powercommscada::transport::BeastHttpTransport transport;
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

void TestApplication::finalEnqueueRejectsObsoleteSecurityStamp()
{
    using namespace powercommscada;
    transport::BeastHttpTransport transport;
    QMutex gate; quint64 epoch = 1; int checks = 0; int accepted = 0;
    const auto delayed = [&](const transport::HttpRequest &) {
        auto promise = std::make_shared<QPromise<transport::HttpResponse>>(); promise->start();
        auto future = promise->future();
        quint64 captured;
        { QMutexLocker lock(&gate); captured = epoch; }
        auto response = transport::HttpResponse::json({{"secret", "obsolete-device-payload"}});
        response.outboundGuard = [&, captured](const std::function<void()> &enqueue) {
            QMutexLocker lock(&gate); ++checks;
            if (captured != epoch) return false;
            enqueue(); ++accepted; return true;
        };
        QTimer::singleShot(10, [&, promise, response = std::move(response)]() mutable {
            promise->addResult(std::move(response));
            { QMutexLocker lock(&gate); ++epoch; }
            promise->finish();
        });
        return future;
    };
    transport.addAsyncRoute("GET", "/guarded", delayed);
    transport.addAsyncRoute("POST", "/write-guarded", delayed);
    QString error; QVERIFY2(transport.listen("127.0.0.1", 0, &error), qPrintable(error));
    QNetworkAccessManager client; int status = 0;
    const auto body = requestJson(&client, "GET", QUrl(QString("http://127.0.0.1:%1/guarded").arg(transport.boundPort())), &status);
    QCOMPARE(status, 403); QCOMPARE(body["code"].toString(), QString("SCOPE_CHANGED"));
    QVERIFY(!body.contains("secret")); QCOMPARE(checks, 1); QCOMPARE(accepted, 0);
    const auto writeBody = requestJson(&client, "POST", QUrl(QString("http://127.0.0.1:%1/write-guarded").arg(transport.boundPort())), &status);
    QCOMPARE(status, 503); QCOMPARE(writeBody["code"].toString(), QString("SCOPE_RESULT_UNKNOWN"));
    QVERIFY(!writeBody.contains("secret")); QCOMPARE(checks, 2); QCOMPARE(accepted, 0);
    transport.stop();
}

void TestApplication::preservesHttpWireSemantics()
{
    using namespace powercommscada::transport;
    BeastHttpTransport http({}, [](QStringView, QStringView path) -> std::size_t {
        return path == u"/submit" ? 3 : 1024;
    });
    HttpRequest captured;
    bool onOwner = false;
    http.addRoute("POST", "/submit", [&](const HttpRequest &request) {
        captured = request;
        onOwner = QThread::currentThread() == http.thread();
        HttpResponse response;
        response.contentType = "application/octet-stream";
        response.body = QByteArray("x\0y", 3);
        response.headers = {{"Set-Cookie", "one=1"}, {"Set-Cookie", "two=2"}};
        return response;
    });
    QString error;
    QVERIFY2(http.listen("127.0.0.1", 0, &error), qPrintable(error));
    // Routes may be registered after listen, as in the engineering browser harness.
    http.addRoute("GET", "/last", [](const HttpRequest &) {
        return HttpResponse::json({{"last", true}});
    });
    QByteArray wire;
    QTcpSocket socket;
    connect(&socket, &QTcpSocket::readyRead, this, [&] { wire += socket.readAll(); });
    socket.connectToHost(QHostAddress::LocalHost, http.boundPort());
    QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
    socket.write("POST /submit?tag=x%2By%26z HTTP/1.1\r\nHost: localhost\r\n"
                 "Expect: 100-continue\r\nTransfer-Encoding: chunked\r\nCookie: a=1\r\n"
                 "Cookie: b=2\r\nOrigin: https://one.test\r\nOrigin: https://two.test\r\n"
                 "X-Request-Id: client-id\r\n\r\n");
    QTRY_VERIFY(wire.startsWith("HTTP/1.1 100 "));
    socket.write("1\r\na\r\n2\r\nbc\r\n0\r\n\r\nGET /last HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
    QVERIFY(onOwner);
    QCOMPARE(captured.query, "tag=x%2By%26z");
    QCOMPARE(captured.body, "abc");
    QCOMPARE(captured.headers.value("cookie"), "a=1; b=2");
    QCOMPARE(captured.headers.value("origin"), "https://one.test,https://two.test");
    QCOMPARE(captured.requestId, "client-id");
    QCOMPARE(wire.count("HTTP/1.1 200 "), 2);
    QCOMPARE(wire.toLower().count("set-cookie:"), 2);
    QVERIFY(wire.contains(QByteArray("x\0yHTTP/1.1", 11)));
    QVERIFY(wire.endsWith("{\"last\":true}"));

    QNetworkAccessManager client;
    QNetworkRequest req(QUrl(QString("http://127.0.0.1:%1/submit").arg(http.boundPort())));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
    auto *reply = client.post(req, "abcd");
    QTRY_VERIFY(reply->isFinished());
    QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 413);
    QCOMPARE(QJsonDocument::fromJson(reply->readAll()).object()["code"].toString(), "PAYLOAD_TOO_LARGE");
    QCOMPARE(captured.body, "abc");
    reply->deleteLater();
    http.stop();
    const auto metrics = http.networkMetrics();
    QCOMPARE(metrics["networkActiveHttp"].toString(), "0");
    QCOMPARE(metrics["networkInFlightBytes"].toString(), "0");
    QVERIFY(metrics["networkBytesWritten"].toString().toULongLong() > 0);
}

void TestApplication::reservesLargeBodiesBeforeContinue()
{
    AppConfig config;
    config.http.port = 0;
    Application application(config);
    QString error;
    QVERIFY2(application.start(&error), qPrintable(error));
    // Check the public model limit without allocating the full Base64 payload.
    // The second reservation would exceed the shared 512 MiB request budget.
    constexpr auto maximum = powercommscada::project::MaximumForwardRuntimeModelRecordBytes;
    const auto submit = [&](QTcpSocket &socket, qint64 bytes) {
        socket.connectToHost(QHostAddress::LocalHost, application.listeningPort());
        QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
        socket.write("POST /api/v1/draft-artifacts HTTP/1.1\r\nHost: localhost\r\n"
                     "Expect: 100-continue\r\nContent-Length: " + QByteArray::number(bytes) + "\r\n\r\n");
        QTRY_VERIFY(socket.bytesAvailable() >= 13);
    };
    QTcpSocket first, second, oversized;
    submit(first, maximum);
    QVERIFY(first.readAll().startsWith("HTTP/1.1 100 "));
    submit(second, maximum);
    QVERIFY(second.readAll().startsWith("HTTP/1.1 503 "));
    submit(oversized, maximum + 1);
    QVERIFY(oversized.readAll().startsWith("HTTP/1.1 413 "));
    application.stop();
}

void TestApplication::deliversIncrementalBodyToRoute()
{
    using namespace powercommscada::transport;
    // Exercise multiple read buffers in CI. Capacity runs can also exercise
    // the full encoded model without buffering the entire upload in the client.
    const qsizetype bytes = qEnvironmentVariableIntValue("POWERCOMM_TEST_FULL_MODEL_UPLOAD") == 1
        ? powercommscada::project::MaximumForwardRuntimeModelRecordBytes
        : 2 * 1024 * 1024 + 19;
    BeastHttpTransport http({}, [bytes](QStringView, QStringView) { return std::size_t(bytes); });
    qsizetype received = 0;
    bool intact = false;
    http.addRoute("POST", "/upload", [&](const HttpRequest &request) {
        received = request.body.size();
        intact = request.body.count('A') == bytes - 1 && request.body.endsWith('B');
        return HttpResponse::json({{"ok", intact}});
    });
    QString error;
    QVERIFY2(http.listen("127.0.0.1", 0, &error), qPrintable(error));
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, http.boundPort());
    QVERIFY(socket.waitForConnected(5000));
    socket.write("POST /upload HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\nContent-Length: "
                 + QByteArray::number(bytes) + "\r\n\r\n");
    const QByteArray block(256 * 1024, 'A');
    for (qsizetype left = bytes - 1; left > 0;) {
        const auto size = std::min(left, block.size());
        QCOMPARE(socket.write(block.constData(), size), size);
        left -= size;
        while (socket.bytesToWrite() > block.size())
            QVERIFY(socket.waitForBytesWritten(5000));
    }
    QCOMPARE(socket.write("B", 1), 1);
    QTRY_COMPARE_WITH_TIMEOUT(socket.state(), QAbstractSocket::UnconnectedState, 15000);
    QCOMPARE(received, bytes);
    QVERIFY(intact);
    QVERIFY(socket.readAll().startsWith("HTTP/1.1 200 "));
    QTRY_COMPARE(http.networkMetrics()["networkInFlightBytes"].toString(), QStringLiteral("0"));
}

void TestApplication::restartInvalidatesOldCompletion()
{
    using namespace powercommscada::transport;
    BeastHttpTransport http;
    QPromise<HttpResponse> promise;
    promise.start();
    bool entered = false;
    http.addAsyncRoute("GET", "/slow", [&](const auto &) {
        entered = true;
        return promise.future();
    });
    http.addRoute("GET", "/current", [](const auto &) {
        return HttpResponse::json({{"generation", "new"}});
    });
    QString error;
    QVERIFY2(http.listen("127.0.0.1", 0, &error), qPrintable(error));
    const auto port = http.boundPort();
    const auto base = QString("http://127.0.0.1:%1").arg(port);
    QNetworkAccessManager oldClient;
    auto *old = oldClient.get(QNetworkRequest(QUrl(base + "/slow")));
    QTRY_VERIFY(entered);
    http.stop();
    QCOMPARE(http.boundPort(), 0);
    QTRY_VERIFY(old->isFinished());
    old->deleteLater();
    QVERIFY2(http.listen("127.0.0.1", port, &error), qPrintable(error));
    bool staleEnqueue = false;
    auto stale = HttpResponse::json({{"generation", "old"}});
    stale.outboundGuard = [&](const auto &enqueue) { staleEnqueue = true; enqueue(); return true; };
    promise.addResult(std::move(stale));
    promise.finish();
    int status = 0;
    QNetworkAccessManager newClient;
    const auto json = requestJson(&newClient, "GET", QUrl(base + "/current"), &status);
    QCOMPARE(status, 200);
    QCOMPARE(json["generation"].toString(), "new");
    QVERIFY(!staleEnqueue);
    http.stop();
}

QTEST_GUILESS_MAIN(TestApplication)

#include "test_application.moc"
