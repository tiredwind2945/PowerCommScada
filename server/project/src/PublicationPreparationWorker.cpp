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

Result unavailable()
{
    return Result::failure({persistence::DbErrorCode::Unavailable,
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
        QString publicationId;
        identity::CurrentSessionResult session;
        integration::forward_::ForwardWelcome admittedSession;
        QSet<QString> admittedCapabilities;
        std::shared_ptr<QPromise<Result>> completion;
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
                entry.completion->addResult(unavailable());
                entry.completion->finish();
            }
            if (!hasItem) break;
            try {
                item.completion->addResult(gate.authorize(
                    item.publicationId, item.session, item.admittedSession,
                    item.admittedCapabilities, QDateTime::currentDateTimeUtc()));
            } catch (const std::exception &) {
                item.completion->addResult(unavailable());
            } catch (...) {
                item.completion->addResult(unavailable());
            }
            item.completion->finish();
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
    QSet<QString> admittedCapabilities)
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
    m_impl->pending.push_back(Impl::Pending{
        std::move(publicationId), std::move(session),
        std::move(admittedSession), std::move(admittedCapabilities),
        std::move(completion)});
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
