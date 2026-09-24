#include "powercommscada/project/PublicationPreparationWorker.h"

#include <QDateTime>
#include <QMutex>
#include <QMutexLocker>
#include <QPromise>
#include <QThread>
#include <QWaitCondition>

#include <deque>
#include <exception>
#include <utility>

namespace powercommscada::project {
namespace {
using Result = persistence::DbResult<AuthorizedPublicationSource>;
using TaskResult = persistence::DbResult<PublicationTask>;

template<typename T>
persistence::DbResult<T> unavailable()
{
    return persistence::DbResult<T>::failure({persistence::DbErrorCode::Unavailable,
        QStringLiteral("发布准备工作线程不可用"),
        QStringLiteral("PUBLICATION_WORKER_UNAVAILABLE"), true});
}
} // namespace

class BoundedPublicationPreparationWorker::Impl final : public QThread
{
public:
    enum class State { Stopped, Starting, Running, Stopping, Failed };
    struct Pending
    {
        enum class Kind { Authorize, Transition, CommitAppliedSingleNode } kind = Kind::Authorize;
        QString publicationId;
        identity::CurrentSessionResult session;
        integration::forward_::ForwardWelcome admittedSession;
        QSet<QString> admittedCapabilities;
        PublicationTaskStatus expectedStatus =
            PublicationTaskStatus::PendingAuthorization;
        PublicationTaskStatus nextStatus =
            PublicationTaskStatus::PendingAuthorization;
        quint64 expectedTaskRowVersion = 0;
        quint64 expectedProjectRowVersion = 0;
        QString actualRevisionId;
        std::shared_ptr<QPromise<Result>> authorizationCompletion;
        std::shared_ptr<QPromise<TaskResult>> transitionCompletion;
    };

    Impl(PublicationTaskRepositoryFactory repositoryFactory,
         PublicationPreparationPolicy workerPolicy)
        : factory(std::move(repositoryFactory)), policy(workerPolicy) {}

    bool validPolicy() const
    {
        return factory && policy.maximumInFlightRequests > 0
            && policy.maximumInFlightRequests <= 1024
            && policy.initializationTimeoutMilliseconds > 0
            && policy.initializationTimeoutMilliseconds <= 60000
            && policy.shutdownTimeoutMilliseconds > 0
            && policy.shutdownTimeoutMilliseconds <= 60000;
    }

