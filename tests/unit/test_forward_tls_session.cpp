#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include "powercommscada/app/ForwardPublicationDispatch.h"
#include "powercommscada/app/ForwardPublicationCoordinator.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/ProtocolControlDispatch.h"
#include "powercommscada/app/ControlForwardBridge.h"
#include <future>
#include <stdexcept>
#include "powercommscada/app/ForwardPublicationResultRecorder.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/app/PublicationBatchService.h"
#include "powercommscada/project/PublicationPreparationGate.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include <powercomm/forwardwire/RuntimeBundleTransfer.h>

#include <powercomm/controlwire/ProtocolContext.h>
#include <powercomm/forwardwire/DerivedPoint.h>
#include "../support/ProtocolEventFixture.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <powercomm/controlwire/ProtocolCommand.h>
#include <powercomm/controlwire/ProtocolRecovery.h>
#include "powercommscada/control/ProtocolControlAuthorization.h"
#include <QUuid>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSignalSpy>
#include <QProcess>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <type_traits>

using namespace powercommscada::integration::forward_;
using powercommscada::transport::QtTlsFrameServer;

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

QSslCertificate cert(const QString &directory, const QString &name)
{
    const auto all = QSslCertificate::fromPath(
        directory + u"/" + name + u".crt", QSsl::Pem);
    return all.isEmpty() ? QSslCertificate{} : all.first();
}

QSslKey key(const QString &directory, const QString &name)
{
    QFile file(directory + u"/" + name + u".key");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem);
}

QSslConfiguration configuration(const QString &directory, const QString &name,
                                const QList<QSslCertificate> &trusted)
{
    auto result = QSslConfiguration::defaultConfiguration();
    result.setProtocol(QSsl::TlsV1_3OrLater);
    result.setLocalCertificate(cert(directory, name));
    result.setPrivateKey(key(directory, name));
    result.setCaCertificates(trusted);
    result.setPeerVerifyMode(QSslSocket::VerifyPeer);
    return result;
}

QByteArray frame(QByteArrayView payload)
{
    QByteArray result(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),
                          reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(), payload.end(), result.data() + 4);
    return result;
}

QByteArray hello(bool wrongIdentity = false, bool firstApply = false)
{
    QFile file(QStringLiteral(FORWARD_CONTRACT_DIR "/examples/forward-hello.json"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
    if (wrongIdentity)
        object.insert(QStringLiteral("machineIdentityId"),
                      QStringLiteral("machine-other"));
    if (firstApply) {
        object.insert(QStringLiteral("capabilities"), QJsonArray{
            QStringLiteral("configFirstApply"),
            QStringLiteral("pointSnapshotCursor"),
            QStringLiteral("pointUpdateBatch")});
        object.insert(QStringLiteral("appliedConfigRevision"), QJsonValue::Null);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray fixture(const char *name)
{
    QFile file(QString::fromLatin1(FORWARD_CONTRACT_DIR)
               + QStringLiteral("/examples/") + QString::fromLatin1(name)
               + QStringLiteral(".json"));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray takeFrame(QSslSocket *socket, QByteArray *buffer)
{
    for (int i = 0; i < 500; ++i) {
        *buffer += socket->readAll();
        if (buffer->size() >= 4) {
            const quint32 count = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(buffer->constData()));
            if (buffer->size() >= qsizetype(count) + 4) {
                const QByteArray payload = buffer->mid(4, count);
                buffer->remove(0, count + 4);
                return payload;
            }
        }
        QTest::qWait(10);
    }
    return {};
}

TrustedForwardPeer trustedPeer()
{
    TrustedForwardPeer result;
    result.registration = {QStringLiteral("node-1"), QStringLiteral("machine-1"),
                           true, true, {QStringLiteral("project-a")}};
    result.trustedConfigRevisions.insert(QStringLiteral("project-a"),
                                          QString{});
    return result;
}

struct PointSnapshotFixture
{
    QVector<QJsonObject> frames;
    QByteArray chunksSha256;
};

PointSnapshotFixture pointSnapshotFixture(bool early = false)
{
    const auto envelope = [early](const QString &type) {
        return QJsonObject{{"protocolVersion", "1"}, {"schemaVersion", 1},
            {"messageType", type}, {"projectId", "project-a"}, {"nodeId", "node-1"},
            {"instanceId", "instance-1"}, {"configRevision", "revision-3"},
            {"streamId", early ? "display-stream" : "point-stream"},
            {"snapshotId", early ? "display-snapshot" : "snapshot-1"}};
    };
    const QJsonObject point{{"pointId", "point-1"}, {"bindingId", "binding-1"},
        {"channelId", "channel-1"}, {"sourceGeneration", "1"},
        {"value", QJsonObject{{"kind", "singlePoint"}, {"value", false}}},
        {"quality", QJsonObject{{"validity", "good"}, {"freshness", "fresh"},
            {"test", false}, {"substituted", false}, {"raw", QJsonValue::Null}}},
        {"sourceTime", QJsonValue::Null},
        {"receivedTime", QJsonObject{{"seconds", "123"}, {"nanos", 0}}}};
    auto begin = envelope("BeginPointSnapshot");
    if (early) begin["recoveryDisplayOnly"] = true;
    begin["pointCount"] = 1; begin["chunkCount"] = 1; begin["nextSequence"] = "1";
    auto chunk = envelope("PointSnapshotChunk");
    chunk["chunkIndex"] = 0; chunk["points"] = QJsonArray{point};
    const auto bytes = PowerComm::ForwardWire::Recovery::encode(chunk);
    char length[8];
    qToBigEndian<quint64>(quint64(bytes.size()), reinterpret_cast<uchar *>(length));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayView(length, 8)); hash.addData(bytes);
    const auto digest = hash.result();
    auto cursor = envelope("PointSnapshotCursor");
    cursor["nextSequence"] = "1";
    cursor["sourceGenerations"] = QJsonArray{QJsonObject{{"bindingId", "binding-1"}, {"generation", "1"}}};
    auto end = envelope("EndPointSnapshot");
    end["pointCount"] = 1; end["chunkCount"] = 1; end["nextSequence"] = "1";
    end["chunksSha256"] = QString::fromLatin1(digest.toHex());
    return {{begin, chunk, cursor, end}, digest};
}

class AcceptModel final : public IRuntimeModelValidator
{
public:
    RuntimeModelValidation validate(QByteArrayView) const override
    { return {true, {}}; }
};

struct RecorderActivity
{
    std::atomic<quintptr> transitionThread{0};
    std::atomic<quintptr> commitThread{0};
    std::atomic<int> authorizationReads{0};
    std::atomic<int> batchReads{0};
    std::atomic<int> batchCommands{0};
    std::atomic<int> bundleLoads{0};
    std::atomic<int> bundleStampChecks{0};
    std::atomic<int> legacyLoads{0};
    std::atomic<int> legacyStampChecks{0};
    std::atomic<bool> pauseReservation{false};
    std::atomic<bool> pauseAfterReservation{false};
    std::atomic<bool> reservationStarted{false};
    std::atomic<bool> releaseReservation{false};
};

class FakePublicationBatch final : public powercommscada::project::IPublicationBatchRepository
{
public:
    FakePublicationBatch(powercommscada::project::PublicationBatch batch,
                         std::shared_ptr<RecorderActivity> activity)
        : batch(std::move(batch)), activity(std::move(activity)) {}
    powercommscada::persistence::DbResult<QJsonObject> sources(QStringView,QStringView) override
    { return powercommscada::persistence::DbResult<QJsonObject>::success({}); }
    powercommscada::persistence::DbResult<powercommscada::project::PublicationBatch> create(
        const powercommscada::project::PublicationBatchCreate &,
        const powercommscada::identity::CurrentSessionResult &) override
    { return powercommscada::persistence::DbResult<powercommscada::project::PublicationBatch>::success(batch); }
    powercommscada::persistence::DbResult<std::optional<powercommscada::project::PublicationBatch>> find(
        QStringView projectId,QStringView batchId) override
    {
        ++activity->batchReads;
        using Result=powercommscada::persistence::DbResult<std::optional<powercommscada::project::PublicationBatch>>;
        return Result::success(projectId==batch.projectId&&batchId==batch.batchId
            ?std::optional<powercommscada::project::PublicationBatch>{batch}:std::nullopt);
    }
    powercommscada::persistence::DbResult<std::optional<powercommscada::project::PublicationBatch>> operation(QStringView,QStringView) override
    { return powercommscada::persistence::DbResult<std::optional<powercommscada::project::PublicationBatch>>::success({}); }
    powercommscada::persistence::DbResult<powercommscada::project::PublicationBatch> command(
        const powercommscada::project::PublicationBatchCommand &,
        const powercommscada::identity::CurrentSessionResult &) override
    { ++activity->batchCommands;return powercommscada::persistence::DbResult<powercommscada::project::PublicationBatch>::success(batch); }
    powercommscada::persistence::DbResult<quint64> recover() override
    { return powercommscada::persistence::DbResult<quint64>::success(0); }
private:
    powercommscada::project::PublicationBatch batch;
    std::shared_ptr<RecorderActivity> activity;
};

class FakePublicationTasks final
    : public powercommscada::project::IPublicationTaskRepository
{
public:
    FakePublicationTasks(powercommscada::project::PublicationTask task,
                         std::shared_ptr<RecorderActivity> activity,
                         std::optional<powercommscada::project::NodeRuntimeArtifact> artifact = {},
                         std::optional<powercommscada::project::RuntimeBundleArtifact> bundle = {})
        : current(std::move(task)), activity(std::move(activity)),
          artifact(std::move(artifact)), bundle(std::move(bundle)) {}

    powercommscada::persistence::DbResult<
        powercommscada::project::PublicationRecoverySummary>
    reconcileInterrupted() override
    {
        return powercommscada::persistence::DbResult<
            powercommscada::project::PublicationRecoverySummary>::success({});
    }

    powercommscada::persistence::DbResult<QHash<QString, QString>>
    activeRevisions(const QSet<QString> &) override
    {
        return powercommscada::persistence::DbResult<
            QHash<QString, QString>>::success({});
    }

    powercommscada::persistence::DbResult<powercommscada::project::PublicationTask>
    createPending(QStringView,
                  const powercommscada::project::NodeRuntimeArtifact &,
                  QStringView, QStringView, bool) override
    { return failure(); }
    powercommscada::persistence::DbResult<powercommscada::project::PublicationTask>
    createPendingFromStored(
        const powercommscada::project::PublicationTaskCreationRequest &,
        QStringView) override
    { return failure(); }
    powercommscada::persistence::DbResult<
        std::optional<powercommscada::project::PublicationTask>>
    find(QStringView id) override
    {
        using Result = powercommscada::persistence::DbResult<
            std::optional<powercommscada::project::PublicationTask>>;
        if (id != current.publicationId) return Result::success(std::nullopt);
        return Result::success(current);
    }
    powercommscada::persistence::DbResult<
        powercommscada::project::CurrentPublicationSource>
    loadCurrentSource(QStringView id,
        powercommscada::project::PublicationTaskStatus expected) override
    {
        if (artifact && id == current.publicationId && expected == current.status) {
            ++activity->legacyLoads;
            powercommscada::project::CurrentPublicationSource source;
            source.task = current;
            source.artifact = *artifact;
            source.projectRowVersion = 2;
            source.revisionRowVersion = current.sourceRowVersion;
            return powercommscada::persistence::DbResult<
                powercommscada::project::CurrentPublicationSource>::success(
                    std::move(source));
        }
        return powercommscada::persistence::DbResult<
            powercommscada::project::CurrentPublicationSource>::failure(
                failure().error());
    }
    powercommscada::persistence::DbResult<powercommscada::project::CurrentPublicationSource>
    loadCurrentSourceBounded(QStringView id, powercommscada::project::PublicationTaskStatus expected,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override
    {
        using Result=powercommscada::persistence::DbResult<powercommscada::project::CurrentPublicationSource>;
        if (!bundle || id!=current.publicationId || expected!=current.status) return Result::failure(failure().error());
        auto lease=budget.tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
        if(!lease)return Result::failure(failure().error());
        ++activity->bundleLoads;
        powercommscada::project::CurrentPublicationSource source;
        source.task=current;source.projectRowVersion=2;source.revisionRowVersion=current.sourceRowVersion;
        source.runtimeBundle=*bundle;source.runtimeBundle->publicationLease=std::move(lease);
        return Result::success(std::move(source));
    }
    powercommscada::persistence::DbResult<void> verifyBundleStamp(
        const powercommscada::project::PublicationBundleStamp &stamp) override
    {
        using Result=powercommscada::persistence::DbResult<void>;
        ++activity->bundleStampChecks;
        if(!bundle || stamp.publicationId!=current.publicationId || stamp.taskStatus!=current.status
            || stamp.taskRowVersion!=current.rowVersion || stamp.projectRowVersion!=2
            || stamp.sourceRowVersion!=current.sourceRowVersion || stamp.artifactRowVersion!=bundle->rowVersion
            || stamp.manifestSha256!=current.modelSha256 || stamp.planSha256!=bundle->bundle.manifest.planSha256)
            return Result::failure(failure().error());
        return Result::success();
    }
    powercommscada::persistence::DbResult<void> verifyLegacyStamp(
        const powercommscada::project::PublicationLegacyStamp &stamp) override
    {
        using Result=powercommscada::persistence::DbResult<void>;
        ++activity->legacyStampChecks;
        if(!artifact || stamp.publicationId!=current.publicationId || stamp.taskStatus!=current.status
            || stamp.taskRowVersion!=current.rowVersion || stamp.projectRowVersion!=2
            || stamp.sourceRowVersion!=current.sourceRowVersion || stamp.artifactRowVersion!=artifact->rowVersion
            || stamp.modelSha256!=current.modelSha256 || stamp.modelSha256!=artifact->modelSha256)
            return Result::failure(failure().error());
        return Result::success();
    }
    powercommscada::persistence::DbResult<powercommscada::project::PublicationTask>
    expire(QStringView, quint64) override
    { return failure(); }
    powercommscada::persistence::DbResult<powercommscada::project::PublicationTask>
    transition(QStringView id,
               powercommscada::project::PublicationTaskStatus expected,
               powercommscada::project::PublicationTaskStatus next,
               quint64 expectedVersion) override
    {
        activity->transitionThread = reinterpret_cast<quintptr>(
            QThread::currentThreadId());
        if (next == powercommscada::project::PublicationTaskStatus::Activating && activity->pauseReservation && !activity->pauseAfterReservation) {
            activity->reservationStarted=true;
            while (!activity->releaseReservation) QThread::msleep(1);
        }
        if (id != current.publicationId || current.status != expected
            || current.rowVersion != expectedVersion
            || !powercommscada::project::canTransitionPublicationTask(expected, next))
            return failure();
        current.status = next;
        ++current.rowVersion;
        if (next == powercommscada::project::PublicationTaskStatus::Activating && activity->pauseReservation && activity->pauseAfterReservation) {
            activity->reservationStarted=true;
            while (!activity->releaseReservation) QThread::msleep(1);
        }
        return powercommscada::persistence::DbResult<
            powercommscada::project::PublicationTask>::success(current);
    }
    powercommscada::persistence::DbResult<powercommscada::project::PublicationTask>
    commitAppliedSingleNode(QStringView id, quint64 expectedTaskVersion,
                            quint64 expectedProjectVersion,
                            QStringView actualRevision) override
    {
        activity->commitThread = reinterpret_cast<quintptr>(
            QThread::currentThreadId());
        if (id != current.publicationId || expectedTaskVersion != current.rowVersion
            || expectedProjectVersion != 2 || actualRevision != current.revisionId
            || current.status
                != powercommscada::project::PublicationTaskStatus::NodeAppliedPendingCommit)
            return failure();
        current.status = powercommscada::project::PublicationTaskStatus::Completed;
        ++current.rowVersion;
        return powercommscada::persistence::DbResult<
            powercommscada::project::PublicationTask>::success(current);
    }

private:
    static powercommscada::persistence::DbResult<
        powercommscada::project::PublicationTask> failure()
    {
        return powercommscada::persistence::DbResult<
            powercommscada::project::PublicationTask>::failure(
                {powercommscada::persistence::DbErrorCode::Conflict,
                 QStringLiteral("fake conflict"), QStringLiteral("FAKE_CONFLICT"), false});
    }
    powercommscada::project::PublicationTask current;
    std::shared_ptr<RecorderActivity> activity;
    std::optional<powercommscada::project::NodeRuntimeArtifact> artifact;
    std::optional<powercommscada::project::RuntimeBundleArtifact> bundle;
};

class FakePublicationIdentity final : public powercommscada::identity::IIdentityBackend
{
public:
    FakePublicationIdentity(
        powercommscada::identity::CurrentSessionResult current,
        QString expectedToken, std::shared_ptr<RecorderActivity> activity,
        int denyAtRead)
        : current(std::move(current)), expectedToken(std::move(expectedToken)),
          activity(std::move(activity)), denyAtRead(denyAtRead) {}

    powercommscada::identity::AuthenticationResult authenticate(
        powercommscada::identity::AuthenticationRequest) override
    { return {}; }
    powercommscada::identity::CurrentSessionResult currentSession(
        powercommscada::identity::CurrentSessionRequest request) override
    {
        const int read = ++activity->authorizationReads;
        if (request.rawToken != expectedToken
            || (denyAtRead > 0 && read >= denyAtRead)) return {
            powercommscada::identity::CurrentSessionOutcome::InvalidSession};
        current.evaluatedAtUtc = QDateTime::currentDateTimeUtc();
        return current;
    }
    powercommscada::identity::LogoutResult logout(
        powercommscada::identity::LogoutRequest) override
    { return {}; }

private:
    powercommscada::identity::CurrentSessionResult current;
    QString expectedToken;
    std::shared_ptr<RecorderActivity> activity;
    int denyAtRead = 0;
};

} // namespace

class TestForwardTlsSession : public QObject
{
    Q_OBJECT
private slots:
    void partitionedChannelObservationsRequireExactPublishedChannels();
    void protocolEventsRequireNegotiationAndExactCommittedBatch_data();
    void protocolEventsRequireNegotiationAndExactCommittedBatch();
    void partitionedChannelObservationsRequireExactPublishedChannels_data();
    void nodeTrustFencesTls_data();
    void nodeTrustFencesTls();
    void initTestCase();
    void tlsFrameReadYields_data();
    void tlsFrameReadYields();
    void tlsPartialFrameAndLimit();
    void authenticatesCertificateAndAdmitsHello_data();
    void authenticatesCertificateAndAdmitsHello();
    void derivedPointsRequireNegotiationContextAndMatchingReceipts_data();
    void derivedPointsRequireNegotiationContextAndMatchingReceipts();
    void rejectsDivergentNodeRevisionBeforePrepare();
    void receivesPublishedPointSnapshotAndIncrement_data();
    void pointAckPressure_data();
    void pointAckPressure();
    void coverageEvidenceRequiresConsumerBeforeAck_data();
    void coverageEvidenceRequiresConsumerBeforeAck();
    void completedRecoveryTimersDoNotRecreatePendingRequests();
    void recoveryReleaseChecksFinalScopeGuard_data();
    void recoveryReleaseChecksFinalScopeGuard();
    void receivesPublishedPointSnapshotAndIncrement();
    void coordinatesPublicationWithFreshAuthorization_data();
    void coordinatesPublicationWithFreshAuthorization();
    void bundleBackpressurePreservesPendingFrames_data();
    void bundleBackpressurePreservesPendingFrames();
    void boundsQueuedDispatchAndCancelsOnStop();
    void knownOldRetryRetainsTokenAfterAuthenticatedRead_data();
    void knownOldRetryRetainsTokenAfterAuthenticatedRead();
    void monoAnchorWaitsForExactDurablePrefix_data();
    void monoAnchorWaitsForExactDurablePrefix();
    void rawDurableAckPreservesPublicationReplyChannel_data();
    void rawDurableAckPreservesPublicationReplyChannel();
    void largeSingleModelTlsRequiresNegotiation_data();
    void largeSingleModelTlsRequiresNegotiation();
    void publicationQuiesceBeforeMissingSnapshot_data();
    void publicationQuiesceBeforeMissingSnapshot();
    void recoveryRecordFieldsRemainStrict();
    void validatedObservationGroupsKeepExactBudgets();
    void rejectsWrongClaimAndUnknownCertificate();

private:
    QTemporaryDir m_directory;
};

void TestForwardTlsSession::largeSingleModelTlsRequiresNegotiation_data()
{
    QTest::addColumn<bool>("supported");
    QTest::newRow("old-node") << false;
    QTest::newRow("upgraded-node") << true;
}

void TestForwardTlsSession::largeSingleModelTlsRequiresNegotiation()
{
    QFETCH(bool, supported);
    const auto certificate = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(certificate.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0, configuration(m_directory.path(), "localhost", {certificate})));
    QPointer<ForwardTlsSession> session;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server, [&](auto *connection) {
        session = new ForwardTlsSession(connection, [fingerprint](QByteArrayView actual) -> std::optional<TrustedForwardPeer> {
            if (actual != fingerprint) return std::nullopt;
            auto peer = trustedPeer();peer.trustedConfigRevisions["project-a"] = "revision-3";
            peer.supportedOptionalCapabilities.insert("largeSingleModelV1");return peer;
        }, 7, &server);
    });
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto greeting=QJsonDocument::fromJson(hello()).object();auto caps=greeting["capabilities"].toArray();
    caps.append("capabilityNegotiationV1");caps.append("configReplace");if(supported)caps.append("largeSingleModelV1");greeting["capabilities"]=caps;
    const auto wire=frame(QJsonDocument(greeting).toJson(QJsonDocument::Compact));QCOMPARE(client.write(wire),wire.size());
    QTRY_VERIFY(session && session->welcome());QByteArray buffer;QVERIFY(!takeFrame(&client,&buffer).isEmpty());
    QCOMPARE(session->welcome()->negotiatedCapabilities.contains("largeSingleModelV1"),supported);
    QByteArray model(50 * 1024 * 1024, ' ');model[0]='{';model[1]='}';
    PrepareForwardConfig prepare;prepare.context={"project-a","node-1","instance-1",7,"publication-large","revision-4",QCryptographicHash::hash(model,QCryptographicHash::Sha256).toHex()};
    prepare.expectedActualRevision="revision-3";prepare.initiatedBy="user-1";prepare.projectModelJson=model;
    QCOMPARE(session->sendPrepare(prepare),supported);
    if(supported){
        const auto received=takeFrame(&client,&buffer);QVERIFY(received.size()>64*1024*1024);
        const auto object=QJsonDocument::fromJson(received).object();QCOMPARE(object["messageType"],QJsonValue("PrepareConfig"));
        QCOMPARE(QByteArray::fromBase64(object["projectModelBase64"].toString().toLatin1()),model);
    }
}

void TestForwardTlsSession::publicationQuiesceBeforeMissingSnapshot_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("exact-ack-allows-only-original-task") << 0;
    QTest::newRow("forged-ack-closes-session") << 1;
    QTest::newRow("old-point-after-ack-closes-session") << 2;
}

void TestForwardTlsSession::publicationQuiesceBeforeMissingSnapshot()
{
    QFETCH(int, mode);
    const auto certificate = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(certificate.toDer(), QCryptographicHash::Sha256).toHex();
    const QSet<QString> optional{"publicationQuiesceV1", "recoveryObservationTransportV2",
        "recoveryObservationsV1", "recoveryObservationsV2", "recoveryObservationBoundariesV1",
        "alarmRecoveryAnchorV1", "channelStateV1"};
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0, configuration(m_directory.path(), "localhost", {certificate})));
    QPointer<ForwardTlsSession> session;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server, [&](auto *connection) {
        session = new ForwardTlsSession(connection, [fingerprint, optional](QByteArrayView actual) -> std::optional<TrustedForwardPeer> {
            if (actual != fingerprint) return std::nullopt;
            auto peer = trustedPeer(); peer.supportedOptionalCapabilities = optional;
            peer.trustedConfigRevisions["project-a"] = "revision-3";
            return peer;
        }, 7, &server);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto greeting = QJsonDocument::fromJson(hello()).object();
    auto caps = greeting["capabilities"].toArray();
    caps.append("capabilityNegotiationV1"); caps.append("configReplace");
    for (const auto &cap : optional) caps.append(cap);
    greeting["capabilities"] = caps;
    auto kinds = greeting["supportedValueKinds"].toArray(); kinds.append("singlePoint"); greeting["supportedValueKinds"] = kinds;
    const auto wire = frame(QJsonDocument(greeting).toJson(QJsonDocument::Compact));
    QCOMPARE(client.write(wire), wire.size());
    QTRY_VERIFY(session && session->welcome());
    QByteArray buffer;
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &buffer)).object()["messageType"], QJsonValue("ForwardWelcome"));
    QVERIFY(session->publicationRecoveryPending(u"project-a"));
    QVERIFY(!session->queryConfigurationApplied({"unsupported-proof","project-a","node-1","instance-1",7}));
    QVERIFY(session->canQuiescePublication());
    QSignalSpy stopped(session, &ForwardTlsSession::publicationQuiesced);
    QVERIFY(session->requestPublicationQuiesce(u"project-a", u"publication-1"));
    auto request = QJsonDocument::fromJson(takeFrame(&client, &buffer)).object();
    // A channel probe may already have been queued before quiescing.
    if (request["messageType"] == QJsonValue("ChannelStateRequest"))
        request = QJsonDocument::fromJson(takeFrame(&client, &buffer)).object();
    QCOMPARE(request["messageType"], QJsonValue("PublicationQuiesce"));
    auto ack = request; ack["messageType"] = "PublicationQuiesceAck";
    if (mode == 1) ack["publicationId"] = "different";
    const auto ackWire = frame(QJsonDocument(ack).toJson(QJsonDocument::Compact));
    QCOMPARE(client.write(ackWire), ackWire.size());
    if (mode == 1) { QTRY_VERIFY(!session || !session->welcome()); QCOMPARE(stopped.size(), 0); return; }
    QTRY_COMPARE(stopped.size(), 1);
    QVERIFY(session->publicationQuiescedFor(u"project-a", u"publication-1"));
    QVERIFY(!session->publicationQuiescedFor(u"project-a", u"other"));
    if (mode == 2) {
        const auto late = frame(QByteArrayLiteral("{\"messageType\":\"BeginPointSnapshot\"}"));
        QCOMPARE(client.write(late), late.size()); QTRY_VERIFY(!session || !session->welcome()); return;
    }
    PrepareForwardConfig prepare;
    prepare.context = {"project-a", "node-1", "instance-1", 7, "publication-1", "revision-4",
        QCryptographicHash::hash(QByteArrayLiteral("{}"), QCryptographicHash::Sha256).toHex()};
    prepare.expectedActualRevision = "revision-3"; prepare.initiatedBy = "user-1";
    prepare.projectModelJson = QByteArrayLiteral("{}");
    auto other = prepare; other.context.publicationId = "other";
    QVERIFY(!session->sendPrepare(other));
    QVERIFY(session->sendPrepare(prepare));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &buffer)).object()["messageType"], QJsonValue("PrepareConfig"));
}

