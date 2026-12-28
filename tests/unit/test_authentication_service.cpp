#include "powercommscada/identity/AuthenticationService.h"
#include "powercommscada/identity/AuthorizationLeaseProof.h"

#include <QElapsedTimer>
#include <QMutex>
#include <QThread>
#include <QMutexLocker>
#include <QTest>
#include <QWaitCondition>

#include <future>
#include <stdexcept>
#include <thread>

using namespace powercommscada;

namespace {

const QDateTime kNow = QDateTime::fromString(
    QStringLiteral("2026-09-22T10:00:00.000Z"), Qt::ISODateWithMs);

identity::StoredPasswordHash passwordRecord(char marker = 'h')
{
    return identity::StoredPasswordHash{
        identity::PasswordHasher::algorithmId(),
        identity::PasswordHasher::formatVersion(),
        600000,
        QByteArray(16, 's'),
        QByteArray(32, marker),
        QStringLiteral("identity.password.pepper.v1"),
    };
}

identity::LoginIdentityRecord loginIdentity()
{
    identity::LoginIdentityRecord result;
    result.user.userId = QStringLiteral("user-001");
    result.user.username = QStringLiteral("epacs");
    result.user.normalizedUsername = QStringLiteral("epacs");
    result.user.displayName = QStringLiteral("系统管理员");
    result.user.enabled = true;
    result.user.authzVersion = 3;
    result.user.rowVersion = 2;
    result.user.createdAtUtc = kNow.addDays(-1);
    result.user.updatedAtUtc = kNow.addSecs(-10);
    result.password = passwordRecord();
    return result;
}

identity::AuthorizationSnapshot authorization()
{
    identity::RoleBinding binding;
    binding.subjectId = QStringLiteral("user-001");
    binding.roleId = QStringLiteral("role-ops");
    binding.projectId = QStringLiteral("project-001");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions = {QStringLiteral("workspace.ops.enter")};
    return identity::AuthorizationSnapshot{3, {binding}};
}

QVector<identity::WorkspaceDefinition> workspaces()
{
    return {
        identity::WorkspaceDefinition{
            QStringLiteral("ops"), QStringLiteral("运行监控"),
            QStringLiteral("workspace.ops.enter"), QStringLiteral("/ops"),
            QStringLiteral("monitor"), 10, true},
        identity::WorkspaceDefinition{
            QStringLiteral("engineering"), QStringLiteral("工程配置"),
            QStringLiteral("workspace.engineering.enter"),
            QStringLiteral("/engineering"), QStringLiteral("engineering"),
            20, true},
    };
}

class FakeIdentityRepository final : public identity::IIdentityRepository
{
public:
    std::optional<identity::LoginIdentityRecord> login = loginIdentity();
    std::optional<identity::LoginIdentityRecord> current = loginIdentity();

    persistence::DbResult<identity::LoginIdentityRecord> create(
        const identity::LoginIdentityRecord &record) override
    {
        return persistence::DbResult<identity::LoginIdentityRecord>::success(record);
    }

    persistence::DbResult<std::optional<identity::LoginIdentityRecord>> findForLogin(
        QStringView) override
    {
        return persistence::DbResult<std::optional<identity::LoginIdentityRecord>>::success(
            login);
    }

    persistence::DbResult<std::optional<identity::LoginIdentityRecord>> findById(
        QStringView) override
    {
        return persistence::DbResult<std::optional<identity::LoginIdentityRecord>>::success(
            current);
    }
};

class FakeAuthorizationRepository final : public identity::IAuthorizationRepository
{
public:
    identity::AuthorizationSnapshot snapshot = authorization();

    persistence::DbResult<identity::RoleDefinition> createRole(
        const identity::RoleDefinition &role) override
    {
        return persistence::DbResult<identity::RoleDefinition>::success(role);
    }

