#include "powercommscada/project/PublicationPreparationWorker.h"
#include "powercommscada/identity/Authorization.h"

#include <QDateTime>
#include <QCryptographicHash>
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
using LookupResult = persistence::DbResult<std::optional<PublicationTask>>;
using SourceResult = persistence::DbResult<PublicationSourceSummary>;

template<typename T>
persistence::DbResult<T> unavailable()
{
    return persistence::DbResult<T>::failure({persistence::DbErrorCode::Unavailable,
        QStringLiteral("发布准备工作线程不可用"),
        QStringLiteral("PUBLICATION_WORKER_UNAVAILABLE"), true});
}

TaskResult createAuthorized(IPublicationTaskRepository &repository,
                            const PublicationTaskCreationRequest &request,
                            const identity::CurrentSessionResult &current,
                            const PowerComm::ForwardWire::RuntimeBundleBudget *creationBudget)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const auto denied = [](QString code) -> TaskResult {
        return TaskResult::failure({persistence::DbErrorCode::PermissionDenied,
            QStringLiteral("发布任务创建未通过当前会话授权"), std::move(code), false});
    };
    if (!current.succeeded() || !current.evaluatedAtUtc.isValid()
        || current.evaluatedAtUtc.timeSpec() != Qt::UTC
        || current.evaluatedAtUtc > now
        || current.evaluatedAtUtc.msecsTo(now) > 2000)
        return denied(QStringLiteral("PUBLICATION_CREATE_SESSION_STALE"));
    const auto &session = *current.success;
    if (session.authorization.authzVersion == 0
        || session.authorization.authzVersion != session.user.authzVersion
        || identity::SessionTokenService{}.evaluate(
            session.session, session.user, now) != identity::SessionState::Active)
        return denied(QStringLiteral("PUBLICATION_CREATE_SESSION_INVALID"));
    identity::ResourceContext resource;
    resource.projectId = request.projectId;
    const identity::AuthorizationEvaluator evaluator;
    if (!evaluator.allows(session.user.userId, session.authorization.bindings,
                          QStringLiteral("project.publish"), resource, now)
        || (request.activationRequired
            && !evaluator.allows(session.user.userId, session.authorization.bindings,
                                 QStringLiteral("project.activate"), resource, now)))
        return denied(QStringLiteral("PUBLICATION_CREATE_PERMISSION_DENIED"));
    auto auditedRequest=request;
    auditedRequest.auditContext.sessionId=session.session.sessionId;
    auditedRequest.auditContext.authzVersion=session.user.authzVersion;
    if (creationBudget)
        return repository.createPendingAuthorizedBounded(auditedRequest, current, *creationBudget);
    return repository.createPendingFromStoredForDispatch(auditedRequest, session.user.userId);
}
} // namespace

