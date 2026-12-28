#include "powercommscada/identity/AuthenticationWorker.h"

#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QPromise>
#include <QThread>
#include <QWaitCondition>

#include <deque>
#include <exception>
#include <type_traits>
#include <utility>
#include <variant>

namespace powercommscada::identity {
namespace {

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value)
        character = QChar{};
    value.clear();
}

AuthenticationResult unavailable(AuthenticationDiagnostic diagnostic)
{
    return AuthenticationResult{AuthenticationOutcome::ServiceUnavailable,
                                diagnostic, std::nullopt};
}

CurrentSessionResult unavailable(CurrentSessionDiagnostic diagnostic)
{
    return {CurrentSessionOutcome::ServiceUnavailable, diagnostic, std::nullopt};
}

LogoutResult unavailable(LogoutDiagnostic diagnostic)
{
    return {LogoutOutcome::ServiceUnavailable, diagnostic};
}

PasswordChangeResult passwordChangeUnavailable()
{
    return {PasswordChangeOutcome::ServiceUnavailable};
}

UserLookupResult userLookupUnavailable()
{
    return {UserLookupOutcome::ServiceUnavailable, std::nullopt};
}

UserDirectoryResult userDirectoryUnavailable()
{
    return {UserLookupOutcome::ServiceUnavailable, {}, {}};
}

ProjectDirectoryResult projectDirectoryUnavailable()
{
    return {ProjectDirectoryOutcome::ServiceUnavailable, {}, {}};
}

}  // namespace

class BoundedAuthenticationWorker::Impl final : public QThread
{
public:
    enum class State
    {
        Stopped,
        Starting,
        Running,
        Stopping,
        Failed,
    };

    struct AuthenticationPending
    {
        AuthenticationRequest request;
        std::shared_ptr<QPromise<AuthenticationResult>> completion;
    };

    struct CurrentSessionPending
    {
        CurrentSessionRequest request;
        std::shared_ptr<QPromise<CurrentSessionResult>> completion;
        QElapsedTimer enqueued;
    };

    struct LogoutPending
    {
        LogoutRequest request;
        std::shared_ptr<QPromise<LogoutResult>> completion;
    };

    struct PasswordChangePending
    {
        PasswordChangeRequest request;
        std::shared_ptr<QPromise<PasswordChangeResult>> completion;
    };

    struct UserLookupPending
    {
        UserLookupRequest request;
        std::shared_ptr<QPromise<UserLookupResult>> completion;
    };

    struct UserDirectoryPending
    {
        UserDirectoryRequest request;
        std::shared_ptr<QPromise<UserDirectoryResult>> completion;
    };

    struct ProjectDirectoryPending
    {
        ProjectDirectoryRequest request;
        std::shared_ptr<QPromise<ProjectDirectoryResult>> completion;
    };

    struct AdministrationPending
    {
        AdministrationRequest request;
        std::shared_ptr<QPromise<AdministrationResult>> completion;
    };

    using Pending = std::variant<AuthenticationPending, CurrentSessionPending,
                                 LogoutPending, PasswordChangePending,
                                 UserLookupPending, UserDirectoryPending,
                                 ProjectDirectoryPending, AdministrationPending>;

    Impl(AuthenticationBackendFactory backendFactory,
         AuthenticationWorkerPolicy workerPolicy)
        : factory(std::move(backendFactory))
        , policy(workerPolicy)
    {
    }

    bool policyIsValid() const
    {
        return factory && policy.maximumInFlightRequests > 0
               && policy.maximumInFlightRequests <= 100000
               && policy.initializationTimeoutMilliseconds > 0
               && policy.initializationTimeoutMilliseconds <= 60 * 1000
               && policy.shutdownTimeoutMilliseconds > 0
               && policy.shutdownTimeoutMilliseconds <= 60 * 1000;
    }

    void leaseLost()
    {
        leaseProof->invalidate();
        std::function<void()> notify;
        { QMutexLocker locker(&mutex);if(state==State::Stopping||state==State::Stopped)return;notify=leaseLostHandler; }
        if(notify){try{notify();}catch(...){}}
    }

    bool verifyLease(IIdentityBackend &backend)
    {
        const auto started=AuthorizationLeaseProof::observationStarted();
        try {
            if (backend.verifyAuthorizationLease() &&
                (backend.reportsAuthorizationLeaseObservation() ? leaseProof->usable()
                                                               : leaseProof->renewFrom(started))) return true;
        } catch (...) {}
        leaseLost();return false;
    }

