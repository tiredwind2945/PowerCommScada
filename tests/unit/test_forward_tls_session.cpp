#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include "powercommscada/app/ForwardPublicationDispatch.h"
#include "powercommscada/app/ForwardPublicationCoordinator.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/ProtocolControlDispatch.h"
#include "powercommscada/app/ControlForwardBridge.h"
#include <future>
#include "powercommscada/app/ForwardPublicationResultRecorder.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/project/PublicationPreparationGate.h"

#include <powercomm/controlwire/ProtocolContext.h>
#include <powercomm/controlwire/ProtocolCommand.h>
#include "powercommscada/control/ProtocolControlAuthorization.h"
#include <QUuid>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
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
};

class FakePublicationTasks final
    : public powercommscada::project::IPublicationTaskRepository
{
public:
    FakePublicationTasks(powercommscada::project::PublicationTask task,
                         std::shared_ptr<RecorderActivity> activity,
                         std::optional<powercommscada::project::NodeRuntimeArtifact> artifact = {})
        : current(std::move(task)), activity(std::move(activity)),
          artifact(std::move(artifact)) {}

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
    find(QStringView) override
    {
        return powercommscada::persistence::DbResult<
            std::optional<powercommscada::project::PublicationTask>>::failure(
                failure().error());
    }
    powercommscada::persistence::DbResult<
        powercommscada::project::CurrentPublicationSource>
    loadCurrentSource(QStringView id,
        powercommscada::project::PublicationTaskStatus expected) override
    {
        if (artifact && id == current.publicationId && expected == current.status) {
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
        if (id != current.publicationId || current.status != expected
            || current.rowVersion != expectedVersion
            || !powercommscada::project::canTransitionPublicationTask(expected, next))
            return failure();
        current.status = next;
        ++current.rowVersion;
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
    void initTestCase();
    void authenticatesCertificateAndAdmitsHello();
    void rejectsDivergentNodeRevisionBeforePrepare();
    void receivesPublishedPointSnapshotAndIncrement_data();
    void recoveryReleaseChecksFinalScopeGuard_data();
    void recoveryReleaseChecksFinalScopeGuard();
    void receivesPublishedPointSnapshotAndIncrement();
    void coordinatesPublicationWithFreshAuthorization_data();
    void coordinatesPublicationWithFreshAuthorization();
    void boundsQueuedDispatchAndCancelsOnStop();
    void rejectsWrongClaimAndUnknownCertificate();

private:
    QTemporaryDir m_directory;
};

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

void TestForwardTlsSession::authenticatesCertificateAndAdmitsHello()
{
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
        dispatch, worker, reserved, 2);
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
    QCOMPARE(terminalTask.status,
             powercommscada::project::PublicationTaskStatus::Completed);
    QCOMPARE(terminalTask.rowVersion, quint64{6});
    QCOMPARE(dispatch.state(),
             powercommscada::project::ForwardPublicationState::Completed);
    QCOMPARE(uncertainCount, 0);
    const quintptr tlsThread = reinterpret_cast<quintptr>(QThread::currentThreadId());
    QVERIFY(recorderActivity->transitionThread != tlsThread);
    QCOMPARE(recorderActivity->commitThread.load(),
             recorderActivity->transitionThread.load());

    QByteArray oversized(4, Qt::Uninitialized);
    qToBigEndian<quint32>(1024 * 1024 + 1,
                         reinterpret_cast<uchar *>(oversized.data()));
    client.write(oversized);
    QTRY_VERIFY_WITH_TIMEOUT(client.state() == QAbstractSocket::UnconnectedState, 5000);
    QVERIFY(!session);
    QCOMPARE(dispatch.state(),
             powercommscada::project::ForwardPublicationState::Completed);
    QVERIFY(worker.stop());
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
    QTest::newRow("bridge-scope-closed-before-context-enqueue")<<27;
    QTest::newRow("bridge-scope-closed-after-persist-before-command")<<28;
    QTest::newRow("bridge-scope-closed-before-select-grant")<<29;
    QTest::newRow("bridge-scope-closed-before-execute-grant")<<30;
}
void TestForwardTlsSession::receivesPublishedPointSnapshotAndIncrement()
{
    QFETCH(int,contextMode);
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
            [fingerprint, partition](QByteArrayView actual)
                -> std::optional<TrustedForwardPeer> {
                if (actual != fingerprint) return std::nullopt;
                auto peer = trustedPeer();
                peer.supportedOptionalCapabilities={"controlContextV1","controlProtocolV1"};
                peer.trustedConfigRevisions[QStringLiteral("project-a")]
                    = QStringLiteral("revision-3");
                peer.publishedPointBindings.insert(QStringLiteral("project-a"),
                    {{QStringLiteral("point-1"),
                      {QStringLiteral("binding-1"), QStringLiteral("channel-1"),QStringLiteral("iec104"),QStringLiteral("doublePoint")}}});
                peer.pointPartitions.insert(QStringLiteral("project-a"),
                    partition);
                return peer;
            }, 7, &server);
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
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();caps.append("capabilityNegotiationV1");if(contextMode!=4)caps.append("controlContextV1");if(contextMode!=16)caps.append("controlProtocolV1");h["capabilities"]=caps;
    client.write(frame(QJsonDocument(h).toJson(QJsonDocument::Compact)));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(session && session->welcome(), 5000);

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
    QVERIFY(session->pointSnapshot(u"project-a"));
    QCOMPARE(session->pointSnapshot(u"project-a")->nextSequence, quint64{42});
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
    QCOMPARE(session->pointSnapshot(u"project-a")->nextSequence, quint64{43});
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
    if(contextMode>=17){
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
        if(contextMode==17||contextMode==18){QCOMPARE(receivedResult["state"],QJsonValue(contextMode==18?"result_unknown":"protocol_completed"));QCOMPARE(calls.load(),4);}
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
        c.status=ctl::ControlStatus::Dispatching;c.executionGeneration=7;c.createdAtUtc=c.updatedAtUtc=QDateTime::currentDateTimeUtc();c.deadlineUtc=c.createdAtUtc.addSecs(10);c.rowVersion=1;c.requestSha256=ctl::controlCommandDigest(c);QVERIFY(ctl::validateControlCommand(c));
        const auto instance=session->welcome()->instanceId;ctl::ProtocolControlAuthorization authority(c,instance,9);
        QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",c.projectId},{"commandId",c.commandId},{"nodeId",t.nodeId},
            {"instanceId",instance},{"sessionEpoch","7"},{"channelGeneration","9"},{"executionSha256",QString::fromLatin1(authority.executionDigest().toHex())},{"command",ctl::controlCommandToJson(c)}};
        if(contextMode==16){QVERIFY(!session->sendProtocolControl(request));client.disconnectFromHost();QTRY_VERIFY(!session);return;}
        if(contextMode==11){QTest::qWait(1600);QVERIFY(!session->sendProtocolControl(request));client.disconnectFromHost();QTRY_VERIFY(!session);return;}
        for(const auto field:{"instanceId","channelGeneration","executionSha256"}){auto wrong=request;wrong[field]="other";QVERIFY(!session->sendProtocolControl(wrong));}
        QVERIFY(session->sendProtocolControl(request));QVERIFY(!session->sendProtocolControl(request));QVERIFY(!session->queryProtocolControlContext(query));
        QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&received)).object(),request);
        QJsonObject completed{{"protocolVersion",1},{"messageType","ProtocolControlResult"},{"projectId",c.projectId},{"commandId",c.commandId},{"nodeId",t.nodeId},
            {"instanceId",instance},{"sessionEpoch","7"},{"executionSha256",request["executionSha256"]},{"requestSha256",QString::fromLatin1(c.requestSha256)},
            {"state","protocol_completed"},{"reasonCode","CONTROL_PROTOCOL_COMPLETED"},{"persisted",true}};
        auto e=wire::requestExecution(request);QVERIFY(e);int checks=0,results=0;QJsonObject last;
        QObject::connect(session,&ForwardTlsSession::protocolControlAuthorizationRequested,&server,[&](const auto &r){++checks;last=r;});
        QObject::connect(session,&ForwardTlsSession::protocolControlResultReceived,&server,[&](const auto &r){++results;QCOMPARE(r["state"],completed["state"]);});
        if(contextMode==12){client.write(frame(encode(completed)));QTRY_VERIFY(!session);QCOMPARE(results,0);return;}
        if(contextMode==8){client.write(frame(encode(wire::challenge(*e,instance,"execute",QString::fromLatin1(c.requestSha256)))));QTRY_VERIFY(!session);QCOMPARE(checks,0);return;}
        for(int phase=0;phase<2;++phase){
            const auto challenge=wire::challenge(*e,instance,phase?"execute":"select",QString::fromLatin1(c.requestSha256));
            client.write(frame(encode(challenge)));QTRY_COMPARE(checks,phase+1);QCOMPARE(last,challenge);
            if(contextMode==15){QTRY_VERIFY(!session);QCOMPARE(checks,1);return;}
            auto grant=authority.respond(last,[&](const auto&){return !(phase==1&&contextMode==7);});
            auto wrong=grant;wrong["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);QVERIFY(!session->sendProtocolControlAuthorization(wrong));
            QVERIFY(session->sendProtocolControlAuthorization(grant));QVERIFY(!session->sendProtocolControlAuthorization(grant));
            QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&received)).object(),grant);
            if(contextMode==10){client.write(frame(encode(challenge)));QTRY_VERIFY(!session);QCOMPARE(checks,1);return;}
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
    QTest::newRow("authorized") << 0;
    QTest::newRow("denied-at-start") << 1;
    QTest::newRow("revoked-after-prepare") << 3;
}

void TestForwardTlsSession::coordinatesPublicationWithFreshAuthorization()
{
    QFETCH(int, denyAtRead);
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
                if (candidate != fingerprint) return std::nullopt;
                return trustedPeer();
            }, 7, &server);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),
        QStringLiteral("client"),
        {cert(m_directory.path(), QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                  server.serverPort(), QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello(false, true)));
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
    powercommscada::identity::BoundedAuthenticationWorker identity(
        [current, token = issued->rawToken, activity, denyAtRead](QString *)
            -> std::unique_ptr<powercommscada::identity::IIdentityBackend> {
            return std::make_unique<FakePublicationIdentity>(
                current, token, activity, denyAtRead);
        });
    powercommscada::project::BoundedPublicationPreparationWorker publications(
        [pending, artifact, activity](QString *)
            -> std::unique_ptr<powercommscada::project::IPublicationTaskRepository> {
            return std::make_unique<FakePublicationTasks>(pending, activity, artifact);
        });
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
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &received)).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PrepareConfig")));
    client.write(frame(fixture("config-result-prepared")));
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
