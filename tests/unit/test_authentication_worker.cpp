#include "powercommscada/identity/AuthenticationWorker.h"

#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <QWaitCondition>

#include <future>
#include <memory>
#include <atomic>
#include <stdexcept>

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

struct LeaseProbe { std::atomic<bool> held{true};std::atomic<int> checks{0};std::atomic<QThread*> owner{nullptr}; };
class LeaseBackend final : public identity::IIdentityBackend {
public:
    explicit LeaseBackend(std::shared_ptr<LeaseProbe> probe):m_probe(std::move(probe)){}
    bool verifyAuthorizationLease() override {m_probe->owner=QThread::currentThread();++m_probe->checks;return m_probe->held;}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override{return {};}
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest) override{return {};}
    identity::LogoutResult logout(identity::LogoutRequest) override{return {};}
private: std::shared_ptr<LeaseProbe> m_probe;
};

struct ObservedLeaseProbe {
    std::atomic<int> observations{0};
    std::atomic<bool> rejected{false};
    std::atomic<QThread *> owner{nullptr};
    bool blockBeyondLifetime = false;
};
class ObservedLeaseBackend final : public identity::IIdentityBackend {
public:
    explicit ObservedLeaseBackend(std::shared_ptr<ObservedLeaseProbe> probe):m_probe(std::move(probe)){}
    void setAuthorizationLeaseObservation(std::function<bool(std::int64_t)> observer) override { m_observer=std::move(observer); }
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override {
        m_probe->owner=QThread::currentThread();
        for(int stage=0;stage<2;++stage){
            QThread::msleep(m_probe->blockBeyondLifetime
                ? identity::AuthorizationLeaseProof::LifetimeMilliseconds+100 : 850);
            // This fake backend models an owner-thread successful lease query;
            // production supplies the actual MySQL query's start timestamp.
            const auto started=identity::AuthorizationLeaseProof::observationStarted();
            ++m_probe->observations;
            if(!m_observer || !m_observer(started)){
                m_probe->rejected=true;return {};
            }
        }
        return {identity::AuthenticationOutcome::InvalidCredentials,
            identity::AuthenticationDiagnostic::CredentialsRejected,std::nullopt};
    }
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest) override{return {};}
    identity::LogoutResult logout(identity::LogoutRequest) override{return {};}
private:
    std::shared_ptr<ObservedLeaseProbe> m_probe;
    std::function<bool(std::int64_t)> m_observer;
};

identity::AuthenticationRequest request(QString username)
{
    return {std::move(username), QStringLiteral("secret"),
            QStringLiteral("ip:127.0.0.1"), QStringLiteral("/ops"), {}};
}

}  // namespace

namespace {
struct ParallelProbe {
    bool failFactory = false;
    QSemaphore primaryStarted, primaryContinue, readerStarted, readerContinue, logoutStarted, logoutContinue;
    std::atomic<int> mainChecks{0}, readChecks{0};
    QThread *primary = nullptr;
    QThread *reader = nullptr;
    std::atomic<bool> readerDestroyedOnOwner{false};
};

class ParallelBackend final : public identity::IIdentityBackend {
public:
    explicit ParallelBackend(std::shared_ptr<ParallelProbe> p) : probe(std::move(p)) {}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override { return {}; }
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest) override {
        if (++probe->mainChecks == 1) {
            probe->primary = QThread::currentThread();
            probe->primaryStarted.release();
            probe->primaryContinue.tryAcquire(1, 5000);
        }
        return {identity::CurrentSessionOutcome::InvalidSession, identity::CurrentSessionDiagnostic::SessionNotFound};
    }
    identity::SessionReaderFactory sessionReaderFactory() const override {
        if (probe->failFactory) throw std::runtime_error("reader unavailable");
        return [p = probe]() -> identity::ReadOnlySessionLookup {
            struct Owner {
                std::shared_ptr<ParallelProbe> probe;
                QThread *thread = QThread::currentThread();
                ~Owner() { probe->readerDestroyedOnOwner = thread == QThread::currentThread(); }
            };
            auto owner = std::shared_ptr<Owner>(new Owner{p});
            return [p, owner](identity::CurrentSessionRequest req) -> identity::CurrentSessionResult {
                if (req.recordActivity || req.nowUtc.timeSpec() != Qt::UTC || !req.nowUtc.isValid()
                    || QThread::currentThread() != owner->thread) return {};
                p->reader = QThread::currentThread();
                ++p->readChecks;
                p->readerStarted.release();
                p->readerContinue.tryAcquire(1, 5000);
                return {identity::CurrentSessionOutcome::InvalidSession, identity::CurrentSessionDiagnostic::SessionNotFound};
            };
        };
    }
    identity::LogoutResult logout(identity::LogoutRequest) override {
        probe->logoutStarted.release();
        probe->logoutContinue.tryAcquire(1, 5000);
        return {};
    }
private:
    std::shared_ptr<ParallelProbe> probe;
};
}

