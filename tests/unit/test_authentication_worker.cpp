#include "powercommscada/identity/AuthenticationWorker.h"

#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QTest>
#include <QThread>
#include <QWaitCondition>

#include <future>
#include <memory>

using namespace powercommscada;

namespace {

struct BackendProbe
{
    QMutex mutex;
    QWaitCondition enteredCondition;
    QWaitCondition releaseCondition;
    QThread *factoryThread = nullptr;
    QThread *authenticationThread = nullptr;
    QThread *sessionThread = nullptr;
    QThread *logoutThread = nullptr;
    QThread *destructionThread = nullptr;
    QDateTime requestTime;
    bool entered = false;
    bool released = false;
};

class BlockingBackend final : public identity::IIdentityBackend
{
public:
    explicit BlockingBackend(std::shared_ptr<BackendProbe> value)
        : probe(std::move(value))
    {
    }

    ~BlockingBackend() override
    {
        QMutexLocker locker(&probe->mutex);
        probe->destructionThread = QThread::currentThread();
    }

    identity::AuthenticationResult authenticate(
        identity::AuthenticationRequest request) override
    {
        QMutexLocker locker(&probe->mutex);
        probe->authenticationThread = QThread::currentThread();
        probe->requestTime = request.nowUtc;
        probe->entered = true;
        probe->enteredCondition.wakeAll();
        while (!probe->released)
            probe->releaseCondition.wait(&probe->mutex);
        return {identity::AuthenticationOutcome::InvalidCredentials,
                identity::AuthenticationDiagnostic::CredentialsRejected,
                std::nullopt};
    }

    identity::CurrentSessionResult currentSession(
        identity::CurrentSessionRequest request) override
    {
        QMutexLocker locker(&probe->mutex);
        probe->sessionThread = QThread::currentThread();
        if (!request.nowUtc.isValid() || request.nowUtc.timeSpec() != Qt::UTC) {
            return {identity::CurrentSessionOutcome::ServiceUnavailable,
                    identity::CurrentSessionDiagnostic::RequestInvalid,
                    std::nullopt};
        }
        return {identity::CurrentSessionOutcome::InvalidSession,
                identity::CurrentSessionDiagnostic::SessionNotFound,
                std::nullopt};
    }

    identity::LogoutResult logout(identity::LogoutRequest request) override
    {
        QMutexLocker locker(&probe->mutex);
        probe->logoutThread = QThread::currentThread();
        if (!request.nowUtc.isValid() || request.nowUtc.timeSpec() != Qt::UTC) {
            return {identity::LogoutOutcome::ServiceUnavailable,
                    identity::LogoutDiagnostic::RequestInvalid};
        }
        return {identity::LogoutOutcome::Success,
                identity::LogoutDiagnostic::SessionAlreadyAbsent};
    }

private:
    std::shared_ptr<BackendProbe> probe;
};

identity::AuthenticationRequest request(QString username)
{
    return {std::move(username), QStringLiteral("secret"),
            QStringLiteral("ip:127.0.0.1"), QStringLiteral("/ops"), {}};
}

}  // namespace

class TestAuthenticationWorker : public QObject
{
    Q_OBJECT

private slots:
    void ownsBackendOnWorkerThreadAndBoundsQueue();
    void stopCompletesRunningRequestAndRejectsQueuedRequest();
    void executesSessionReadAndLogoutOnSameWorkerThread();
    void reportsInitializationFailureWithoutAcceptingWork();
};

void TestAuthenticationWorker::ownsBackendOnWorkerThreadAndBoundsQueue()
{
    const auto probe = std::make_shared<BackendProbe>();
    QThread *callerThread = QThread::currentThread();
    identity::AuthenticationWorkerPolicy policy;
    policy.maximumInFlightRequests = 1;
    identity::BoundedAuthenticationWorker worker(
        [probe](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            {
                QMutexLocker locker(&probe->mutex);
                probe->factoryThread = QThread::currentThread();
            }
            return std::make_unique<BlockingBackend>(probe);
        },
        policy);

    QString error;
    QVERIFY2(worker.start(&error), qPrintable(error));
    QVERIFY(worker.isRunning());
    auto first = worker.submit(request(QStringLiteral("epacs")));
    QVERIFY(first.accepted());

    {
        QMutexLocker locker(&probe->mutex);
        if (!probe->entered)
            probe->enteredCondition.wait(&probe->mutex, 5000);
        QVERIFY(probe->entered);
    }

    auto overflow = worker.submit(request(QStringLiteral("other")));
    QCOMPARE(overflow.status,
             identity::AuthenticationSubmitStatus::CapacityExceeded);
    QVERIFY(!overflow.result.isValid());

    {
        QMutexLocker locker(&probe->mutex);
        probe->released = true;
        probe->releaseCondition.wakeAll();
    }
    first.result.waitForFinished();
    QCOMPARE(first.result.result().outcome,
             identity::AuthenticationOutcome::InvalidCredentials);
    QVERIFY2(worker.stop(&error), qPrintable(error));
    QVERIFY(!worker.isRunning());

    const auto stopped = worker.submit(request(QStringLiteral("after-stop")));
    QCOMPARE(stopped.status, identity::AuthenticationSubmitStatus::NotRunning);
    QVERIFY(!stopped.result.isValid());

    QMutexLocker locker(&probe->mutex);
    QVERIFY(probe->factoryThread != nullptr);
    QCOMPARE(probe->factoryThread, probe->authenticationThread);
    QCOMPARE(probe->factoryThread, probe->destructionThread);
    QVERIFY(probe->factoryThread != callerThread);
    QVERIFY(probe->requestTime.isValid());
    QCOMPARE(probe->requestTime.timeSpec(), Qt::UTC);
}