void TestForwardTlsSession::initTestCase()
{
    QVERIFY(m_directory.isValid());
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable; real TLS test pending");
    QVERIFY(certificate(m_directory.path(), QStringLiteral("localhost")));
    QVERIFY(certificate(m_directory.path(), QStringLiteral("client")));
    QVERIFY(certificate(m_directory.path(), QStringLiteral("unknown")));
}

void TestForwardTlsSession::tlsFrameReadYields_data()
{
    QTest::addColumn<QString>("mode");
    for (const auto *mode : {"count", "large", "slow-handler", "stop"})
        QTest::newRow(mode) << QString::fromLatin1(mode);
}

void TestForwardTlsSession::tlsFrameReadYields()
{
    QFETCH(QString, mode);
    using Peer = powercommscada::transport::QtTlsFrameConnection;
    const auto greeting = hello();
    QVector<QByteArray> expected, received;
    int atYield = -1, disconnected = 0;
    if (mode == "large") expected.append(QByteArray(300 * 1024, 'x'));
    for (int i = 0; i < 50; ++i) expected.append(QByteArray::number(i));
    QByteArray wire;
    for (const auto &payload : expected) wire += frame(payload);
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
                          configuration(m_directory.path(), "localhost", {cert(m_directory.path(), "client")})));
    bool greeted = false;
    connect(&server, &QtTlsFrameServer::peerConnected, &server, [&](Peer *peer) {
        connect(peer, &Peer::disconnected, &server, [&] { ++disconnected; });
        connect(peer, &Peer::frameReceived, &server, [&, peer](const QByteArray &payload) {
            if (!greeted) {
                QCOMPARE(payload, greeting);
                greeted = true;
                peer->setReceiveLimit(320 * 1024);
                return;
            }
            received.append(payload);
            if (received.size() != 1) return;
            // This posted event must run before a continuation handles the
            // remainder, even if more encrypted data arrives in the meantime.
            QMetaObject::invokeMethod(&server, [&] {
                atYield = int(received.size());
                if (mode == "stop") server.close();
            }, Qt::QueuedConnection);
            if (mode == "slow-handler" || mode == "stop") QThread::msleep(5);
        });
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    const auto input = frame(greeting) + wire;
    connect(&client, &QSslSocket::encrypted, &client, [&] {
        QCOMPARE(client.write(input), input.size());
    });
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(atYield >= 1, 5000);
    QVERIFY(greeted);
    if (mode == "count") QVERIFY(atYield <= 16);
    else QCOMPARE(atYield, 1);
    if (mode == "stop") {
        QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(disconnected, 1);
        QCOMPARE(received.size(), 1);
        return;
    }
    QTRY_COMPARE_WITH_TIMEOUT(received.size(), expected.size(), 5000);
    QVERIFY(received == expected);
    QCOMPARE(disconnected, 0);
}

void TestForwardTlsSession::tlsPartialFrameAndLimit()
{
    using Peer = powercommscada::transport::QtTlsFrameConnection;
    struct PostedReads : QObject {
        int count = 0;
        bool eventFilter(QObject *, QEvent *event) override {
            if (event->type() == QEvent::MetaCall) ++count;
            return false;
        }
    } posted;
    QPointer<Peer> peer;
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
                          configuration(m_directory.path(), "localhost", {cert(m_directory.path(), "client")})));
    connect(&server, &QtTlsFrameServer::peerConnected, &server, [&](Peer *connection) {
        peer = connection;
        peer->installEventFilter(&posted);
        peer->setReceiveLimit(64);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(peer && client.isEncrypted(), 5000);
    QSignalSpy frames(peer, &Peer::frameReceived), disconnected(peer, &Peer::disconnected);
    auto *socket = peer->findChild<QSslSocket *>();
    QVERIFY(socket);
    QSignalSpy readable(socket, &QSslSocket::readyRead);
    const auto payload = QByteArray(64, 'a');
    const auto packet = frame(payload);
    for (const auto &part : {packet.left(2), packet.mid(2, 35)}) {
        readable.clear();
        QCOMPARE(client.write(part), part.size());
        QTRY_VERIFY(!readable.isEmpty());
        QTRY_VERIFY(peer && socket->bytesAvailable() == 0);
        const auto idle = posted.count;
        QTest::qWait(20);
        QCOMPARE(posted.count, idle);
        QCOMPARE(frames.size(), 0);
    }
    const auto tail = packet.mid(37) + packet.left(8);
    QCOMPARE(client.write(tail), tail.size());
    QTRY_COMPARE(frames.size(), 1);
    QCOMPARE(frames.first().first().toByteArray(), payload);
    QTRY_VERIFY(peer && socket->bytesAvailable() == 0);
    // The second frame's header is already buffered. A smaller limit must
    // reject it even if the peer never sends the rest of its payload.
    peer->setReceiveLimit(63);
    QTRY_COMPARE(disconnected.size(), 1);
    QCOMPARE(frames.size(), 1);
}

void TestForwardTlsSession::recoveryRecordFieldsRemainStrict()
{
    namespace R=PowerComm::ForwardWire::Recovery;
    const QJsonObject context{{"projectId","project-a"},{"nodeId","node-1"},
        {"configRevision","revision-3"},{"captureId","capture"},{"monotonicEpoch","epoch"}};
    const QJsonObject quality{{"validity","suspect"},{"freshness","stale"},{"test",false},
        {"substituted",true},{"raw",QJsonValue::Null}};
    const QJsonObject source{{"seconds","-1"},{"nanos",24000000},
        {"precision","millisecond"},{"trust","untrusted"}};
    const QJsonObject value{{"kind","doublePoint"},{"value","indeterminate"}};
    auto point=pointSnapshotFixture().frames[1]["points"].toArray()[0].toObject();
    point["sequence"]="1";
    point["sourceTime"]=source;
    point["value"]=value;
    point["quality"]=quality;
    QJsonObject record{{"schemaVersion",1},{"streamId","stream"},{"sequence","2"},
        {"context",context},{"kind","observation"},{"storeSequence","1"},
        {"monotonicNanos","1"},{"point",point},{"reason",""}};

    // Preserve object size while replacing any required field, including
    // nullable or empty fields. Undefined must never stand for explicit null.
    const auto rejectsRenamed=[](const QJsonObject &object,auto accept){
        for(const auto &key:object.keys()){
            auto changed=object;
            const auto old=changed.take(key);
            changed["unexpected"]=old;
            if(accept(changed))return false;
        }
        return true;
    };
    QVERIFY(R::record(record));
    QVERIFY(rejectsRenamed(record,R::record));
    QVERIFY(rejectsRenamed(context,R::context));
    QVERIFY(rejectsRenamed(point,R::point));
    QVERIFY(rejectsRenamed(quality,R::quality));
    QVERIFY(rejectsRenamed(source,R::sourceTime));
    QVERIFY(rejectsRenamed(value,R::typedValue));
    record["schemaVersion"]=2;
    record["fence"]=QJsonValue::Null;
    const auto encoded=R::encode(record);
    QVERIFY(R::record(QJsonDocument::fromJson(encoded).object()));
    QVERIFY(rejectsRenamed(record,R::record));
    record["reason"]=QJsonValue::Null;
    QVERIFY(!R::record(record));
    record["kind"]="gap";
    record["point"]=QJsonValue::Null;
    record["reason"]="captureStarted";
    QVERIFY(!R::record(record));
    record["reason"]="captureStopped";
    QVERIFY(R::record(record));
    record["fence"]=false;
    QVERIFY(!R::record(record));

    auto badTime=source;
    badTime["nanos"]=24000001;
    QVERIFY(!R::sourceTime(badTime));
    badTime["precision"]="nanosecond";
    QVERIFY(R::sourceTime(badTime));
    for(const auto &n:QJsonArray{-1,1000000000,0.25,"1",true}){
        badTime["nanos"]=n;
        QVERIFY(!R::sourceTime(badTime));
    }
    badTime=source;
    badTime["seconds"]="-0";
    QVERIFY(!R::sourceTime(badTime));
    badTime=source;
    badTime["trust"]="trusted ";
    QVERIFY(!R::sourceTime(badTime));
    auto badQuality=quality;
    badQuality["freshness"]="Fresh";
    QVERIFY(!R::quality(badQuality));
    QVERIFY(!R::typedValue(QJsonObject{{"kind","doublePoint"},{"value",1}}));
    QVERIFY(!R::typedValue(QJsonObject{{"kind","decimal"},{"coefficient","1"},{"scale",0.5}}));
    QVERIFY(R::typedValue(QJsonObject{{"kind","decimal"},{"coefficient","-1"},{"scale",18}}));
    QVERIFY(R::typedValue(QJsonObject{{"kind","text"},{"value",QString(4096,u'值')}}));
    QVERIFY(!R::typedValue(QJsonObject{{"kind","text"},{"value",QString(4097,u'值')}}));
}

void TestForwardTlsSession::validatedObservationGroupsKeepExactBudgets()
{
    namespace R=PowerComm::ForwardWire::Recovery;
    const QJsonObject context{{"projectId","project-a"},{"nodeId","node-1"},
        {"configRevision","revision-3"},{"captureId","capture"},{"monotonicEpoch","epoch"}};
    const auto makeBatch=[&](quint64 first,int count,const QString &text){
        const auto source=pointSnapshotFixture().frames[1]["points"].toArray()[0].toObject();
        QJsonArray rows;
        for(int index=0;index<count;++index){
            const auto sequence=first+quint64(index);auto point=source;
            point["sequence"]=QString::number(sequence);
            point["value"]=QJsonObject{{"kind","text"},{"value",text}};
            rows.append(QJsonObject{{"schemaVersion",1},{"streamId","raw-stream"},
                {"sequence",QString::number(sequence)},{"context",context},{"kind","observation"},
                {"storeSequence",QString::number(sequence)},{"monotonicNanos",QString::number(sequence)},
                {"point",point},{"reason",""}});
        }
        return QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},
            {"messageType","RecoveryObservationBatch"},{"projectId","project-a"},
            {"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-3"},
            {"sessionEpoch","7"},{"streamId","raw-stream"},{"records",rows}};
    };
    const auto firstObject=makeBatch(1,1,QString::fromUtf8("值\"\\\n"));
    auto first=R::ValidatedBatch::fromObject(firstObject);QVERIFY(first);
    QCOMPARE(first->encodedSize(),R::encode(firstObject).size());
    const auto original=firstObject["records"].toArray().first().toObject();
    QByteArray canonical;
    QVERIFY(R::recordWithBytes(original,&canonical));
    QCOMPARE(canonical,R::encode(original));
    auto versionTwo=original;versionTwo["schemaVersion"]=2;versionTwo["fence"]=QJsonValue::Null;
    QVERIFY(R::recordWithBytes(versionTwo,&canonical));
    QCOMPARE(canonical,R::encode(versionTwo));
    QVERIFY(!R::recordV1(versionTwo));
    auto secondFrame=firstObject;secondFrame["schemaVersion"]=2;secondFrame["records"]=QJsonArray{versionTwo};
    qsizetype checkedLength=0;
    QVERIFY(R::batch(secondFrame,&checkedLength));
    QCOMPARE(checkedLength,R::encode(secondFrame).size());
    versionTwo["fence"]=false;
    QVERIFY(!R::recordWithBytes(versionTwo,&canonical));QVERIFY(canonical.isEmpty());

    // Structurally valid channel and source lists can exceed the independent
    // per-record ceiling even though the enclosing frame fits in 1 MiB.
    const QString large="18446744073709551613";
    QJsonArray channels,sources;
    for(int i=0;i<128;++i){
        const auto id=QString::number(i).rightJustified(64,'0');
        channels.append(QJsonObject{{"channelId",id},{"state","running"},{"generation",large}});
        sources.append(QJsonObject{{"pointId",id},{"bindingId",id},{"channelId",id},
            {"sourceGeneration",large},{"lastRawSequence",large},{"lastStoreSequence",large},
            {"lastMonotonicNanos",large},{"validity","valid"}});
    }
    const QJsonObject fence{{"schemaVersion",1},{"observedTime",QJsonObject{{"seconds","123"},{"nanos",0}}},
        {"previousSequence","0"},{"previousMonotonicNanos","0"},{"nodeState","running"},
        {"sources",sources},{"channels",channels}};
    QVERIFY(R::fence(fence));
    versionTwo["kind"]="clockFence";versionTwo["point"]=QJsonValue::Null;versionTwo["fence"]=fence;
    versionTwo["sequence"]="18446744073709551614";versionTwo["storeSequence"]=large;versionTwo["monotonicNanos"]=large;
    QVERIFY(R::encode(versionTwo).size()>R::MaximumRecordBytes);
    QVERIFY(!R::recordWithBytes(versionTwo,&canonical));QVERIFY(canonical.isEmpty());
    QVERIFY(!R::record(versionTwo));
    secondFrame["records"]=QJsonArray{versionTwo};
    QVERIFY(!R::batch(secondFrame));
    const auto pretty=QJsonDocument(firstObject).toJson(QJsonDocument::Indented);
    const auto decoded=R::ValidatedBatch::fromBytes(pretty);QVERIFY(decoded);
    QCOMPARE(decoded->object(),firstObject);
    QCOMPARE(decoded->canonicalRecords().size(),1);
    QCOMPARE(decoded->canonicalRecords().first(),R::encode(firstObject["records"].toArray().first().toObject()));
    auto detached=decoded->canonicalRecords();
    detached[0].fill('x');
    QCOMPARE(decoded->canonicalRecords(),first->canonicalRecords());
    QVERIFY(pretty.size()>decoded->encodedSize());
    QVERIFY(!R::ValidatedBatch::fromBytes(QByteArray("{")));
    QVERIFY(!R::ValidatedBatch::fromBytes(QByteArray("[]")));
    QVERIFY(!R::ValidatedBatch::fromBytes(R::encode(firstObject)+QByteArray(R::MaximumBatchBytes,' ')));
    auto malformed=firstObject;malformed["extra"]=true;QVERIFY(!R::ValidatedBatch::fromObject(malformed));
    malformed=makeBatch(1,2,{});auto malformedRows=malformed["records"].toArray();
    auto row=malformedRows[1].toObject();auto otherContext=context;otherContext["captureId"]="other-capture";
    row["context"]=otherContext;malformedRows[1]=row;malformed["records"]=malformedRows;
    QVERIFY(!R::ValidatedBatch::fromObject(malformed));
    auto discontinuous=R::ValidatedBatch::fromObject(makeBatch(3,1,{}));QVERIFY(discontinuous);
    QVERIFY(!first->append(*discontinuous));QCOMPARE(first->object(),firstObject);
    auto otherEnvelope=makeBatch(2,1,{});otherEnvelope["sessionEpoch"]="8";
    const auto other=R::ValidatedBatch::fromObject(otherEnvelope);QVERIFY(other);
    QVERIFY(!first->append(*other));QCOMPARE(first->object(),firstObject);
    auto otherCapture=makeBatch(2,1,{});auto otherRows=otherCapture["records"].toArray();
    row=otherRows[0].toObject();row["context"]=otherContext;otherRows[0]=row;otherCapture["records"]=otherRows;
    const auto capture=R::ValidatedBatch::fromObject(otherCapture);QVERIFY(capture);
    QVERIFY(!first->append(*capture));QCOMPARE(first->object(),firstObject);

    // Fill a group to exactly 1 MiB, including non-ASCII and escaped contents.
    // Both source frames fit independently; adding one more ASCII byte must
    // reject the merge without modifying its first frame.
    auto exact=makeBatch(1,256,QString::fromUtf8("值\"\\\n")+QString(2400,'x'));
    auto rows=exact["records"].toArray();
    auto remaining=R::MaximumBatchBytes-R::encode(exact).size();QVERIFY(remaining>0);
    qsizetype adjustable=-1;
    for(qsizetype index=0;index<rows.size()&&remaining>0;++index){
        auto record=rows[index].toObject();auto point=record["point"].toObject();
        auto value=point["value"].toObject();auto text=value["value"].toString();
        const auto added=qMin(remaining,qsizetype(4096)-text.size());
        text+=QString(added,'x');remaining-=added;
        if(text.size()<4096)adjustable=index;
        value["value"]=text;point["value"]=value;record["point"]=point;rows[index]=record;
    }
    QCOMPARE(remaining,0);QVERIFY(adjustable>=0);exact["records"]=rows;
    QCOMPARE(R::encode(exact).size(),R::MaximumBatchBytes);QVERIFY(R::ValidatedBatch::fromObject(exact));
    const auto half=[&](const QJsonObject &whole,bool second){
        auto object=whole;const auto all=whole["records"].toArray();QJsonArray selected;
        for(qsizetype index=second?128:0;index<(second?256:128);++index)selected.append(all[index]);
        object["records"]=selected;return R::ValidatedBatch::fromObject(object);
    };
    auto prefix=half(exact,false);const auto suffix=half(exact,true);QVERIFY(prefix);QVERIFY(suffix);
    QVERIFY(prefix->append(*suffix));QCOMPARE(prefix->encodedSize(),R::MaximumBatchBytes);
    QCOMPARE(prefix->object(),exact);QVERIFY(R::batch(prefix->object()));
    QCOMPARE(prefix->canonicalRecords().size(),rows.size());
    for(qsizetype i=0;i<rows.size();++i)
        QCOMPARE(prefix->canonicalRecords().at(i),R::encode(rows.at(i).toObject()));
    row=rows[adjustable].toObject();auto point=row["point"].toObject();auto value=point["value"].toObject();
    value["value"]=value["value"].toString()+u'x';point["value"]=value;row["point"]=point;rows[adjustable]=row;
    auto oversized=exact;oversized["records"]=rows;QCOMPARE(R::encode(oversized).size(),R::MaximumBatchBytes+1);
    QVERIFY(!R::ValidatedBatch::fromObject(oversized));
    prefix=half(oversized,false);const auto oversizedSuffix=half(oversized,true);QVERIFY(prefix);QVERIFY(oversizedSuffix);
    const auto unchanged=prefix->object();const auto unchangedSize=prefix->encodedSize();
    const auto unchangedCanonical=prefix->canonicalRecords();
    QVERIFY(!prefix->append(*oversizedSuffix));QCOMPARE(prefix->object(),unchanged);QCOMPARE(prefix->encodedSize(),unchangedSize);
    QCOMPARE(prefix->canonicalRecords(),unchangedCanonical);

    auto counted=R::ValidatedBatch::fromObject(makeBatch(1,512,{}));
    const auto next=R::ValidatedBatch::fromObject(makeBatch(513,512,{}));
    const auto extra=R::ValidatedBatch::fromObject(makeBatch(1025,1,{}));
    QVERIFY(counted);QVERIFY(next);QVERIFY(extra);QVERIFY(counted->append(*next));
    QCOMPARE(counted->object()["records"].toArray().size(),R::MaximumBatchRecords);
    QCOMPARE(counted->encodedSize(),R::encode(counted->object()).size());
    const auto countLimitObject=counted->object();QVERIFY(!counted->append(*extra));QCOMPARE(counted->object(),countLimitObject);

    static_assert(!std::is_convertible_v<R::ValidatedGroup,R::ValidatedBatch>);
    R::ValidatedGroup group(*R::ValidatedBatch::fromObject(makeBatch(1,1024,{})));
    qsizetype groupBytes=group.encodedSize();
    for(int index=1;index<4;++index){
        const auto member=R::ValidatedBatch::fromObject(makeBatch(quint64(index*1024+1),1024,{}));QVERIFY(member);
        groupBytes+=member->encodedSize();QVERIFY(group.append(*member));
        QCOMPARE(group.frames()[index].object(),member->object());
    }
    QCOMPARE(group.frameCount(),R::MaximumGroupFrames);QCOMPARE(group.recordCount(),R::MaximumGroupRecords);
    QCOMPARE(group.encodedSize(),groupBytes);QVERIFY(groupBytes<R::MaximumGroupBytes);
    const auto groupRows=group.records();const auto fifth=R::ValidatedBatch::fromObject(makeBatch(4097,1,{}));QVERIFY(fifth);
    QVERIFY(!group.append(*fifth));QCOMPARE(group.records(),groupRows);QCOMPARE(group.encodedSize(),groupBytes);
    auto notWire=group.frames().first().object();notWire["records"]=group.records();
    QVERIFY(!R::batch(notWire));QVERIFY(!R::ValidatedBatch::fromObject(notWire));
    R::ValidatedGroup identity(*R::ValidatedBatch::fromObject(firstObject));
    for(const auto &invalid:QVector<R::ValidatedBatch>{*discontinuous,*other,*capture}){
        QVERIFY(!identity.append(invalid));QCOMPARE(identity.frameCount(),qsizetype(1));
        QCOMPARE(identity.frames().first().object(),firstObject);QCOMPARE(identity.encodedSize(),first->encodedSize());
    }

    // The transaction accounts for all four original envelopes, rather than
    // pretending the concatenated records are a larger wire frame.
    const auto exactFrame=[&](quint64 first)->std::optional<R::ValidatedBatch>{
        auto object=makeBatch(first,256,QString::fromUtf8("值\"\\\n")+QString(2400,'x'));
        auto selected=object["records"].toArray();auto spare=R::MaximumBatchBytes-R::encode(object).size();
        for(qsizetype index=0;index<selected.size()&&spare>0;++index){
            auto record=selected[index].toObject();auto p=record["point"].toObject();auto v=p["value"].toObject();auto text=v["value"].toString();
            const auto added=qMin(spare,qsizetype(4096)-text.size());text+=QString(added,'x');spare-=added;
            v["value"]=text;p["value"]=v;record["point"]=p;selected[index]=record;
        }
        if(spare!=0)return std::nullopt;object["records"]=selected;return R::ValidatedBatch::fromObject(object);
    };
    const auto exactFirst=exactFrame(1);QVERIFY(exactFirst);R::ValidatedGroup byteLimited(*exactFirst);
    for(int index=1;index<4;++index){const auto member=exactFrame(quint64(index*256+1));QVERIFY(member);
        QCOMPARE(member->encodedSize(),R::MaximumBatchBytes);QVERIFY(byteLimited.append(*member));}
    QCOMPARE(byteLimited.encodedSize(),R::MaximumGroupBytes);QCOMPARE(byteLimited.frameCount(),R::MaximumGroupFrames);
    const auto byteLimitRows=byteLimited.records();QVERIFY(!byteLimited.append(*extra));
    QCOMPARE(byteLimited.records(),byteLimitRows);QCOMPARE(byteLimited.encodedSize(),R::MaximumGroupBytes);
    QCOMPARE(byteLimited.canonicalRecords().size(),byteLimitRows.size());
    qsizetype retained=0;
    for(qsizetype i=0;i<byteLimitRows.size();++i){
        const auto &bytes=byteLimited.canonicalRecords().at(i);
        QCOMPARE(bytes,R::encode(byteLimitRows.at(i).toObject()));
        retained+=bytes.size();
    }
    QVERIFY(retained<=R::MaximumGroupBytes);
    // A copy in the flattened view must not duplicate the byte payload.
    QCOMPARE(static_cast<const void *>(byteLimited.canonicalRecords().first().constData()),
             static_cast<const void *>(exactFirst->canonicalRecords().first().constData()));
}