class TestAuthenticationWorker : public QObject
{
    Q_OBJECT

private slots:
    void ownsBackendOnWorkerThreadAndBoundsQueue();
    void stopCompletesRunningRequestAndRejectsQueuedRequest();
    void executesSessionReadAndLogoutOnSameWorkerThread();
    void readOnlyChecksOverlapRenewalAndFenceLogout();
    void stoppingInvalidatesConcurrentSessionCheck();
    void optionalReaderInitializationFailureKeepsPrimaryFifo();
    void reportsInitializationFailureWithoutAcceptingWork();
    void leaseProofExpiresWithoutRevivingEarlierEvidence();
    void idleLeaseLossInvalidatesProofWithoutAnHttpRequest();
    void normalStopInvalidatesProofWithoutReportingLeaseLoss();
    void delayedLeaseReplyCannotIssueFreshEvidence();
    void ownerThreadObservationsKeepLongOperationWithinLease();
    void lateOwnerObservationCannotReviveBlockedOperation();
};

void TestAuthenticationWorker::readOnlyChecksOverlapRenewalAndFenceLogout()
{
    auto probe = std::make_shared<ParallelProbe>();
    identity::AuthenticationWorkerPolicy policy;
    policy.maximumInFlightRequests = 4;
    identity::BoundedAuthenticationWorker worker(
        [probe](QString *) { return std::make_unique<ParallelBackend>(probe); }, policy);
    QVERIFY(worker.start());
    auto renewal = worker.submit(identity::CurrentSessionRequest{"renew", {}, true});
    QVERIFY(probe->primaryStarted.tryAcquire(1, 1000));
    auto read = worker.submit(identity::CurrentSessionRequest{"read", {}, false});
    QVERIFY(probe->readerStarted.tryAcquire(1, 1000));
    QVERIFY(probe->primary != probe->reader);
    auto logout = worker.submit(identity::LogoutRequest{"logout", {}});
    auto next = worker.submit(identity::CurrentSessionRequest{"after", {}, false});
    QVERIFY(logout.accepted() && next.accepted());
    QCOMPARE(worker.submit(identity::CurrentSessionRequest{"overflow", {}, false}).status,
             identity::AuthenticationSubmitStatus::CapacityExceeded);
    probe->primaryContinue.release();
    QTRY_VERIFY(renewal.result.isFinished());
    QVERIFY(!probe->logoutStarted.tryAcquire(1, 50));
    probe->readerContinue.release();
    QVERIFY(probe->logoutStarted.tryAcquire(1, 1000));
    QCOMPARE(read.result.result().outcome, identity::CurrentSessionOutcome::InvalidSession);
    QVERIFY(!next.result.isFinished());
    probe->logoutContinue.release();
    QTRY_VERIFY(next.result.isFinished());
    QCOMPARE(probe->readChecks.load(), 1);
    QVERIFY(worker.stop());
    QVERIFY(probe->readerDestroyedOnOwner);
}