    persistence::DbResult<identity::SubjectRoleScopeBinding> createBinding(
        const identity::SubjectRoleScopeBinding &binding) override
    {
        return persistence::DbResult<identity::SubjectRoleScopeBinding>::success(binding);
    }

    persistence::DbResult<identity::AuthorizationSnapshot> loadForHumanUser(
        QStringView) override
    {
        return persistence::DbResult<identity::AuthorizationSnapshot>::success(snapshot);
    }
};

class FakeSessionRepository final : public identity::ISessionRepository
{
public:
    int createdCount = 0;
    std::optional<identity::SessionRecord> created;

    persistence::DbResult<identity::SessionRecord> create(
        const identity::SessionRecord &session) override
    {
        ++createdCount;
        created = session;
        return persistence::DbResult<identity::SessionRecord>::success(session);
    }

    persistence::DbResult<std::optional<identity::SessionRecord>> findByTokenHash(
        QByteArrayView) override
    {
        return persistence::DbResult<std::optional<identity::SessionRecord>>::success(
            created);
    }

    persistence::DbResult<identity::SessionRecord> recordActivity(
        QStringView, quint64, const QDateTime &, const QDateTime &) override
    {
        return persistence::DbResult<identity::SessionRecord>::success(*created);
    }

    persistence::DbResult<identity::SessionRecord> revokeByTokenHash(
        QByteArrayView, const QDateTime &, QStringView) override
    {
        return persistence::DbResult<identity::SessionRecord>::success(*created);
    }

    persistence::DbResult<quint64> revokeAllForUser(
        QStringView, const QDateTime &, QStringView) override
    {
        return persistence::DbResult<quint64>::success(0);
    }
};

class ImmediatePasswordExecutor final
    : public identity::IPasswordVerificationExecutor
{
public:
    identity::PasswordVerification result = identity::PasswordVerification::Match;
    identity::PasswordVerificationSubmitStatus submitStatus =
        identity::PasswordVerificationSubmitStatus::Accepted;
    QVector<identity::StoredPasswordHash> submittedRecords;

    identity::PasswordVerificationSubmission submit(
        QString, identity::StoredPasswordHash record) override
    {
        submittedRecords.push_back(std::move(record));
        if (submitStatus != identity::PasswordVerificationSubmitStatus::Accepted)
            return {submitStatus, {}};
        std::promise<identity::PasswordVerification> promise;
        auto future = promise.get_future();
        promise.set_value(result);
        return {identity::PasswordVerificationSubmitStatus::Accepted,
                std::move(future)};
    }
};

class PendingPasswordExecutor final
    : public identity::IPasswordVerificationExecutor
{
public:
    identity::PasswordVerificationSubmission submit(
        QString, identity::StoredPasswordHash) override
    {
        promise = std::make_shared<std::promise<identity::PasswordVerification>>();
        return {identity::PasswordVerificationSubmitStatus::Accepted,
                promise->get_future()};
    }

    std::shared_ptr<std::promise<identity::PasswordVerification>> promise;
};

class SlowPasswordExecutor final : public identity::IPasswordVerificationExecutor
{
public:
    ~SlowPasswordExecutor() override { if (job.joinable()) job.join(); }
    identity::PasswordVerificationSubmission submit(
        QString, identity::StoredPasswordHash) override
    {
        auto promise = std::make_shared<std::promise<identity::PasswordVerification>>();
        auto future = promise->get_future();
        job = std::thread([promise] {
            std::this_thread::sleep_for(std::chrono::milliseconds(
                identity::AuthorizationLeaseProof::LifetimeMilliseconds + 300));
            promise->set_value(identity::PasswordVerification::Match);
        });
        return {identity::PasswordVerificationSubmitStatus::Accepted, std::move(future)};
    }
private:
    std::thread job;
};

class BlockingPepperProvider final : public identity::IPasswordPepperProvider
{
public:
    std::optional<QByteArray> resolve(QStringView) const override
    {
        QMutexLocker locker(&mutex);
        entered = true;
        enteredCondition.wakeAll();
        while (!released)
            releaseCondition.wait(&mutex);
        return std::nullopt;
    }

