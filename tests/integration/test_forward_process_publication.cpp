#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/integration/forward/ConfigPublication.h"
#include "powercommscada/project/PublicationTask.h"

#include <powercomm/app/powercommapp.h>
#include <powercomm/iec104/iec104server.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QProcess>
#include <QSslCertificate>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>

using namespace powercommscada;
using namespace integration::forward_;

namespace {

bool certificate(const QString &directory, const QString &name)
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

QByteArray runtimeModel(quint16 port)
{
    using namespace PowerComm::App;
    ProjectModel model;
    ChannelDefinition channel;
    channel.id = {QStringLiteral("input")};
    channel.name = QStringLiteral("isolated IEC104 source");
    channel.protocol = ProtocolKind::Iec104;
    channel.role = ChannelRole::Client;
    Iec104ClientConfig config;
    config.remoteAddress = QStringLiteral("127.0.0.1");
    config.port = port;
    config.autoReconnect = true;
    config.reconnectIntervalMs = 100;
    config.automaticGeneralInterrogation = false;
    channel.config = config;
    model.channels = {channel};
    model.points = {{{QStringLiteral("point-1")}, QStringLiteral("point-1"), {},
                     PointKind::Status, ValueType::Boolean, {}}};
    model.bindings = {{{QStringLiteral("binding-1")}, {QStringLiteral("point-1")},
                       {QStringLiteral("input")}, BindingMode::DataInput,
                       Iec104Address{1001, 1}, true}};
    const auto encoded = ProjectModelJsonCodec::encode(model);
    return encoded ? encoded.value() : QByteArray{};
}

} // namespace

class TestForwardProcessPublication final : public QObject
{
    Q_OBJECT
private slots:
    void firstApplyAndReconnectThroughScadaIngress();
};