    static void finishSession(CurrentSessionPending &operation, CurrentSessionResult result,
                              qint64 queued, bool reader, bool activity)
    {
        const auto elapsed = operation.enqueued.nsecsElapsed();
        result.queueMicros = queued / 1000;
        result.backendMicros = (elapsed - queued) / 1000;
        if (elapsed >= 250000000)
            qWarning() << "SESSION_READ_STALL" << "at_ms" << QDateTime::currentMSecsSinceEpoch()
                << "parallel" << int(reader) << "activity" << int(activity)
                << "queue_us" << result.queueMicros << "backend_us" << result.backendMicros;
        operation.completion->addResult(std::move(result));
    }

    void runReader(const SessionReaderFactory &makeReader)
    {
        ReadOnlySessionLookup read;
        try { read = makeReader(); } catch (...) {}
        if (!read) {
            // No requests have been removed. The primary still serves the FIFO.
            qWarning() << "SESSION_READER_UNAVAILABLE";
            return;
        }
        QMutexLocker locker(&mutex);
        while (state == State::Running) {
            // Never overtake an earlier logout, administration, password
            // change or even a pending activity renewal. Only the first
            // read-only request can overlap the active session check.
            auto *front = pending.empty() ? nullptr : std::get_if<CurrentSessionPending>(&pending.front());
            if (!primarySession || !front || front->request.recordActivity) {
                readerAvailable.wait(&mutex);
                continue;
            }
            auto operation = std::move(*front);
            pending.pop_front();
            readerBusy = true;
            locker.unlock();
            const auto epoch = leaseProof->stamp();
            const auto queued = operation.enqueued.nsecsElapsed();
            auto result = unavailable(CurrentSessionDiagnostic::IdentityWorkerUnavailable);
            if (leaseProof->usable(epoch)) {
                operation.request.nowUtc = QDateTime::currentDateTimeUtc();
                try { result = read(std::move(operation.request)); }
                catch (...) { result = unavailable(CurrentSessionDiagnostic::IdentityWorkerExecutionFailed); }
            }
            wipe(operation.request.rawToken);
            if (!leaseProof->usable(epoch))
                result = unavailable(CurrentSessionDiagnostic::IdentityWorkerUnavailable);
            finishSession(operation, std::move(result), queued, true, false);
            operation.completion->finish();
            locker.relock();
            --inFlight;
            readerBusy = false;
            workAvailable.wakeOne();
        }
    }