void TestAuthenticationWorker::stoppingInvalidatesConcurrentSessionCheck()
{
    auto probe = std::make_shared<ParallelProbe>();
    identity::BoundedAuthenticationWorker worker(
        [probe](QString *) { return std::make_unique<ParallelBackend>(probe); });
    QVERIFY(worker.start());
    auto primary = worker.submit(identity::CurrentSessionRequest{"renew", {}, true});
    QVERIFY(probe->primaryStarted.tryAcquire(1, 1000));
    auto read = worker.submit(identity::CurrentSessionRequest{"read", {}, false});
    QVERIFY(probe->readerStarted.tryAcquire(1, 1000));
    auto queued = worker.submit(identity::CurrentSessionRequest{"renew2", {}, true});
    auto stop = std::async(std::launch::async, [&] { return worker.stop(); });
    QTRY_VERIFY(!worker.isRunning());
    probe->readerContinue.release();
    probe->primaryContinue.release();
    QVERIFY(stop.get());
    QCOMPARE(read.result.result().outcome, identity::CurrentSessionOutcome::ServiceUnavailable);
    QCOMPARE(queued.result.result().outcome, identity::CurrentSessionOutcome::ServiceUnavailable);
    QVERIFY(primary.result.isFinished());
    QCOMPARE(probe->readChecks.load(), 1);
    QVERIFY(probe->readerDestroyedOnOwner);
}

void TestAuthenticationWorker::optionalReaderInitializationFailureKeepsPrimaryFifo()
{
    auto probe = std::make_shared<ParallelProbe>();
    probe->failFactory = true;
    identity::BoundedAuthenticationWorker worker(
        [probe](QString *) { return std::make_unique<ParallelBackend>(probe); });
    QVERIFY(worker.start());
    auto primary = worker.submit(identity::CurrentSessionRequest{"renew", {}, true});
    QVERIFY(probe->primaryStarted.tryAcquire(1, 1000));
    auto read = worker.submit(identity::CurrentSessionRequest{"read", {}, false});
    QVERIFY(!probe->readerStarted.tryAcquire(1, 50));
    probe->primaryContinue.release();
    QTRY_VERIFY(read.result.isFinished());
    QVERIFY(primary.result.isFinished());
    QCOMPARE(read.result.result().outcome, identity::CurrentSessionOutcome::InvalidSession);
    QCOMPARE(probe->mainChecks.load(), 2);
    QVERIFY(worker.stop());
}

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

    // A read may not overtake a running request. Queue and execution times
    // stay separate, even when the token is invalid.
    auto login = worker.submit(request(QStringLiteral("blocking")));
    QVERIFY(login.accepted());
    {
        QMutexLocker locker(&probe->mutex);
        if (!probe->entered)
            probe->enteredCondition.wait(&probe->mutex, 5000);
    }
    auto session = worker.submit(identity::CurrentSessionRequest{
        QString(43, u'a'), {}, false});
    QTest::qSleep(10);
    {
        QMutexLocker locker(&probe->mutex);
        probe->released = true;
        probe->releaseCondition.wakeAll();
    }
    QVERIFY(session.accepted());
    session.result.waitForFinished();
    QCOMPARE(session.result.result().outcome,
             identity::CurrentSessionOutcome::InvalidSession);
    QVERIFY(session.result.result().queueMicros >= 5000);
    QVERIFY(session.result.result().backendMicros >= 0);
    QCOMPARE(identity::CurrentSessionResult{}.queueMicros, -1);
    QCOMPARE(identity::CurrentSessionResult{}.backendMicros, -1);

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

void TestAuthenticationWorker::leaseProofExpiresWithoutRevivingEarlierEvidence()
{
    identity::AuthorizationLeaseProof proof;QVERIFY(!proof.usable());
    proof.beginEpoch();QVERIFY(proof.renew(10));const auto first=proof.stamp();QVERIFY(proof.usable(first));
    QTest::qSleep(20);QVERIFY(!proof.usable(first));QVERIFY(!proof.renew());
    proof.beginEpoch();QVERIFY(proof.renew());QVERIFY(proof.usable());QVERIFY(!proof.usable(first));
    const auto second=proof.stamp();QVERIFY(proof.invalidate());QVERIFY(!proof.usable(second));QVERIFY(!proof.renew());
}

void TestAuthenticationWorker::idleLeaseLossInvalidatesProofWithoutAnHttpRequest()
{
    const auto lease=std::make_shared<LeaseProbe>();std::atomic<int> lost{0};
    identity::BoundedAuthenticationWorker worker([lease](QString*){return std::make_unique<LeaseBackend>(lease);});
    worker.setAuthorizationLeaseLostHandler([&]{++lost;});
    const auto proof=worker.authorizationLeaseProof();QVERIFY(!proof->usable());QVERIFY(worker.start());
    const auto stamp=proof->stamp();QVERIFY(proof->usable(stamp));
    QTRY_VERIFY_WITH_TIMEOUT(lease->checks.load()>=3,2000);QVERIFY(lease->owner.load()!=QThread::currentThread());
    lease->held=false;
    QTRY_VERIFY_WITH_TIMEOUT(lost.load()>0,2000);QVERIFY(!proof->usable(stamp));
    QTRY_VERIFY_WITH_TIMEOUT(!worker.isRunning(),2000);QVERIFY(!worker.submit(request("ignored")).accepted());
    lease->held=true;QTest::qWait(300);QVERIFY(!proof->usable());QVERIFY(worker.stop());
}