void TestForwardTlsSession::boundsQueuedDispatchAndCancelsOnStop()
{
    using namespace powercommscada;
    identity::BoundedAuthenticationWorker identities(
        [](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return nullptr;
        });
    project::BoundedPublicationPreparationWorker publications(
        [](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            return nullptr;
        });
    app::ForwardIngress ingress;
    app::PublicationDispatchService service(identities, publications, ingress);
    project::PublicationTask task;
    QVector<QFuture<app::PublicationDispatchStartResult>> pending;
    for (int index = 0; index < 16; ++index)
        pending.append(service.start(task, QStringLiteral("test-token")));
    QCOMPARE(service.metrics().pendingRequests, qsizetype{16});
    auto overflow = service.start(task, QStringLiteral("test-token"));
    overflow.waitForFinished();
    QCOMPARE(overflow.result(), app::PublicationDispatchStartResult::Busy);
    QCOMPARE(service.metrics().rejectedCapacity, quint64{1});
    service.stop();
    for (auto &future : pending) {
        future.waitForFinished();
        QCOMPARE(future.result(), app::PublicationDispatchStartResult::Unavailable);
    }
    QCOMPARE(service.metrics().pendingRequests, qsizetype{0});
    service.resume();
    QCOMPARE(service.metrics().activeNodes, qsizetype{0});
    task.publicationId = QStringLiteral("publication-1");
    task.projectId = QStringLiteral("project-a");
    task.revisionId = QStringLiteral("revision-1");
    task.nodeId = QStringLiteral("node-1");
    task.initiatedBy = QStringLiteral("user-1");
    task.sourceRowVersion = 1;
    task.artifactRowVersion = 1;
    task.modelSha256 = QByteArray(64, 'a');
    task.status = project::PublicationTaskStatus::PendingAuthorization;
    task.createdAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    task.updatedAtUtc = QDateTime::currentDateTimeUtc();
    auto offline = service.start(task, QStringLiteral("test-token"));
    QTRY_VERIFY_WITH_TIMEOUT(offline.isFinished(), 1000);
    QCOMPARE(offline.result(),
        FrameworkAppRuntimeModelValidator{}.available()
            ? app::PublicationDispatchStartResult::NodeOffline
            : app::PublicationDispatchStartResult::Unavailable);
    task.activationRequired = true;
    auto activationOffline = service.start(task, QStringLiteral("test-token"));
    QTRY_VERIFY_WITH_TIMEOUT(activationOffline.isFinished(), 1000);
    QCOMPARE(activationOffline.result(),
        FrameworkAppRuntimeModelValidator{}.available()
            ? app::PublicationDispatchStartResult::NodeOffline
            : app::PublicationDispatchStartResult::Unavailable);
    service.stop();
}

void TestForwardTlsSession::knownOldRetryRetainsTokenAfterAuthenticatedRead_data()
{
    QTest::addColumn<bool>("authorized");
    QTest::newRow("original-nonempty-token-reaches-node-eligibility")<<true;
    QTest::newRow("different-nonempty-token-cannot-read-batch")<<false;
}

void TestForwardTlsSession::knownOldRetryRetainsTokenAfterAuthenticatedRead()
{
    using namespace powercommscada;
    QFETCH(bool,authorized);
    const auto now=QDateTime::currentDateTimeUtc();
    identity::UserAccount user;
    user.userId=user.username=user.normalizedUsername=QStringLiteral("batch-publisher");
    user.displayName=QStringLiteral("Batch publisher");
    user.authzVersion=1;
    const auto issued=identity::SessionTokenService{}.issue(user,now);
    QVERIFY(issued);
    QVERIFY(!issued->rawToken.isEmpty());
    identity::CurrentSessionSuccess success;
    success.user=user;success.session=issued->record;success.authorization.authzVersion=1;
    identity::RoleBinding grant;
    grant.subjectId=user.userId;grant.roleId=QStringLiteral("publisher");
    grant.projectId=grant.scopeId=QStringLiteral("project-a");
    grant.scopeType=identity::ScopeType::Project;
    grant.permissions={QStringLiteral("workspace.engineering.enter"),QStringLiteral("project.publish")};
    success.authorization.bindings={grant};
    identity::CurrentSessionResult current{identity::CurrentSessionOutcome::Success,
        identity::CurrentSessionDiagnostic::None,success,now};
    auto activity=std::make_shared<RecorderActivity>();
    identity::BoundedAuthenticationWorker authentication(
        [current,token=issued->rawToken,activity](QString *)->std::unique_ptr<identity::IIdentityBackend>{
            return std::make_unique<FakePublicationIdentity>(current,token,activity,0);
        });
    QVERIFY(authentication.start());
    project::BoundedPublicationPreparationWorker publications(
        [](QString *)->std::unique_ptr<project::IPublicationTaskRepository>{return {};});
    app::ForwardIngress ingress;
    app::PublicationDispatchService dispatch(authentication,publications,ingress);
    project::PublicationBatch batch;
    batch.projectId=grant.projectId;batch.batchId=QStringLiteral("blocked-batch");
    batch.status=QStringLiteral("blocked");batch.rowVersion=7;
    project::PublicationBatchNode node;
    node.task.nodeId=QStringLiteral("offline-node");
    node.task.status=project::PublicationTaskStatus::ActualUnknown;
    batch.nodes={node};
    app::PublicationBatchService service(authentication,dispatch,ingress,{},
        [batch,activity]{return std::make_unique<FakePublicationBatch>(batch,activity);});
    project::PublicationBatchCommand request;
    request.projectId=batch.projectId;request.batchId=batch.batchId;
    request.nodeId=node.task.nodeId;request.expectedBatchRowVersion=batch.rowVersion;
    request.operationId=QStringLiteral("known-old-operation");
    auto future=service.retryKnownOld(request,
        authorized?issued->rawToken:QStringLiteral("different-nonempty-token"));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(),2000);
    QVERIFY(!future.result());
    QCOMPARE(future.result().error().diagnosticCode,authorized
        ?QStringLiteral("PUBLICATION_BATCH_RETRY_NOT_ELIGIBLE")
        :QStringLiteral("PUBLICATION_BATCH_ACCESS_DENIED"));
    QCOMPARE(activity->authorizationReads.load(),1);
    QCOMPARE(activity->batchReads.load(),authorized?1:0);
    QCOMPARE(activity->batchCommands.load(),0);
    // An authenticated read reaches the actual offline-node guard without
    // dispatching, changing SQL state, or making up a known-old receipt.
    service.stop();dispatch.stop();
    QVERIFY(authentication.stop());
}


void TestForwardTlsSession::protocolEventsRequireNegotiationAndExactCommittedBatch_data(){
    QTest::addColumn<int>("mode");QTest::newRow("exact-ack-and-retry")<<0;QTest::newRow("unnegotiated-rejected")<<1;QTest::newRow("other-project-rejected")<<2;QTest::newRow("other-epoch-rejected")<<3;QTest::newRow("historical-revision-keeps-original")<<4;
}
void TestForwardTlsSession::protocolEventsRequireNegotiationAndExactCommittedBatch(){
    namespace P=PowerComm::ForwardWire::ProtocolEvents;QFETCH(int,mode);
    const auto clientCert=cert(m_directory.path(),"client"),serverCert=cert(m_directory.path(),"localhost");
    const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;QVERIFY(server.listen(QHostAddress::LocalHost,0,configuration(m_directory.path(),"localhost",{clientCert})));
    QPointer<ForwardTlsSession> session;QJsonObject received;int count=0;
    connect(&server,&QtTlsFrameServer::peerConnected,&server,[&](auto *connection){
        session=new ForwardTlsSession(connection,[fingerprint,mode](QByteArrayView actual)->std::optional<TrustedForwardPeer>{
            if(actual!=fingerprint)return std::nullopt;auto peer=trustedPeer();peer.trustedConfigRevisions["project-a"]="revision-3";
            if(mode!=1)peer.supportedOptionalCapabilities.insert(P::Capability);return peer;
        },7,&server);
        connect(session,&ForwardTlsSession::protocolEventsReceived,&server,[&](const QJsonObject &b){received=b;++count;});
    });
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{serverCert}));client.connectToHostEncrypted("127.0.0.1",server.serverPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();caps.append("capabilityNegotiationV1");caps.append(P::Capability);h["capabilities"]=caps;
    QVERIFY(client.write(frame(QJsonDocument(h).toJson(QJsonDocument::Compact)))>0);QByteArray buffer;QVERIFY(!takeFrame(&client,&buffer).isEmpty());QTRY_VERIFY(session&&session->welcome());
    auto e=protocolEventFixture();if(mode==2)e["projectId"]="other-project";if(mode==4)e["configRevision"]="retired-revision";e["incidentId"]=P::incident(e);
    const auto batch=protocolBatchFixture({e},"instance-1",mode==3?"8":"7");QVERIFY(client.write(frame(P::bytes(batch)))>0);
    if(mode==1||mode==2||mode==3){QTRY_COMPARE_WITH_TIMEOUT(client.state(),QAbstractSocket::UnconnectedState,3000);QCOMPARE(count,0);return;}
    QTRY_COMPARE(count,1);QTest::qWait(30);buffer+=client.readAll();QVERIFY(buffer.isEmpty()); // No memory admission ACK.
    auto changed=batch;changed["events"]=QJsonArray{protocolEventFixture()};QVERIFY(!session->completeProtocolEventInput(changed,true));
    QVERIFY(session->completeProtocolEventInput(batch,false));auto retry=QJsonDocument::fromJson(takeFrame(&client,&buffer)).object();auto expected=P::acknowledgement(batch);expected["status"]="retry";QCOMPARE(retry,expected);
    QVERIFY(client.write(frame(P::bytes(batch)))>0);QTRY_COMPARE(count,2);QVERIFY(session->completeProtocolEventInput(batch,true));QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&buffer)).object(),P::acknowledgement(batch));
    QVERIFY(!session->completeProtocolEventInput(batch,true));session->revoke();QVERIFY(!session->completeProtocolEventInput(batch,true));
}

void TestForwardTlsSession::partitionedChannelObservationsRequireExactPublishedChannels_data(){
    QTest::addColumn<int>("networkMode");QTest::newRow("legacy")<<0;QTest::newRow("negotiated-network")<<1;QTest::newRow("unsolicited-network")<<2;
}
void TestForwardTlsSession::partitionedChannelObservationsRequireExactPublishedChannels()
{
    QFETCH(int,networkMode);
    const auto clientCert=cert(m_directory.path(),QStringLiteral("client"));
    const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost,0,configuration(m_directory.path(),"localhost",{clientCert})));
    QPointer<ForwardTlsSession> session;int received=0;
    QObject::connect(&server,&QtTlsFrameServer::peerConnected,&server,[&](auto *connection){
        session=new ForwardTlsSession(connection,[fingerprint,networkMode](QByteArrayView actual)->std::optional<TrustedForwardPeer>{
            if(actual!=fingerprint)return std::nullopt;
            auto peer=trustedPeer();peer.trustedConfigRevisions["project-a"]="revision-3";
            peer.supportedOptionalCapabilities={"channelStateV1","forwardingStateV1"};
            if(networkMode==1)peer.supportedOptionalCapabilities.insert("networkDiagnosticsV1");
            peer.publishedChannelBindings.insert("project-a",{"channel-1"});return peer;
        },7,&server);
        QObject::connect(session,&ForwardTlsSession::channelStatesReceived,&server,[&](const QJsonObject &,quint32){++received;});
    });
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",server.serverPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();
    caps.append("capabilityNegotiationV1");caps.append("channelStateV1");caps.append("forwardingStateV1");h["capabilities"]=caps;
    if(networkMode==1){caps.append("networkDiagnosticsV1");h["capabilities"]=caps;}
    QVERIFY(client.write(frame(QJsonDocument(h).toJson(QJsonDocument::Compact)))>0);
    QByteArray buffer;QVERIFY(!takeFrame(&client,&buffer).isEmpty());QTRY_VERIFY(session&&session->welcome());
    auto request=QJsonDocument::fromJson(takeFrame(&client,&buffer)).object();
    QCOMPARE(request["messageType"],QJsonValue("ChannelStateRequest"));
    const auto reply=[&](QJsonObject value,const QString &channel,int sequence){
        value["messageType"]="ChannelStateBatch";value["sequence"]=QString::number(sequence);
        value["sampledTime"]=PowerComm::ForwardWire::instant(QDateTime::currentDateTimeUtc());
        value["channels"]=QJsonArray{QJsonObject{{"channelId",channel},{"generation","1"},{"state","running"}}};
        if(networkMode){
            auto row=value["channels"].toArray()[0].toObject();
            for(const auto key:{"receivedPoints","submittedRequests","completedRequests","failedRequests"})row[key]="0";
            row["queuedRequests"]=0;row["lastReceiveTime"]=QJsonValue::Null;row["lastSubmitTime"]=QJsonValue::Null;row["udp"]=QJsonValue::Null;
            row["network"]=QJsonObject{{"protocol","iec104"},{"role","client"},{"receivedBytes","0"},{"sentBytes","0"},{"reconnectCount","0"},
                {"errorCount","0"},{"timedOutRequests","0"},{"cancelledRequests","0"},{"droppedRequests","0"},{"inFlightRequests",0},{"lastErrorCode","none"}};
            value["runtimeStatistics"]=QJsonArray{row};
        }
        return client.write(frame(QJsonDocument(value).toJson(QJsonDocument::Compact)))>0;
    };
    QVERIFY(reply(request,"channel-1",1));
    if(networkMode==2){QTRY_COMPARE_WITH_TIMEOUT(client.state(),QAbstractSocket::UnconnectedState,3000);QCOMPARE(received,0);return;}
    QTRY_COMPARE_WITH_TIMEOUT(received,1,3000);
    request=QJsonDocument::fromJson(takeFrame(&client,&buffer)).object();
    QCOMPARE(request["messageType"],QJsonValue("ChannelStateRequest"));
    QVERIFY(reply(request,"untrusted-channel",2));
    QTRY_COMPARE_WITH_TIMEOUT(client.state(),QAbstractSocket::UnconnectedState,3000);
    QCOMPARE(received,1);
}

void TestForwardTlsSession::monoAnchorWaitsForExactDurablePrefix_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("anchor-before-raw-prefix-and-boundary-before-anchor-commit")<<0;
    QTest::newRow("committed-prefix-before-anchor")<<1;
    QTest::newRow("other-stream-cannot-release-anchor")<<2;
    QTest::newRow("other-capture-cannot-release-anchor")<<3;
    QTest::newRow("other-monotonic-epoch-cannot-release-anchor")<<4;
    QTest::newRow("schema1-receipt-cannot-release-mono-anchor")<<5;
    QTest::newRow("cumulative-commit-releases-only-durable-schema2-prefix")<<6;
}

void TestForwardTlsSession::monoAnchorWaitsForExactDurablePrefix()
{
    QFETCH(int,mode);namespace R=PowerComm::ForwardWire::Recovery;
    const auto clientCert=cert(m_directory.path(),QStringLiteral("client"));
    const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost,0,configuration(m_directory.path(),"localhost",{clientCert})));
    QPointer<ForwardTlsSession> session;int anchors=0,boundaries=0,batches=0;
    const QSet<QString> capabilities{"recoveryObservationTransportV2","alarmRecoveryAnchorV1","recoveryObservationsV1","recoveryObservationsV2","recoveryObservationBoundariesV1","channelStateV1"};
    auto partition=std::make_shared<powercommscada::realtime::PointPartitionStore>();
    QObject::connect(&server,&QtTlsFrameServer::peerConnected,&server,[&](auto *connection){
        session=new ForwardTlsSession(connection,[fingerprint,capabilities,partition](QByteArrayView actual)->std::optional<TrustedForwardPeer>{
            if(actual!=fingerprint)return std::nullopt;auto peer=trustedPeer();peer.supportedOptionalCapabilities=capabilities;
            peer.trustedConfigRevisions["project-a"]="revision-3";
            peer.publishedPointBindings.insert("project-a",{{"point-1",{"binding-1","channel-1","iec104","singlePoint"}}});
            peer.pointPartitions.insert("project-a",partition);
            return peer;
        },7,&server);
        QObject::connect(session,&ForwardTlsSession::alarmAnchorReceived,&server,[&]{++anchors;});
        QObject::connect(session,&ForwardTlsSession::recoveryObservationBoundaryReceived,&server,[&]{++boundaries;});
        QObject::connect(session,&ForwardTlsSession::recoveryObservationBatchReceived,&server,[&]{++batches;});
    });
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",server.serverPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();caps.append("capabilityNegotiationV1");for(const auto &cap:capabilities)caps.append(cap);h["capabilities"]=caps;auto kinds=h["supportedValueKinds"].toArray();kinds.append("singlePoint");h["supportedValueKinds"]=kinds;
    const auto send=[&](const QJsonObject &object){return client.write(frame(R::encode(object)))>0;};
    QVERIFY(send(h));QByteArray buffer;QVERIFY(!takeFrame(&client,&buffer).isEmpty());QTRY_VERIFY(session&&session->welcome());
    QVERIFY(session->welcome()->negotiatedCapabilities.contains("recoveryObservationsV2"));
    int channelSequence=0;
    const auto nextFrame=[&]{for(int i=0;i<10;++i){auto object=QJsonDocument::fromJson(takeFrame(&client,&buffer)).object();if(object["messageType"]!=QJsonValue("ChannelStateRequest"))return object;
        object["messageType"]="ChannelStateBatch";object["sequence"]=QString::number(++channelSequence);object["sampledTime"]=PowerComm::ForwardWire::instant(QDateTime::currentDateTimeUtc());object["channels"]=QJsonArray{QJsonObject{{"channelId","channel-1"},{"generation","1"},{"state","running"}}};if(!PowerComm::ForwardWire::validChannelStateBatch(object)||!send(object))return QJsonObject{};}return QJsonObject{};};
    const auto snapshot=pointSnapshotFixture();const auto &digest=snapshot.chunksSha256;
    for(const auto &object:snapshot.frames)QVERIFY(send(object));
    QTRY_VERIFY(session->pointSnapshot(u"project-a"));QCOMPARE(nextFrame()["messageType"],QJsonValue("DataAck"));
    const QJsonObject context{{"projectId","project-a"},{"nodeId","node-1"},{"configRevision","revision-3"},{"captureId","capture-2"},{"monotonicEpoch","epoch-2"}};
    const QJsonObject cursor{{"streamId","raw-stream"},{"context",context},{"nextSequence","3"},{"lastStoreSequence","1"},{"storeThroughSequence","1"},{"monotonicNanos","100"}};
    AlarmRecoveryAnchor anchor;anchor.anchorId="anchor-1";anchor.identity={"project-a","node-1","instance-1","revision-3","point-stream"};anchor.sessionEpoch=7;anchor.snapshotId="snapshot-1";anchor.pointNextSequence=1;anchor.chunksSha256=digest;anchor.eventStreamId="event-stream";anchor.eventReplayFrom=anchor.eventNextSequence=1;anchor.captureId="capture-2";anchor.observationCursor=cursor;anchor.observationBoundaryId="boundary-1";
    QVERIFY(AlarmRecoveryAnchorCodec::validate(anchor));
    const auto raw=[&](int variant,bool last){auto c=context;QString stream="raw-stream";if(variant==2)stream="other-stream";if(variant==3)c["captureId"]="other-capture";if(variant==4)c["monotonicEpoch"]="other-epoch";
        QJsonObject record{{"schemaVersion",variant==5?1:2},{"streamId",stream},{"sequence",last?"2":"1"},{"context",c},{"kind","gap"},{"storeSequence",last?"1":"0"},{"monotonicNanos",last?"100":"0"},{"point",QJsonValue::Null},{"reason",last?"captureStopped":"captureStarted"}};
        if(variant!=5)record["fence"]=QJsonValue::Null;
        if(last&&variant!=5){record["kind"]="clockFence";record["reason"]="";record["fence"]=QJsonObject{{"schemaVersion",1},{"observedTime",QJsonObject{{"seconds","123"},{"nanos",0}}},{"previousSequence","0"},{"previousMonotonicNanos","0"},{"nodeState","running"},{"sources",QJsonArray{QJsonObject{{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"lastRawSequence","0"},{"lastStoreSequence","0"},{"lastMonotonicNanos","0"},{"validity","baseline"}}}},{"channels",QJsonArray{QJsonObject{{"channelId","channel-1"},{"generation","1"},{"state","running"}}}}};}
        QJsonObject batch{{"protocolVersion","1"},{"schemaVersion",variant==5?1:2},{"messageType","RecoveryObservationBatch"},{"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-3"},{"sessionEpoch","7"},{"streamId",stream},{"records",QJsonArray{record}}};return batch;};
    const auto durable=[&](int variant,bool last){const auto batch=raw(variant,last);if(!R::batch(batch)||!send(batch))return false;const int expected=batches+1;for(int i=0;i<100&&batches!=expected;++i)QTest::qWait(5);if(batches!=expected||!session||!session->completeRecoveryObservationInput("durable-checkpoint",last?3:2))return false;return nextFrame()["messageType"]==QJsonValue("RecoveryObservationAck");};
    if(mode==1){QVERIFY(durable(0,false));QVERIFY(durable(0,true));}
    QVERIFY(send(AlarmRecoveryAnchorCodec::json(anchor)));QTest::qWait(80);QVERIFY(session);QCOMPARE(anchors,mode==1?1:0);
    QJsonObject boundary{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","RecoveryObservationBoundary"},{"boundaryId","boundary-1"},{"anchorId","anchor-1"},{"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-3"},{"sessionEpoch","7"},{"pointStreamId","point-stream"},{"snapshotId","snapshot-1"},{"snapshotChunksSha256",QString::fromLatin1(digest.toHex())},{"cursor",cursor}};
    QVERIFY(R::boundary(boundary));QVERIFY(send(boundary));QTest::qWait(80);QVERIFY(session);QCOMPARE(boundaries,0);QVERIFY(!session->completeRecoveryObservationBoundary(u"boundary-1"));
    if(mode==6){
        QVERIFY(send(raw(0,false)));QVERIFY(send(raw(0,true)));QTRY_COMPARE(batches,2);QCOMPARE(anchors,0);
        QVERIFY(!session->completeAlarmAnchor(u"project-a",u"anchor-1"));QVERIFY(!session->completeRecoveryObservationInput("uncommitted",4));
        QVERIFY(session->completeRecoveryObservationInput("durable-group",3));
        QCOMPARE(nextFrame()["messageType"],QJsonValue("RecoveryObservationAck"));QCOMPARE(anchors,1);
    }
    else if(mode!=1){QVERIFY(!session->completeAlarmAnchor(u"project-a",u"anchor-1"));if(mode>=2){QVERIFY(durable(mode,false));QVERIFY(durable(mode,true));QCOMPARE(anchors,0);}QVERIFY(durable(0,false));QCOMPARE(anchors,0);QVERIFY(durable(0,true));QCOMPARE(anchors,1);}
    QCOMPARE(boundaries,0);QVERIFY(session->completeAlarmAnchor(u"project-a",u"anchor-1"));QCOMPARE(boundaries,1);
    QCOMPARE(nextFrame()["messageType"],QJsonValue("AlarmRecoveryAnchorAck"));
    QVERIFY(session->completeRecoveryObservationBoundary(u"boundary-1"));QCOMPARE(nextFrame()["messageType"],QJsonValue("RecoveryObservationBoundaryAck"));
    QCOMPARE(anchors,1);QVERIFY(session);client.disconnectFromHost();
}

void TestForwardTlsSession::rawDurableAckPreservesPublicationReplyChannel_data()
{
    QTest::addColumn<int>("publicationStage");
    QTest::addColumn<int>("rejection");
    QTest::addColumn<bool>("early");
    QTest::addColumn<QString>("preview");
    const QStringList stages{"preparing", "prepared", "activating"};
    const QStringList outcomes{"original-applied-received", "wrong-wire-revision",
                               "wrong-session", "overlapping-second-batch"};
    for (int stage = 0; stage < stages.size(); ++stage)
        for (int outcome = 0; outcome < outcomes.size(); ++outcome)
            QTest::newRow(qPrintable(stages[stage] + u'-' + outcomes[outcome]))
                << stage << outcome << false << QString{};
    QTest::newRow("display-during-held-raw-then-full-boundary") << 0 << 0 << true << QString{};
    for (const char *scenario : {"online-held", "online-crossed", "online-unsolicited", "online-divergent", "online-overdue",
                                 "online-early-business", "online-no-preview", "online-unnegotiated"})
        QTest::newRow(scenario) << 0 << 0 << false << QString(scenario);
    QTest::newRow("online-after-handoff") << 0 << 0 << true << QString("online-held");
    for (const char *scenario : {"exact", "unnegotiated", "wrong-generation", "early-business",
                                 "divergent", "timeout", "overdue", "wrong-stream", "gap"})
        QTest::newRow(qPrintable(QStringLiteral("preview-") + scenario)) << 0 << 0 << true << QString(scenario);
}