    bool waitUntilEntered()
    {
        QMutexLocker locker(&mutex);
        if (!entered)
            enteredCondition.wait(&mutex, 5000);
        return entered;
    }

    void release()
    {
        QMutexLocker locker(&mutex);
        released = true;
        releaseCondition.wakeAll();
    }

private:
    mutable QMutex mutex;
    mutable QWaitCondition enteredCondition;
    mutable QWaitCondition releaseCondition;
    mutable bool entered = false;
    mutable bool released = false;
};

identity::AuthenticationRequest request(QString username = QStringLiteral("epacs"),
                                        QString source = QStringLiteral("ip:127.0.0.1"))
{
    return identity::AuthenticationRequest{
        std::move(username), QStringLiteral("secret"), std::move(source),
        QStringLiteral("/ops/overview"), kNow};
}

}  // namespace

class TestAuthenticationService : public QObject
{
    Q_OBJECT

private slots:
    void limitsAccountAndSourceWithIndependentBuckets();
    void successfulLoginCreatesSessionAndComputesWorkspaces();
    void missingWrongDisabledAndBackendFailuresSharePublicOutcome();
    void repeatedFailuresAreLimitedBeforePasswordWork();
    void rejectsUnsafeReturnPathAndConcurrentAuthorizationChange();
    void mapsPasswordQueueTimeoutWithoutCreatingSession();
    void boundedPasswordExecutorRejectsWorkAboveCapacity();
    void slowPasswordFutureKeepsOwnerLeaseProofAndCreatesSession();
    void leaseFailureBeforePasswordResultCannotCreateSession_data();
    void leaseFailureBeforePasswordResultCannotCreateSession();
    void passwordWaitUsesOneDeadlineIncludingLeaseProbeTime();
};

void TestAuthenticationService::limitsAccountAndSourceWithIndependentBuckets()
{
    identity::LoginAttemptPolicy policy;
    policy.accountFailureLimit = 3;
    policy.sourceFailureLimit = 4;
    identity::LoginAttemptLimiter attempts(policy);

    QCOMPARE(attempts.recordFailure(QStringLiteral("用户"), QStringLiteral("ip:a"), kNow),
             identity::LoginAttemptDecision::Allowed);
    QCOMPARE(attempts.recordFailure(QStringLiteral("用户"), QStringLiteral("ip:b"), kNow),
             identity::LoginAttemptDecision::Allowed);
    QCOMPARE(attempts.recordFailure(QStringLiteral("用户"), QStringLiteral("ip:c"), kNow),
             identity::LoginAttemptDecision::AccountLimited);
    QCOMPARE(attempts.check(QStringLiteral("用户"), QStringLiteral("ip:new"), kNow),
             identity::LoginAttemptDecision::AccountLimited);

    identity::LoginAttemptLimiter sourceAttempts(policy);
    for (int index = 0; index < 3; ++index) {
        QCOMPARE(sourceAttempts.recordFailure(
                     QStringLiteral("user-%1").arg(index),
                     QStringLiteral("ip:sweep"), kNow),
                 identity::LoginAttemptDecision::Allowed);
    }
    QCOMPARE(sourceAttempts.recordFailure(QStringLiteral("user-3"),
                                          QStringLiteral("ip:sweep"), kNow),
             identity::LoginAttemptDecision::SourceLimited);
    QCOMPARE(sourceAttempts.check(QStringLiteral("new-user"),
                                  QStringLiteral("ip:sweep"), kNow),
             identity::LoginAttemptDecision::SourceLimited);

    sourceAttempts.recordSuccess(QStringLiteral("user-3"), kNow);
    QCOMPARE(sourceAttempts.check(QStringLiteral("user-3"),
                                  QStringLiteral("ip:clean"), kNow),
             identity::LoginAttemptDecision::Allowed);
    QCOMPARE(sourceAttempts.check(QStringLiteral("another"),
                                  QStringLiteral("ip:sweep"), kNow),
             identity::LoginAttemptDecision::SourceLimited);

    identity::LoginAttemptLimiter resetAttempts(policy);
    resetAttempts.recordFailure(QStringLiteral("reset-me"),
                                QStringLiteral("ip:one"), kNow);
    resetAttempts.recordFailure(QStringLiteral("reset-me"),
                                QStringLiteral("ip:two"), kNow);
    resetAttempts.recordSuccess(QStringLiteral("reset-me"), kNow);
    QCOMPARE(resetAttempts.check(QStringLiteral("reset-me"),
                                 QStringLiteral("ip:clean"), kNow),
             identity::LoginAttemptDecision::Allowed);

    identity::LoginAttemptPolicy capacityPolicy = policy;
    capacityPolicy.maximumAccountBuckets = 1;
    capacityPolicy.maximumSourceBuckets = 1;
    identity::LoginAttemptLimiter capacityAttempts(capacityPolicy);
    QCOMPARE(capacityAttempts.recordFailure(QStringLiteral("first"),
                                            QStringLiteral("ip:first"), kNow),
             identity::LoginAttemptDecision::Allowed);
    QCOMPARE(capacityAttempts.recordFailure(QStringLiteral("second"),
                                            QStringLiteral("ip:second"), kNow),
             identity::LoginAttemptDecision::CapacityExceeded);
}