void TestAuthenticationWorker::stopCompletesRunningRequestAndRejectsQueuedRequest()
{
    const auto probe = std::make_shared<BackendProbe>();
    identity::AuthenticationWorkerPolicy policy;
    policy.maximumInFlightRequests = 2;
    identity::BoundedAuthenticationWorker worker(
        [probe](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<BlockingBackend>(probe);
        },
        policy);
    QVERIFY(worker.start());

    auto running = worker.submit(request(QStringLiteral("first")));
    QVERIFY(running.accepted());
    {
        QMutexLocker locker(&probe->mutex);
        if (!probe->entered)
            probe->enteredCondition.wait(&probe->mutex, 5000);
        QVERIFY(probe->entered);
    }
    auto queued = worker.submit(request(QStringLiteral("second")));
    QVERIFY(queued.accepted());

    auto stopping = std::async(std::launch::async, [&worker] {
        return worker.stop();
    });
    QElapsedTimer timer;
    timer.start();
    identity::AuthenticationSubmitStatus observed =
        identity::AuthenticationSubmitStatus::CapacityExceeded;
    while (observed == identity::AuthenticationSubmitStatus::CapacityExceeded
           && timer.elapsed() < 5000) {
        observed = worker.submit(request(QStringLiteral("during-stop"))).status;
        QThread::yieldCurrentThread();
    }
    QCOMPARE(observed, identity::AuthenticationSubmitStatus::ShuttingDown);

    {
        QMutexLocker locker(&probe->mutex);
        probe->released = true;
        probe->releaseCondition.wakeAll();
    }
    running.result.waitForFinished();
    QCOMPARE(running.result.result().outcome,
             identity::AuthenticationOutcome::InvalidCredentials);
    queued.result.waitForFinished();
    const auto rejected = queued.result.result();
    QCOMPARE(rejected.outcome, identity::AuthenticationOutcome::ServiceUnavailable);
    QCOMPARE(rejected.diagnostic,
             identity::AuthenticationDiagnostic::AuthenticationWorkerUnavailable);
    QVERIFY(stopping.get());
}

void TestAuthenticationWorker::executesSessionReadAndLogoutOnSameWorkerThread()
{
    const auto probe = std::make_shared<BackendProbe>();
    identity::BoundedAuthenticationWorker worker(
        [probe](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            {
                QMutexLocker locker(&probe->mutex);
                probe->factoryThread = QThread::currentThread();
            }
            return std::make_unique<BlockingBackend>(probe);
        });
    QVERIFY(worker.start());

    auto session = worker.submit(identity::CurrentSessionRequest{
        QString(43, u'a'), {}, false});
    QVERIFY(session.accepted());
    session.result.waitForFinished();
    QCOMPARE(session.result.result().outcome,
             identity::CurrentSessionOutcome::InvalidSession);

    auto logout = worker.submit(identity::LogoutRequest{QString(43, u'a'), {}});
    QVERIFY(logout.accepted());
    logout.result.waitForFinished();
    QVERIFY(logout.result.result().succeeded());
    QVERIFY(worker.stop());

    QMutexLocker locker(&probe->mutex);
    QCOMPARE(probe->factoryThread, probe->sessionThread);
    QCOMPARE(probe->factoryThread, probe->logoutThread);
    QCOMPARE(probe->factoryThread, probe->destructionThread);
}

void TestAuthenticationWorker::reportsInitializationFailureWithoutAcceptingWork()
{
    identity::BoundedAuthenticationWorker worker(
        [](QString *error) -> std::unique_ptr<identity::IIdentityBackend> {
            if (error)
                *error = QStringLiteral("测试初始化失败");
            return nullptr;
        });

    QString error;
    QVERIFY(!worker.start(&error));
    QCOMPARE(error, QStringLiteral("测试初始化失败"));
    const auto rejected = worker.submit(request(QStringLiteral("epacs")));
    QCOMPARE(rejected.status, identity::AuthenticationSubmitStatus::NotRunning);
    QVERIFY(worker.stop());
}

QTEST_APPLESS_MAIN(TestAuthenticationWorker)

#include "test_authentication_worker.moc"