void TestForwardTlsSession::rawDurableAckPreservesPublicationReplyChannel()
{
    QFETCH(int, publicationStage);
    QFETCH(int, rejection);
    QFETCH(bool, early);
    QFETCH(QString, preview);
    const bool online = preview.startsWith("online-");
    bool pressure = online && preview != "online-unsolicited";
    namespace R = PowerComm::ForwardWire::Recovery;
    const auto clientCertificate = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(
        clientCertificate.toDer(), QCryptographicHash::Sha256).toHex();
    QSet<QString> capabilities{"recoveryObservationTransportV2","recoveryObservationsV1", "recoveryObservationsV2",
        "recoveryObservationBoundariesV1", "alarmRecoveryAnchorV1", "channelStateV1"};
    if (online || early) capabilities.insert("recoveryPointDisplayV1");
    if (online) capabilities.insert("pointAckPreviewV1");
    if (!preview.isEmpty() && preview != "unnegotiated") {
        if (preview != "online-unnegotiated") capabilities.insert("recoveryPointPreviewV1");
        capabilities.insert("publicationQuiesceV1");
    }
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), "localhost", {clientCertificate})));
    QPointer<ForwardTlsSession> session;
    QVector<QJsonObject> batches;
    std::unique_ptr<QSignalSpy> batchSignals;
    QVector<ForwardConfigPhase> results;
    int anchors = 0, boundaries = 0, pressureChecks = 0;
    const auto partition = std::make_shared<powercommscada::realtime::PointPartitionStore>();
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
        [&](auto *connection) {
            session = new ForwardTlsSession(connection,
                [fingerprint, capabilities, partition](QByteArrayView actual)
                    -> std::optional<TrustedForwardPeer> {
                    if (actual != fingerprint) return std::nullopt;
                    auto peer = trustedPeer();
                    peer.supportedOptionalCapabilities = capabilities;
                    peer.trustedConfigRevisions["project-a"] = "revision-3";
                    peer.publishedPointBindings.insert("project-a",
                        {{"point-1", {"binding-1", "channel-1", "iec104", "singlePoint"}}});
                    peer.pointPartitions.insert("project-a", partition);
                    return peer;
                }, 7, &server);
            if (early || online) QVERIFY(session->setPointAckPressure([&](bool) {
                ++pressureChecks;
                return online ? pressure : preview.isEmpty();
            }));
            batchSignals=std::make_unique<QSignalSpy>(session,&ForwardTlsSession::recoveryObservationBatchReceived);
            QObject::connect(session, &ForwardTlsSession::recoveryObservationBatchReceived,
                &server, [&](const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch,qsizetype wireBytes) {
                    QVERIFY(batchSignals->isValid());QVERIFY(!batchSignals->isEmpty());
                    const auto &arguments=batchSignals->last();
                    const auto *observed=get_if<PowerComm::ForwardWire::Recovery::ValidatedBatch>(&arguments[0]);
                    QVERIFY(observed);QCOMPARE(observed->object(),batch.object());QCOMPARE(arguments[1].toLongLong(),wireBytes);
                    QCOMPARE(batch.encodedSize(),PowerComm::ForwardWire::Recovery::encode(batch.object()).size());
                    QVERIFY(wireBytes>=batch.encodedSize());
                    batches.append(batch.object());
                    // Deliberately leave the durable SQL completion pending.
                });
            QObject::connect(session, &ForwardTlsSession::configResultReceived,
                &server, [&](const ForwardConfigResult &result) {
                    results.append(result.phase);
                });
            QObject::connect(session, &ForwardTlsSession::alarmAnchorReceived,
                &server, [&] { ++anchors; });
            QObject::connect(session, &ForwardTlsSession::recoveryObservationBoundaryReceived,
                &server, [&] { ++boundaries; });
        });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client",
        {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    const auto send = [&](const QJsonObject &object) {
        const auto bytes = frame(R::encode(object));
        return client.write(bytes) == bytes.size();
    };
    auto greeting = QJsonDocument::fromJson(hello()).object();
    auto offered = greeting["capabilities"].toArray();
    offered.append("capabilityNegotiationV1");
    offered.append("configReplace");
    for (const auto &capability : capabilities) offered.append(capability);
    greeting["capabilities"] = offered;
    auto kinds = greeting["supportedValueKinds"].toArray();
    kinds.append("singlePoint"); greeting["supportedValueKinds"] = kinds;
    QVERIFY(send(greeting));
    QByteArray received;
    int channelSequence = 0;
    const auto nextFrame = [&] {
        for (int attempt = 0; attempt < 16; ++attempt) {
            auto object = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
            if (object["messageType"] != QJsonValue("ChannelStateRequest")) return object;
            object["messageType"] = "ChannelStateBatch";
            object["sequence"] = QString::number(++channelSequence);
            object["sampledTime"] = PowerComm::ForwardWire::instant(QDateTime::currentDateTimeUtc());
            object["channels"] = QJsonArray{QJsonObject{{"channelId", "channel-1"},
                {"generation", "1"}, {"state", "running"}}};
            if (!PowerComm::ForwardWire::validChannelStateBatch(object) || !send(object))
                return QJsonObject{};
        }
        return QJsonObject{};
    };
    QCOMPARE(nextFrame()["messageType"], QJsonValue("ForwardWelcome"));
    QTRY_VERIFY(session && session->welcome());
    QVERIFY(session->welcome()->negotiatedCapabilities.contains("recoveryObservationsV1"));
    QVERIFY(session->welcome()->negotiatedCapabilities.contains("recoveryObservationsV2"));
    QVERIFY(session->publicationRecoveryPending(u"project-a"));

    const auto raw = [](const QString &stream, const QString &capture,
                        const QString &recordRevision) {
        const QJsonObject context{{"projectId", "project-a"}, {"nodeId", "node-1"},
            {"configRevision", recordRevision}, {"captureId", capture},
            {"monotonicEpoch", capture + "-epoch"}};
        const QJsonObject record{{"schemaVersion", 2}, {"streamId", stream},
            {"sequence", "1"}, {"context", context}, {"kind", "gap"},
            {"storeSequence", "0"}, {"monotonicNanos", "0"},
            {"point", QJsonValue::Null}, {"reason", "captureStarted"},
            {"fence", QJsonValue::Null}};
        return QJsonObject{{"protocolVersion", "1"}, {"schemaVersion", 2},
            {"messageType", "RecoveryObservationBatch"}, {"projectId", "project-a"},
            {"nodeId", "node-1"}, {"instanceId", "instance-1"},
            {"configRevision", "revision-3"}, {"sessionEpoch", "7"},
            {"streamId", stream}, {"records", QJsonArray{record}}};
    };
    const auto prefix = raw("prefix-stream", "capture-prefix", "revision-3");
    QVERIFY(R::batch(prefix));
    if (early) {
        QVERIFY(session->welcome()->negotiatedCapabilities.contains("recoveryPointDisplayV1"));
        QVERIFY(send(prefix));
        QTRY_COMPARE(batches.size(), 1);
        const auto display = pointSnapshotFixture(true);
        for (const auto &object : display.frames) QVERIFY(send(object));
        const auto first = nextFrame();
        QCOMPARE(first["messageType"], QJsonValue("DataAck"));
        QCOMPARE(first["level"], QJsonValue("received"));
        QCOMPARE(first["streamId"], QJsonValue("display-stream"));
        QCOMPARE(first["nextSequence"], QJsonValue("1"));
        QVERIFY(session->pointDisplayOnly(u"project-a"));
        auto batch = display.frames[1];
        auto update = batch.take("points").toArray().first().toObject();
        batch.remove("snapshotId");
        batch.remove("chunkIndex");
        batch["messageType"] = "PointUpdateBatch";
        update["sequence"] = "1";
        batch["updates"] = QJsonArray{update};
        QVERIFY(send(batch));
        const auto ack = nextFrame();
        QCOMPARE(ack["messageType"], QJsonValue("DataAck"));
        QCOMPARE(ack["level"], QJsonValue("received"));
        QCOMPARE(ack["streamId"], QJsonValue("display-stream"));
        QCOMPARE(ack["nextSequence"], QJsonValue("2"));
        QCOMPARE(pressureChecks, 0);
        QVERIFY(session->publicationRecoveryPending(u"project-a"));
        QCOMPARE(session->pointView(u"project-a").nextSequence(), quint64(2));
        QVERIFY(!session->pointSnapshot(u"project-a"));
        QVERIFY(!partition->readView());
        QCOMPARE(anchors, 0);
        QCOMPARE(boundaries, 0);
    }
    // Complete the real V2 prerequisite: a current point snapshot and an exact
    // durable raw prefix, followed by its anchor and observation boundary.
    const auto snapshot = pointSnapshotFixture();
    for (const auto &object : snapshot.frames) QVERIFY(send(object));
    QTRY_VERIFY(session->pointSnapshot(u"project-a"));
    const auto snapshotAck = nextFrame();
    QCOMPARE(snapshotAck["messageType"], QJsonValue("DataAck"));
    QCOMPARE(snapshotAck["streamId"], QJsonValue("point-stream"));
    QCOMPARE(snapshotAck["nextSequence"], QJsonValue("1"));
    QVERIFY(!session->pointDisplayOnly(u"project-a"));
    QVERIFY(session->publicationRecoveryPending(u"project-a"));
    if (!early) QVERIFY(send(prefix));
    QTRY_COMPARE(batches.size(), 1);
    QVERIFY(session->completeRecoveryObservationInput("prefix-durable", 2));
    QCOMPARE(nextFrame(), R::receipt(prefix, "prefix-durable", 2));
    const auto context = prefix["records"].toArray().first().toObject()["context"].toObject();
    const QJsonObject cursor{{"streamId", "prefix-stream"}, {"context", context},
        {"nextSequence", "2"}, {"lastStoreSequence", "0"},
        {"storeThroughSequence", "0"}, {"monotonicNanos", "0"}};
    AlarmRecoveryAnchor anchor;
    anchor.anchorId = "publication-anchor";
    anchor.identity = {"project-a", "node-1", "instance-1", "revision-3", "point-stream"};
    anchor.sessionEpoch = 7; anchor.snapshotId = "snapshot-1";
    anchor.pointNextSequence = 1; anchor.chunksSha256 = snapshot.chunksSha256;
    anchor.eventStreamId = "event-stream"; anchor.eventReplayFrom = anchor.eventNextSequence = 1;
    anchor.captureId = "capture-prefix"; anchor.observationCursor = cursor;
    anchor.observationBoundaryId = "publication-boundary";
    QVERIFY(AlarmRecoveryAnchorCodec::validate(anchor));
    QVERIFY(send(AlarmRecoveryAnchorCodec::json(anchor)));
    QTRY_COMPARE(anchors, 1);
    QVERIFY(session->completeAlarmAnchor(u"project-a", u"publication-anchor"));
    QCOMPARE(nextFrame()["messageType"], QJsonValue("AlarmRecoveryAnchorAck"));
    const QJsonObject boundary{{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "RecoveryObservationBoundary"}, {"boundaryId", "publication-boundary"},
        {"anchorId", "publication-anchor"}, {"projectId", "project-a"}, {"nodeId", "node-1"},
        {"instanceId", "instance-1"}, {"configRevision", "revision-3"}, {"sessionEpoch", "7"},
        {"pointStreamId", "point-stream"}, {"snapshotId", "snapshot-1"},
        {"snapshotChunksSha256", QString::fromLatin1(snapshot.chunksSha256.toHex())},
        {"cursor", cursor}};
    QVERIFY(R::boundary(boundary)); QVERIFY(send(boundary));
    QTRY_COMPARE(boundaries, 1);
    int shown = 0, consumed = 0;
    connect(session, &ForwardTlsSession::pointPreviewApplied, &client, [&](const auto &) { ++shown; });
    connect(session, &ForwardTlsSession::pointBatchApplied, &client, [&](const auto &) { ++consumed; });
    const auto increment = [&](int sequence, bool previewFrame, bool value = true) {
        auto batch = snapshot.frames[1];
        auto update = batch.take("points").toArray().first().toObject();
        batch.remove("snapshotId");
        batch.remove("chunkIndex");
        batch["messageType"] = previewFrame ? "PointPreviewBatch" : "PointUpdateBatch";
        if (preview == "wrong-stream") batch["streamId"] = "display-stream";
        if (preview == "wrong-generation") update["sourceGeneration"] = "2";
        update["sequence"] = QString::number(sequence);
        update["value"] = QJsonObject{{"kind", "singlePoint"}, {"value", value}};
        batch["updates"] = QJsonArray{update};
        return batch;
    };
    if (!online && !preview.isEmpty()) {
        QVERIFY(send(increment(preview == "gap" ? 2 : 1, preview != "early-business")));
        if (preview != "exact" && preview != "divergent" && preview != "timeout" && preview != "overdue") {
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(shown, 0);
            QCOMPARE(consumed, 0);
            return;
        }
        QTRY_COMPARE(shown, 1);
        QCOMPARE(session->handoffPreview(u"project-a").nextSequence(), quint64(2));
        QCOMPARE(session->pointView(u"project-a").nextSequence(), quint64(1));
        QCOMPARE(partition->readView().nextSequence(), quint64(1));
        QCOMPARE(consumed, 0);
        QCOMPARE(pressureChecks, 0);
        auto *deadline = session->findChild<QTimer *>("recoveryDisplayTransferDeadline");
        QVERIFY(deadline && deadline->isActive());
        QCOMPARE(deadline->interval(), 30000);
        if (preview == "timeout" || preview == "overdue") {
            deadline->start(5);
            if (preview == "overdue") {
                QTest::qSleep(20); // Keep the queued timeout from running.
                QVERIFY(deadline->isActive());
                const auto stale = session->handoffPreview(u"project-a");
                QVERIFY(stale);
                QCOMPARE(stale.availability(), powercommscada::realtime::PartitionAvailability::Stale);
                QCOMPARE(stale.nextSequence(), quint64(2));
            }
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(consumed, 0);
            return;
        }
        QVERIFY(send(increment(2, true)));
        QTRY_COMPARE(shown, 2);
    }
    QVERIFY(session->completeRecoveryObservationBoundary(u"publication-boundary"));
    QCOMPARE(nextFrame()["messageType"], QJsonValue("RecoveryObservationBoundaryAck"));
    PrepareForwardConfig prepare;
    prepare.context = {"project-a", "node-1", "instance-1", 7,
        "publication-1", "revision-4",
        QCryptographicHash::hash(QByteArrayLiteral("{}"), QCryptographicHash::Sha256).toHex()};
    prepare.initiatedBy = "user-1";
    prepare.expectedActualRevision = "revision-3";
    prepare.projectModelJson = QByteArrayLiteral("{}");
    prepare.requiredCapabilities.insert("configReplace");
    if (online) {
        QCOMPARE(session->welcome()->negotiatedCapabilities.contains("pointAckPreviewV1"),
                 preview != "online-unnegotiated");
        QVERIFY(!session->publicationRecoveryPending(u"project-a"));
        QVERIFY(send(increment(1, false)));
        QTRY_COMPARE(consumed, 1);
        const auto notice = [&](int next) {
            return QJsonObject{{"protocolVersion", "1"}, {"schemaVersion", 1},
                {"messageType", "PointAckDeferred"}, {"projectId", "project-a"},
                {"nodeId", "node-1"}, {"instanceId", "instance-1"}, {"sessionEpoch", "7"},
                {"configRevision", "revision-3"}, {"streamId", "point-stream"},
                {"nextSequence", QString::number(next)}};
        };
        if (preview == "online-unsolicited" || preview == "online-unnegotiated") {
            if (pressure) {
                QTRY_VERIFY(pressureChecks > 1);
                pressure = false;
            }
            QCOMPARE(nextFrame()["messageType"], QJsonValue("DataAck"));
            QVERIFY(send(increment(2, true)));
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(shown, 0);
            return;
        }
        QCOMPARE(nextFrame(), notice(2));
        QVERIFY(!session->sendPrepare(prepare));
        QVERIFY(!session->canQuiescePublication());
        if (preview == "online-early-business") {
            QVERIFY(send(increment(2, false)));
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(consumed, 1);
            return;
        }
        if (preview == "online-crossed" || preview == "online-no-preview") {
            pressure = false;
            QCOMPARE(nextFrame()["nextSequence"], QJsonValue("2"));
        }
        if (preview == "online-no-preview") {
            QVERIFY(send(increment(2, false)));
            QCOMPARE(nextFrame()["nextSequence"], QJsonValue("3"));
            QVERIFY(send(increment(3, true))); // The unused permission expired.
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(shown, 0);
            QCOMPARE(consumed, 2);
            return;
        }
        const auto second = increment(2, true, false);
        QVERIFY(send(second));
        QTRY_COMPARE(shown, 1);
        QCOMPARE(session->handoffPreview(u"project-a").nextSequence(), quint64(3));
        QCOMPARE(partition->readView().nextSequence(), quint64(2));
        QCOMPARE(consumed, 1);
        QVERIFY(session->publicationRecoveryPending(u"project-a"));
        if (preview == "online-overdue") {
            QTest::qSleep(8100); // Neither timeout callback has run yet.
            const auto stale = session->handoffPreview(u"project-a");
            QVERIFY(stale);
            QCOMPARE(stale.availability(), powercommscada::realtime::PartitionAvailability::Stale);
            QCOMPARE(stale.nextSequence(), quint64(3));
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(consumed, 1);
            return;
        }
        if (pressure) {
            QTRY_VERIFY(pressureChecks > 1);
            pressure = false;
            const auto ack = nextFrame();
            QCOMPARE(ack["messageType"], QJsonValue("DataAck"));
            QCOMPARE(ack["nextSequence"], QJsonValue("2")); // Never acknowledge the preview.
        }
        QVERIFY(send(increment(2, false, preview == "online-divergent")));
        if (preview == "online-divergent") {
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(consumed, 1);
            return;
        }
        QCOMPARE(nextFrame()["nextSequence"], QJsonValue("3"));
        QVERIFY(!session->handoffPreview(u"project-a"));
        QCOMPARE(consumed, 2);
        QVERIFY(!session->publicationRecoveryPending(u"project-a"));

        // A second pressure episode gets its own watermark but shares one
        // per-project timer. Old grants cannot start a third episode.
        pressure = true;
        QVERIFY(send(increment(3, false)));
        QCOMPARE(nextFrame(), notice(4));
        QVERIFY(send(increment(4, true)));
        QTRY_COMPARE(shown, 2);
        const auto timers = session->findChildren<QTimer *>("recoveryDisplayTransferDeadline");
        QCOMPARE(timers.size(), 1);
        QVERIFY(timers.first()->isActive());
        QCOMPARE(timers.first()->interval(), 30000);
        QCOMPARE(consumed, 3);
        pressure = false;
        QCOMPARE(nextFrame()["nextSequence"], QJsonValue("4"));
        QVERIFY(send(increment(4, false)));
        QCOMPARE(nextFrame()["nextSequence"], QJsonValue("5"));
        QVERIFY(!timers.first()->isActive());
        QCOMPARE(consumed, 4);
        QVERIFY(send(increment(5, true)));
        QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(shown, 2);
        return;
    }
    QCOMPARE(session->publicationRecoveryPending(u"project-a"), !preview.isEmpty());
    if (!preview.isEmpty()) {
        QVERIFY(!session->canQuiescePublication());
        QVERIFY(!session->sendPrepare(prepare));
        QVERIFY(send(increment(1, false, preview != "divergent")));
        if (preview == "divergent") {
            QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(consumed, 0);
            return;
        }
        QCOMPARE(nextFrame()["nextSequence"], QJsonValue("2"));
        QCOMPARE(consumed, 1);
        QVERIFY(session->publicationRecoveryPending(u"project-a"));
        QVERIFY(!session->sendPrepare(prepare));
        QCOMPARE(session->handoffPreview(u"project-a").nextSequence(), quint64(3));
        QCOMPARE(session->pointView(u"project-a").nextSequence(), quint64(2));
        QVERIFY(send(increment(3, true)));
        QTRY_COMPARE(shown, 3);
        for (int n : {2, 3}) {
            QVERIFY(send(increment(n, false)));
            QCOMPARE(nextFrame()["nextSequence"], QJsonValue(QString::number(n + 1)));
            QCOMPARE(consumed, n);
        }
        QVERIFY(!session->handoffPreview(u"project-a"));
        QVERIFY(!session->publicationRecoveryPending(u"project-a"));
        QVERIFY(session->canQuiescePublication());
        QCOMPARE(session->pointView(u"project-a").nextSequence(), quint64(4));
        QVERIFY(!session->findChild<QTimer *>("recoveryDisplayTransferDeadline")->isActive());
        QVERIFY(send(increment(4, true)));
        QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(shown, 3);
        QCOMPARE(consumed, 3);
        return;
    }
    batches.clear();
    const auto held = raw("held-stream", "capture-current", "revision-3");
    QVERIFY(R::batch(held));
    QVERIFY(send(held));
    QTRY_COMPARE(batches.size(), 1);
    QCOMPARE(batches.last(), held);
    QTest::qWait(20);
    received += client.readAll();
    QVERIFY(received.isEmpty()); // No receipt before the real durable completion.

    QVERIFY(session->sendPrepare(prepare));
    QCOMPARE(nextFrame()["messageType"], QJsonValue("PrepareConfig"));
    const auto prepared = QJsonDocument::fromJson(fixture("config-result-prepared")).object();
    QVERIFY(!prepared.isEmpty());
    if (publicationStage >= 1) {
        QVERIFY(send(prepared));
        QTRY_COMPARE(results.size(), 1);
        QCOMPARE(results.last(), ForwardConfigPhase::Prepared);
    }
    if (publicationStage == 2) {
        QVERIFY(session->sendActivate(prepare.context));
        QCOMPARE(nextFrame()["messageType"], QJsonValue("ActivateConfig"));
    }

    QVERIFY(!session->completeRecoveryObservationInput("wrong-next", 3));
    QVERIFY(!session->completeRecoveryObservationInput({}, 2));
    QVERIFY(session->completeRecoveryObservationInput("held-durable-checkpoint", 2));
    QCOMPARE(nextFrame(), R::receipt(held, "held-durable-checkpoint", 2));
    QVERIFY(!session->completeRecoveryObservationInput("duplicate-checkpoint", 2));

    // The wire remains the currently trusted revision. Historical record context
    // is archive input, while another current capture is independent live input.
    const QVector<QJsonObject> further{
        raw("archive-stream", "capture-old", "revision-2"),
        raw("current-stream", "capture-new", "revision-3")};
    for (int index = 0; index < further.size(); ++index) {
        const auto &batch = further[index];
        QVERIFY(R::batch(batch));
        QVERIFY(send(batch));
        QTRY_COMPARE(batches.size(), index + 2);
        QCOMPARE(batches.last(), batch);
        const auto checkpoint = QStringLiteral("next-durable-%1").arg(index);
        QVERIFY(!session->completeRecoveryObservationInput(checkpoint, 3));
        QVERIFY(session->completeRecoveryObservationInput(checkpoint, 2));
        QCOMPARE(nextFrame(), R::receipt(batch, checkpoint, 2));
        QVERIFY(!session->completeRecoveryObservationInput(checkpoint, 2));
    }

    if (rejection != 0) {
        auto invalid = raw("rejected-stream", "capture-rejected", "revision-3");
        if (rejection == 1) invalid["configRevision"] = "revision-untrusted";
        if (rejection == 2) invalid["sessionEpoch"] = "8";
        QVERIFY(R::batch(invalid));
        if (rejection == 3) {
            QVERIFY(send(invalid));
            QTRY_COMPARE(batches.size(), 4);
            QCOMPARE(batches.last(), invalid);
        }
        const auto batchCount = batches.size();
        const auto resultCount = results.size();
        QVERIFY(send(invalid));
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
        QTRY_VERIFY(!session);
        QCOMPARE(batches.size(), batchCount);
        QCOMPARE(results.size(), resultCount);
        received += client.readAll();
        QVERIFY(received.isEmpty());
        return;
    }

    if (publicationStage == 0) {
        QVERIFY(send(prepared));
        QTRY_COMPARE(results.size(), 1);
        QCOMPARE(results.last(), ForwardConfigPhase::Prepared);
    }
    if (publicationStage != 2) {
        QVERIFY(session->sendActivate(prepare.context));
        QCOMPARE(nextFrame()["messageType"], QJsonValue("ActivateConfig"));
    }
    const auto applied = QJsonDocument::fromJson(fixture("config-result-applied")).object();
    QVERIFY(!applied.isEmpty());
    QVERIFY(send(applied));
    QTRY_COMPARE(results.size(), 2);
    QCOMPARE(results.last(), ForwardConfigPhase::Applied);
    QCOMPARE(session->reportedActualRevision(), QStringLiteral("revision-3"));
    QCOMPARE(session->welcome()->expectedConfigRevisions.value("project-a"), QStringLiteral("revision-3"));
    QCOMPARE(batches.size(), 3);
    QVERIFY(!session->completeRecoveryObservationInput("already-completed", 2));
    client.disconnectFromHost();
}