void TestForwardProcessPublication::firstApplyAndReconnectThroughScadaIngress()
{
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(certificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(certificate(directory.path(), QStringLiteral("client")));
    const auto clientCertificates = QSslCertificate::fromPath(
        directory.filePath(QStringLiteral("client.crt")), QSsl::Pem);
    QVERIFY(!clientCertificates.isEmpty());

    app::AppConfig::ForwardIngressSettings settings;
    settings.enabled = true;
    settings.port = 0;
    settings.serverCertificatePath = directory.filePath(QStringLiteral("localhost.crt"));
    settings.serverPrivateKeyPath = directory.filePath(QStringLiteral("localhost.key"));
    settings.caCertificatePath = directory.filePath(QStringLiteral("client.crt"));
    app::AppConfig::ForwardIngressSettings::Registration registration;
    registration.certificateSha256 = QCryptographicHash::hash(
        clientCertificates.first().toDer(), QCryptographicHash::Sha256).toHex();
    registration.nodeId = QStringLiteral("node-1");
    registration.machineIdentityId = QStringLiteral("machine-1");
    registration.projectIds = {QStringLiteral("project-a")};
    settings.registrations = {registration};
    QTcpServer ingressPortProbe;
    QVERIFY(ingressPortProbe.listen(QHostAddress::LocalHost, 0));
    settings.port = ingressPortProbe.serverPort();
    ingressPortProbe.close();
    const auto bindingsLoader = [](
        QStringView, QStringView, QStringView revision, QString *)
            -> std::optional<QHash<QString, TrustedSnapshotBinding>> {
        if (revision != u"revision-4") return std::nullopt;
        return QHash<QString, TrustedSnapshotBinding>{
            {QStringLiteral("point-1"),
             {QStringLiteral("binding-1"), QStringLiteral("input")}}};
    };
    app::ForwardIngress ingress;
    QString error;
    QVERIFY2(ingress.start(settings, {}, &error, bindingsLoader), qPrintable(error));

    QTcpServer portProbe;
    QVERIFY(portProbe.listen(QHostAddress::LocalHost, 0));
    const quint16 channelPort = portProbe.serverPort();
    portProbe.close();
    PowerComm::Iec104::Iec104Server sourceServer;
    sourceServer.start(QStringLiteral("127.0.0.1"), channelPort, 1);
    QTRY_VERIFY_WITH_TIMEOUT(sourceServer.isRunning(), 5000);
    const QByteArray model = runtimeModel(channelPort);
    QVERIFY(!model.isEmpty());
    const QString snapshotPath = directory.filePath(QStringLiteral("applied.json"));
    QProcess process;
    process.start(QStringLiteral(FORWARDER_TEST_EXECUTABLE), {
        QStringLiteral("--managed-snapshot"), snapshotPath,
        QStringLiteral("--managed-node-id"), QStringLiteral("node-1"),
        QStringLiteral("--managed-machine-id"), QStringLiteral("machine-1"),
        QStringLiteral("--scada-host"), QStringLiteral("127.0.0.1"),
        QStringLiteral("--scada-port"), QString::number(ingress.listeningPort()),
        QStringLiteral("--scada-peer-name"), QStringLiteral("localhost"),
        QStringLiteral("--scada-client-cert"), directory.filePath(QStringLiteral("client.crt")),
        QStringLiteral("--scada-client-key"), directory.filePath(QStringLiteral("client.key")),
        QStringLiteral("--scada-ca"), directory.filePath(QStringLiteral("localhost.crt")),
        QStringLiteral("--allow-first-activation")});
    QVERIFY(process.waitForStarted(5000));
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    auto session = ingress.activeSession(u"node-1");
    QVERIFY(session && session->welcome());
    QVERIFY(session->capabilities().contains(QStringLiteral("configFirstApply")));
    const QString firstInstance = session->welcome()->instanceId;
    const quint64 firstEpoch = session->welcome()->sessionEpoch;

    PrepareForwardConfig prepare;
    prepare.context = {QStringLiteral("project-a"), QStringLiteral("node-1"),
                       firstInstance, firstEpoch, QStringLiteral("publication-1"),
                       QStringLiteral("revision-4"),
                       QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex()};
    prepare.initiatedBy = QStringLiteral("user-1");
    prepare.requiredCapabilities = {QStringLiteral("configFirstApply")};
    prepare.projectModelJson = model;
    QVector<ForwardConfigResult> results;
    QObject::connect(session, &ForwardTlsSession::configResultReceived,
                     &ingress, [&](const ForwardConfigResult &result) {
        results.append(result);
    });
    QVERIFY(session->sendPrepare(prepare));
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 5000);
    QCOMPARE(results.first().phase, ForwardConfigPhase::Prepared);
    QVERIFY(!QFile::exists(snapshotPath));
    QVERIFY(session->sendActivate(prepare.context));
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 2, 10000);
    QCOMPARE(results.last().phase, ForwardConfigPhase::Applied);
    QCOMPARE(results.last().actualRevision, QStringLiteral("revision-4"));
    QVERIFY(QFile::exists(snapshotPath));

    project::PublicationTask committed;
    committed.publicationId = prepare.context.publicationId;
    committed.projectId = prepare.context.projectId;
    committed.revisionId = prepare.context.configRevision;
    committed.nodeId = prepare.context.nodeId;
    committed.initiatedBy = prepare.initiatedBy;
    committed.sourceRowVersion = 1;
    committed.artifactRowVersion = 1;
    committed.modelSha256 = prepare.context.modelSha256;
    committed.status = project::PublicationTaskStatus::Completed;
    committed.rowVersion = 1;
    committed.createdAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    committed.updatedAtUtc = QDateTime::currentDateTimeUtc();
    QVERIFY(ingress.adoptCommittedSingleNode(committed));
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1")
        && ingress.activeSession(u"node-1")->welcome()->sessionEpoch != firstEpoch,
        5000);
    const auto reconnected = ingress.activeSession(u"node-1");
    QVERIFY(reconnected && reconnected->welcome());
    QVERIFY(reconnected->welcome()->instanceId != firstInstance);
    QCOMPARE(reconnected->welcome()->expectedConfigRevisions.value(
                 QStringLiteral("project-a")), QStringLiteral("revision-4"));
    QVERIFY(reconnected->capabilities().contains(QStringLiteral("pointUpdateBatch")));
    PowerComm::Iec104::DataUpdate update;
    update.ioa = 1001;
    update.typeId = 1;
    update.value = true;
    QVERIFY(sourceServer.requestPointUpdate(update) != 0);
    QTRY_VERIFY_WITH_TIMEOUT(ingress.pointSnapshot(u"node-1", u"project-a")
        && ingress.pointSnapshot(u"node-1", u"project-a")->points.contains(
            QStringLiteral("point-1")), 10000);
    auto pointImage = ingress.pointSnapshot(u"node-1", u"project-a");
    QCOMPARE(pointImage->availability, realtime::PartitionAvailability::Current);
    QCOMPARE(pointImage->points.value(QStringLiteral("point-1")).bindingId,
             QStringLiteral("binding-1"));
    const quint64 snapshotNextSequence = pointImage->nextSequence;
    update.value = false;
    QVERIFY(sourceServer.requestPointUpdate(update) != 0);
    QTRY_VERIFY_WITH_TIMEOUT(ingress.pointSnapshot(u"node-1", u"project-a")
        && ingress.pointSnapshot(u"node-1", u"project-a")->nextSequence
               > snapshotNextSequence, 10000);
    pointImage = ingress.pointSnapshot(u"node-1", u"project-a");
    QVERIFY(std::holds_alternative<bool>(
        pointImage->points.value(QStringLiteral("point-1")).value));
    QCOMPARE(std::get<bool>(
        pointImage->points.value(QStringLiteral("point-1")).value), false);
    const quint64 beforeDeviceLossEpoch = ingress.activeSession(u"node-1")
        ->welcome()->sessionEpoch;
    sourceServer.stop();
    QTRY_VERIFY_WITH_TIMEOUT(!sourceServer.isRunning(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(ingress.pointSnapshot(u"node-1", u"project-a")
        && ingress.pointSnapshot(u"node-1", u"project-a")->availability
               == realtime::PartitionAvailability::Stale, 10000);
    sourceServer.start(QStringLiteral("127.0.0.1"), channelPort, 1);
    QTRY_VERIFY_WITH_TIMEOUT(sourceServer.isRunning(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1")
        && ingress.activeSession(u"node-1")->welcome()->sessionEpoch
               > beforeDeviceLossEpoch, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(sourceServer.clientCount() > 0, 10000);
    update.value = true;
    QVERIFY(sourceServer.requestPointUpdate(update) != 0);
    QTRY_VERIFY_WITH_TIMEOUT(ingress.pointSnapshot(u"node-1", u"project-a")
        && ingress.pointSnapshot(u"node-1", u"project-a")->availability
               == realtime::PartitionAvailability::Current, 10000);
    pointImage = ingress.pointSnapshot(u"node-1", u"project-a");
    QVERIFY(std::holds_alternative<bool>(
        pointImage->points.value(QStringLiteral("point-1")).value));
    QCOMPARE(std::get<bool>(
        pointImage->points.value(QStringLiteral("point-1")).value), true);
    const QString beforeScadaLossStream = pointImage->identity.streamId;
    ingress.stop();
    QTRY_VERIFY_WITH_TIMEOUT(sourceServer.clientCount() > 0, 5000);
    QCOMPARE(process.state(), QProcess::Running);
    update.value = false;
    QVERIFY(sourceServer.requestPointUpdate(update) != 0);
    QTest::qWait(150);
    QVERIFY2(ingress.start(settings,
        {{QStringLiteral("project-a"), QStringLiteral("revision-4")}},
        &error, bindingsLoader), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(ingress.pointSnapshot(u"node-1", u"project-a")
        && ingress.pointSnapshot(u"node-1", u"project-a")->availability
               == realtime::PartitionAvailability::Current
        && ingress.pointSnapshot(u"node-1", u"project-a")->points.contains(
            QStringLiteral("point-1"))
        && std::holds_alternative<bool>(ingress.pointSnapshot(
            u"node-1", u"project-a")->points.value(
                QStringLiteral("point-1")).value)
        && !std::get<bool>(ingress.pointSnapshot(
            u"node-1", u"project-a")->points.value(
                QStringLiteral("point-1")).value), 10000);
    QVERIFY(ingress.pointSnapshot(u"node-1", u"project-a")->identity.streamId
            != beforeScadaLossStream);
    QCOMPARE(process.state(), QProcess::Running);
    process.terminate();
    QVERIFY(process.waitForFinished(5000));
    QCOMPARE(process.exitCode(), 0);
    ingress.stop();
}

QTEST_GUILESS_MAIN(TestForwardProcessPublication)
#include "test_forward_process_publication.moc"