class BoundedPublicationPreparationWorker::Impl final : public QThread
{
public:
    enum class State { Stopped, Starting, Running, Stopping, Failed };
    struct Pending
    {
        enum class Kind { Authorize, Create, Cancel, Transition, CommitAppliedSingleNode,
                          Find, PublicationSource, Reconcile }
            kind = Kind::Authorize;
        QString publicationId;
        QString projectId;
        QString revisionId;
        QString nodeId;
        PublicationTaskCreationRequest creation;
        integration::forward_::ConfigState observation;
        QDateTime observedAtUtc;
        identity::CurrentSessionResult session;
        integration::forward_::ForwardWelcome admittedSession;
        QSet<QString> admittedCapabilities;
        PublicationTaskStatus expectedStatus =
            PublicationTaskStatus::PendingAuthorization;
        std::optional<AuthorizedPublicationSource> retained;
        PublicationTaskStatus nextStatus =
            PublicationTaskStatus::PendingAuthorization;
        quint64 expectedTaskRowVersion = 0;
        quint64 expectedProjectRowVersion = 0;
        QString actualRevisionId;
        std::shared_ptr<QPromise<Result>> authorizationCompletion;
        std::shared_ptr<QPromise<TaskResult>> transitionCompletion;
        std::shared_ptr<QPromise<LookupResult>> lookupCompletion;
        std::shared_ptr<QPromise<SourceResult>> sourceCompletion;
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
            && policy.shutdownTimeoutMilliseconds <= 60000
            && (!policy.enableBundleDispatch
                || (policy.bundleBudget && policy.bundleBudget->valid()))
            && (!policy.enableBundleTaskCreation
                || (policy.taskCreationBudget && policy.taskCreationBudget->valid()
                    && (!policy.bundleBudget || policy.taskCreationBudget == policy.bundleBudget)));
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
        PublicationRecoverySummary recovered;
        QHash<QString, QString> activeRevisions;QVector<PublicationTask> partitionTasks;
        if (repository) {
            try {
                const auto result = repository->reconcileInterrupted();
                if (result) recovered = result.value();
                else {
                    factoryError = QStringLiteral("中断发布任务恢复失败（%1）")
                        .arg(result.error().diagnosticCode);
                    repository.reset();
                }
            } catch (const std::exception &) {
                factoryError = QStringLiteral("中断发布任务恢复异常");
                repository.reset();
            } catch (...) {
                factoryError = QStringLiteral("中断发布任务恢复异常");
                repository.reset();
            }
        }
        if (repository) {
            try {
                const auto result = policy.enableBundleDispatch?repository->activeRevisionsForPartitionRuntime(policy.startupProjectIds):repository->activeRevisions(policy.startupProjectIds);
                if (result) activeRevisions = result.value();
                else {
                    factoryError = QStringLiteral("工程生效版本读取失败（%1）")
                        .arg(result.error().diagnosticCode);
                    repository.reset();
                }
            } catch (const std::exception &) {
                factoryError = QStringLiteral("工程生效版本读取异常");
                repository.reset();
            } catch (...) {
                factoryError = QStringLiteral("工程生效版本读取异常");
                repository.reset();
            }
        }
        if(repository&&policy.enableBundleDispatch&&!policy.startupProjectIds.isEmpty()){
            try {
                const auto tasks=repository->committedPartitionTasks(policy.startupProjectIds);
                if(tasks)partitionTasks=tasks.value();else{factoryError=tasks.error().diagnosticCode;repository.reset();}
            } catch (...) {
                factoryError=QStringLiteral("已提交分区任务读取异常");repository.reset();
            }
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
            recovery = recovered;
            startupRevisions = std::move(activeRevisions);startupPartitions=std::move(partitionTasks);
            state = State::Running;
            initialized.wakeAll();
        }
        // A creation budget must not implicitly enable bundle reconciliation.
        // Explicit partition dispatch/reconciliation owns its own opt-in,
        // sharing the creation controller when both paths are configured.
        const auto bundleBudget = policy.bundleBudget;
        PublicationPreparationGate gate(*repository, policy.enableBundleDispatch,
                                         bundleBudget.get());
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
                } else if (entry.kind == Pending::Kind::Find) {
                    entry.lookupCompletion->addResult(
                        unavailable<std::optional<PublicationTask>>());
                    entry.lookupCompletion->finish();
                } else if (entry.kind == Pending::Kind::PublicationSource) {
                    entry.sourceCompletion->addResult(
                        unavailable<PublicationSourceSummary>());
                    entry.sourceCompletion->finish();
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
                        item.expectedStatus, item.retained ? &*item.retained : nullptr));
                else if (item.kind == Pending::Kind::Create)
                    item.transitionCompletion->addResult(createAuthorized(
                        *repository, item.creation, item.session,
                        policy.enableBundleTaskCreation ? policy.taskCreationBudget.get() : nullptr));
                else if (item.kind == Pending::Kind::Cancel)
                    item.transitionCompletion->addResult(repository->cancelPendingAuthorized(item.creation, item.session));
                else if (item.kind == Pending::Kind::Transition)
                    item.transitionCompletion->addResult(repository->transition(
                        item.publicationId, item.expectedStatus, item.nextStatus,
                        item.expectedTaskRowVersion));
                else if (item.kind == Pending::Kind::Reconcile) {
                    auto authorized = gate.authorize(item.publicationId, item.session,
                        item.admittedSession, item.admittedCapabilities, QDateTime::currentDateTimeUtc(),
                        PublicationTaskStatus::ActualUnknown);
                    // Source loading may block on SQL; freshness is checked at the commit boundary.
                    const auto now = QDateTime::currentDateTimeUtc();
                    const auto &observation = item.observation;
                    if (!authorized) item.transitionCompletion->addResult(TaskResult::failure(authorized.error()));
                    else if (item.session.evaluatedAtUtc > now
                        || item.session.evaluatedAtUtc.msecsTo(now) > 2000
                        || (!observation.committed && !(observation.empty && item.admittedSession.negotiatedCapabilities.contains("configEmptyStateV1") && authorized.value().publication.activationRequired && authorized.value().publication.expectedActualRevision.isEmpty())) || !item.observedAtUtc.isValid()
                        || item.observedAtUtc.timeSpec() != Qt::UTC || item.observedAtUtc > now
                        || item.observedAtUtc.msecsTo(now) > 2000
                        || observation.query.nodeId != item.admittedSession.nodeId
                        || observation.query.instanceId != item.admittedSession.instanceId
                        || observation.query.sessionEpoch != item.admittedSession.sessionEpoch
                        || observation.query.projectId != authorized.value().publication.projectId)
                        item.transitionCompletion->addResult(TaskResult::failure({
                            persistence::DbErrorCode::Conflict, QStringLiteral("发布核查证据失效"),
                            QStringLiteral("PUBLICATION_OBSERVATION_STALE"), false}));
                    else if (authorized.value().publication.runtimeBundle) {
                        const auto &value = authorized.value();
                        const auto &bundle = *value.publication.runtimeBundle;
                        PublicationBundleStamp stamp;
                        stamp.publicationId = item.publicationId;
                        stamp.taskStatus = PublicationTaskStatus::ActualUnknown;
                        stamp.taskRowVersion = value.taskRowVersion;
                        stamp.projectRowVersion = value.publication.projectRowVersion;
                        stamp.sourceRowVersion = value.publication.revisionRowVersion;
                        stamp.artifactRowVersion = bundle.rowVersion;
                        stamp.manifestSha256 = QCryptographicHash::hash(
                            PowerComm::ForwardWire::encodeRuntimeBundleManifest(bundle.bundle.manifest),
                            QCryptographicHash::Sha256).toHex();
                        stamp.planSha256 = bundle.bundle.manifest.planSha256;
                        item.transitionCompletion->addResult(repository->reconcileObservedBundle(
                            stamp, *bundleBudget, bundle.publicationLease, observation.empty,
                            observation.actualRevision, observation.publicationId, observation.modelSha256));
                    }
                    else if(observation.empty) item.transitionCompletion->addResult(repository->reconcileObservedEmptyNode(
                        item.publicationId, authorized.value().taskRowVersion, authorized.value().publication.projectRowVersion));
                    else item.transitionCompletion->addResult(repository->reconcileObservedSingleNode(
                        item.publicationId, authorized.value().taskRowVersion,
                        authorized.value().publication.projectRowVersion, observation.actualRevision,
                        observation.publicationId, observation.modelSha256));
                }
                else if (item.kind == Pending::Kind::Find)
                    item.lookupCompletion->addResult(item.publicationId.isEmpty()
                        ? repository->findCurrent(item.projectId) : repository->find(item.publicationId));
                else if (item.kind == Pending::Kind::PublicationSource)
                    item.sourceCompletion->addResult(repository->publicationSource(
                        item.projectId, item.revisionId, item.nodeId));
                else
                    item.transitionCompletion->addResult(
                        repository->commitAppliedSingleNode(
                            item.publicationId, item.expectedTaskRowVersion,
                            item.expectedProjectRowVersion, item.actualRevisionId));
            } catch (const std::exception &) {
                if (item.kind == Pending::Kind::Authorize)
                    item.authorizationCompletion->addResult(
                        unavailable<AuthorizedPublicationSource>());
                else if (item.kind == Pending::Kind::Find)
                    item.lookupCompletion->addResult(
                        unavailable<std::optional<PublicationTask>>());
                else if (item.kind == Pending::Kind::PublicationSource)
                    item.sourceCompletion->addResult(
                        unavailable<PublicationSourceSummary>());
                else
                    item.transitionCompletion->addResult(
                        unavailable<PublicationTask>());
            } catch (...) {
                if (item.kind == Pending::Kind::Authorize)
                    item.authorizationCompletion->addResult(
                        unavailable<AuthorizedPublicationSource>());
                else if (item.kind == Pending::Kind::Find)
                    item.lookupCompletion->addResult(
                        unavailable<std::optional<PublicationTask>>());
                else if (item.kind == Pending::Kind::PublicationSource)
                    item.sourceCompletion->addResult(
                        unavailable<PublicationSourceSummary>());
                else
                    item.transitionCompletion->addResult(
                        unavailable<PublicationTask>());
            }
            if (item.kind == Pending::Kind::Authorize)
                item.authorizationCompletion->finish();
            else if (item.kind == Pending::Kind::Find)
                item.lookupCompletion->finish();
            else if (item.kind == Pending::Kind::PublicationSource)
                item.sourceCompletion->finish();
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
    PublicationRecoverySummary recovery;
    QHash<QString, QString> startupRevisions;
    QVector<PublicationTask> startupPartitions;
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
    m_impl->recovery = {};
    m_impl->startupRevisions.clear();m_impl->startupPartitions.clear();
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
    PublicationTaskStatus expectedStatus,
    std::optional<AuthorizedPublicationSource> retained)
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
    item.retained = std::move(retained);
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
BoundedPublicationPreparationWorker::submitCancelPending(
    PublicationTaskCreationRequest request,
    identity::CurrentSessionResult session)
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
    item.kind = Impl::Pending::Kind::Cancel;
    item.creation = std::move(request);
    item.session = std::move(session);
    item.transitionCompletion = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    m_impl->workAvailable.wakeOne();
    return {PublicationPreparationSubmitStatus::Accepted, std::move(future)};
}