void TestForwardTlsSession::nodeTrustFencesTls_data()
{
    QTest::addColumn<QString>("action");
    for(const auto *name:{"hello","idle","inbound","outbound","exception"})QTest::newRow(name)<<QString::fromLatin1(name);
}
void TestForwardTlsSession::nodeTrustFencesTls()
{
    QFETCH(QString,action);
    const auto clientCert=cert(m_directory.path(),"client");
    const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost,0,configuration(m_directory.path(),"localhost",{clientCert})));
    bool allowed=action!="hello",admitted=false,closed=false;
    auto reason=ForwardSessionCloseReason::None;
    QPointer<ForwardTlsSession> session;
    connect(&server,&QtTlsFrameServer::peerConnected,&server,[&](auto *connection){
        session=new ForwardTlsSession(connection,[&](QByteArrayView cert)->std::optional<TrustedForwardPeer>{
            if(cert!=fingerprint)return std::nullopt;
            auto peer=trustedPeer();
            peer.nodeTrustGuard=[&](const std::function<void()> &next){
                if(!allowed){if(action=="exception")throw std::runtime_error("unavailable");return false;}
                next();return true;
            };
            return peer;
        },7,&server);
        connect(session,&ForwardTlsSession::admitted,&server,[&]{admitted=true;});
        connect(session,&ForwardTlsSession::closed,&server,[&]{closed=true;reason=session->closeReason();});
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",server.serverPort(),"localhost");
    QTRY_VERIFY(client.isEncrypted());
    auto greeting=QJsonDocument::fromJson(hello(false,true)).object();
    auto caps=greeting["capabilities"].toArray();caps.append("configStateQuery");greeting["capabilities"]=caps;
    client.write(frame(QJsonDocument(greeting).toJson(QJsonDocument::Compact)));
    if(action=="hello") {QTRY_VERIFY(closed);QVERIFY(!admitted);}
    else {
        QTRY_VERIFY(admitted);QByteArray buffer;QVERIFY(!takeFrame(&client,&buffer).isEmpty());
        allowed=false;
        if(action=="outbound"||action=="exception") {
            ConfigStateQuery query;query.requestId="trust-query";query.projectId="project-a";query.nodeId="node-1";
            query.instanceId="instance-1";query.sessionEpoch=7;
            QVERIFY(!session->queryConfigState(query));QVERIFY(closed);
        } else if(action=="inbound")client.write(frame("invalid payload after revocation"));
        QTRY_VERIFY(closed);
    }
    QCOMPARE(reason,ForwardSessionCloseReason::CenterRevoked);
    QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);
    QCOMPARE(client.readAll().size(),qsizetype(0));
}

void TestForwardTlsSession::authenticatesCertificateAndAdmitsHello_data(){QTest::addColumn<bool>("deferBatchCommit");QTest::newRow("single-node-commit")<<false;QTest::newRow("batch-member-defers-commit")<<true;}
void TestForwardTlsSession::authenticatesCertificateAndAdmitsHello()
{
    QFETCH(bool,deferBatchCommit);
    const auto clientCert = cert(m_directory.path(), QStringLiteral("client"));
    const QByteArray allowedFingerprint = QCryptographicHash::hash(
        clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    const auto serverConfig = configuration(
        m_directory.path(), QStringLiteral("localhost"),
        {clientCert, cert(m_directory.path(), QStringLiteral("unknown"))});
    QVERIFY(server.listen(QHostAddress::LocalHost, 0, serverConfig));
    QPointer<ForwardTlsSession> session;
    bool admitted = false;
    int acceptedConnections = 0;
    int resultCount = 0;
    ForwardConfigPhase lastPhase = ForwardConfigPhase::Rejected;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
                     [&](auto *connection) {
        ++acceptedConnections;
        session = new ForwardTlsSession(connection,
            [allowedFingerprint](QByteArrayView fingerprint)
                -> std::optional<TrustedForwardPeer> {
                if (fingerprint != allowedFingerprint) return std::nullopt;
                return trustedPeer();
            }, 7, &server);
        QObject::connect(session, &ForwardTlsSession::admitted,
                         &server, [&] { admitted = true; });
        QObject::connect(session, &ForwardTlsSession::configResultReceived,
                         &server, [&](const ForwardConfigResult &result) {
            ++resultCount;
            lastPhase = result.phase;
        });
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),
        QStringLiteral("client"),
        {cert(m_directory.path(), QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"), server.serverPort(),
                                  QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    QVERIFY(!hello().isEmpty());
    QCOMPARE(client.write(frame(hello(false, true))),
             frame(hello(false, true)).size());
    QTRY_VERIFY_WITH_TIMEOUT(acceptedConnections > 0, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(admitted, 5000);
    QVERIFY(session && session->welcome());
    QCOMPARE(session->welcome()->sessionEpoch, quint64(7));
    QByteArray received;
    const QByteArray welcome = takeFrame(&client, &received);
    QVERIFY(!welcome.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(welcome).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ForwardWelcome")));

    PrepareForwardConfig prepare;
    prepare.context = {QStringLiteral("project-a"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"), 7,
                       QStringLiteral("publication-1"), QStringLiteral("revision-4"),
                       QCryptographicHash::hash(QByteArrayLiteral("{}"),
                                                QCryptographicHash::Sha256).toHex()};
    prepare.initiatedBy = QStringLiteral("user-1");
    prepare.projectModelJson = QByteArrayLiteral("{}");
    auto wrongBaseline = prepare;
    wrongBaseline.expectedActualRevision = QStringLiteral("revision-old");
    QVERIFY(!session->sendPrepare(wrongBaseline));
    AcceptModel modelValidator;
    powercommscada::app::ForwardPublicationDispatch dispatch(modelValidator);
    powercommscada::project::AuthorizedPublicationSource authorized;
    authorized.publication.publicationId = prepare.context.publicationId;
    authorized.publication.projectId = prepare.context.projectId;
    authorized.publication.nodeId = prepare.context.nodeId;
    authorized.publication.revisionId = prepare.context.configRevision;
    authorized.publication.initiatedBy = prepare.initiatedBy;
    authorized.publication.projectModelJson = prepare.projectModelJson;
    authorized.publication.requiredCapabilities.insert(
        QStringLiteral("configFirstApply"));
    authorized.publication.projectRowVersion = 2;
    authorized.publication.revisionRowVersion = 3;
    authorized.authorization.authzVersion = 1;
    powercommscada::identity::RoleBinding binding;
    binding.subjectId = prepare.initiatedBy;
    binding.roleId = QStringLiteral("publisher");
    binding.projectId = prepare.context.projectId;
    binding.scopeType = powercommscada::identity::ScopeType::Project;
    binding.scopeId = prepare.context.projectId;
    binding.permissions.insert(QStringLiteral("project.publish"));
    authorized.authorization.bindings.append(binding);
    authorized.taskStatus =
        powercommscada::project::PublicationTaskStatus::Preparing;
    authorized.taskRowVersion = 2;
    authorized.artifactRowVersion = 1;
    authorized.authorizationEvaluatedAtUtc = QDateTime::currentDateTimeUtc();
    powercommscada::project::PublicationTask reserved;
    reserved.publicationId = authorized.publication.publicationId;
    reserved.projectId = authorized.publication.projectId;
    reserved.nodeId = authorized.publication.nodeId;
    reserved.revisionId = authorized.publication.revisionId;
    reserved.initiatedBy = authorized.publication.initiatedBy;
    reserved.sourceRowVersion = authorized.publication.revisionRowVersion;
    reserved.artifactRowVersion = authorized.artifactRowVersion;
    reserved.modelSha256 = prepare.context.modelSha256;
    reserved.rowVersion = 2;
    reserved.createdAtUtc = QDateTime::currentDateTimeUtc().addSecs(-60);
    reserved.updatedAtUtc = QDateTime::currentDateTimeUtc();
    reserved.status = powercommscada::project::PublicationTaskStatus::Preparing;
    auto staleAuthorization = authorized;
    staleAuthorization.authorizationEvaluatedAtUtc =
        QDateTime::currentDateTimeUtc().addSecs(-3);
    QVERIFY(!dispatch.sendPrepare(staleAuthorization, reserved, session));
    auto wrongReservation = reserved;
    wrongReservation.rowVersion = 3;
    QVERIFY(!dispatch.sendPrepare(authorized, wrongReservation, session));
    auto recorderActivity = std::make_shared<RecorderActivity>();
    powercommscada::project::BoundedPublicationPreparationWorker worker(
        [reserved, recorderActivity](QString *)
            -> std::unique_ptr<powercommscada::project::IPublicationTaskRepository> {
            return std::make_unique<FakePublicationTasks>(
                reserved, recorderActivity);
        });
    QVERIFY(worker.start());
    powercommscada::app::ForwardPublicationResultRecorder recorder(
        dispatch, worker, reserved, 2,nullptr,deferBatchCommit);
    int preparedCount = 0;
    int terminalCount = 0;
    int uncertainCount = 0;
    powercommscada::project::PublicationTask preparedTask;
    powercommscada::project::PublicationTask terminalTask;
    QObject::connect(&recorder,
        &powercommscada::app::ForwardPublicationResultRecorder::prepared,
        &recorder, [&](const auto &task) {
            ++preparedCount;
            preparedTask = task;
        });
    QObject::connect(&recorder,
        &powercommscada::app::ForwardPublicationResultRecorder::terminal,
        &recorder, [&](const auto &task) {
            ++terminalCount;
            terminalTask = task;
        });
    QObject::connect(&recorder,
        &powercommscada::app::ForwardPublicationResultRecorder::persistenceUncertain,
        &recorder, [&](const QString &) { ++uncertainCount; });
    QVERIFY(dispatch.sendPrepare(authorized, reserved, session));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &received)).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PrepareConfig")));
    const QByteArray prepared = fixture("config-result-prepared");
    QVERIFY(!prepared.isEmpty());
    client.write(frame(prepared));
    QTRY_COMPARE_WITH_TIMEOUT(resultCount, 1, 5000);
    QCOMPARE(lastPhase, ForwardConfigPhase::Prepared);
    QCOMPARE(dispatch.state(),
             powercommscada::project::ForwardPublicationState::AwaitingReauthorization);
    QTRY_COMPARE_WITH_TIMEOUT(preparedCount, 1, 5000);
    QCOMPARE(preparedTask.status,
             powercommscada::project::PublicationTaskStatus::Prepared);
    QCOMPARE(preparedTask.rowVersion, quint64{3});
    auto activating = worker.submitTransition(
        preparedTask.publicationId,
        powercommscada::project::PublicationTaskStatus::Prepared,
        powercommscada::project::PublicationTaskStatus::Activating,
        preparedTask.rowVersion);
    QVERIFY(activating.accepted());
    activating.result.waitForFinished();
    QVERIFY(activating.result.result());
    QVERIFY(recorder.adoptActivatingTask(activating.result.result().value()));
    authorized.taskStatus =
        powercommscada::project::PublicationTaskStatus::Activating;
    authorized.taskRowVersion = 4;
    authorized.authorizationEvaluatedAtUtc = QDateTime::currentDateTimeUtc();
    reserved.status = powercommscada::project::PublicationTaskStatus::Activating;
    reserved.rowVersion = 4;
    QVERIFY(dispatch.sendActivate(authorized, reserved));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &received)).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ActivateConfig")));
    const QByteArray applied = fixture("config-result-applied");
    QVERIFY(!applied.isEmpty());
    client.write(frame(applied));
    QTRY_COMPARE_WITH_TIMEOUT(resultCount, 2, 5000);
    QCOMPARE(lastPhase, ForwardConfigPhase::Applied);
    QTRY_COMPARE_WITH_TIMEOUT(terminalCount, 1, 5000);
    QCOMPARE(terminalTask.status,deferBatchCommit?powercommscada::project::PublicationTaskStatus::NodeAppliedPendingCommit:powercommscada::project::PublicationTaskStatus::Completed);
    QCOMPARE(terminalTask.rowVersion,deferBatchCommit?quint64{5}:quint64{6});
    QCOMPARE(dispatch.state(),deferBatchCommit?powercommscada::project::ForwardPublicationState::NodeAppliedPendingCommit:powercommscada::project::ForwardPublicationState::Completed);
    QCOMPARE(uncertainCount,0);
    const quintptr tlsThread=reinterpret_cast<quintptr>(QThread::currentThreadId());QVERIFY(recorderActivity->transitionThread!=tlsThread);
    if(deferBatchCommit)QCOMPARE(recorderActivity->commitThread.load(),quintptr{0});else QCOMPARE(recorderActivity->commitThread.load(),recorderActivity->transitionThread.load());

    QByteArray oversized(4, Qt::Uninitialized);
    qToBigEndian<quint32>(1024 * 1024 + 1,
                         reinterpret_cast<uchar *>(oversized.data()));
    client.write(oversized);
    QTRY_VERIFY_WITH_TIMEOUT(client.state() == QAbstractSocket::UnconnectedState, 5000);
    QVERIFY(!session);
    if(deferBatchCommit){QCOMPARE(recorderActivity->commitThread.load(),quintptr{0});QCOMPARE(terminalCount,1);QCOMPARE(terminalTask.status,powercommscada::project::PublicationTaskStatus::NodeAppliedPendingCommit);}
    else QCOMPARE(dispatch.state(),powercommscada::project::ForwardPublicationState::Completed);
    QVERIFY(worker.stop());
}

void TestForwardTlsSession::derivedPointsRequireNegotiationContextAndMatchingReceipts_data()
{
    QTest::addColumn<bool>("centerSupports");QTest::addColumn<bool>("forwardSupports");
    QTest::newRow("negotiated")<<true<<true;
    QTest::newRow("center-capability-absent")<<false<<true;
    QTest::newRow("forward-capability-absent")<<true<<false;
}

void TestForwardTlsSession::derivedPointsRequireNegotiationContextAndMatchingReceipts()
{
    QFETCH(bool,centerSupports);QFETCH(bool,forwardSupports);
    namespace wire=PowerComm::ForwardWire;
    const auto clientCert=cert(m_directory.path(),QStringLiteral("client"));
    const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost,0,configuration(m_directory.path(),QStringLiteral("localhost"),{clientCert})));
    QPointer<ForwardTlsSession> session;QVector<QJsonObject> results;
    QObject::connect(&server,&QtTlsFrameServer::peerConnected,&server,[&](auto *connection){
        session=new ForwardTlsSession(connection,[fingerprint,centerSupports](QByteArrayView actual)->std::optional<TrustedForwardPeer>{
            if(actual!=fingerprint)return std::nullopt;
            auto peer=trustedPeer();peer.trustedConfigRevisions["project-a"]="revision-3";
            if(centerSupports)peer.supportedOptionalCapabilities={"derivedPointInputV1"};return peer;
        },7,&server);
        QObject::connect(session,&ForwardTlsSession::derivedPointResultReceived,&server,[&](const QJsonObject &result){results.append(result);});
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),QStringLiteral("client"),{cert(m_directory.path(),QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),server.serverPort(),QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();caps.append("capabilityNegotiationV1");if(forwardSupports)caps.append("derivedPointInputV1");h["capabilities"]=caps;
    client.write(frame(QJsonDocument(h).toJson(QJsonDocument::Compact)));
    QByteArray buffer;const auto welcome=QJsonDocument::fromJson(takeFrame(&client,&buffer)).object();QCOMPARE(welcome["messageType"].toString(),QStringLiteral("ForwardWelcome"));QTRY_VERIFY(session&&session->welcome());
    const auto *w=session->welcome();const bool negotiated=centerSupports&&forwardSupports;QCOMPARE(w->negotiatedCapabilities.contains("derivedPointInputV1"),negotiated);
    const QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};
    QJsonObject request{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DerivedPointInput"},{"projectId","project-a"},{"nodeId",w->nodeId},{"instanceId",w->instanceId},{"configRevision","revision-3"},{"sessionEpoch",QString::number(w->sessionEpoch)},{"routeId","derived-route"},{"pointId","calculated-point"},{"executionId",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"sequence","1"},{"leaseMillis",1000},{"definitionSha256",QString(64,'a')},{"calculationExecutionId",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"calculationSequence","9007199254740993"},{"value",QJsonObject{{"kind","int64"},{"value","9007199254740993"}}},{"quality",quality},{"sourceTime",QJsonValue::Null},{"receivedTime",wire::instant(QDateTime::currentDateTimeUtc())}};
    QVERIFY(wire::validDerivedPointInput(request));
    if(!negotiated){QVERIFY(!session->sendDerivedPoint(request));QTest::qWait(30);QVERIFY(client.readAll().isEmpty());QVERIFY(results.isEmpty());QVERIFY(session);return;}
    for(const auto &patch:QList<QPair<QString,QJsonValue>>{{"projectId","project-other"},{"configRevision","revision-other"},{"sessionEpoch","8"},{"nodeId","node-other"},{"instanceId","instance-other"}}){auto invalid=request;invalid[patch.first]=patch.second;QVERIFY(wire::validDerivedPointInput(invalid));QVERIFY(!session->sendDerivedPoint(invalid));}
    QTest::qWait(30);QVERIFY(client.readAll().isEmpty());QVERIFY(results.isEmpty());
    QVERIFY(session->sendDerivedPoint(request));QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&buffer)).object(),request);
    auto next=request;next["sequence"]="2";QVERIFY(!session->sendDerivedPoint(next));
    const auto accepted=wire::derivedPointInputResult(request,"accepted","DERIVED_ACCEPTED");QVERIFY(wire::validDerivedPointInputResult(accepted));client.write(frame(QJsonDocument(accepted).toJson(QJsonDocument::Compact)));
    QTRY_COMPARE_WITH_TIMEOUT(results.size(),1,1000);QCOMPARE(results.first(),accepted);QVERIFY(session);
    QElapsedTimer elapsed;elapsed.start();QVERIFY(session->sendDerivedPoint(next));QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&buffer)).object(),next);
    QTest::qWait(100);QCOMPARE(results.size(),1);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(),2,2000);QVERIFY(elapsed.elapsed()>=650);QVERIFY(elapsed.elapsed()<2500);
    const auto timeout=wire::derivedPointInputResult(next,"rejected","DERIVED_RECEIPT_TIMEOUT");QCOMPARE(results.last(),timeout);QVERIFY(session);
    next["sequence"]="3";QVERIFY(session->sendDerivedPoint(next));QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&buffer)).object(),next);
    auto wrong=wire::derivedPointInputResult(next,"accepted","DERIVED_ACCEPTED");wrong["sequence"]="4";QVERIFY(wire::validDerivedPointInputResult(wrong));client.write(frame(QJsonDocument(wrong).toJson(QJsonDocument::Compact)));
    QTRY_COMPARE_WITH_TIMEOUT(client.state(),QAbstractSocket::UnconnectedState,5000);QTRY_VERIFY(!session);QCOMPARE(results.size(),2);
}

void TestForwardTlsSession::rejectsDivergentNodeRevisionBeforePrepare()
{
    const auto clientCert = cert(m_directory.path(), QStringLiteral("client"));
    const QByteArray fingerprint = QCryptographicHash::hash(
        clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), QStringLiteral("localhost"), {clientCert})));
    QPointer<ForwardTlsSession> session;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
                     [&](auto *connection) {
        session = new ForwardTlsSession(connection,
            [fingerprint](QByteArrayView candidate)
                -> std::optional<TrustedForwardPeer> {
                return candidate == fingerprint ? std::optional{trustedPeer()}
                                                : std::nullopt;
            }, 9, &server);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),
        QStringLiteral("client"), {cert(m_directory.path(), QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                  server.serverPort(), QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    QJsonObject divergent = QJsonDocument::fromJson(hello(false, true)).object();
    divergent.insert(QStringLiteral("appliedConfigRevision"), QStringLiteral("revision-3"));
    client.write(frame(QJsonDocument(divergent).toJson(QJsonDocument::Compact)));
    QTRY_VERIFY_WITH_TIMEOUT(session && session->welcome(), 5000);
    QCOMPARE(session->reportedActualRevision(), QStringLiteral("revision-3"));
    QCOMPARE(session->welcome()->expectedConfigRevisions.value(
                 QStringLiteral("project-a")), QString{});
    PrepareForwardConfig request;
    request.context = {QStringLiteral("project-a"), QStringLiteral("node-1"),
                       session->welcome()->instanceId, session->welcome()->sessionEpoch,
                       QStringLiteral("publication-1"), QStringLiteral("revision-4"),
                       QCryptographicHash::hash(QByteArrayLiteral("{}"),
                                                QCryptographicHash::Sha256).toHex()};
    request.initiatedBy = QStringLiteral("user-1");
    request.requiredCapabilities = {QStringLiteral("configFirstApply")};
    request.projectModelJson = QByteArrayLiteral("{}");
    QVERIFY(!session->sendPrepare(request));
    QVERIFY(session->welcome());
    client.disconnectFromHost();
}

void TestForwardTlsSession::completedRecoveryTimersDoNotRecreatePendingRequests(){
    namespace wire=PowerComm::ControlWire;
    const auto clientCert=cert(m_directory.path(),QStringLiteral("client"));
    const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost,0,configuration(m_directory.path(),QStringLiteral("localhost"),{clientCert})));
    QPointer<ForwardTlsSession> session;
    QObject::connect(&server,&QtTlsFrameServer::peerConnected,&server,[&](auto *connection){
        session=new ForwardTlsSession(connection,[fingerprint](QByteArrayView actual)->std::optional<TrustedForwardPeer>{
            if(actual!=fingerprint)return std::nullopt;
            auto peer=trustedPeer();peer.supportedOptionalCapabilities={"controlProtocolJournalQueryV1","controlProtocolReleaseV1"};return peer;
        },7,&server);
    });
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),QStringLiteral("client"),{cert(m_directory.path(),QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),server.serverPort(),QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();
    for(const auto *name:{"capabilityNegotiationV1","controlProtocolJournalQueryV1","controlProtocolReleaseV1"})caps.append(name);
    h["capabilities"]=caps;client.write(frame(QJsonDocument(h).toJson(QJsonDocument::Compact)));
    QByteArray buffer;QVERIFY(!takeFrame(&client,&buffer).isEmpty());QTRY_VERIFY(session&&session->welcome());
    const auto *w=session->welcome();
    QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlJournalQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"projectId","project-a"},{"commandId","completed-command"},{"nodeId",w->nodeId},{"instanceId",w->instanceId},
        {"sessionEpoch",QString::number(w->sessionEpoch)},{"requestSha256",QString(64,'a')}};
    int queries=0,releases=0;QObject::connect(session,&ForwardTlsSession::protocolControlJournalReceived,&server,[&]{++queries;});
    QObject::connect(session,&ForwardTlsSession::protocolControlReleaseReceived,&server,[&]{++releases;});
    auto completeQuery=[&]{
        query["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
        if(!session||!session->queryProtocolControlJournal(query))return false;
        if(QJsonDocument::fromJson(takeFrame(&client,&buffer)).object()!=query)return false;
        client.write(frame(QJsonDocument(wire::journalResult(query,true)).toJson(QJsonDocument::Compact)));return true;
    };
    QVERIFY(completeQuery());QTRY_COMPARE(queries,1);
    QTest::qWait(4200);QVERIFY(session);QVERIFY(completeQuery());QTRY_COMPARE(queries,2);
    auto release=query;release["messageType"]="ProtocolControlReleaseRequest";release["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
    release["releaseId"]="release-1";release["reviewVersion"]="1";release["expectedJournalVersion"]="1";
    release["expectedJournalSha256"]=QString(64,'b');release["releaseSha256"]=QString(64,'c');release["deadline"]=QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODateWithMs);
    QVERIFY(session->sendProtocolControlRelease(release));QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&buffer)).object(),release);
    client.write(frame(QJsonDocument(wire::releaseResult(release,false,false,{},"CONTROL_RELEASE_TEST_REJECTED")).toJson(QJsonDocument::Compact)));
    QTRY_COMPARE(releases,1);QTest::qWait(6200);QVERIFY(session);QVERIFY(completeQuery());QTRY_COMPARE(queries,3);
    client.disconnectFromHost();
}

void TestForwardTlsSession::recoveryReleaseChecksFinalScopeGuard_data(){
    QTest::addColumn<int>("mode");QTest::newRow("release-scope-open-positive")<<0;
    QTest::newRow("release-scope-closed-before-request")<<1;
    QTest::newRow("release-scope-closed-before-late-grant")<<2;
}