    void run() override
    {
        QString factoryError;
        std::unique_ptr<IIdentityBackend> backend;
        try {
            backend = factory(&factoryError);
        } catch (const std::exception &) {
            factoryError = QStringLiteral("认证后端初始化异常");
        } catch (...) {
            factoryError = QStringLiteral("认证后端初始化异常");
        }

        if(backend) {
            backend->setAuthorizationLeaseLostHandler([this]{leaseLost();});
            backend->setAuthorizationLeaseObservation([this](std::int64_t started){
                if(leaseProof->renewFrom(started))return true;
                leaseLost();return false;
            });
            if(!verifyLease(*backend)) {
                backend.reset();factoryError=QStringLiteral("身份实例租约不可用");
            }
        }
        {
            QMutexLocker locker(&mutex);
            if (!backend) {
                initializationError = factoryError.isEmpty()
                    ? QStringLiteral("认证后端初始化失败")
                    : factoryError;
                state = State::Failed;
                initialized.wakeAll();
                return;
            }
            if (state == State::Stopping) {
                initialized.wakeAll();
                return;
            }
            state = State::Running;
            initialized.wakeAll();
        }

        std::unique_ptr<QThread> reader;
        if (policy.maximumInFlightRequests > 1) {
            try {
                if (auto create = backend->sessionReaderFactory()) {
                    reader.reset(QThread::create([this, create = std::move(create)] { runReader(create); }));
                    reader->start();
                }
            } catch (...) {
                qWarning() << "SESSION_READER_UNAVAILABLE";
            }
        }
        for (;;) {
            const bool leaseOkay=verifyLease(*backend);
            Pending current;
            bool hasCurrent = false;
            std::deque<Pending> rejected;
            {
                QMutexLocker locker(&mutex);
                if(state==State::Running&&!leaseOkay)state=State::Failed;
                // The only concurrent operation is a session check. Any
                // mutation queued behind it must wait for both readers.
                const auto mustWait = [&] {
                    return pending.empty() || (readerBusy
                        && !std::holds_alternative<CurrentSessionPending>(pending.front()));
                };
                if (state == State::Running && mustWait())
                    workAvailable.wait(&mutex,AuthorizationLeaseProof::ProbeIntervalMilliseconds);
                if (state == State::Running && mustWait()) continue;
                if (state != State::Running) {
                    rejected.swap(pending);
                    inFlight -= static_cast<qsizetype>(rejected.size());
                } else {
                    current = std::move(pending.front());
                    pending.pop_front();
                    primarySession = std::holds_alternative<CurrentSessionPending>(current);
                    if (primarySession && !pending.empty()) readerAvailable.wakeOne();
                    hasCurrent = true;
                }
            }

            for (Pending &item : rejected) {
                std::visit([](auto &operation) {
                    using Operation = std::decay_t<decltype(operation)>;
                    if constexpr (std::is_same_v<Operation,
                                                 AuthenticationPending>) {
                        wipe(operation.request.password);
                        operation.completion->addResult(unavailable(
                            AuthenticationDiagnostic::AuthenticationWorkerUnavailable));
                    } else if constexpr (std::is_same_v<Operation,
                                                        CurrentSessionPending>) {
                        wipe(operation.request.rawToken);
                        operation.completion->addResult(unavailable(
                            CurrentSessionDiagnostic::IdentityWorkerUnavailable));
                    } else if constexpr (std::is_same_v<Operation, LogoutPending>) {
                        wipe(operation.request.rawToken);
                        operation.completion->addResult(unavailable(
                            LogoutDiagnostic::IdentityWorkerUnavailable));
                    } else if constexpr (std::is_same_v<Operation,
                                                        PasswordChangePending>) {
                        wipe(operation.request.rawToken);
                        wipe(operation.request.currentPassword);
                        wipe(operation.request.newPassword);
                        operation.completion->addResult(passwordChangeUnavailable());
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserLookupPending>) {
                        wipe(operation.request.rawToken);
                        operation.completion->addResult(userLookupUnavailable());
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserDirectoryPending>) {
                        wipe(operation.request.rawToken);
                        operation.completion->addResult(userDirectoryUnavailable());
                    } else if constexpr (std::is_same_v<Operation, AdministrationPending>) {
                        wipe(operation.request.rawToken);
                        wipe(operation.request.password);
                        operation.completion->addResult(AdministrationResult{});
                    } else {
                        wipe(operation.request.rawToken);
                        operation.completion->addResult(projectDirectoryUnavailable());
                    }
                    operation.completion->finish();
                }, item);
            }
            if (!hasCurrent)
                break;

            AuthorizationMutationFence mutationFence;
            { QMutexLocker locker(&mutex); mutationFence = this->mutationFence; }
            std::visit([&backend, &mutationFence](auto &operation) {
                using Operation = std::decay_t<decltype(operation)>;
                operation.request.nowUtc = QDateTime::currentDateTimeUtc();
                try {
                    backend->setAuthorizationMutationFence(mutationFence);
                    if constexpr (std::is_same_v<Operation,
                                                 AuthenticationPending>) {
                        operation.completion->addResult(
                            backend->authenticate(std::move(operation.request)));
                    } else if constexpr (std::is_same_v<Operation,
                                                        CurrentSessionPending>) {
                        const auto queued = operation.enqueued.nsecsElapsed();
                        const bool activity = operation.request.recordActivity;
                        auto result = backend->currentSession(std::move(operation.request));
                        finishSession(operation, std::move(result), queued, false, activity);
                    } else if constexpr (std::is_same_v<Operation, LogoutPending>) {
                        operation.completion->addResult(
                            backend->logout(std::move(operation.request)));
                    } else if constexpr (std::is_same_v<Operation,
                                                        PasswordChangePending>) {
                        operation.completion->addResult(
                            backend->changePassword(std::move(operation.request)));
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserLookupPending>) {
                        operation.completion->addResult(
                            backend->lookupUser(std::move(operation.request)));
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserDirectoryPending>) {
                        operation.completion->addResult(
                            backend->listUsers(std::move(operation.request)));
                    } else if constexpr (std::is_same_v<Operation, AdministrationPending>) {
                        operation.completion->addResult(
                            backend->administer(std::move(operation.request)));
                    } else {
                        operation.completion->addResult(
                            backend->listProjects(std::move(operation.request)));
                    }
                } catch (const std::exception &) {
                    if constexpr (std::is_same_v<Operation,
                                                 AuthenticationPending>) {
                        operation.completion->addResult(unavailable(
                            AuthenticationDiagnostic::AuthenticationWorkerExecutionFailed));
                    } else if constexpr (std::is_same_v<Operation,
                                                        CurrentSessionPending>) {
                        operation.completion->addResult(unavailable(
                            CurrentSessionDiagnostic::IdentityWorkerExecutionFailed));
                    } else if constexpr (std::is_same_v<Operation, LogoutPending>) {
                        operation.completion->addResult(unavailable(
                            LogoutDiagnostic::IdentityWorkerExecutionFailed));
                    } else if constexpr (std::is_same_v<Operation,
                                                        PasswordChangePending>) {
                        operation.completion->addResult(passwordChangeUnavailable());
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserLookupPending>) {
                        operation.completion->addResult(userLookupUnavailable());
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserDirectoryPending>) {
                        operation.completion->addResult(userDirectoryUnavailable());
                    } else if constexpr (std::is_same_v<Operation, AdministrationPending>) {
                        wipe(operation.request.rawToken);
                        wipe(operation.request.password);
                        operation.completion->addResult(AdministrationResult{});
                    } else {
                        operation.completion->addResult(projectDirectoryUnavailable());
                    }
                } catch (...) {
                    if constexpr (std::is_same_v<Operation,
                                                 AuthenticationPending>) {
                        operation.completion->addResult(unavailable(
                            AuthenticationDiagnostic::AuthenticationWorkerExecutionFailed));
                    } else if constexpr (std::is_same_v<Operation,
                                                        CurrentSessionPending>) {
                        operation.completion->addResult(unavailable(
                            CurrentSessionDiagnostic::IdentityWorkerExecutionFailed));
                    } else if constexpr (std::is_same_v<Operation, LogoutPending>) {
                        operation.completion->addResult(unavailable(
                            LogoutDiagnostic::IdentityWorkerExecutionFailed));
                    } else if constexpr (std::is_same_v<Operation,
                                                        PasswordChangePending>) {
                        operation.completion->addResult(passwordChangeUnavailable());
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserLookupPending>) {
                        operation.completion->addResult(userLookupUnavailable());
                    } else if constexpr (std::is_same_v<Operation,
                                                        UserDirectoryPending>) {
                        operation.completion->addResult(userDirectoryUnavailable());
                    } else if constexpr (std::is_same_v<Operation, AdministrationPending>) {
                        wipe(operation.request.rawToken);
                        wipe(operation.request.password);
                        operation.completion->addResult(AdministrationResult{});
                    } else {
                        operation.completion->addResult(projectDirectoryUnavailable());
                    }
                }
                operation.completion->finish();
            }, current);
            {
                QMutexLocker locker(&mutex);
                primarySession = false;
                --inFlight;
            }
        }

        leaseProof->invalidate();
        if (reader) {
            readerAvailable.wakeAll();
            reader->wait();
        }
        backend.reset();
        QMutexLocker locker(&mutex);
        if (state == State::Stopping)
            state = State::Stopped;
    }