void TestAuthenticationWorker::normalStopInvalidatesProofWithoutReportingLeaseLoss()
{
    const auto lease=std::make_shared<LeaseProbe>();std::atomic<int> lost{0};
    identity::BoundedAuthenticationWorker worker([lease](QString*){return std::make_unique<LeaseBackend>(lease);});
    worker.setAuthorizationLeaseLostHandler([&]{++lost;});QVERIFY(worker.start());
    const auto proof=worker.authorizationLeaseProof();QVERIFY(proof->usable());
    QVERIFY(worker.stop());QVERIFY(!proof->usable());QCOMPARE(lost.load(),0);
}

void TestAuthenticationWorker::delayedLeaseReplyCannotIssueFreshEvidence()
{
    identity::AuthorizationLeaseProof proof;proof.beginEpoch();
    const auto started=proof.observationStarted();QTest::qSleep(20);
    QVERIFY(!proof.renewFrom(started,10));QVERIFY(!proof.usable());QVERIFY(!proof.renew());
    proof.beginEpoch();QVERIFY(proof.renew());
    QVERIFY(!proof.renewFrom(0));QVERIFY(!proof.usable());QVERIFY(!proof.renew());
}

void TestAuthenticationWorker::ownerThreadObservationsKeepLongOperationWithinLease()
{
    const auto probe=std::make_shared<ObservedLeaseProbe>();
    identity::BoundedAuthenticationWorker worker([probe](QString*){return std::make_unique<ObservedLeaseBackend>(probe);});
    QVERIFY(worker.start());const auto proof=worker.authorizationLeaseProof();const auto epoch=proof->stamp();
    QElapsedTimer elapsed;elapsed.start();auto submitted=worker.submit(request("operator"));QVERIFY(submitted.accepted());
    while(!submitted.result.isFinished()&&elapsed.elapsed()<5000){QVERIFY(proof->usable(epoch));QTest::qSleep(10);}
    QVERIFY(submitted.result.isFinished());QVERIFY(elapsed.elapsed()>=1500);
    QCOMPARE(submitted.result.result().outcome,identity::AuthenticationOutcome::InvalidCredentials);
    QCOMPARE(probe->observations.load(),2);QVERIFY(!probe->rejected.load());
    QVERIFY(probe->owner.load()!=QThread::currentThread());QVERIFY(proof->usable(epoch));QVERIFY(worker.isRunning());
    QVERIFY(worker.stop());
}

void TestAuthenticationWorker::lateOwnerObservationCannotReviveBlockedOperation()
{
    const auto probe=std::make_shared<ObservedLeaseProbe>();probe->blockBeyondLifetime=true;std::atomic<int> lost{0};
    identity::BoundedAuthenticationWorker worker([probe](QString*){return std::make_unique<ObservedLeaseBackend>(probe);});
    worker.setAuthorizationLeaseLostHandler([&]{++lost;});QVERIFY(worker.start());
    const auto proof=worker.authorizationLeaseProof();const auto epoch=proof->stamp();
    auto submitted=worker.submit(request("operator"));QVERIFY(submitted.accepted());
    QTRY_VERIFY_WITH_TIMEOUT(submitted.result.isFinished(),4000);
    QCOMPARE(submitted.result.result().outcome,identity::AuthenticationOutcome::ServiceUnavailable);
    QCOMPARE(probe->observations.load(),1);QVERIFY(probe->rejected.load());QVERIFY(!proof->usable(epoch));
    QTRY_VERIFY_WITH_TIMEOUT(lost.load()>0&&!worker.isRunning(),2000);QVERIFY(worker.stop());
}

QTEST_APPLESS_MAIN(TestAuthenticationWorker)

#include "test_authentication_worker.moc"