void TestForwardTlsSession::recoveryReleaseChecksFinalScopeGuard(){
    QFETCH(int,mode);namespace wire=PowerComm::ControlWire;
    powercommscada::app::ForwardIngress ingress;
    QVERIFY(ingress.setSupportedOptionalCapabilities({"controlProtocolJournalQueryV1","controlProtocolReleaseV1"}));
    powercommscada::app::AppConfig::ForwardIngressSettings settings;settings.enabled=true;settings.port=0;
    settings.serverCertificatePath=m_directory.path()+"/localhost.crt";settings.serverPrivateKeyPath=m_directory.path()+"/localhost.key";
    settings.caCertificatePath=m_directory.path()+"/client.crt";
    settings.registrations.append({QCryptographicHash::hash(cert(m_directory.path(),"client").toDer(),QCryptographicHash::Sha256).toHex(),"node-1","machine-1",{"project-a"}});
    QString error;QVERIFY2(ingress.start(settings,{},&error),qPrintable(error));
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();
    for(const auto *name:{"capabilityNegotiationV1","controlProtocolJournalQueryV1","controlProtocolReleaseV1"})caps.append(name);
    h["capabilities"]=caps;client.write(frame(QJsonDocument(h).toJson(QJsonDocument::Compact)));
    QByteArray received;QVERIFY(!takeFrame(&client,&received).isEmpty());QTRY_VERIFY(ingress.activeSession(u"node-1"));
    powercommscada::control::ControlCommand command;command.projectId="project-a";command.commandId="release-command";
    command.target.nodeId="node-1";command.requestSha256=QByteArray(64,'a');
    const QJsonObject fields{{"releaseId","release-1"},{"reviewVersion","1"},{"expectedJournalVersion","1"},
        {"expectedJournalSha256",QString(64,'b')},{"releaseSha256",QString(64,'c')},
        {"deadline",QDateTime::currentDateTimeUtc().addSecs(20).toString(Qt::ISODateWithMs)}};
    std::atomic_bool open=mode!=1,wrongThread=false;std::atomic_int checks=0,authorizations=0;
    powercommscada::transport::OutboundGuard guard=[&](const std::function<void()> &enqueue){
        if(QThread::currentThread()!=ingress.thread())wrongThread=true;
        ++checks;if(!open)return false;enqueue();return true;
    };
    auto result=std::async(std::launch::async,[&]{return powercommscada::app::exchangeControlRecovery(&ingress,command,fields,[&]{
        if(QThread::currentThread()==ingress.thread())wrongThread=true;
        if(++authorizations==2&&mode==2)open=false;return true;
    },guard);});
    if(mode==1){QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
        QVERIFY(result.get().isEmpty());QCOMPARE(checks.load(),1);QCOMPARE(authorizations.load(),1);
        QVERIFY(received.isEmpty());QVERIFY(client.readAll().isEmpty());QVERIFY(!wrongThread);ingress.stop();return;}
    const auto request=QJsonDocument::fromJson(takeFrame(&client,&received)).object();QVERIFY(wire::validReleaseRequest(request));
    const auto challenge=wire::releaseAuthorizationCheck(request);
    client.write(frame(QJsonDocument(challenge).toJson(QJsonDocument::Compact)));
    if(mode==2){QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
        QVERIFY(result.get().isEmpty());QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);
        QVERIFY(received.isEmpty());QVERIFY(client.readAll().isEmpty());}
    else {const auto grant=QJsonDocument::fromJson(takeFrame(&client,&received)).object();
        QVERIFY(wire::releaseAuthorizationGranted(grant,challenge,QDateTime::currentDateTimeUtc()));
        QCOMPARE(grant["messageType"],QJsonValue("ProtocolControlReleaseAuthorizationResult"));QVERIFY(grant["authorized"].toBool());
        client.write(frame(QJsonDocument(wire::releaseResult(request,false,false,{},"CONTROL_RELEASE_TEST_REJECTED")).toJson(QJsonDocument::Compact)));
        QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
        QCOMPARE(result.get()["messageType"],QJsonValue("ProtocolControlReleaseResult"));}
    QCOMPARE(checks.load(),2);QCOMPARE(authorizations.load(),2);QVERIFY(!wrongThread);ingress.stop();
}

void TestForwardTlsSession::pointAckPressure_data()
{
    QTest::addColumn<bool>("revoke");
    QTest::newRow("duplicate-waits-for-release") << false;
    QTest::newRow("revoke-while-held") << true;
}

void TestForwardTlsSession::pointAckPressure()
{
    QFETCH(bool, revoke);
    namespace R = PowerComm::ForwardWire::Recovery;
    const auto clientCert = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    bool pressured = true;
    int initialChecks = 0, heldChecks = 0, receivedBatches = 0, applied = 0;
    auto partition = std::make_shared<powercommscada::realtime::PointPartitionStore>();
    QPointer<ForwardTlsSession> session;
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0, configuration(m_directory.path(), "localhost", {clientCert})));
    connect(&server, &QtTlsFrameServer::peerConnected, &server, [&](auto *connection) {
        session = new ForwardTlsSession(connection, [fingerprint, partition](QByteArrayView actual)
            -> std::optional<TrustedForwardPeer> {
            if (actual != fingerprint) return std::nullopt;
            auto peer = trustedPeer();
            peer.trustedConfigRevisions["project-a"] = "revision-3";
            peer.publishedPointBindings["project-a"] = {
                {"point-1", {"binding-1", "channel-1", "iec104", "singlePoint"}}};
            peer.pointPartitions["project-a"] = partition;
            return peer;
        }, 7, &server);
        QVERIFY(session->setPointAckPressure([&](bool held) {
            if (held) ++heldChecks;
            else ++initialChecks;
            return pressured;
        }));
        QVERIFY(!session->setPointAckPressure([](bool) { return false; }));
        connect(session, &ForwardTlsSession::pointBatchApplied, &server, [&] { ++applied; });
        connect(connection, &powercommscada::transport::QtTlsFrameConnection::frameReceived,
                &server, [&](const QByteArray &payload) {
            if (payload.contains("PointUpdateBatch")) ++receivedBatches;
        });
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto greeting = QJsonDocument::fromJson(hello()).object();
    greeting["supportedValueKinds"] = QJsonArray{"singlePoint"};
    const auto send = [&](const QJsonObject &object) { return client.write(frame(R::encode(object))) > 0; };
    QByteArray buffered;
    const auto nextFrame = [&] { return QJsonDocument::fromJson(takeFrame(&client, &buffered)).object(); };
    QVERIFY(send(greeting));
    QCOMPARE(nextFrame()["messageType"], QJsonValue("ForwardWelcome"));
    const auto snapshot = pointSnapshotFixture();
    for (const auto &object : snapshot.frames) QVERIFY(send(object));
    const auto snapshotAck = nextFrame();
    QCOMPARE(snapshotAck["level"], QJsonValue("received"));
    QCOMPARE(snapshotAck["nextSequence"], QJsonValue("1"));
    QCOMPARE(initialChecks, 0);
    QCOMPARE(heldChecks, 0);

    auto batch = snapshot.frames[1];
    auto update = batch.take("points").toArray().first().toObject();
    batch.remove("snapshotId");
    batch.remove("chunkIndex");
    batch["messageType"] = "PointUpdateBatch";
    update["sequence"] = "1";
    batch["updates"] = QJsonArray{update};
    QVERIFY(send(batch));
    QTRY_VERIFY_WITH_TIMEOUT(heldChecks > 0, 1000);
    QCOMPARE(initialChecks, 1);
    QCOMPARE(applied, 1);
    QCOMPARE(partition->readView().nextSequence(), quint64(2));
    QVERIFY(send(batch));
    QTRY_COMPARE(receivedBatches, 2);
    // Wait through a poll after the duplicate reached the receiver.
    const int previousChecks = heldChecks;
    QTRY_VERIFY_WITH_TIMEOUT(heldChecks > previousChecks, 1000);
    QCOMPARE(applied, 1);
    QCOMPARE(initialChecks, 1);
    buffered += client.readAll();
    QVERIFY(buffered.isEmpty());
    QVERIFY(session && session->welcome());
    if (revoke) {
        session->revoke();
        pressured = false;
        QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
        QVERIFY(client.readAll().isEmpty());
        return;
    }
    pressured = false;
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() > 0, 1000);
    const auto ack = nextFrame();
    QCOMPARE(ack["messageType"], QJsonValue("DataAck"));
    QCOMPARE(ack["level"], QJsonValue("received"));
    QCOMPARE(ack["streamId"], QJsonValue("point-stream"));
    QCOMPARE(ack["nextSequence"], QJsonValue("2"));
    // A second ACK for the duplicate would precede this fresh cursor.
    update["sequence"] = "2";
    batch["updates"] = QJsonArray{update};
    QVERIFY(send(batch));
    QCOMPARE(nextFrame()["nextSequence"], QJsonValue("3"));
    QCOMPARE(initialChecks, 2);
    QCOMPARE(applied, 2);
}

void TestForwardTlsSession::coverageEvidenceRequiresConsumerBeforeAck_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("same-session-baseline-loss-recovery") << 0;
    QTest::newRow("missing-consumer") << 1;
    QTest::newRow("consumer-rejects") << 2;
    QTest::newRow("consumer-throws") << 3;
    QTest::newRow("unscoped-sequence-gap") << 4;
    QTest::newRow("old-revision") << 5;
    QTest::newRow("revoked-during-consumer") << 6;
    QTest::newRow("configuration-proof-with-missing-input-and-anchor") << 7;
    QTest::newRow("ack-pressure") << 8;
}

void TestForwardTlsSession::coverageEvidenceRequiresConsumerBeforeAck()
{
    QFETCH(int, mode);
    namespace RT = powercommscada::realtime;
    const auto clientCert = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0, configuration(m_directory.path(), "localhost", {clientCert})));
    auto partition = std::make_shared<RT::PointPartitionStore>();
    QPointer<ForwardTlsSession> session;
    QVector<RT::PointEvidenceBatch> admitted;
    bool consumerSawOnlyPrecedingView=true;
    bool pressured = true;
    int heldChecks = 0;
    int legacyBatches = 0;
    connect(&server, &QtTlsFrameServer::peerConnected, &server, [&](auto *connection) {
        session = new ForwardTlsSession(connection, [fingerprint, partition, mode](QByteArrayView actual)
            -> std::optional<TrustedForwardPeer> {
            if (actual != fingerprint) return std::nullopt;
            auto peer = trustedPeer();
            peer.supportedOptionalCapabilities = {"pointDependencyIsolationV1"};
            if(mode==7)peer.supportedOptionalCapabilities.unite({"alarmRecoveryAnchorV1","channelStateV1",
                "recoveryObservationTransportV2","recoveryObservationsV1","recoveryObservationsV2",
                "recoveryObservationBoundariesV1"});
            peer.trustedConfigRevisions["project-a"] = "revision-3";
            peer.publishedPointBindings["project-a"] = {
                {"point-1", {"binding-1", "channel-1", "iec104", "doublePoint", 3}},
                {"point-2", {"binding-2", "channel-2", "iec104", "doublePoint", 3}}};
            peer.pointPartitions["project-a"] = partition;
            return peer;
        }, 7, &server);
        if (mode == 8) QVERIFY(session->setPointAckPressure([&](bool held) {
            if (held) ++heldChecks;
            return pressured;
        }));
        if (mode != 1) QVERIFY(session->setPointEvidenceConsumer([&](const RT::PointEvidenceBatch &batch,const RT::PointPartitionView &before) {
            consumerSawOnlyPrecedingView=consumerSawOnlyPrecedingView
                &&before.nextSequence()==batch.changes.first().sequence
                &&partition->readView().nextSequence()==before.nextSequence()
                &&partition->readView().pointCount()==before.pointCount();
            admitted.append(batch);
            if (mode == 3) throw std::runtime_error("injected consumer failure");
            if (mode == 6) partition->markStale();
            return mode != 2;
        }));
        connect(session, &ForwardTlsSession::pointBatchApplied, &server, [&](const auto &) { ++legacyBatches; });
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto encode=[](const QJsonObject &value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); };
    auto greeting=QJsonDocument::fromJson(hello()).object(); auto caps=greeting["capabilities"].toArray();
    caps.append("capabilityNegotiationV1"); caps.append("pointDependencyIsolationV1");
    if(mode==7)for(const auto *cap:{"configStateQuery","alarmRecoveryAnchorV1","channelStateV1","recoveryObservationTransportV2",
        "recoveryObservationsV1","recoveryObservationsV2","recoveryObservationBoundariesV1"})caps.append(cap);
    greeting["capabilities"]=caps;
    client.write(frame(encode(greeting)));
    QByteArray buffered;
    quint64 channelSequence=0;
    const auto nextFrame=[&]{
        for(int attempt=0;attempt<16;++attempt){
            auto object=QJsonDocument::fromJson(takeFrame(&client,&buffered)).object();
            if(object["messageType"]!=QJsonValue("ChannelStateRequest"))return object;
            object["messageType"]="ChannelStateBatch";object["sequence"]=QString::number(++channelSequence);
            object["sampledTime"]=PowerComm::ForwardWire::instant(QDateTime::currentDateTimeUtc());
            object["channels"]=QJsonArray{QJsonObject{{"channelId","channel-1"},{"generation","1"},{"state","running"}},
                QJsonObject{{"channelId","channel-2"},{"generation","1"},{"state","running"}}};
            if(!PowerComm::ForwardWire::validChannelStateBatch(object)||client.write(frame(encode(object)))<0)return QJsonObject{};
        }return QJsonObject{};
    };
    QCOMPARE(nextFrame()["messageType"], QJsonValue("ForwardWelcome"));
    QVERIFY(session && session->welcome());
    QVERIFY(!session->setPointEvidenceConsumer([](const auto &,const auto &) { return true; }));
    ConfigStateQuery configQuery{"configuration-proof","project-a","node-1","instance-1",7};
    const auto configurationState=[&]{return QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ConfigState"},
        {"requestId",configQuery.requestId},{"projectId",configQuery.projectId},{"nodeId",configQuery.nodeId},
        {"instanceId",configQuery.instanceId},{"sessionEpoch","7"},{"state","committed"},
        {"publicationId","publication-1"},{"actualRevision","revision-3"},{"modelSha256",QString(64,'a')}};};
    if(mode==7){
        QVERIFY(session->welcome()->negotiatedCapabilities.contains("recoveryObservationsV2"));
        QVERIFY(session->publicationRecoveryPending(u"project-a"));
        QVERIFY(!session->queryConfigState(configQuery)); // Legacy reconciliation remains fenced.
        auto wrong=configQuery;wrong.sessionEpoch=8;QVERIFY(!session->queryConfigurationApplied(wrong));
        QSignalSpy unavailable(session,&ForwardTlsSession::channelStatesUnavailable);
        QVERIFY(session->queryConfigurationApplied(configQuery));
        QVERIFY(!session->queryConfigurationApplied(configQuery));
        QCOMPARE(unavailable.size(),0);
        const auto query=nextFrame();
        QCOMPARE(query["messageType"],QJsonValue("QueryConfigState"));
        QCOMPARE(query["requestId"],QJsonValue(configQuery.requestId));
        QVERIFY(!session->releaseConfigStateRead(configQuery)); // No premature proof completion.
    }
    auto envelope=[](const QString &type, int version=3) {
        return QJsonObject{{"protocolVersion","1"},{"schemaVersion",version},{"messageType",type},
            {"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},
            {"configRevision","revision-3"},{"streamId","stream-1"}};
    };
    const QVector<PowerComm::ForwardWire::PointCoverageBinding> catalog{
        {"point-1","binding-1","channel-1","iec104","doublePoint",3},
        {"point-2","binding-2","channel-2","iec104","doublePoint",3}};
    const auto digest=PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-a",u"revision-3",u"node-1",catalog);
    auto begin=envelope("BeginPointSnapshot");
    begin["snapshotId"]="snapshot-1";begin["pointCount"]=2;begin["chunkCount"]=1;
    begin["nextSequence"]="1";begin["catalogSha256"]=QString::fromLatin1(digest.toHex());
    auto chunk=envelope("PointSnapshotChunk");chunk["snapshotId"]="snapshot-1";chunk["chunkIndex"]=0;
    QJsonArray missing;
    for (const auto &binding:catalog) missing.append(QJsonObject{{"pointId",binding.pointId},
        {"bindingId",binding.bindingId},{"channelId",binding.channelId},{"availability","missingFirstValue"}});
    chunk["points"]=missing;
    const auto chunkBytes=encode(chunk);
    QByteArray length(8, '\0'); qToBigEndian<quint64>(quint64(chunkBytes.size()), length.data());
    QCryptographicHash hash(QCryptographicHash::Sha256); hash.addData(length);hash.addData(chunkBytes);
    auto cursor=envelope("PointSnapshotCursor",2);cursor["snapshotId"]="snapshot-1";
    cursor["nextSequence"]="1";cursor["sourceGenerations"]=QJsonArray{};
    auto end=begin;end["messageType"]="EndPointSnapshot";end["chunksSha256"]=QString::fromLatin1(hash.result().toHex());
    for (const auto &bytes:{encode(begin),chunkBytes,encode(cursor),encode(end)})client.write(frame(bytes));
    if(mode==1){
        QTRY_VERIFY_WITH_TIMEOUT(!session||!session->welcome(),5000);
        QVERIFY(admitted.isEmpty()); QVERIFY(!partition->readView()); return;
    }
    auto ack=nextFrame();
    QCOMPARE(ack["nextSequence"],QJsonValue("1")); QCOMPARE(ack["level"],QJsonValue("received"));
    QCOMPARE(partition->readView().coveredPointCount(),2); QCOMPARE(partition->readView().pointCount(),0);
    if(mode==7){
        QSignalSpy replies(session,&ForwardTlsSession::configStateReceived);
        const auto state=configurationState();ConfigState decoded;
        QVERIFY(ConfigStateCodec::decodeState(encode(state),&decoded));
        client.write(frame(encode(state)));QTRY_COMPARE(replies.size(),1);
        QVERIFY(session->releaseConfigStateRead(configQuery));
        QVERIFY(session->publicationRecoveryPending(u"project-a"));
        QVERIFY(admitted.isEmpty()); // Configuration proof required no first input or raw boundary.
        configQuery.requestId="configuration-proof-2";
        QVERIFY(session->queryConfigurationApplied(configQuery));
        QCOMPARE(nextFrame()["messageType"],QJsonValue("QueryConfigState"));
        // A complete all-missing baseline and its independently persisted anchor
        // can arrive while the configuration query is outstanding.
        namespace R=PowerComm::ForwardWire::Recovery;
        const QJsonObject context{{"projectId","project-a"},{"nodeId","node-1"},{"configRevision","revision-3"},
            {"captureId","capture-1"},{"monotonicEpoch","mono-1"}};
        QJsonArray sources,channels;
        for(const auto &b:catalog){
            sources.append(QJsonObject{{"pointId",b.pointId},{"bindingId",b.bindingId},{"channelId",b.channelId},
                {"sourceGeneration","0"},{"lastRawSequence","0"},{"lastStoreSequence","0"},
                {"lastMonotonicNanos","0"},{"validity","unknown"}});
            channels.append(QJsonObject{{"channelId",b.channelId},{"generation","1"},{"state","running"}});
        }
        const QJsonObject gap{{"schemaVersion",2},{"streamId","raw-stream"},{"sequence","1"},{"context",context},
            {"kind","gap"},{"storeSequence","0"},{"monotonicNanos","0"},{"point",QJsonValue::Null},
            {"reason","captureStarted"},{"fence",QJsonValue::Null}};
        auto fence=gap;fence["sequence"]="2";fence["kind"]="clockFence";fence["reason"]="";fence["monotonicNanos"]="1000";
        fence["fence"]=QJsonObject{{"schemaVersion",1},{"observedTime",QJsonObject{{"seconds","123"},{"nanos",0}}},
            {"previousSequence","0"},{"previousMonotonicNanos","0"},{"nodeState","running"},{"sources",sources},{"channels",channels}};
        const QJsonObject raw{{"protocolVersion","1"},{"schemaVersion",2},{"messageType","RecoveryObservationBatch"},
            {"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-3"},
            {"sessionEpoch","7"},{"streamId","raw-stream"},{"records",QJsonArray{gap,fence}}};
        QVERIFY(R::batch(raw));QSignalSpy rawInput(session,&ForwardTlsSession::recoveryObservationBatchReceived);
        client.write(frame(encode(raw)));QTRY_COMPARE(rawInput.size(),1);
        const QJsonObject cursor{{"streamId","raw-stream"},{"context",context},{"nextSequence","3"},
            {"lastStoreSequence","0"},{"storeThroughSequence","0"},{"monotonicNanos","1000"}};
        AlarmRecoveryAnchor anchor;
        anchor.anchorId="coverage-anchor";anchor.identity={"project-a","node-1","instance-1","revision-3","stream-1"};
        anchor.sessionEpoch=7;anchor.snapshotId="snapshot-1";anchor.pointNextSequence=1;
        anchor.chunksSha256=hash.result();anchor.eventStreamId="event-stream";
        anchor.eventReplayFrom=1;anchor.eventNextSequence=1;anchor.captureId="capture-1";anchor.catalogDigest=digest;
        anchor.observationCursor=cursor;anchor.observationBoundaryId="coverage-boundary";
        QVERIFY(AlarmRecoveryAnchorCodec::validate(anchor));
        QSignalSpy anchors(session,&ForwardTlsSession::alarmAnchorReceived);
        client.write(frame(encode(AlarmRecoveryAnchorCodec::json(anchor))));
        QTest::qWait(20);QCOMPARE(anchors.size(),0); // The query cannot release an uncommitted raw prefix.
        QVERIFY(session&&session->welcome());
        QVERIFY(session->completeRecoveryObservationInput("raw-durable",3));
        QCOMPARE(nextFrame(),R::receipt(raw,"raw-durable",3));
        QTRY_COMPARE(anchors.size(),1);
        QVERIFY(session->completeAlarmAnchor(u"project-a",u"coverage-anchor"));
        QCOMPARE(nextFrame()["messageType"],QJsonValue("AlarmRecoveryAnchorAck"));
        QVERIFY(session->publicationRecoveryPending(u"project-a"));
        const QJsonObject boundary{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","RecoveryObservationBoundary"},
            {"boundaryId","coverage-boundary"},{"anchorId",anchor.anchorId},{"projectId","project-a"},
            {"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-3"},{"sessionEpoch","7"},
            {"pointStreamId","stream-1"},{"snapshotId","snapshot-1"},{"snapshotChunksSha256",QString::fromLatin1(hash.result().toHex())},
            {"cursor",cursor}};
        QVERIFY(R::boundary(boundary));QSignalSpy boundaries(session,&ForwardTlsSession::recoveryObservationBoundaryReceived);
        client.write(frame(encode(boundary)));QTRY_COMPARE(boundaries.size(),1);
        QVERIFY(session->completeRecoveryObservationBoundary(u"coverage-boundary"));
        QCOMPARE(nextFrame()["messageType"],QJsonValue("RecoveryObservationBoundaryAck"));
        QVERIFY(!session->publicationRecoveryPending(u"project-a"));
    }
    const QJsonObject observation{{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},
        {"sourceGeneration","1"},{"value",QJsonObject{{"kind","doublePoint"},{"value","on"}}},
        {"quality",QJsonObject{{"validity","bad"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},
        {"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","123"},{"nanos",0}}}};
    auto batch=envelope("PointDependencyEvidenceBatch",1);batch["catalogSha256"]=begin["catalogSha256"];
    batch["changes"]=QJsonArray{QJsonObject{{"sequence",mode==4?"2":"1"},{"kind","baseline"},
        {"scopeId","point-1"},{"observation",observation}}};
    if(mode==5)batch["configRevision"]="old-revision";
    client.write(frame(encode(batch)));
    if(mode>=2&&mode<=6){
        QTRY_VERIFY_WITH_TIMEOUT(!session||!session->welcome(),5000);
        QCOMPARE(admitted.size(),mode<4||mode==6?1:0);
        QVERIFY(!partition->readView().evidence(u"point-1")->streamTrusted);
        QVERIFY(consumerSawOnlyPrecedingView);
        QCOMPARE(partition->readView().nextSequence(),quint64(1));
        QCOMPARE(partition->readView().pointCount(),0);
        buffered+=client.readAll(); QVERIFY(!buffered.contains("DataAck"));
        QCOMPARE(legacyBatches,0);return;
    }
    if (mode == 8) {
        QTRY_VERIFY_WITH_TIMEOUT(heldChecks > 0, 1000);
        QCOMPARE(admitted.size(), 1);
        QCOMPARE(partition->readView().nextSequence(), quint64(2));
        buffered += client.readAll();
        QVERIFY(buffered.isEmpty());
        pressured = false;
    }
    ack=nextFrame();
    QCOMPARE(ack["nextSequence"],QJsonValue("2")); QCOMPARE(admitted.size(),1);
    QCOMPARE(admitted[0].sessionEpoch,quint64(7)); QVERIFY(partition->readView().evidence(u"point-1")->available());
    QVERIFY(!partition->readView().evidence(u"point-2")->observation);
    batch["changes"]=QJsonArray{
        QJsonObject{{"sequence","2"},{"kind","channelUnavailable"},{"scopeId","channel-1"},{"reason","channelDisconnected"}},
        QJsonObject{{"sequence","3"},{"kind","baseline"},{"scopeId","point-1"},{"observation",observation}}};
    client.write(frame(encode(batch)));
    ack=nextFrame();
    QCOMPARE(ack["nextSequence"],QJsonValue("4")); QCOMPARE(admitted.size(),2);
    QCOMPARE(admitted[1].changes.size(),2); QCOMPARE(admitted[1].changes[0].kind,RT::PointEvidenceKind::ChannelUnavailable);
    QCOMPARE(admitted[1].changes[1].kind,RT::PointEvidenceKind::Baseline);
    QCOMPARE(partition->readView().evidence(u"point-1")->baselineSequence,quint64(3));
    QVERIFY(partition->readView().evidence(u"point-1")->available());
    QCOMPARE(session->welcome()->sessionEpoch,quint64(7)); QCOMPARE(legacyBatches,0);
    QVERIFY(consumerSawOnlyPrecedingView);
    if(mode==7){
        QSignalSpy replies(session,&ForwardTlsSession::configStateReceived);
        const auto state=configurationState();
        ConfigState decoded;QVERIFY(ConfigStateCodec::decodeState(encode(state),&decoded));
        client.write(frame(encode(state)));QTRY_COMPARE(replies.size(),1);
        auto wrong=configQuery;wrong.requestId="other";QVERIFY(!session->releaseConfigStateRead(wrong));
        QVERIFY(session->releaseConfigStateRead(configQuery));
        QVERIFY(!session->publicationRecoveryPending(u"project-a"));
        QCOMPARE(partition->readView().nextSequence(),quint64(4));
    }
}