    void run() override
    {
        QString factoryError;
        std::unique_ptr<IPublicationTaskRepository> repository;
        try {
            repository = factory(&factoryError);
        } catch (const std::exception &) {
            factoryError = QStringLiteral("发布任务仓储初始化异常");
        } catch (...) {
            factoryError = QStringLiteral("发布任务仓储初始化异常");
        }
        {
            QMutexLocker locker(&mutex);
            if (!repository) {
                initializationError = factoryError.isEmpty()
                    ? QStringLiteral("发布任务仓储初始化失败") : factoryError;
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
        PublicationPreparationGate gate(*repository);
        for (;;) {
            Pending item;
            bool hasItem = false;
            std::deque<Pending> rejected;
            {
                QMutexLocker locker(&mutex);
                while (state == State::Running && pending.empty())
                    workAvailable.wait(&mutex);
                if (state != State::Running) {
                    rejected.swap(pending);
                    inFlight -= static_cast<qsizetype>(rejected.size());
                    rejectedShutdown += rejected.size();
                } else {
                    item = std::move(pending.front());
                    pending.pop_front();
                    hasItem = true;
                }
            }
            for (auto &entry : rejected) {
                if (entry.kind == Pending::Kind::Authorize) {
                    entry.authorizationCompletion->addResult(
                        unavailable<AuthorizedPublicationSource>());
                    entry.authorizationCompletion->finish();
                } else {
                    entry.transitionCompletion->addResult(
                        unavailable<PublicationTask>());
                    entry.transitionCompletion->finish();
                }
            }
            if (!hasItem) break;
            try {
                if (item.kind == Pending::Kind::Authorize)
                    item.authorizationCompletion->addResult(gate.authorize(
                        item.publicationId, item.session, item.admittedSession,
                        item.admittedCapabilities, QDateTime::currentDateTimeUtc(),
                        item.expectedStatus));
                else if (item.kind == Pending::Kind::Transition)
                    item.transitionCompletion->addResult(repository->transition(
                        item.publicationId, item.expectedStatus, item.nextStatus,
                        item.expectedTaskRowVersion));
                else
                    item.transitionCompletion->addResult(
                        repository->commitAppliedSingleNode(
                            item.publicationId, item.expectedTaskRowVersion,
                            item.expectedProjectRowVersion, item.actualRevisionId));
            } catch (const std::exception &) {
                if (item.kind == Pending::Kind::Authorize)
                    item.authorizationCompletion->addResult(
                        unavailable<AuthorizedPublicationSource>());
                else
                    item.transitionCompletion->addResult(
                        unavailable<PublicationTask>());
            } catch (...) {
                if (item.kind == Pending::Kind::Authorize)
                    item.authorizationCompletion->addResult(
                        unavailable<AuthorizedPublicationSource>());
                else
                    item.transitionCompletion->addResult(
                        unavailable<PublicationTask>());
            }
            if (item.kind == Pending::Kind::Authorize)
                item.authorizationCompletion->finish();
            else
                item.transitionCompletion->finish();
            {
                QMutexLocker locker(&mutex);
                --inFlight;
                ++processed;
            }
        }
        repository.reset();
        QMutexLocker locker(&mutex);
        state = State::Stopped;
    }

    PublicationTaskRepositoryFactory factory;
    PublicationPreparationPolicy policy;
    mutable QMutex mutex;
    QWaitCondition initialized;
    QWaitCondition workAvailable;
    std::deque<Pending> pending;
    qsizetype inFlight = 0;
    quint64 processed = 0;
    quint64 rejectedCapacity = 0;
    quint64 rejectedShutdown = 0;
    State state = State::Stopped;
    QString initializationError;
};

BoundedPublicationPreparationWorker::BoundedPublicationPreparationWorker(
    PublicationTaskRepositoryFactory factory, PublicationPreparationPolicy policy)
    : m_impl(std::make_unique<Impl>(std::move(factory), policy)) {}

BoundedPublicationPreparationWorker::~BoundedPublicationPreparationWorker()
{
    if (!stop(nullptr) && m_impl->QThread::isRunning()) m_impl->wait();
}

bool BoundedPublicationPreparationWorker::start(QString *error)
{
    if (!m_impl->validPolicy()) {
        if (error) *error = QStringLiteral("发布准备工作线程配置无效");
        return false;
    }
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Stopped) {
        if (error) *error = QStringLiteral("发布准备工作线程状态不允许启动");
        return false;
    }
    m_impl->state = Impl::State::Starting;
    m_impl->initializationError.clear();
    m_impl->QThread::start();
    while (m_impl->state == Impl::State::Starting) {
        if (!m_impl->initialized.wait(
                &m_impl->mutex,
                m_impl->policy.initializationTimeoutMilliseconds)) {
            m_impl->state = Impl::State::Stopping;
            m_impl->workAvailable.wakeAll();
            if (error) *error = QStringLiteral("发布任务仓储初始化超时");
            return false;
        }
    }
    if (m_impl->state != Impl::State::Running) {
        if (error) *error = m_impl->initializationError;
        return false;
    }
    return true;
}

PublicationPreparationSubmission BoundedPublicationPreparationWorker::submit(
    QString publicationId, identity::CurrentSessionResult session,
    integration::forward_::ForwardWelcome admittedSession,
    QSet<QString> admittedCapabilities,
    PublicationTaskStatus expectedStatus)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        if (m_impl->state == Impl::State::Running)
            ++m_impl->rejectedCapacity;
        else if (m_impl->state == Impl::State::Stopping)
            ++m_impl->rejectedShutdown;
        return {m_impl->state == Impl::State::Stopping
                    ? PublicationPreparationSubmitStatus::ShuttingDown
                    : m_impl->state != Impl::State::Running
                        ? PublicationPreparationSubmitStatus::NotRunning
                        : PublicationPreparationSubmitStatus::CapacityExceeded,
                {}};
    }
    auto completion = std::make_shared<QPromise<Result>>();
    completion->start();
    auto future = completion->future();
    ++m_impl->inFlight;
    Impl::Pending item;
    item.publicationId = std::move(publicationId);
    item.session = std::move(session);
    item.admittedSession = std::move(admittedSession);
    item.admittedCapabilities = std::move(admittedCapabilities);
    item.expectedStatus = expectedStatus;
    item.authorizationCompletion = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    m_impl->workAvailable.wakeOne();
    return {PublicationPreparationSubmitStatus::Accepted, std::move(future)};
}