    State stateSnapshot() const
    {
        QMutexLocker locker(&mutex);
        return state;
    }

    AuthenticationBackendFactory factory;
    AuthorizationMutationFence mutationFence;
    std::function<void()> leaseLostHandler;
    std::shared_ptr<AuthorizationLeaseProof> leaseProof=std::make_shared<AuthorizationLeaseProof>();
    AuthenticationWorkerPolicy policy;
    mutable QMutex mutex;
    QWaitCondition initialized;
    QWaitCondition workAvailable;
    QWaitCondition readerAvailable;
    bool primarySession = false;
    bool readerBusy = false;
    std::deque<Pending> pending;
    qsizetype inFlight = 0;
    State state = State::Stopped;
    QString initializationError;
};

BoundedAuthenticationWorker::BoundedAuthenticationWorker(
    AuthenticationBackendFactory factory, AuthenticationWorkerPolicy policy)
    : m_impl(std::make_unique<Impl>(std::move(factory), policy))
{
}

BoundedAuthenticationWorker::~BoundedAuthenticationWorker()
{
    if (!m_impl)
        return;
    if (!stop(nullptr) && m_impl->QThread::isRunning())
        m_impl->wait();
}

bool BoundedAuthenticationWorker::start(QString *error)
{
    if (!m_impl->policyIsValid()) {
        if (error)
            *error = QStringLiteral("认证工作线程配置无效");
        return false;
    }

    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Stopped) {
        if (error)
            *error = QStringLiteral("认证工作线程状态不允许启动");
        return false;
    }
    m_impl->state = Impl::State::Starting;
    m_impl->leaseProof->beginEpoch();
    m_impl->initializationError.clear();
    m_impl->QThread::start();
    if (!m_impl->initialized.wait(
            &m_impl->mutex,
            m_impl->policy.initializationTimeoutMilliseconds)) {
        m_impl->state = Impl::State::Stopping;
        m_impl->workAvailable.wakeAll();
        if (error)
            *error = QStringLiteral("认证后端初始化超时");
        return false;
    }
    if (m_impl->state != Impl::State::Running) {
        if (error)
            *error = m_impl->initializationError;
        return false;
    }
    return true;
}