void TestAuthenticationService::successfulLoginCreatesSessionAndComputesWorkspaces()
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    ImmediatePasswordExecutor passwords;
    identity::LoginAttemptLimiter attempts;
    identity::AuthenticationService service(
        identities, authorizations, sessions, passwords, attempts,
        passwordRecord('d'), workspaces());

    const identity::AuthenticationResult result = service.authenticate(request());
    QVERIFY(result.succeeded());
    QCOMPARE(sessions.createdCount, 1);
    QCOMPARE(result.success->issuedSession.rawToken.size(), 43);
    QCOMPARE(result.success->issuedSession.record.authzVersionAtIssue, quint64{3});
    QCOMPARE(result.success->workspaceAccess.decision,
             identity::WorkspaceEntryDecision::EnterSingle);
    QCOMPARE(result.success->workspaceAccess.availableWorkspaces.size(), 1);
    QCOMPARE(result.success->workspaceAccess.availableWorkspaces.front().id,
             QStringLiteral("ops"));
    QCOMPARE(result.success->validatedReturnPath,
             QStringLiteral("/ops/overview"));
    QVERIFY(!result.success->passwordRehashRequired);
}

void TestAuthenticationService::missingWrongDisabledAndBackendFailuresSharePublicOutcome()
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    ImmediatePasswordExecutor passwords;
    identity::LoginAttemptPolicy limiterPolicy;
    limiterPolicy.accountFailureLimit = 100;
    limiterPolicy.sourceFailureLimit = 100;
    identity::LoginAttemptLimiter attempts(limiterPolicy);
    identity::AuthenticationService service(
        identities, authorizations, sessions, passwords, attempts,
        passwordRecord('d'), workspaces());

    identities.login = std::nullopt;
    passwords.result = identity::PasswordVerification::Mismatch;
    const auto missing = service.authenticate(request(QStringLiteral("missing")));
    QCOMPARE(missing.outcome, identity::AuthenticationOutcome::InvalidCredentials);
    QCOMPARE(passwords.submittedRecords.back().derivedKey, QByteArray(32, 'd'));

    identities.login = loginIdentity();
    passwords.result = identity::PasswordVerification::Mismatch;
    const auto wrong = service.authenticate(request());
    QCOMPARE(wrong.outcome, identity::AuthenticationOutcome::InvalidCredentials);

    identities.login->user.enabled = false;
    passwords.result = identity::PasswordVerification::Match;
    const auto disabled = service.authenticate(request());
    QCOMPARE(disabled.outcome, identity::AuthenticationOutcome::InvalidCredentials);

    identities.login = loginIdentity();
    passwords.result = identity::PasswordVerification::PepperUnavailable;
    const auto missingPepper = service.authenticate(request());
    QCOMPARE(missingPepper.outcome,
             identity::AuthenticationOutcome::InvalidCredentials);
    QCOMPARE(missingPepper.diagnostic,
             identity::AuthenticationDiagnostic::CredentialBackendUnavailable);

    identities.login = loginIdentity();
    identities.login->user.passwordChangeRequired = true;
    identities.current->user.passwordChangeRequired = true;
    passwords.result = identity::PasswordVerification::Match;
    const auto passwordChange = service.authenticate(
        request(QStringLiteral("change-required"), QStringLiteral("ip:change")));
    QVERIFY(passwordChange.succeeded());
    QVERIFY(passwordChange.success->user.passwordChangeRequired);
    // The legacy flag no longer redirects users or changes assigned grants.
    QCOMPARE(passwordChange.success->authorization.bindings.size(), 1);
    QCOMPARE(passwordChange.success->authorization.bindings.front().permissions,
             authorizations.snapshot.bindings.front().permissions);
    QCOMPARE(passwordChange.success->workspaceAccess.availableWorkspaces.size(), 1);
    QCOMPARE(passwordChange.success->workspaceAccess.availableWorkspaces.front().id, QStringLiteral("ops"));
    QCOMPARE(passwordChange.success->validatedReturnPath, QStringLiteral("/ops/overview"));
    QCOMPARE(sessions.createdCount, 1);
}

