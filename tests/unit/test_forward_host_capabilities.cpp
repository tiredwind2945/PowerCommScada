#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/integration/forward/ForwardTlsSession.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <thread>

using namespace powercommscada;
namespace fw = integration::forward_;

namespace {
bool certificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes",
        "-days", "1", "-keyout", name + ".key", "-out", name + ".crt",
        "-subj", "/CN=" + name, "-addext", "subjectAltName=DNS:localhost"});
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QSslCertificate cert(const QString &directory, const QString &name)
{
    const auto certificates = QSslCertificate::fromPath(directory + "/" + name + ".crt");
    return certificates.isEmpty() ? QSslCertificate{} : certificates.first();
}

QSslConfiguration configuration(const QString &directory, const QString &name,
    const QList<QSslCertificate> &trusted)
{
    auto result = QSslConfiguration::defaultConfiguration();
    result.setProtocol(QSsl::TlsV1_3OrLater);
    result.setLocalCertificate(cert(directory, name));
    QFile file(directory + "/" + name + ".key");
    if (file.open(QIODevice::ReadOnly)) result.setPrivateKey(QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem));
    result.setCaCertificates(trusted);
    result.setPeerVerifyMode(QSslSocket::VerifyPeer);
    return result;
}

QByteArray bytes(const QJsonObject &object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }

QByteArray frame(QByteArrayView payload)
{
    QByteArray result(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()), reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(), payload.end(), result.data() + 4);
    return result;
}

QByteArray takeFrame(QSslSocket *socket, QByteArray *buffer)
{
    for (int attempt = 0; attempt < 500; ++attempt) {
        *buffer += socket->readAll();
        if (buffer->size() >= 4) {
            const quint32 size = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(buffer->constData()));
            if (buffer->size() >= qsizetype(size) + 4) {
                const auto payload = buffer->mid(4, size);
                buffer->remove(0, size + 4);
                return payload;
            }
        }
        QTest::qWait(10);
    }
    return {};
}

QByteArray hello(bool declaresAnchor = true)
{
    QJsonArray capabilities{"pointSnapshotCursor", "pointUpdateBatch", "eventBatch",
        "capabilityNegotiationV1", "controlSimulationV1", "iec61850DataV1", "iec61850ResourcesV1"};
    if (declaresAnchor) capabilities.append("alarmRecoveryAnchorV1");
    return bytes({{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "ForwardHello"}, {"nodeId", "node-1"}, {"instanceId", "instance-1"},
        {"machineIdentityId", "machine-1"}, {"mode", "managed"},
        {"appliedConfigRevision", "revision-3"}, {"capabilities", capabilities},
        {"maxBatchBytes", 4096}, {"supportedValueKinds", QJsonArray{"doublePoint"}},
        {"sourceProtocols", QJsonArray{"iec104"}}});
}

app::AppConfig::ForwardIngressSettings settings(const QString &directory)
{
    app::AppConfig::ForwardIngressSettings result;
    result.enabled = true;
    result.port = 0;
    result.serverCertificatePath = directory + "/localhost.crt";
    result.serverPrivateKeyPath = directory + "/localhost.key";
    result.caCertificatePath = directory + "/client.crt";
    app::AppConfig::ForwardIngressSettings::Registration registration;
    registration.certificateSha256 = QCryptographicHash::hash(
        cert(directory, "client").toDer(), QCryptographicHash::Sha256).toHex();
    registration.nodeId = "node-1";
    registration.machineIdentityId = "machine-1";
    registration.projectIds = {QStringLiteral("project-a")};
    result.registrations = {registration};
    return result;
}

app::ForwardIngress::PublishedBindingsLoader bindingsLoader()
{
    return [](QStringView, QStringView, QStringView, QString *)
        -> std::optional<QHash<QString, fw::TrustedSnapshotBinding>> {
        return QHash<QString, fw::TrustedSnapshotBinding>{
            {"point-1", {"binding-1", "channel-1", "iec104", "doublePoint"}}};
    };
}

struct SnapshotFrames {
    QList<QByteArray> payloads;
    QByteArray digest;
};