AuthenticationSubmission BoundedAuthenticationWorker::submit(
    AuthenticationRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state == Impl::State::Stopping) {
        wipe(request.password);
        return {AuthenticationSubmitStatus::ShuttingDown, {}};
    }
    if (m_impl->state != Impl::State::Running) {
        wipe(request.password);
        return {AuthenticationSubmitStatus::NotRunning, {}};
    }
    if (m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        wipe(request.password);
        return {AuthenticationSubmitStatus::CapacityExceeded, {}};
    }

    auto completion = std::make_shared<QPromise<AuthenticationResult>>();
    completion->start();
    QFuture<AuthenticationResult> result = completion->future();
    ++m_impl->inFlight;
    m_impl->pending.push_back(Impl::AuthenticationPending{
        std::move(request), std::move(completion)});
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

CurrentSessionSubmission BoundedAuthenticationWorker::submit(
    CurrentSessionRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state == Impl::State::Stopping) {
        wipe(request.rawToken);
        return {AuthenticationSubmitStatus::ShuttingDown, {}};
    }
    if (m_impl->state != Impl::State::Running) {
        wipe(request.rawToken);
        return {AuthenticationSubmitStatus::NotRunning, {}};
    }
    if (m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        wipe(request.rawToken);
        return {AuthenticationSubmitStatus::CapacityExceeded, {}};
    }

    auto completion = std::make_shared<QPromise<CurrentSessionResult>>();
    completion->start();
    QFuture<CurrentSessionResult> result = completion->future();
    ++m_impl->inFlight;
    QElapsedTimer enqueued;
    enqueued.start();
    m_impl->pending.push_back(Impl::CurrentSessionPending{
        std::move(request), std::move(completion), enqueued});
    if (m_impl->primarySession) m_impl->readerAvailable.wakeOne();
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

LogoutSubmission BoundedAuthenticationWorker::submit(LogoutRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state == Impl::State::Stopping) {
        wipe(request.rawToken);
        return {AuthenticationSubmitStatus::ShuttingDown, {}};
    }
    if (m_impl->state != Impl::State::Running) {
        wipe(request.rawToken);
        return {AuthenticationSubmitStatus::NotRunning, {}};
    }
    if (m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        wipe(request.rawToken);
        return {AuthenticationSubmitStatus::CapacityExceeded, {}};
    }

    auto completion = std::make_shared<QPromise<LogoutResult>>();
    completion->start();
    QFuture<LogoutResult> result = completion->future();
    ++m_impl->inFlight;
    m_impl->pending.push_back(Impl::LogoutPending{
        std::move(request), std::move(completion)});
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

PasswordChangeSubmission BoundedAuthenticationWorker::submit(
    PasswordChangeRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        const auto status = m_impl->state == Impl::State::Stopping
            ? AuthenticationSubmitStatus::ShuttingDown
            : m_impl->state != Impl::State::Running
                ? AuthenticationSubmitStatus::NotRunning
                : AuthenticationSubmitStatus::CapacityExceeded;
        wipe(request.rawToken);
        wipe(request.currentPassword);
        wipe(request.newPassword);
        return {status, {}};
    }
    auto completion = std::make_shared<QPromise<PasswordChangeResult>>();
    completion->start();
    QFuture<PasswordChangeResult> result = completion->future();
    ++m_impl->inFlight;
    m_impl->pending.push_back(Impl::PasswordChangePending{
        std::move(request), std::move(completion)});
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

UserLookupSubmission BoundedAuthenticationWorker::submit(UserLookupRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        const auto status = m_impl->state == Impl::State::Stopping
            ? AuthenticationSubmitStatus::ShuttingDown
            : m_impl->state != Impl::State::Running
                ? AuthenticationSubmitStatus::NotRunning
                : AuthenticationSubmitStatus::CapacityExceeded;
        wipe(request.rawToken);
        return {status, {}};
    }
    auto completion = std::make_shared<QPromise<UserLookupResult>>();
    completion->start();
    QFuture<UserLookupResult> result = completion->future();
    ++m_impl->inFlight;
    m_impl->pending.push_back(Impl::UserLookupPending{
        std::move(request), std::move(completion)});
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