void TestAuthenticationService::repeatedFailuresAreLimitedBeforePasswordWork()
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    ImmediatePasswordExecutor passwords;
    passwords.result = identity::PasswordVerification::Mismatch;
    identity::LoginAttemptPolicy policy;
    policy.accountFailureLimit = 2;
    policy.sourceFailureLimit = 20;
    identity::LoginAttemptLimiter attempts(policy);
    identity::AuthenticationService service(
        identities, authorizations, sessions, passwords, attempts,
        passwordRecord('d'), workspaces());

    QCOMPARE(service.authenticate(request()).outcome,
             identity::AuthenticationOutcome::InvalidCredentials);
    QCOMPARE(service.authenticate(request()).outcome,
             identity::AuthenticationOutcome::InvalidCredentials);
    const qsizetype submittedBeforeLimit = passwords.submittedRecords.size();
    const auto limited = service.authenticate(request());
    QCOMPARE(limited.outcome, identity::AuthenticationOutcome::RateLimited);
    QCOMPARE(limited.diagnostic,
             identity::AuthenticationDiagnostic::AccountLimited);
    QCOMPARE(passwords.submittedRecords.size(), submittedBeforeLimit);
}

void TestAuthenticationService::rejectsUnsafeReturnPathAndConcurrentAuthorizationChange()
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    ImmediatePasswordExecutor passwords;
    identity::LoginAttemptLimiter attempts;
    identity::AuthenticationService service(
        identities, authorizations, sessions, passwords, attempts,
        passwordRecord('d'), workspaces());

    auto unsafe = request();
    unsafe.returnPath = QStringLiteral("//outside.example/path");
    QCOMPARE(service.authenticate(std::move(unsafe)).outcome,
             identity::AuthenticationOutcome::InvalidRequest);
    QCOMPARE(passwords.submittedRecords.size(), 0);

    authorizations.snapshot.authzVersion = 4;
    const auto changed = service.authenticate(request());
    QCOMPARE(changed.outcome,
             identity::AuthenticationOutcome::ServiceUnavailable);
    QCOMPARE(changed.diagnostic,
             identity::AuthenticationDiagnostic::AuthorizationChangedDuringLogin);
    QCOMPARE(sessions.createdCount, 0);

    passwords.submitStatus =
        identity::PasswordVerificationSubmitStatus::CapacityExceeded;
    authorizations.snapshot.authzVersion = 3;
    const auto busy = service.authenticate(request(QStringLiteral("other")));
    QCOMPARE(busy.outcome, identity::AuthenticationOutcome::ServiceBusy);
}