PublicationTaskTransitionSubmission
BoundedPublicationPreparationWorker::submitTransition(
    QString publicationId, PublicationTaskStatus expectedStatus,
    PublicationTaskStatus nextStatus, quint64 expectedTaskRowVersion)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        if (m_impl->state == Impl::State::Running)
            ++m_impl->rejectedCapacity;
        else if (m_impl->state == Impl::State::Stopping)
            ++m_impl->rejectedShutdown;
        return {m_impl->state == Impl::State::Stopping
                    ? PublicationPreparationSubmitStatus::ShuttingDown
                    : m_impl->state != Impl::State::Running
                        ? PublicationPreparationSubmitStatus::NotRunning
                        : PublicationPreparationSubmitStatus::CapacityExceeded,
                {}};
    }
    auto completion = std::make_shared<QPromise<TaskResult>>();
    completion->start();
    auto future = completion->future();
    ++m_impl->inFlight;
    Impl::Pending item;
    item.kind = Impl::Pending::Kind::Transition;
    item.publicationId = std::move(publicationId);
    item.expectedStatus = expectedStatus;
    item.nextStatus = nextStatus;
    item.expectedTaskRowVersion = expectedTaskRowVersion;
    item.transitionCompletion = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    m_impl->workAvailable.wakeOne();
    return {PublicationPreparationSubmitStatus::Accepted, std::move(future)};
}

PublicationTaskTransitionSubmission
BoundedPublicationPreparationWorker::submitCommitAppliedSingleNode(
    QString publicationId, quint64 expectedTaskRowVersion,
    quint64 expectedProjectRowVersion, QString actualRevisionId)
{
    QMutexLocker locker(&m_impl->mutex);
    if (m_impl->state != Impl::State::Running
        || m_impl->inFlight >= m_impl->policy.maximumInFlightRequests) {
        if (m_impl->state == Impl::State::Running)
            ++m_impl->rejectedCapacity;
        else if (m_impl->state == Impl::State::Stopping)
            ++m_impl->rejectedShutdown;
        return {m_impl->state == Impl::State::Stopping
                    ? PublicationPreparationSubmitStatus::ShuttingDown
                    : m_impl->state != Impl::State::Running
                        ? PublicationPreparationSubmitStatus::NotRunning
                        : PublicationPreparationSubmitStatus::CapacityExceeded,
                {}};
    }
    auto completion = std::make_shared<QPromise<TaskResult>>();
    completion->start();
    auto future = completion->future();
    ++m_impl->inFlight;
    Impl::Pending item;
    item.kind = Impl::Pending::Kind::CommitAppliedSingleNode;
    item.publicationId = std::move(publicationId);
    item.expectedTaskRowVersion = expectedTaskRowVersion;
    item.expectedProjectRowVersion = expectedProjectRowVersion;
    item.actualRevisionId = std::move(actualRevisionId);
    item.transitionCompletion = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    m_impl->workAvailable.wakeOne();
    return {PublicationPreparationSubmitStatus::Accepted, std::move(future)};
}

bool BoundedPublicationPreparationWorker::stop(QString *error)
{
    bool alreadyStopped = false;
    {
        QMutexLocker locker(&m_impl->mutex);
        alreadyStopped = m_impl->state == Impl::State::Stopped;
        if (m_impl->state == Impl::State::Failed) {
            m_impl->state = Impl::State::Stopped;
        } else if (!alreadyStopped) {
            m_impl->state = Impl::State::Stopping;
            m_impl->workAvailable.wakeAll();
        }
    }
    if (alreadyStopped && !m_impl->QThread::isRunning()) return true;
    if (!m_impl->wait(m_impl->policy.shutdownTimeoutMilliseconds)) {
        if (error) *error = QStringLiteral("发布准备工作线程停止超时");
        return false;
    }
    return true;
}

bool BoundedPublicationPreparationWorker::isRunning() const
{
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->state == Impl::State::Running;
}

PublicationPreparationWorkerMetrics
BoundedPublicationPreparationWorker::metrics() const
{
    QMutexLocker locker(&m_impl->mutex);
    return {m_impl->inFlight, static_cast<qsizetype>(m_impl->pending.size()),
            m_impl->processed, m_impl->rejectedCapacity,
            m_impl->rejectedShutdown};
}

} // namespace powercommscada::project