UserDirectorySubmission BoundedAuthenticationWorker::submit(
    UserDirectoryRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        const auto status = m_impl->state == Impl::State::Stopping
            ? AuthenticationSubmitStatus::ShuttingDown
            : m_impl->state != Impl::State::Running
                ? AuthenticationSubmitStatus::NotRunning
                : AuthenticationSubmitStatus::CapacityExceeded;
        wipe(request.rawToken);
        return {status, {}};
    }
    auto completion = std::make_shared<QPromise<UserDirectoryResult>>();
    completion->start();
    QFuture<UserDirectoryResult> result = completion->future();
    ++m_impl->inFlight;
    m_impl->pending.push_back(Impl::UserDirectoryPending{
        std::move(request), std::move(completion)});
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

ProjectDirectorySubmission BoundedAuthenticationWorker::submit(
    ProjectDirectoryRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        const auto status = m_impl->state == Impl::State::Stopping
            ? AuthenticationSubmitStatus::ShuttingDown
            : m_impl->state != Impl::State::Running
                ? AuthenticationSubmitStatus::NotRunning
                : AuthenticationSubmitStatus::CapacityExceeded;
        wipe(request.rawToken);
        return {status, {}};
    }
    auto completion = std::make_shared<QPromise<ProjectDirectoryResult>>();
    completion->start();
    QFuture<ProjectDirectoryResult> result = completion->future();
    ++m_impl->inFlight;
    m_impl->pending.push_back(Impl::ProjectDirectoryPending{
        std::move(request), std::move(completion)});
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

AdministrationSubmission BoundedAuthenticationWorker::submit(AdministrationRequest request)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        const auto status = m_impl->state == Impl::State::Stopping
            ? AuthenticationSubmitStatus::ShuttingDown
            : m_impl->state != Impl::State::Running
                ? AuthenticationSubmitStatus::NotRunning
                : AuthenticationSubmitStatus::CapacityExceeded;
        wipe(request.rawToken);
        wipe(request.password);
        return {status, {}};
    }
    auto completion = std::make_shared<QPromise<AdministrationResult>>();
    completion->start();
    auto result = completion->future();
    ++m_impl->inFlight;
    m_impl->pending.push_back(Impl::AdministrationPending{std::move(request), std::move(completion)});
    m_impl->workAvailable.wakeOne();
    return {AuthenticationSubmitStatus::Accepted, std::move(result)};
}

bool BoundedAuthenticationWorker::stop(QString *error)
{
    {
        QMutexLocker locker(&m_impl->mutex);
        if (m_impl->state == Impl::State::Stopped
            && !m_impl->QThread::isRunning()) {
            return true;
        }
        if (m_impl->state != Impl::State::Failed)
            m_impl->state = Impl::State::Stopping;
        m_impl->leaseProof->invalidate();
        m_impl->workAvailable.wakeAll();
        m_impl->initialized.wakeAll();
    }
    if (!m_impl->wait(m_impl->policy.shutdownTimeoutMilliseconds)) {
        if (error)
            *error = QStringLiteral("认证工作线程停止超时");
        return false;
    }
    QMutexLocker locker(&m_impl->mutex);
    m_impl->state = Impl::State::Stopped;
    return true;
}

bool BoundedAuthenticationWorker::isRunning() const
{
    return m_impl && m_impl->stateSnapshot() == Impl::State::Running;
}

void BoundedAuthenticationWorker::setAuthorizationMutationFence(AuthorizationMutationFence fence)
{
    QMutexLocker locker(&m_impl->mutex);
    m_impl->mutationFence = std::move(fence);
}

void BoundedAuthenticationWorker::setAuthorizationLeaseLostHandler(std::function<void()> handler)
{
    bool lost=false;
    { QMutexLocker locker(&m_impl->mutex);m_impl->leaseLostHandler=handler;
      lost=m_impl->state==Impl::State::Failed; }
    if(lost&&handler)handler();
}

std::shared_ptr<const AuthorizationLeaseProof> BoundedAuthenticationWorker::authorizationLeaseProof() const
{
    return m_impl->leaseProof;
}

}  // namespace powercommscada::identity