void TestAuthenticationService::mapsPasswordQueueTimeoutWithoutCreatingSession()
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    PendingPasswordExecutor passwords;
    identity::LoginAttemptLimiter attempts;
    identity::AuthenticationPolicy policy;
    policy.passwordVerificationTimeoutMilliseconds = 1;
    identity::AuthenticationService service(
        identities, authorizations, sessions, passwords, attempts,
        passwordRecord('d'), workspaces(), identity::PasswordHasher{},
        identity::SessionTokenService{}, policy);

    const auto result = service.authenticate(request());
    QCOMPARE(result.outcome, identity::AuthenticationOutcome::ServiceUnavailable);
    QCOMPARE(result.diagnostic,
             identity::AuthenticationDiagnostic::PasswordVerificationTimedOut);
    QCOMPARE(sessions.createdCount, 0);
}

void TestAuthenticationService::boundedPasswordExecutorRejectsWorkAboveCapacity()
{
    BlockingPepperProvider peppers;
    identity::BoundedPasswordVerificationExecutor executor(
        identity::PasswordHasher{}, peppers, 1, 1);
    auto first = executor.submit(QStringLiteral("secret"), passwordRecord());
    QVERIFY(first.accepted());
    QVERIFY(peppers.waitUntilEntered());

    auto overflow = executor.submit(QStringLiteral("another"), passwordRecord());
    QCOMPARE(overflow.status,
             identity::PasswordVerificationSubmitStatus::CapacityExceeded);
    QVERIFY(!overflow.result.valid());

    peppers.release();
    QVERIFY(first.result.wait_for(std::chrono::seconds(5))
            == std::future_status::ready);
    QCOMPARE(first.result.get(), identity::PasswordVerification::PepperUnavailable);
}

void TestAuthenticationService::slowPasswordFutureKeepsOwnerLeaseProofAndCreatesSession()
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    SlowPasswordExecutor passwords;
    identity::LoginAttemptLimiter attempts;
    identity::AuthenticationPolicy policy;
    policy.passwordVerificationTimeoutMilliseconds = 4000;
    identity::AuthenticationService service(identities, authorizations, sessions,
        passwords, attempts, passwordRecord('d'), workspaces(),
        identity::PasswordHasher{}, identity::SessionTokenService{}, policy);
    identity::AuthorizationLeaseProof proof;
    proof.beginEpoch(); QVERIFY(proof.renew());
    const auto epoch = proof.stamp();
    auto *owner = QThread::currentThread();
    int observations = 0;
    bool allOnOwner = true;
    // This domain-service test models successful observations. The real MySQL
    // held-lock/KILL tests independently verify the production SQL callback.
    service.setAuthorizationLeaseVerifier([&] {
        ++observations;
        allOnOwner = allOnOwner && QThread::currentThread() == owner;
        return proof.renewFrom(identity::AuthorizationLeaseProof::observationStarted());
    });
    QElapsedTimer elapsed; elapsed.start();
    const auto result = service.authenticate(request());
    QVERIFY(result.succeeded());
    QVERIFY(elapsed.elapsed() >= static_cast<qint64>(identity::AuthorizationLeaseProof::LifetimeMilliseconds));
    QVERIFY(observations > 2);
    QVERIFY(allOnOwner);
    QCOMPARE(proof.stamp(), epoch);
    QVERIFY(proof.usable(epoch));
    QCOMPARE(sessions.createdCount, 1);
}