void TestForwardTlsSession::receivesPublishedPointSnapshotAndIncrement_data(){
    QTest::addColumn<int>("contextMode");QTest::newRow("context-success")<<0;QTest::newRow("context-replay")<<1;
    QTest::newRow("context-timeout")<<2;QTest::newRow("context-mismatch")<<3;QTest::newRow("context-no-capability")<<4;QTest::newRow("context-unavailable")<<5;
    QTest::newRow("protocol-success")<<6;QTest::newRow("protocol-execute-revoked")<<7;QTest::newRow("protocol-skip-select")<<8;
    QTest::newRow("protocol-result-tampered")<<9;QTest::newRow("protocol-replayed-select")<<10;QTest::newRow("protocol-stale-context")<<11;
    QTest::newRow("protocol-premature-completion")<<12;QTest::newRow("protocol-unpersisted-completion")<<13;QTest::newRow("protocol-result-unknown")<<14;QTest::newRow("protocol-authority-timeout")<<15;QTest::newRow("protocol-capability-absent")<<16;
    QTest::newRow("bridge-completed")<<17;QTest::newRow("bridge-execute-revoked")<<18;
    QTest::newRow("bridge-disconnected")<<19;QTest::newRow("bridge-context-timeout")<<20;
    QTest::newRow("bridge-current-lost")<<21;QTest::newRow("bridge-bad-result")<<22;
    QTest::newRow("bridge-authority-timeout")<<23;QTest::newRow("bridge-pre-send-revoked")<<24;
    QTest::newRow("bridge-persist-before-send")<<25;QTest::newRow("bridge-persist-failure-zero-send")<<26;
    QTest::newRow("bridge-scope-closed-before-context-enqueue")<<27;
    QTest::newRow("bridge-scope-closed-after-persist-before-command")<<28;
    QTest::newRow("bridge-scope-closed-before-select-grant")<<29;
    QTest::newRow("bridge-scope-closed-before-execute-grant")<<30;
    QTest::newRow("display-subset-with-recovery")<<31;
    QTest::newRow("managed-direct-one-execute")<<32;
    QTest::newRow("managed-direct-rejects-select")<<33;
    QTest::newRow("managed-direct-capability-missing")<<34;
    QTest::newRow("managed-direct-duplicate-execute-denied")<<35;
}
void TestForwardTlsSession::receivesPublishedPointSnapshotAndIncrement()
{
    QFETCH(int,contextMode);
    const bool direct=contextMode>=32;
    const auto clientCert = cert(m_directory.path(), QStringLiteral("client"));
    const QByteArray fingerprint = QCryptographicHash::hash(
        clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), QStringLiteral("localhost"), {clientCert})));
    QPointer<ForwardTlsSession> session;
    auto partition = std::make_shared<powercommscada::realtime::PointPartitionStore>();
    int changes = 0;
    QVector<powercommscada::realtime::PointPartitionBatch> appliedBatches;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
                     [&](auto *connection) {
        session = new ForwardTlsSession(connection,
            [fingerprint, partition, contextMode](QByteArrayView actual)
                -> std::optional<TrustedForwardPeer> {
                if (actual != fingerprint) return std::nullopt;
                auto peer = trustedPeer();
                peer.supportedOptionalCapabilities={"controlContextV1","controlProtocolV1"};
                peer.trustedConfigRevisions[QStringLiteral("project-a")]
                    = QStringLiteral("revision-3");
                peer.publishedPointBindings.insert(QStringLiteral("project-a"),
                    {{QStringLiteral("point-1"),
                      {QStringLiteral("binding-1"), QStringLiteral("channel-1"),QStringLiteral("iec104"),QStringLiteral("doublePoint")}}});
                if(contextMode>=32)peer.supportedOptionalCapabilities.unite({"controlManagedDirectV1","controlProtocolFeedbackV1"});
                if(contextMode==31){
                    peer.supportedOptionalCapabilities.unite({"pointDisplaySubsetV1","alarmRecoveryAnchorV1"});
                    peer.publishedPointBindings["project-a"].insert("point-2",{"binding-2","channel-2","iec104","doublePoint"});
                }
                peer.pointPartitions.insert(QStringLiteral("project-a"),
                    partition);
                return peer;
            }, 7, &server);
        if (contextMode == 31) QVERIFY(session->setPointAckPressure([](bool) { return true; }));
        QObject::connect(session, &ForwardTlsSession::pointStateChanged,
                         &server, [&](const QString &) { ++changes; });
        QObject::connect(session, &ForwardTlsSession::pointBatchApplied,
                         &server, [&](const auto &applied) {
            appliedBatches.push_back(applied);
        });
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),
        QStringLiteral("client"), {cert(m_directory.path(), QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"), server.serverPort(),
                                  QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();caps.append("capabilityNegotiationV1");if(contextMode!=4)caps.append("controlContextV1");if(contextMode!=16)caps.append("controlProtocolV1");if(contextMode==31){caps.append("pointDisplaySubsetV1");caps.append("alarmRecoveryAnchorV1");}if(direct){caps.append("controlProtocolFeedbackV1");if(contextMode!=34)caps.append("controlManagedDirectV1");}
    h["capabilities"]=caps;
    client.write(frame(QJsonDocument(h).toJson(QJsonDocument::Compact)));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(session && session->welcome(), 5000);

    if (contextMode == 0) QVERIFY(!session->setPointAckPressure([](bool) { return true; }));
    auto envelope = [](QString type) {
        return QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("1")},
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("messageType"), type},
            {QStringLiteral("projectId"), QStringLiteral("project-a")},
            {QStringLiteral("nodeId"), QStringLiteral("node-1")},
            {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
            {QStringLiteral("configRevision"), QStringLiteral("revision-3")},
            {QStringLiteral("streamId"), QStringLiteral("stream-1")}};
    };
    auto encode = [](const QJsonObject &object) {
        return QJsonDocument(object).toJson(QJsonDocument::Compact);
    };
    const QJsonObject value{{QStringLiteral("pointId"), QStringLiteral("point-1")},
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("channelId"), QStringLiteral("channel-1")},
        {QStringLiteral("sourceGeneration"), QStringLiteral("1")},
        {QStringLiteral("value"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("doublePoint")},
                                                {QStringLiteral("value"), QStringLiteral("on")}}},
        {QStringLiteral("quality"), QJsonObject{{QStringLiteral("validity"), QStringLiteral("good")},
                                                  {QStringLiteral("freshness"), QStringLiteral("fresh")},
                                                  {QStringLiteral("test"), false},
                                                  {QStringLiteral("substituted"), false},
                                                  {QStringLiteral("raw"), QJsonValue::Null}}},
        {QStringLiteral("sourceTime"), QJsonValue::Null},
        {QStringLiteral("receivedTime"), QJsonObject{{QStringLiteral("seconds"), QStringLiteral("123")},
                                                       {QStringLiteral("nanos"), 0}}}};
    auto begin = envelope(QStringLiteral("BeginPointSnapshot"));
    begin.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    begin.insert(QStringLiteral("pointCount"), 1);
    begin.insert(QStringLiteral("chunkCount"), 1);
    begin.insert(QStringLiteral("nextSequence"), QStringLiteral("42"));
    auto chunk = envelope(QStringLiteral("PointSnapshotChunk"));
    chunk.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    chunk.insert(QStringLiteral("chunkIndex"), 0);
    chunk.insert(QStringLiteral("points"), QJsonArray{value});
    const QByteArray chunkPayload = encode(chunk);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char length[8];
    const quint64 chunkLength = static_cast<quint64>(chunkPayload.size());
    for (int i = 0; i < 8; ++i)
        length[i] = static_cast<char>((chunkLength >> (56 - i * 8)) & 0xff);
    hash.addData(QByteArrayView(length, 8));
    hash.addData(QByteArrayView(chunkPayload));
    auto cursor = envelope(QStringLiteral("PointSnapshotCursor"));
    cursor.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    cursor.insert(QStringLiteral("nextSequence"), QStringLiteral("42"));
    cursor.insert(QStringLiteral("sourceGenerations"), QJsonArray{QJsonObject{
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("generation"), QStringLiteral("1")}}});
    auto end = envelope(QStringLiteral("EndPointSnapshot"));
    end.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    end.insert(QStringLiteral("pointCount"), 1);
    end.insert(QStringLiteral("chunkCount"), 1);
    end.insert(QStringLiteral("nextSequence"), QStringLiteral("42"));
    end.insert(QStringLiteral("chunksSha256"), QString::fromLatin1(hash.result().toHex()));
    for (const QByteArray &payload : {encode(begin), chunkPayload, encode(cursor), encode(end)})
        client.write(frame(payload));
    QTRY_COMPARE_WITH_TIMEOUT(changes, 1, 5000);
    if(contextMode==31){QVERIFY(session->pointDisplayOnly(u"project-a"));QVERIFY(!session->pointSnapshot(u"project-a"));}
    else QVERIFY(session->pointSnapshot(u"project-a"));
    QCOMPARE(session->pointView(u"project-a").nextSequence(), quint64{42});
    const auto snapshotAck = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(snapshotAck.value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("DataAck")));
    QCOMPARE(snapshotAck.value(QStringLiteral("level")),
             QJsonValue(QStringLiteral("received")));
    QCOMPARE(snapshotAck.value(QStringLiteral("nextSequence")),
             QJsonValue(QStringLiteral("42")));
    QVERIFY(snapshotAck.value(QStringLiteral("checkpointId")).isNull());
    auto increment = value;
    increment.insert(QStringLiteral("sequence"), QStringLiteral("42"));
    auto batch = envelope(QStringLiteral("PointUpdateBatch"));
    batch.insert(QStringLiteral("updates"), QJsonArray{increment});
    client.write(frame(encode(batch)));
    QTRY_COMPARE_WITH_TIMEOUT(changes, 2, 5000);
    QCOMPARE(appliedBatches.size(), qsizetype{1});
    QCOMPARE(appliedBatches.first().identity.projectId, QStringLiteral("project-a"));
    QCOMPARE(appliedBatches.first().sessionEpoch, quint64{7});
    QCOMPARE(appliedBatches.first().updates.first().sequence, quint64{42});
    QCOMPARE(session->pointView(u"project-a").nextSequence(), quint64{43});
    const auto batchAck = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(batchAck.value(QStringLiteral("nextSequence")),
             QJsonValue(QStringLiteral("43")));
    QVERIFY(batchAck.value(QStringLiteral("checkpointId")).isNull());
    client.write(frame(encode(batch)));
    const auto duplicateAck = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(duplicateAck.value(QStringLiteral("nextSequence")),
             QJsonValue(QStringLiteral("43")));
    QCOMPARE(changes, 2);
    QCOMPARE(appliedBatches.size(), qsizetype{1});
    if(contextMode==31){
        QVERIFY(!session->pointSnapshot(u"project-a"));
        QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlContextQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"projectId","project-a"},{"nodeId","node-1"},{"instanceId",session->welcome()->instanceId},{"sessionEpoch","7"},
            {"configRevision","revision-3"},{"channelId","channel-1"},{"pointId","point-1"},{"bindingId","binding-1"},{"sourceGeneration","1"},{"commonAddress",1}};
        QVERIFY(!session->queryProtocolControlContext(query));
        QCOMPARE(session->pointView(u"project-a").availability(),powercommscada::realtime::PartitionAvailability::Current);
        auto anchor=envelope("AlarmRecoveryAnchor");
        client.write(frame(encode(anchor)));
        QTRY_VERIFY(!session);
        QVERIFY(!partition->readSnapshot());
        return;
    }
    if(contextMode>=17&&contextMode<31){
        namespace ctl=powercommscada::control;namespace wire=PowerComm::ControlWire;
        ctl::ControlCommand c;c.projectId="project-a";c.commandId="bridge-command";c.idempotencyKey="bridge-key";
        c.actor={"operator-1","11111111-1111-4111-8111-111111111111",1};
        auto &t=c.target;t.targetId="target-1";t.equipmentId="fan-1";t.nodeId="node-1";t.pointId="point-1";t.targetBindingId="binding-1";
        t.configRevision="revision-3";t.sourceGeneration="1";t.enabled=true;t.approvalRequired=false;t.executionMode="protocol";
        t.protocolControl=ctl::ControlProtocol{"channel-1",1,500,true};c.status=ctl::ControlStatus::Dispatching;c.executionGeneration=7;
        c.createdAtUtc=c.updatedAtUtc=QDateTime::currentDateTimeUtc();c.deadlineUtc=c.createdAtUtc.addSecs(15);c.rowVersion=1;c.requestSha256=ctl::controlCommandDigest(c);
        std::atomic_int calls=0;bool current=true;std::atomic_bool wrongThread=false;
        std::atomic_bool scopeOpen=contextMode!=27;std::atomic_int guardedEnqueues=0;
        powercommscada::transport::OutboundGuard scopeGuard;
        if(contextMode>=27)scopeGuard=[&](const std::function<void()> &enqueue){
            if(QThread::currentThread()!=server.thread())wrongThread=true;
            ++guardedEnqueues;if(!scopeOpen)return false;enqueue();return true;
        };
        QJsonObject persistedRequest;std::atomic_int persistenceCalls=0;
        powercommscada::app::ProtocolControlBeforeSend persist;
        if(contextMode>=25)persist=[&](const ctl::ControlCommand &bound,const QJsonObject &request){
            if(QThread::currentThread()==server.thread()||bound.requestSha256!=c.requestSha256)wrongThread=true;
            persistedRequest=request;++persistenceCalls;if(contextMode==28)scopeOpen=false;return contextMode!=26;
        };
        auto result=std::async(std::launch::async,[&]{return powercommscada::app::dispatchProtocolControl(&server,[&]{return session;},
            [&]{if(QThread::currentThread()!=server.thread())wrongThread=true;return current;},c,[&]{
                if(QThread::currentThread()==server.thread())wrongThread=true;
                const auto n=++calls;if(contextMode==23&&n==3)QThread::msleep(1700);
                if((contextMode==29&&n==4)||(contextMode==30&&n==5))scopeOpen=false;
                return !(contextMode==18&&n==4)&&!(contextMode==24&&n==2);
            },persist,scopeGuard);});
        if(contextMode==27){QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
            QVERIFY(result.get()["notSent"].toBool());QCOMPARE(calls.load(),1);QCOMPARE(guardedEnqueues.load(),1);
            QCOMPARE(persistenceCalls.load(),0);QVERIFY(received.isEmpty());QVERIFY(client.readAll().isEmpty());QVERIFY(!wrongThread);return;}
        const auto query=QJsonDocument::fromJson(takeFrame(&client,&received)).object();QVERIFY(wire::validContextQuery(query));
        if(contextMode==20){QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
            QVERIFY(result.get().isEmpty());QCOMPARE(calls.load(),1);return;}
        client.write(frame(encode(wire::contextResult(query,9))));
        if(contextMode==24){QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
            QVERIFY(result.get()["notSent"].toBool());QCOMPARE(calls.load(),2);QTRY_VERIFY(!session);return;}
        if(contextMode==26){QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
            QVERIFY(result.get()["notSent"].toBool());QCOMPARE(persistenceCalls.load(),1);QVERIFY(wire::requestExecution(persistedRequest));
            QTRY_VERIFY(!session);QVERIFY(received.isEmpty());QVERIFY(client.readAll().isEmpty());QVERIFY(!wrongThread);return;}
        if(contextMode==28){QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
            QVERIFY(result.get().isEmpty());QCOMPARE(persistenceCalls.load(),1);QCOMPARE(guardedEnqueues.load(),2);
            QTRY_VERIFY(!session);QVERIFY(received.isEmpty());QVERIFY(client.readAll().isEmpty());QVERIFY(!wrongThread);return;}
        const auto request=QJsonDocument::fromJson(takeFrame(&client,&received)).object();const auto e=wire::requestExecution(request);QVERIFY(e);
        const auto instance=request["instanceId"].toString();
        for(int phase=0;phase<2;++phase){
            if(phase==1&&contextMode==19){client.abort();break;}
            if(phase==1&&contextMode==21)current=false;
            client.write(frame(encode(wire::challenge(*e,instance,phase?"execute":"select",QString::fromLatin1(c.requestSha256)))));
            if((contextMode==29&&phase==0)||(contextMode==30&&phase==1)){
                QTRY_VERIFY(!session);QVERIFY(received.isEmpty());QVERIFY(client.readAll().isEmpty());break;}
            if(contextMode==23||(contextMode==21&&phase==1)){QTRY_VERIFY(!session);break;}
            const auto grant=QJsonDocument::fromJson(takeFrame(&client,&received)).object();
            QCOMPARE(grant["messageType"],QJsonValue("ProtocolControlAuthorizationResult"));
            QCOMPARE(grant["authorized"].toBool(),!(contextMode==18&&phase==1));
        }
        if(contextMode!=19&&contextMode!=21&&contextMode!=23&&contextMode!=29&&contextMode!=30){
            QJsonObject receipt{{"protocolVersion",1},{"messageType","ProtocolControlResult"},{"state",contextMode==18?"result_unknown":"protocol_completed"},
                {"reasonCode","CONTROL_PROTOCOL_RESULT"},{"persisted",true},{"requestSha256",QString::fromLatin1(c.requestSha256)}};
            for(const auto key:{"projectId","commandId","nodeId","instanceId","sessionEpoch","executionSha256"})receipt[key]=request[key];
            if(contextMode==22)receipt["executionSha256"]=QString(64,'0');client.write(frame(encode(receipt)));
        }
        QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,4000);
        const auto receivedResult=result.get();QVERIFY(!wrongThread);
        if(contextMode==29||contextMode==30){QCOMPARE(calls.load(),contextMode==29?4:5);QCOMPARE(guardedEnqueues.load(),contextMode==29?3:4);QCOMPARE(persistenceCalls.load(),1);}
        if(contextMode==17||contextMode==18||contextMode==25){QCOMPARE(receivedResult["state"],QJsonValue(contextMode==18?"result_unknown":"protocol_completed"));QCOMPARE(calls.load(),contextMode==25?5:4);
            if(contextMode==25){QCOMPARE(persistenceCalls.load(),1);QCOMPARE(persistedRequest,request);}}
        else QVERIFY(receivedResult.isEmpty());
        client.abort();QTRY_VERIFY(!session);return;
    }
    QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlContextQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"projectId","project-a"},{"nodeId","node-1"},{"instanceId",session->welcome()->instanceId},{"sessionEpoch","7"},
        {"configRevision","revision-3"},{"channelId","channel-1"},{"pointId","point-1"},{"bindingId","binding-1"},{"sourceGeneration","1"},{"commonAddress",1}};
    int replies=0;QObject::connect(session,&ForwardTlsSession::protocolControlContextReceived,&server,[&](const QJsonObject &r){++replies;QCOMPARE(r["channelGeneration"].toString(),contextMode==5?QStringLiteral("0"):QStringLiteral("9"));});
    for(const auto field:{"channelId","pointId","bindingId","configRevision","sourceGeneration","instanceId"}){auto bad=query;bad[field]="other";QVERIFY(!session->queryProtocolControlContext(bad));}
    if(contextMode==4){QVERIFY(!session->queryProtocolControlContext(query));client.disconnectFromHost();QTRY_VERIFY(!session);return;}
    QVERIFY(session->queryProtocolControlContext(query));QVERIFY(!session->queryProtocolControlContext(query));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&received)).object(),query);
    auto result=PowerComm::ControlWire::contextResult(query,contextMode==5?0:9);
    if(contextMode==3)result["bindingId"]="other";
    if(contextMode!=2)client.write(frame(encode(result)));
    if(contextMode==0||contextMode==1||contextMode==5){QTRY_COMPARE(replies,1);if(contextMode==1)client.write(frame(encode(result)));else client.disconnectFromHost();}

    if(contextMode>=6){
        QTRY_COMPARE(replies,1);
        namespace ctl=powercommscada::control;namespace wire=PowerComm::ControlWire;
        ctl::ControlCommand c;c.projectId="project-a";c.commandId="command-1";c.idempotencyKey="key-1";
        c.actor={"operator-1","11111111-1111-4111-8111-111111111111",1};
        auto &t=c.target;t.targetId="target-1";t.equipmentId="fan-1";t.nodeId="node-1";t.pointId="point-1";t.targetBindingId="binding-1";
        t.configRevision="revision-3";t.sourceGeneration="1";t.enabled=true;t.approvalRequired=false;t.executionMode="protocol";t.protocolControl=ctl::ControlProtocol{"channel-1",1,500,true};
        c.status=ctl::ControlStatus::Dispatching;c.executionGeneration=7;c.createdAtUtc=c.updatedAtUtc=QDateTime::currentDateTimeUtc();
        c.deadlineUtc=c.createdAtUtc.addSecs(10);c.rowVersion=1;
        if(direct){
            t.action=ctl::ControlAction::Close;t.approvalRequired=true;t.protocolControl->selectBeforeExecute=false;
            t.feedback=ctl::ControlFeedback{"feedback-1","feedback-binding","1",true,5000};
            c.approver={"operator-2","22222222-2222-4222-8222-222222222222",2};c.approvedAtUtc=c.createdAtUtc;
            ctl::ControlFeedbackEvidence feedback;feedback.armedAtUtc=c.createdAtUtc;
            feedback.deadlineUtc=c.createdAtUtc.addSecs(5);feedback.streamId="stream-1";
            feedback.baselineReceived={c.createdAtUtc.toSecsSinceEpoch(),0};c.feedbackEvidence=feedback;
        }
        c.requestSha256=ctl::controlCommandDigest(c);QVERIFY(ctl::validateControlCommand(c));
        const auto instance=session->welcome()->instanceId;ctl::ProtocolControlAuthorization authority(c,instance,9,{},direct);
        QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",c.projectId},{"commandId",c.commandId},{"nodeId",t.nodeId},
            {"instanceId",instance},{"sessionEpoch","7"},{"channelGeneration","9"},{"executionSha256",QString::fromLatin1(authority.executionDigest().toHex())},{"command",ctl::controlCommandToJson(c)}};
        if(contextMode==16||contextMode==34){QVERIFY(!session->sendProtocolControl(request));client.disconnectFromHost();QTRY_VERIFY(!session);return;}
        if(contextMode==11){QTest::qWait(1600);QVERIFY(!session->sendProtocolControl(request));client.disconnectFromHost();QTRY_VERIFY(!session);return;}
        for(const auto field:{"instanceId","channelGeneration","executionSha256"}){auto wrong=request;wrong[field]="other";QVERIFY(!session->sendProtocolControl(wrong));}
        QVERIFY(session->sendProtocolControl(request));QVERIFY(!session->sendProtocolControl(request));QVERIFY(!session->queryProtocolControlContext(query));
        QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&received)).object(),request);
        QJsonObject completed{{"protocolVersion",1},{"messageType","ProtocolControlResult"},{"projectId",c.projectId},{"commandId",c.commandId},{"nodeId",t.nodeId},
            {"instanceId",instance},{"sessionEpoch","7"},{"executionSha256",request["executionSha256"]},{"requestSha256",QString::fromLatin1(c.requestSha256)},
            {"state","protocol_completed"},{"reasonCode","CONTROL_PROTOCOL_COMPLETED"},{"persisted",true}};
        auto e=wire::requestExecution(request,false,direct);QVERIFY(e);int checks=0,results=0;QJsonObject last;
        QObject::connect(session,&ForwardTlsSession::protocolControlAuthorizationRequested,&server,[&](const auto &r){++checks;last=r;});
        QObject::connect(session,&ForwardTlsSession::protocolControlResultReceived,&server,[&](const auto &r){++results;QCOMPARE(r["state"],completed["state"]);});
        if(contextMode==12){client.write(frame(encode(completed)));QTRY_VERIFY(!session);QCOMPARE(results,0);return;}
        if(contextMode==8){client.write(frame(encode(wire::challenge(*e,instance,"execute",QString::fromLatin1(c.requestSha256)))));QTRY_VERIFY(!session);QCOMPARE(checks,0);return;}
        if(contextMode==33){
            auto unexpected=wire::challenge(*e,instance,"execute",QString::fromLatin1(c.requestSha256));unexpected["phase"]="select";
            client.write(frame(encode(unexpected)));QTRY_VERIFY(!session);QCOMPARE(checks,0);return;
        }
        for(int phase=0;phase<(direct?1:2);++phase){
            const auto challenge=wire::challenge(*e,instance,direct||phase?"execute":"select",QString::fromLatin1(c.requestSha256));
            client.write(frame(encode(challenge)));QTRY_COMPARE(checks,phase+1);QCOMPARE(last,challenge);
            if(contextMode==15){QTRY_VERIFY(!session);QCOMPARE(checks,1);return;}
            auto grant=authority.respond(last,[&](const auto&){return !(phase==1&&contextMode==7);});
            auto wrong=grant;wrong["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);QVERIFY(!session->sendProtocolControlAuthorization(wrong));
            QVERIFY(session->sendProtocolControlAuthorization(grant));QVERIFY(!session->sendProtocolControlAuthorization(grant));
            QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&received)).object(),grant);
            if(contextMode==10||contextMode==35){client.write(frame(encode(challenge)));QTRY_VERIFY(!session);QCOMPARE(checks,1);return;}
        }
        if(contextMode==7){completed["state"]="rejected";completed["reasonCode"]="CONTROL_AUTHORIZATION_REJECTED";}
        if(contextMode==14){completed["state"]="result_unknown";completed["persisted"]=false;}
        if(contextMode==9)completed["executionSha256"]=QString(64,'0');if(contextMode==13)completed["persisted"]=false;
        client.write(frame(encode(completed)));
        if(contextMode==9||contextMode==13){QTRY_VERIFY(!session);QCOMPARE(results,0);return;}
        QTRY_COMPARE(results,1);QVERIFY(!session->sendProtocolControl(request));client.disconnectFromHost();
    }
    QTRY_VERIFY_WITH_TIMEOUT(!session, 5000);
    QVERIFY(partition->readSnapshot());
    QCOMPARE(partition->readSnapshot()->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
}