SnapshotFrames snapshotFrames()
{
    const auto envelope = [](QString type) {
        return QJsonObject{{"protocolVersion", "1"}, {"schemaVersion", 1}, {"messageType", type},
            {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", "instance-1"},
            {"configRevision", "revision-3"}, {"streamId", "point-stream-1"},
            {"snapshotId", "snapshot-1"}};
    };
    auto begin = envelope("BeginPointSnapshot");
    begin.insert("pointCount", 1);
    begin.insert("chunkCount", 1);
    begin.insert("nextSequence", "5");
    auto chunk = envelope("PointSnapshotChunk");
    chunk.insert("chunkIndex", 0);
    chunk.insert("points", QJsonArray{QJsonObject{{"pointId", "point-1"},
        {"bindingId", "binding-1"}, {"channelId", "channel-1"}, {"sourceGeneration", "1"},
        {"value", QJsonObject{{"kind", "doublePoint"}, {"value", "on"}}},
        {"quality", QJsonObject{{"validity", "good"}, {"freshness", "fresh"},
            {"test", false}, {"substituted", false}, {"raw", QJsonValue::Null}}},
        {"sourceTime", QJsonValue::Null},
        {"receivedTime", QJsonObject{{"seconds", "101"}, {"nanos", 0}}}}});
    const auto chunkBytes = bytes(chunk);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char length[8];
    qToBigEndian<quint64>(quint64(chunkBytes.size()), reinterpret_cast<uchar *>(length));
    hash.addData(QByteArrayView(length, 8));
    hash.addData(QByteArrayView(chunkBytes));
    const auto digest = hash.result();
    auto cursor = envelope("PointSnapshotCursor");
    cursor.insert("nextSequence", "5");
    cursor.insert("sourceGenerations", QJsonArray{QJsonObject{
        {"bindingId", "binding-1"}, {"generation", "1"}}});
    auto end = envelope("EndPointSnapshot");
    end.insert("pointCount", 1);
    end.insert("chunkCount", 1);
    end.insert("nextSequence", "5");
    end.insert("chunksSha256", QString::fromLatin1(digest.toHex()));
    return {{bytes(begin), chunkBytes, bytes(cursor), bytes(end)}, digest};
}

fw::AlarmRecoveryAnchor anchor(quint64 epoch, const QByteArray &digest)
{
    fw::AlarmRecoveryAnchor result;
    result.anchorId = "anchor-1";
    result.identity = {"project-a", "node-1", "instance-1", "revision-3", "point-stream-1"};
    result.sessionEpoch = epoch;
    result.snapshotId = "snapshot-1";
    result.pointNextSequence = 5;
    result.chunksSha256 = digest;
    result.eventStreamId = "event-stream-1";
    result.eventReplayFrom = 1;
    result.eventNextSequence = 1;
    result.captureId = "capture-1";
    return result;
}
} // namespace

class TestForwardHostCapabilities final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void tlsSessionUsesExplicitHostCapabilities_data();
    void tlsSessionUsesExplicitHostCapabilities();
    void ingressOnlyNegotiatesAnchorsWithAnInstalledPersister_data();
    void ingressOnlyNegotiatesAnchorsWithAnInstalledPersister();
    void ingressRejectsUnnegotiatedAnchorBeforeCallingPersister();
    void ingressSupportCanOnlyChangeWhileStopped();
    void ingressRejectsCrossThreadSupportChanges();
private:
    QTemporaryDir m_directory;
};

void TestForwardHostCapabilities::initTestCase()
{
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS runtime and OpenSSL certificate tool are required");
    QVERIFY(m_directory.isValid());
    QVERIFY(certificate(m_directory.path(), "localhost"));
    QVERIFY(certificate(m_directory.path(), "client"));
}

void TestForwardHostCapabilities::tlsSessionUsesExplicitHostCapabilities_data()
{
    QTest::addColumn<QStringList>("supported");
    QTest::addColumn<QStringList>("expected");
    QTest::newRow("default-host-supports-no-optionals")
        << QStringList{} << QStringList{"capabilityNegotiationV1"};
    QTest::newRow("host-enables-only-simulation")
        << QStringList{"controlSimulationV1"}
        << QStringList{"capabilityNegotiationV1", "controlSimulationV1"};
    QTest::newRow("host-enables-iec61850")
        << QStringList{"iec61850DataV1", "iec61850ResourcesV1"}
        << QStringList{"capabilityNegotiationV1", "iec61850DataV1", "iec61850ResourcesV1"};
    QTest::newRow("host-explicitly-enables-all-extensions")
        << QStringList{"alarmRecoveryAnchorV1", "controlSimulationV1", "iec61850DataV1", "iec61850ResourcesV1"}
        << QStringList{"capabilityNegotiationV1", "alarmRecoveryAnchorV1", "controlSimulationV1",
            "iec61850DataV1", "iec61850ResourcesV1"};
}