void TestAuthenticationService::leaseFailureBeforePasswordResultCannotCreateSession_data()
{
    QTest::addColumn<bool>("alreadyReady");
    QTest::addColumn<bool>("throws");
    QTest::addColumn<bool>("failInitially");
    QTest::newRow("initial-probe-lost-lease") << true << false << true;
    QTest::newRow("initial-probe-exception") << true << true << true;
    QTest::newRow("ready-result-lost-lease") << true << false << false;
    QTest::newRow("ready-result-probe-exception") << true << true << false;
    QTest::newRow("pending-result-lost-lease") << false << false << false;
    QTest::newRow("pending-result-probe-exception") << false << true << false;
}

void TestAuthenticationService::leaseFailureBeforePasswordResultCannotCreateSession()
{
    QFETCH(bool, alreadyReady);
    QFETCH(bool, throws);
    QFETCH(bool, failInitially);
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    ImmediatePasswordExecutor immediate;
    PendingPasswordExecutor pending;
    identity::IPasswordVerificationExecutor &passwords = alreadyReady
        ? static_cast<identity::IPasswordVerificationExecutor &>(immediate)
        : static_cast<identity::IPasswordVerificationExecutor &>(pending);
    identity::LoginAttemptLimiter attempts;
    identity::AuthenticationPolicy policy;
    policy.passwordVerificationTimeoutMilliseconds = 1200;
    identity::AuthenticationService service(identities, authorizations, sessions,
        passwords, attempts, passwordRecord('d'), workspaces(),
        identity::PasswordHasher{}, identity::SessionTokenService{}, policy);
    int observations = 0;
    service.setAuthorizationLeaseVerifier([&] {
        if (++observations == 1 && !failInitially) return true;
        if (throws) throw std::runtime_error("test lease observation failed");
        return false;
    });
    const auto result = service.authenticate(request());
    QCOMPARE(result.outcome, identity::AuthenticationOutcome::ServiceUnavailable);
    QVERIFY(observations >= (failInitially ? 1 : 2));
    QCOMPARE(sessions.createdCount, 0);
    QVERIFY(!result.success);
    if (!alreadyReady) {
        QVERIFY(pending.promise);
        pending.promise->set_value(identity::PasswordVerification::Match);
        // A late successful KDF must not resume an already-rejected request.
        QCOMPARE(sessions.createdCount, 0);
    }
}

void TestAuthenticationService::passwordWaitUsesOneDeadlineIncludingLeaseProbeTime()
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    PendingPasswordExecutor passwords;
    identity::LoginAttemptLimiter attempts;
    identity::AuthenticationPolicy policy;
    policy.passwordVerificationTimeoutMilliseconds = 380;
    identity::AuthenticationService service(identities, authorizations, sessions,
        passwords, attempts, passwordRecord('d'), workspaces(),
        identity::PasswordHasher{}, identity::SessionTokenService{}, policy);
    QElapsedTimer elapsed; elapsed.start();
    int observations = 0;
    service.setAuthorizationLeaseVerifier([&] {
        ++observations;
        QThread::msleep(80);
        // Bound a broken implementation which restarts its timeout per probe.
        return elapsed.elapsed() < 1200;
    });
    const auto result = service.authenticate(request());
    QCOMPARE(result.outcome, identity::AuthenticationOutcome::ServiceUnavailable);
    QCOMPARE(result.diagnostic, identity::AuthenticationDiagnostic::PasswordVerificationTimedOut);
    QVERIFY(elapsed.elapsed() >= policy.passwordVerificationTimeoutMilliseconds);
    QVERIFY(elapsed.elapsed() < 1000);
    QVERIFY(observations > 1);
    QCOMPARE(sessions.createdCount, 0);
    QVERIFY(passwords.promise);
    passwords.promise->set_value(identity::PasswordVerification::Match);
    QCOMPARE(sessions.createdCount, 0);
}

QTEST_APPLESS_MAIN(TestAuthenticationService)

#include "test_authentication_service.moc"