void TestForwardTlsSession::coordinatesPublicationWithFreshAuthorization_data()
{
    QTest::addColumn<int>("denyAtRead");
    QTest::addColumn<bool>("bundleMode");
    QTest::addColumn<bool>("quiesceMode");
    QTest::newRow("authorized") << 0 << false << false;
    QTest::newRow("disconnect-during-activation-reservation") << -1 << false << false;
    QTest::newRow("disconnect-after-reservation-commit") << -2 << false << false;
    QTest::newRow("denied-at-start") << 1 << false << false;
    QTest::newRow("revoked-after-prepare") << 3 << false << false;
    QTest::newRow("bundle-authorized") << 0 << true << false;
    QTest::newRow("bundle-revoked-after-prepare") << 3 << true << false;
    QTest::newRow("offline-old-source-quiesce") << 0 << false << true;
    QTest::newRow("authorization-revoked-after-quiesce") << 2 << false << true;
}

void TestForwardTlsSession::bundleBackpressurePreservesPendingFrames_data()
{
    QTest::addColumn<bool>("timeout");
    QTest::addColumn<bool>("revokeTrust");
    QTest::addColumn<bool>("inventory");
    QTest::newRow("drain-and-prepare")<<false<<false<<false;
    QTest::newRow("inventory-bound-to-authenticated-prepare")<<false<<false<<true;
    QTest::newRow("duplicate-acks-cannot-extend-timeout")<<true<<false<<false;
    QTest::newRow("node-revoked-before-pending-begin")<<false<<true<<false;
}

void TestForwardTlsSession::bundleBackpressurePreservesPendingFrames()
{
    QFETCH(bool,timeout);
    QFETCH(bool,revokeTrust);
    QFETCH(bool,inventory);
    bool trusted=true;
    using namespace PowerComm::ForwardWire;
    const auto clientCert=cert(m_directory.path(),QStringLiteral("client"));
    const auto fingerprint=QCryptographicHash::hash(clientCert.toDer(),QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost,0,configuration(m_directory.path(),QStringLiteral("localhost"),{clientCert})));
    QPointer<ForwardTlsSession> session;
    QPointer<powercommscada::transport::QtTlsFrameConnection> connection;
    QObject::connect(&server,&QtTlsFrameServer::peerConnected,&server,[&](auto *accepted){
        connection=accepted;session=new ForwardTlsSession(accepted,[fingerprint,&trusted](QByteArrayView id)->std::optional<TrustedForwardPeer>{
            if(id!=fingerprint)return std::nullopt;auto peer=trustedPeer();
            peer.nodeTrustGuard=[&trusted](const std::function<void()> &next){if(!trusted)return false;next();return true;};
            peer.supportedOptionalCapabilities={"runtimeBundleV1","partitionedPointStreamV1","pointSnapshotCompactV2","iec104ControlInventoryV1"};return peer;
        },7,&server);
    });
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),QStringLiteral("client"),{cert(m_directory.path(),QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),server.serverPort(),QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto helloObject=QJsonDocument::fromJson(hello(false,true)).object();
    helloObject["capabilities"]=QJsonArray{"capabilityNegotiationV1","configFirstApply","partitionedPointStreamV1","pointSnapshotCursor","pointSnapshotCompactV2","pointUpdateBatch","runtimeBundleV1"};
    if(inventory){auto caps=helloObject["capabilities"].toArray();caps.append("iec104ControlInventoryV1");helloObject["capabilities"]=caps;}
    helloObject["maxBatchBytes"]=1024*1024;
    client.write(frame(QJsonDocument(helloObject).toJson(QJsonDocument::Compact)));
    QTRY_VERIFY_WITH_TIMEOUT(session&&session->welcome()&&connection,5000);
    QByteArray received;QVERIFY(!takeFrame(&client,&received).isEmpty());

    RuntimeModelSource model;model.projectId="project-a";
    RuntimeIec104ChannelSource channel;channel.channelId="channel-1";channel.name=channel.channelId;channel.nodeId="node-1";
    channel.protocolId="iec104";channel.enabled=channel.configured=channel.acquisitionRole=true;channel.remoteAddress="127.0.0.1";
    channel.port=2404;channel.commonAddress=1;channel.stationTimeZone="UTC";model.channels.append(channel);
    RuntimePointSource point;point.pointId="point-1";point.name=point.pointId;point.type=RuntimePointType::SinglePoint;
    point.inputs.append({"binding-1",channel.channelId,1,1,true});model.points.append(point);
    QString error;auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(model,u"revision-4",3,u"node-1",nullptr,&error);
    QVERIFY2(bundle,qPrintable(error));QCOMPARE(bundle->blocks.size(),qsizetype(1));
    if(inventory)bundle->manifest.iec104ControlInventory={{"schemaVersion",1},{"rows",QJsonArray{
        QJsonObject{{"destinationId","dispatch"},{"targetId","breaker"},{"action","close"},{"upstreamCa",1},
            {"upstreamIoa",101},{"channelId","channel-1"},{"downstreamCa",1},{"downstreamIoa",71},{"downstreamMode","direct"}}}}};
    const auto digest=QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex();
    PrepareForwardConfig prepare;prepare.context={"project-a","node-1","instance-1",7,"publication-1","revision-4",digest};
    prepare.initiatedBy="user-1";prepare.requiredCapabilities={"configFirstApply","runtimeBundleV1","partitionedPointStreamV1","pointSnapshotCompactV2"};
    if(inventory){
        QVERIFY(!session->sendPrepareBundle(prepare,*bundle)); // omission must not leak the catalog
        prepare.requiredCapabilities.insert("iec104ControlInventoryV1");
    }
    const QByteArray control(powercommscada::transport::QtTlsFrameConnection::MaximumFrameBytes,'x');
    QVERIFY(connection->send(control));
    QCOMPARE(connection->trySend(QByteArrayView("x",1)),powercommscada::transport::QtTlsFrameConnection::SendResult::Backpressure);
    // The bounded Begin is retained in memory until this existing frame drains.
    QVERIFY(session->sendPrepareBundle(prepare,*bundle));
    if(revokeTrust){
        trusted=false;
        QVERIFY(QMetaObject::invokeMethod(connection,"writeCapacityAvailable",Qt::DirectConnection));
        QCOMPARE(session->closeReason(),ForwardSessionCloseReason::CenterRevoked);
        QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);
        QVERIFY(!client.readAll().contains("RuntimeBundleBegin"));return;
    }
    QCOMPARE(takeFrame(&client,&received),control);
    const auto begin=decodeRuntimeBundleMessage(takeFrame(&client,&received));QVERIFY(begin);
    QCOMPARE(begin->kind,RuntimeBundleMessageKind::Begin);
    QCOMPARE(begin->manifest.iec104ControlInventory,bundle->manifest.iec104ControlInventory);
    QCOMPARE(begin->identity.manifestSha256,digest);
    RuntimeBundleMessage ack;ack.kind=RuntimeBundleMessageKind::Ack;ack.identity=begin->identity;
    ack.blockIndex=-1;ack.ackSha256=begin->identity.manifestSha256;
    const auto beginAck=frame(encodeRuntimeBundleMessage(ack));client.write(beginAck);client.write(beginAck);
    const auto block=decodeRuntimeBundleMessage(takeFrame(&client,&received));QVERIFY(block);
    QCOMPARE(block->kind,RuntimeBundleMessageKind::Block);QCOMPARE(block->blockIndex,qsizetype(0));
    QTest::qWait(100);received+=client.readAll();QVERIFY(received.isEmpty());
    if(timeout){
        QElapsedTimer elapsed;elapsed.start();
        while(session&&elapsed.elapsed()<35000){client.write(beginAck);QTest::qWait(1000);}
        QVERIFY2(!session,"duplicate Begin ACKs must not postpone the transfer deadline");
        QVERIFY(elapsed.elapsed()<35000);
        return;
    }
    ack.blockIndex=0;ack.ackSha256=bundle->manifest.blocks[0].sha256;client.write(frame(encodeRuntimeBundleMessage(ack)));
    int prepared=0;QObject::connect(session,&ForwardTlsSession::configResultReceived,&server,[&](const auto &){++prepared;});
    client.write(frame(fixture("config-result-prepared")));
    QTRY_COMPARE_WITH_TIMEOUT(prepared,1,5000);
}

void TestForwardTlsSession::coordinatesPublicationWithFreshAuthorization()
{
    QFETCH(int, denyAtRead);
    QFETCH(bool, bundleMode);
    QFETCH(bool, quiesceMode);
    const auto clientCert = cert(m_directory.path(), QStringLiteral("client"));
    const QByteArray fingerprint = QCryptographicHash::hash(
        clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), QStringLiteral("localhost"), {clientCert})));
    QPointer<ForwardTlsSession> session;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
                     [&](auto *connection) {
        session = new ForwardTlsSession(connection,
            [fingerprint,bundleMode,quiesceMode](QByteArrayView candidate)
                -> std::optional<TrustedForwardPeer> {
                if (candidate != fingerprint) return std::nullopt;
                auto peer=trustedPeer();
                peer.supportedOptionalCapabilities={QStringLiteral("pointSnapshotCompactV2")};
                if(bundleMode)peer.supportedOptionalCapabilities.unite({QStringLiteral("runtimeBundleV1"),QStringLiteral("partitionedPointStreamV1")});
                if(quiesceMode){peer.trustedConfigRevisions["project-a"]="revision-3";peer.supportedOptionalCapabilities.unite({"publicationQuiesceV1","recoveryObservationTransportV2","recoveryObservationsV1","recoveryObservationsV2","recoveryObservationBoundariesV1","alarmRecoveryAnchorV1","channelStateV1"});}
                return peer;
            }, 7, &server);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),
        QStringLiteral("client"),
        {cert(m_directory.path(), QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                  server.serverPort(), QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto helloBytes=hello(false,!quiesceMode);
    {
        auto message=QJsonDocument::fromJson(helloBytes).object();
        auto capabilities=message["capabilities"].toArray();
        capabilities.append("capabilityNegotiationV1");capabilities.append("pointSnapshotCompactV2");
        if(quiesceMode){capabilities.append("configReplace");for(const auto &name:QStringList{"publicationQuiesceV1","recoveryObservationTransportV2","recoveryObservationsV1","recoveryObservationsV2","recoveryObservationBoundariesV1","alarmRecoveryAnchorV1","channelStateV1"})capabilities.append(name);}
        if(bundleMode){capabilities.append("partitionedPointStreamV1");capabilities.append("runtimeBundleV1");message["maxBatchBytes"]=1024*1024;}
        message["capabilities"]=capabilities;
        helloBytes=QJsonDocument(message).toJson(QJsonDocument::Compact);
    }
    client.write(frame(helloBytes));
    QTRY_VERIFY_WITH_TIMEOUT(session && session->welcome(), 5000);
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty()); // Welcome

    const QDateTime now = QDateTime::currentDateTimeUtc();
    powercommscada::project::PublicationTask pending;
    pending.publicationId = QStringLiteral("publication-1");
    pending.projectId = QStringLiteral("project-a");
    pending.revisionId = QStringLiteral("revision-4");
    pending.nodeId = QStringLiteral("node-1");
    pending.initiatedBy = QStringLiteral("user-1");
    if(quiesceMode)pending.expectedActualRevision=QStringLiteral("revision-3");
    pending.sourceRowVersion = 3;
    pending.artifactRowVersion = 1;
    const QByteArray modelJson = QByteArrayLiteral(
        "{\"schemaVersion\":6,\"channels\":[]}");
    pending.modelSha256 = QCryptographicHash::hash(
        modelJson, QCryptographicHash::Sha256).toHex();
    pending.createdAtUtc = now.addSecs(-30);
    pending.updatedAtUtc = now.addSecs(-30);
    powercommscada::project::NodeRuntimeArtifact artifact;
    artifact.projectId = pending.projectId;
    artifact.revisionId = pending.revisionId;
    artifact.nodeId = pending.nodeId;
    artifact.sourceRowVersion = pending.sourceRowVersion;
    artifact.modelJson = modelJson;
    artifact.modelSha256 = pending.modelSha256;
    artifact.createdAtUtc = pending.createdAtUtc;
    artifact.updatedAtUtc = pending.updatedAtUtc;
    std::optional<powercommscada::project::RuntimeBundleArtifact> bundle;
    if(bundleMode){
        RuntimeModelSource model;model.projectId=pending.projectId;
        RuntimeIec104ChannelSource channel;channel.channelId="channel-1";channel.name=channel.channelId;
        channel.nodeId=pending.nodeId;channel.protocolId="iec104";channel.enabled=channel.configured=channel.acquisitionRole=true;
        channel.remoteAddress="127.0.0.1";channel.port=2404;channel.commonAddress=1;channel.stationTimeZone="UTC";
        model.channels.append(channel);
        for(int i=0;i<501;++i){RuntimePointSource point;point.pointId=QString("point-%1").arg(i,4,10,QChar('0'));
            point.name=point.pointId;point.type=RuntimePointType::SinglePoint;
            point.inputs.append({QString("binding-%1").arg(i),channel.channelId,quint32(i+1),1,true});model.points.append(point);}
        FrameworkAppRuntimeModelBuilder builder;QString error;
        const auto built=builder.buildRealtimeBundle(model,pending.revisionId,pending.sourceRowVersion,pending.nodeId,nullptr,&error);
        QVERIFY2(built,qPrintable(error));const auto plan=builder.validatedBundlePlan(*built,&error);QVERIFY2(plan,qPrintable(error));
        bundle=powercommscada::project::RuntimeBundleArtifact{*built,*plan,pending.artifactRowVersion};
        pending.artifactFormat="bundle_v1";
        pending.modelSha256=QCryptographicHash::hash(PowerComm::ForwardWire::encodeRuntimeBundleManifest(built->manifest),QCryptographicHash::Sha256).toHex();
    }

    powercommscada::identity::UserAccount user;
    user.userId = pending.initiatedBy;
    user.username = QStringLiteral("publisher");
    user.normalizedUsername = user.username;
    user.displayName = QStringLiteral("Publisher");
    user.authzVersion = 1;
    const auto issued = powercommscada::identity::SessionTokenService{}.issue(user, now);
    QVERIFY(issued);
    powercommscada::identity::CurrentSessionSuccess success;
    success.user = user;
    success.session = issued->record;
    success.authorization.authzVersion = 1;
    powercommscada::identity::RoleBinding binding;
    binding.subjectId = user.userId;
    binding.roleId = QStringLiteral("publisher-role");
    binding.projectId = pending.projectId;
    binding.scopeType = powercommscada::identity::ScopeType::Project;
    binding.scopeId = pending.projectId;
    binding.permissions.insert(QStringLiteral("project.publish"));
    success.authorization.bindings.append(binding);
    powercommscada::identity::CurrentSessionResult current{
        powercommscada::identity::CurrentSessionOutcome::Success,
        powercommscada::identity::CurrentSessionDiagnostic::None,
        std::move(success), now};
    auto activity = std::make_shared<RecorderActivity>();
    activity->pauseReservation = denyAtRead < 0;
    activity->pauseAfterReservation = denyAtRead == -2;
    powercommscada::identity::BoundedAuthenticationWorker identity(
        [current, token = issued->rawToken, activity, denyAtRead](QString *)
            -> std::unique_ptr<powercommscada::identity::IIdentityBackend> {
            return std::make_unique<FakePublicationIdentity>(
                current, token, activity, denyAtRead);
        });
    powercommscada::project::PublicationPreparationPolicy policy;
    if(bundleMode){policy.enableBundleDispatch=true;policy.bundleBudget=std::make_shared<PowerComm::ForwardWire::RuntimeBundleBudget>(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);}
    powercommscada::project::BoundedPublicationPreparationWorker publications(
        [pending, artifact, activity,bundle](QString *)
            -> std::unique_ptr<powercommscada::project::IPublicationTaskRepository> {
            return std::make_unique<FakePublicationTasks>(pending, activity, artifact,bundle);
        },policy);
    QVERIFY(identity.start());
    QVERIFY(publications.start());
    AcceptModel validator;
    powercommscada::app::ForwardPublicationCoordinator coordinator(
        identity, publications, validator);
    int terminalCount = 0;
    int blockedCount = 0;
    powercommscada::project::PublicationTask completed;
    QObject::connect(&coordinator,
        &powercommscada::app::ForwardPublicationCoordinator::terminal,
        &coordinator, [&](const auto &task) {
            ++terminalCount;
            completed = task;
        });
    QObject::connect(&coordinator,
        &powercommscada::app::ForwardPublicationCoordinator::blocked,
        &coordinator, [&](const QString &diagnostic) {
            ++blockedCount;
            qWarning() << "coordinator blocked" << diagnostic;
        });
    QVERIFY(coordinator.begin(pending.publicationId, issued->rawToken, session));
    if (denyAtRead == 1) {
        QTRY_COMPARE_WITH_TIMEOUT(blockedCount, 1, 5000);
        QCOMPARE(terminalCount, 0);
        QCOMPARE(activity->authorizationReads.load(), 1);
        QCOMPARE(activity->transitionThread.load(), quintptr{0});
        QVERIFY(publications.stop());
        QVERIFY(identity.stop());
        return;
    }
    if (quiesceMode) {
        QJsonObject fence;
        for(int i=0;i<3;++i){fence=QJsonDocument::fromJson(takeFrame(&client,&received)).object();if(fence["messageType"]==QJsonValue("PublicationQuiesce"))break;}
        QCOMPARE(fence["messageType"],QJsonValue("PublicationQuiesce"));
        QCOMPARE(activity->transitionThread.load(),quintptr{0});
        fence["messageType"]="PublicationQuiesceAck";
        client.write(frame(QJsonDocument(fence).toJson(QJsonDocument::Compact)));
        if (denyAtRead == 2) {
            QTRY_COMPARE_WITH_TIMEOUT(blockedCount, 1, 5000);
            QCOMPARE(activity->transitionThread.load(), quintptr{0});
            QCOMPARE(terminalCount, 0);
            QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
            QVERIFY(publications.stop()); QVERIFY(identity.stop()); return;
        }
    }
    const auto prepareBytes=takeFrame(&client,&received);
    if(bundleMode){
        using namespace PowerComm::ForwardWire;
        const auto begin=decodeRuntimeBundleMessage(prepareBytes);QVERIFY(begin);QCOMPARE(begin->kind,RuntimeBundleMessageKind::Begin);
        RuntimeBundleMessage ack;ack.kind=RuntimeBundleMessageKind::Ack;ack.identity=begin->identity;
        ack.blockIndex=-1;ack.ackSha256=begin->identity.manifestSha256;client.write(frame(encodeRuntimeBundleMessage(ack)));
        for(qsizetype i=0;i<bundle->bundle.blocks.size();++i){
            const auto block=decodeRuntimeBundleMessage(takeFrame(&client,&received));QVERIFY(block);
            QCOMPARE(block->kind,RuntimeBundleMessageKind::Block);QCOMPARE(block->blockIndex,i);
            ack.blockIndex=i;ack.ackSha256=bundle->bundle.manifest.blocks[i].sha256;client.write(frame(encodeRuntimeBundleMessage(ack)));
        }
    } else QCOMPARE(QJsonDocument::fromJson(prepareBytes).object().value(QStringLiteral("messageType")),QJsonValue(QStringLiteral("PrepareConfig")));
    auto preparedReply=QJsonDocument::fromJson(fixture("config-result-prepared")).object();
    if(quiesceMode)preparedReply["actualRevision"]="revision-3";
    client.write(frame(QJsonDocument(preparedReply).toJson(QJsonDocument::Compact)));
    if (denyAtRead < 0) {
        QTRY_VERIFY_WITH_TIMEOUT(activity->reservationStarted.load(),5000);
        session->revoke();
        activity->releaseReservation=true;
        QTRY_COMPARE_WITH_TIMEOUT(terminalCount,1,5000);
        QCOMPARE(completed.status,powercommscada::project::PublicationTaskStatus::Failed);
        QCOMPARE(completed.rowVersion,quint64{5});
        QCOMPARE(blockedCount,0);
        QVERIFY(publications.stop());QVERIFY(identity.stop());return;
    }
    if (denyAtRead > 0) {
        QTRY_COMPARE_WITH_TIMEOUT(terminalCount, 1, 5000);
        QCOMPARE(completed.status,
                 powercommscada::project::PublicationTaskStatus::Failed);
        QCOMPARE(completed.rowVersion, quint64{4});
        QCOMPARE(blockedCount, 0);
        QCOMPARE(activity->authorizationReads.load(), denyAtRead);
        QTRY_COMPARE_WITH_TIMEOUT(client.state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QVERIFY(publications.stop());
        QVERIFY(identity.stop());
        return;
    }
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &received)).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ActivateConfig")));
    client.write(frame(fixture("config-result-applied")));
    QTRY_COMPARE_WITH_TIMEOUT(terminalCount, 1, 5000);
    QCOMPARE(completed.status,
             powercommscada::project::PublicationTaskStatus::Completed);
    QCOMPARE(completed.rowVersion, quint64{6});
    QCOMPARE(blockedCount, 0);
    QVERIFY(activity->authorizationReads >= 4);
    if(quiesceMode)QVERIFY(activity->authorizationReads >= 5);
    if(bundleMode){QCOMPARE(activity->bundleLoads.load(),1);QCOMPARE(activity->bundleStampChecks.load(),3);}
    else {QCOMPARE(activity->legacyLoads.load(),1);QVERIFY(activity->legacyStampChecks.load()>=3);}
    const quintptr mainThread = reinterpret_cast<quintptr>(QThread::currentThreadId());
    QVERIFY(activity->transitionThread != mainThread);
    QCOMPARE(activity->commitThread.load(), activity->transitionThread.load());
    QVERIFY(publications.stop());
    QVERIFY(identity.stop());
}

void TestForwardTlsSession::rejectsWrongClaimAndUnknownCertificate()
{
    const auto clientCert = cert(m_directory.path(), QStringLiteral("client"));
    const QByteArray allowedFingerprint = QCryptographicHash::hash(
        clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), QStringLiteral("localhost"),
                      {clientCert, cert(m_directory.path(), QStringLiteral("unknown"))})));
    int admissions = 0;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
                     [&](auto *connection) {
        auto *session = new ForwardTlsSession(connection,
            [allowedFingerprint](QByteArrayView fingerprint)
                -> std::optional<TrustedForwardPeer> {
                if (fingerprint != allowedFingerprint) return std::nullopt;
                return trustedPeer();
            }, 8, &server);
        QObject::connect(session, &ForwardTlsSession::admitted,
                         &server, [&] { ++admissions; });
    });
    for (const auto &attempt : {qMakePair(QStringLiteral("client"), true),
                                 qMakePair(QStringLiteral("unknown"), false)}) {
        QSslSocket client;
        client.setSslConfiguration(configuration(m_directory.path(), attempt.first,
            {cert(m_directory.path(), QStringLiteral("localhost"))}));
        client.connectToHostEncrypted(QStringLiteral("127.0.0.1"), server.serverPort(),
                                      QStringLiteral("localhost"));
        QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
        client.write(frame(hello(attempt.second)));
        QTRY_VERIFY_WITH_TIMEOUT(
            client.state() == QAbstractSocket::UnconnectedState, 5000);
    }
    {
        QSslSocket client;
        auto noIdentity = QSslConfiguration::defaultConfiguration();
        noIdentity.setProtocol(QSsl::TlsV1_3OrLater);
        noIdentity.setCaCertificates(
            {cert(m_directory.path(), QStringLiteral("localhost"))});
        noIdentity.setPeerVerifyMode(QSslSocket::VerifyPeer);
        client.setSslConfiguration(noIdentity);
        client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                      server.serverPort(), QStringLiteral("localhost"));
        QTRY_VERIFY_WITH_TIMEOUT(
            client.state() == QAbstractSocket::UnconnectedState, 5000);
    }
    {
        QSslSocket client;
        client.setSslConfiguration(configuration(m_directory.path(),
            QStringLiteral("client"),
            {cert(m_directory.path(), QStringLiteral("localhost"))}));
        client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                      server.serverPort(), QStringLiteral("localhost"));
        QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
        QByteArray oversized(4, Qt::Uninitialized);
        qToBigEndian<quint32>(16 * 1024 + 1,
                              reinterpret_cast<uchar *>(oversized.data()));
        client.write(oversized);
        QTRY_VERIFY_WITH_TIMEOUT(
            client.state() == QAbstractSocket::UnconnectedState, 5000);
    }
    QCOMPARE(admissions, 0);
}

QTEST_GUILESS_MAIN(TestForwardTlsSession)
#include "test_forward_tls_session.moc"