void TestForwardHostCapabilities::tlsSessionUsesExplicitHostCapabilities()
{
    QFETCH(QStringList, supported);
    QFETCH(QStringList, expected);
    const auto clientCertificate = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(clientCertificate.toDer(), QCryptographicHash::Sha256).toHex();
    transport::QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), "localhost", {clientCertificate})));
    QPointer<fw::ForwardTlsSession> session;
    connect(&server, &transport::QtTlsFrameServer::peerConnected, &server, [&](auto *connection) {
        session = new fw::ForwardTlsSession(connection,
            [fingerprint, supported](QByteArrayView candidate) -> std::optional<fw::TrustedForwardPeer> {
                if (candidate != fingerprint) return std::nullopt;
                fw::TrustedForwardPeer peer;
                peer.registration = {"node-1", "machine-1", true, true, {QStringLiteral("project-a")}};
                peer.supportedOptionalCapabilities = QSet<QString>(supported.begin(), supported.end());
                return peer;
            }, 7, &server);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(session && session->welcome(), 5000);
    QCOMPARE(session->welcome()->negotiatedCapabilities,
        QSet<QString>(expected.begin(), expected.end()));
    session->revoke();
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
}

void TestForwardHostCapabilities::ingressOnlyNegotiatesAnchorsWithAnInstalledPersister_data()
{
    QTest::addColumn<bool>("installPersister");
    QTest::addColumn<bool>("explicitlyRequestAnchor");
    QTest::newRow("no-persister-no-anchor") << false << false;
    QTest::newRow("host-setting-cannot-pretend-to-install-a-persister") << false << true;
    QTest::newRow("installed-persister-enables-anchor") << true << false;
    QTest::newRow("installed-and-explicit") << true << true;
}

void TestForwardHostCapabilities::ingressOnlyNegotiatesAnchorsWithAnInstalledPersister()
{
    QFETCH(bool, installPersister);
    QFETCH(bool, explicitlyRequestAnchor);
    std::atomic_int writes{0};
    app::ForwardIngress ingress;
    if (explicitlyRequestAnchor) QVERIFY(ingress.setSupportedOptionalCapabilities({"alarmRecoveryAnchorV1"}));
    if (installPersister) QVERIFY(ingress.setAlarmAnchorPersister(
        [&](const auto &, const auto &) { ++writes; return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    const auto welcome = *ingress.activeSession(u"node-1")->welcome();
    QCOMPARE(welcome.negotiatedCapabilities.contains("alarmRecoveryAnchorV1"), installPersister);
    QVERIFY(!welcome.negotiatedCapabilities.contains("controlSimulationV1"));
    QVERIFY(!welcome.negotiatedCapabilities.contains("iec61850DataV1"));
    QVERIFY(!welcome.negotiatedCapabilities.contains("iec61850ResourcesV1"));
    const auto snapshot = snapshotFrames();
    for (const auto &payload : snapshot.payloads) client.write(frame(payload));
    const auto pointAck = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(pointAck.value("messageType"), QJsonValue("DataAck"));
    QCOMPARE(pointAck.value("nextSequence"), QJsonValue("5"));
    client.write(frame(bytes(fw::AlarmRecoveryAnchorCodec::json(anchor(welcome.sessionEpoch, snapshot.digest)))));
    if (installPersister) {
        const auto acknowledgement = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
        QCOMPARE(acknowledgement.value("messageType"), QJsonValue("AlarmRecoveryAnchorAck"));
        QCOMPARE(acknowledgement.value("status"), QJsonValue("locallyPersisted"));
        QCOMPARE(writes.load(), 1);
        QVERIFY(ingress.activeSession(u"node-1"));
    } else {
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
        QCOMPARE(writes.load(), 0);
    }
    ingress.stop();
}

void TestForwardHostCapabilities::ingressRejectsUnnegotiatedAnchorBeforeCallingPersister()
{
    std::atomic_int writes{0};
    app::ForwardIngress ingress;
    QVERIFY(ingress.setAlarmAnchorPersister([&](const auto &, const auto &) { ++writes; return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello(false)));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    const auto welcome = *ingress.activeSession(u"node-1")->welcome();
    QVERIFY(!welcome.negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    const auto snapshot = snapshotFrames();
    for (const auto &payload : snapshot.payloads) client.write(frame(payload));
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    client.write(frame(bytes(fw::AlarmRecoveryAnchorCodec::json(anchor(welcome.sessionEpoch, snapshot.digest)))));
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
    QCOMPARE(writes.load(), 0);
    QVERIFY(!ingress.activeSession(u"node-1"));
    ingress.stop();
}

void TestForwardHostCapabilities::ingressSupportCanOnlyChangeWhileStopped()
{
    app::ForwardIngress ingress;
    QVERIFY(!ingress.setSupportedOptionalCapabilities({"unknownOptionalV1"}));
    QVERIFY(ingress.setSupportedOptionalCapabilities({"controlSimulationV1"}));
    QVERIFY(ingress.setAlarmAnchorPersister([](const auto &, const auto &) { return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {}, &error), qPrintable(error));
    QVERIFY(!ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(!ingress.setAlarmAnchorPersister({}));
    ingress.stop();
    QVERIFY(ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(ingress.setAlarmAnchorPersister({}));
    QVERIFY2(ingress.start(settings(m_directory.path()), {}, &error), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    QCOMPARE(ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities,
        QSet<QString>{"capabilityNegotiationV1"});
    ingress.stop();
}

void TestForwardHostCapabilities::ingressRejectsCrossThreadSupportChanges()
{
    app::ForwardIngress ingress;
    bool optionalAccepted = true;
    bool persisterAccepted = true;
    std::thread other([&] {
        optionalAccepted = ingress.setSupportedOptionalCapabilities({"controlSimulationV1"});
        persisterAccepted = ingress.setAlarmAnchorPersister([](const auto &, const auto &) { return true; });
    });
    other.join();
    QVERIFY(!optionalAccepted);
    QVERIFY(!persisterAccepted);
    QVERIFY(ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(ingress.setAlarmAnchorPersister({}));
}

QTEST_GUILESS_MAIN(TestForwardHostCapabilities)
#include "test_forward_host_capabilities.moc"
