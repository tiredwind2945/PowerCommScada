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

#include "forward_process_fixture.h"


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
        QStringLiteral("--managed-authority-id"), QStringLiteral("scada-test"),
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
    const auto emptyInstance = ingress.activeSession(u"node-1")->welcome()->instanceId;
    ingress.stop();
    QTest::qWait(1500); // Exercise a failed reconnect before the platform returns.
    QCOMPARE(process.state(), QProcess::Running);
    QVERIFY(!QFile::exists(snapshotPath));
    QVERIFY2(ingress.start(settings, {}, &error, bindingsLoader), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 10000);
    QVERIFY(ingress.activeSession(u"node-1")->welcome()->instanceId != emptyInstance);
    QVERIFY(ingress.activeSession(u"node-1")->reportedActualRevision().isEmpty());
    QVERIFY(!QFile::exists(snapshotPath)); // Reconnection does not activate anything.
    auto session = ingress.activeSession(u"node-1");
    QVERIFY(session && session->welcome());
    QVERIFY(session->capabilities().contains(QStringLiteral("configFirstApply")));
    const QString firstInstance = session->welcome()->instanceId;
    QVERIFY(session->welcome()->negotiatedCapabilities.contains("recoveryObservationTransportV2"));
    QVERIFY(!session->welcome()->negotiatedCapabilities.contains("recoveryObservationsV1"));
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

    // Simulate losing the final commit: the node applied revision-4 but SCADA
    // still advertises an empty baseline. The reconnected session is read-only.
    session->revoke();
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1")
        && ingress.activeSession(u"node-1")->welcome()->sessionEpoch != firstEpoch, 5000);
    auto recovery = ingress.activeSession(u"node-1");
    QVERIFY(recovery->welcome()->negotiatedCapabilities.contains("recoveryObservationTransportV2"));
    QVERIFY(!recovery->welcome()->negotiatedCapabilities.contains("recoveryObservationsV1"));
    QVERIFY(recovery->capabilities().contains(QStringLiteral("configStateQuery")));
    const auto recoveryEpoch = recovery->welcome()->sessionEpoch;
    QVector<ConfigState> observed;
    QObject::connect(recovery, &ForwardTlsSession::configStateReceived, &ingress,
        [&](const ConfigState &state) { observed.append(state); });
    ConfigStateQuery query{QStringLiteral("recovery-query"), QStringLiteral("project-a"),
        QStringLiteral("node-1"), recovery->welcome()->instanceId, recoveryEpoch};
    QVERIFY(recovery->queryConfigState(query));
    QTRY_COMPARE_WITH_TIMEOUT(observed.size(), 1, 5000);
    QVERIFY(observed.front().committed);
    QCOMPARE(observed.front().publicationId, prepare.context.publicationId);
    QCOMPARE(observed.front().actualRevision, prepare.context.configRevision);
    QCOMPARE(observed.front().modelSha256, prepare.context.modelSha256);
    QVERIFY(!recovery->queryConfigState(query));
    QVERIFY(!recovery->sendPrepare(prepare));
    QVERIFY(!ingress.pointSnapshot(u"node-1", u"project-a"));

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
        && ingress.activeSession(u"node-1")->welcome()->sessionEpoch != recoveryEpoch,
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