PublicationTaskTransitionSubmission
BoundedPublicationPreparationWorker::submitCreatePending(
    PublicationTaskCreationRequest request,
    identity::CurrentSessionResult session)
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
    item.kind = Impl::Pending::Kind::Create;
    item.creation = std::move(request);
    item.session = std::move(session);
    item.transitionCompletion = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    m_impl->workAvailable.wakeOne();
    return {PublicationPreparationSubmitStatus::Accepted, std::move(future)};
}

PublicationTaskTransitionSubmission
BoundedPublicationPreparationWorker::submitReconcile(
    QString publicationId, identity::CurrentSessionResult session,
    integration::forward_::ForwardWelcome admittedSession,
    QSet<QString> capabilities, integration::forward_::ConfigState observation,
    QDateTime observedAtUtc)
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
    item.kind = Impl::Pending::Kind::Reconcile;
    item.publicationId = std::move(publicationId);
    item.admittedSession = std::move(admittedSession);
    item.admittedCapabilities = std::move(capabilities);
    item.observation = std::move(observation);
    item.observedAtUtc = std::move(observedAtUtc);
    item.session = std::move(session);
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

PublicationTaskLookupSubmission
BoundedPublicationPreparationWorker::submitFind(QString publicationId, QString projectId)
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
    auto completion = std::make_shared<QPromise<LookupResult>>();
    completion->start();
    auto future = completion->future();
    ++m_impl->inFlight;
    Impl::Pending item;
    item.kind = Impl::Pending::Kind::Find;
    item.projectId = std::move(projectId);
    item.publicationId = std::move(publicationId);
    item.lookupCompletion = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    m_impl->workAvailable.wakeOne();
    return {PublicationPreparationSubmitStatus::Accepted, std::move(future)};
}

PublicationSourceSubmission
BoundedPublicationPreparationWorker::submitPublicationSource(
    QString projectId, QString revisionId, QString nodeId)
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
    auto completion = std::make_shared<QPromise<SourceResult>>();
    completion->start();
    auto future = completion->future();
    ++m_impl->inFlight;
    Impl::Pending item;
    item.kind = Impl::Pending::Kind::PublicationSource;
    item.projectId = std::move(projectId);
    item.revisionId = std::move(revisionId);
    item.nodeId = std::move(nodeId);
    item.sourceCompletion = std::move(completion);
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

PublicationRecoverySummary
BoundedPublicationPreparationWorker::recoverySummary() const
{
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->recovery;
}

QHash<QString, QString>
BoundedPublicationPreparationWorker::startupActiveRevisions() const
{
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->state == Impl::State::Running
        ? m_impl->startupRevisions : QHash<QString, QString>{};
}

QVector<PublicationTask> BoundedPublicationPreparationWorker::startupPartitionTasks()const {
    QMutexLocker lock(&m_impl->mutex);return m_impl->state==Impl::State::Running?m_impl->startupPartitions:QVector<PublicationTask>{};
}
} // namespace powercommscada::project
