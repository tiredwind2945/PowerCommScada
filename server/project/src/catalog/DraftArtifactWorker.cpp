#include "powercommscada/project/DraftArtifactWorker.h"

#include "powercommscada/identity/Authorization.h"

#include <QDateTime>
#include <QMutex>
#include <QMutexLocker>
#include <QPromise>
#include <QThread>
#include <QWaitCondition>

#include <deque>
#include <utility>

namespace powercommscada::project {
namespace {
template<typename T> persistence::DbResult<T> unavailable()
{
    return persistence::DbResult<T>::failure({
        persistence::DbErrorCode::Unavailable,
        QStringLiteral("草稿工件工作线程不可用"),
        QStringLiteral("DRAFT_ARTIFACT_WORKER_UNAVAILABLE"), true});
}

template<typename T> persistence::DbResult<T> denied()
{
    return persistence::DbResult<T>::failure({
        persistence::DbErrorCode::PermissionDenied,
        QStringLiteral("无权编辑该工程草稿"),
        QStringLiteral("DRAFT_ARTIFACT_ACCESS_DENIED"), false});
}

bool authorized(const identity::CurrentSessionResult &current,
                QStringView projectId, QStringView action)
{
    const auto now = QDateTime::currentDateTimeUtc();
    if (!current.succeeded() || !current.evaluatedAtUtc.isValid()
        || current.evaluatedAtUtc.timeSpec() != Qt::UTC
        || current.evaluatedAtUtc > now
        || current.evaluatedAtUtc.msecsTo(now) > 2000) return false;
    const auto &session = *current.success;
    if (session.authorization.authzVersion == 0
        || session.authorization.authzVersion != session.user.authzVersion
        || identity::SessionTokenService{}.evaluate(session.session, session.user, now)
            != identity::SessionState::Active) return false;
    identity::ResourceContext resource;
    resource.projectId = projectId.toString();
    return identity::AuthorizationEvaluator{}.allows(
        session.user.userId, session.authorization.bindings,
        action.toString(), resource, now);
}
} // namespace

class BoundedDraftArtifactWorker::Impl final : public QThread
{
public:
    struct Pending {
        QString projectId;
        QString revisionId;
        QString nodeId;
        DraftArtifactSaveRequest saveRequest;
        bool bundle = false;
        DraftCreateRequest createRequest;
        DraftRevisionListRequest revisionListRequest;
        std::shared_ptr<QPromise<persistence::DbResult<DraftRevisionPage>>> revisionList;
        DraftChannelCreateRequest channelRequest;
        DraftChannelListRequest channelListRequest;
        DraftChannelDeleteRequest channelDeleteRequest;
        std::shared_ptr<QPromise<persistence::DbResult<quint64>>> channelDeleted;
        bool channelUpdate = false;
        std::shared_ptr<QPromise<persistence::DbResult<DraftChannelPage>>> channelList;
        DraftPointCreateRequest pointRequest;
        DraftPointDeleteRequest pointDeleteRequest;
        std::shared_ptr<QPromise<persistence::DbResult<quint64>>> pointDeleted;
        DraftPointListRequest pointListRequest;
        bool pointUpdate = false;
        std::shared_ptr<QPromise<persistence::DbResult<DraftPointPage>>> pointList;
        DraftReadScope readScope = DraftReadScope::ProjectEdit;
        identity::CurrentSessionResult session;
        std::shared_ptr<QPromise<persistence::DbResult<DraftArtifactVersions>>> versions;
        std::shared_ptr<QPromise<persistence::DbResult<NodeRuntimeArtifact>>> saved;
        std::shared_ptr<QPromise<persistence::DbResult<ProjectRevision>>> created;
        std::shared_ptr<QPromise<persistence::DbResult<std::optional<ProjectRevision>>>> found;
        std::shared_ptr<QPromise<persistence::DbResult<Channel>>> channelCreated;
        std::shared_ptr<QPromise<persistence::DbResult<std::optional<Channel>>>> channelFound;
        std::shared_ptr<QPromise<persistence::DbResult<LogicalPoint>>> pointCreated;
        std::shared_ptr<QPromise<persistence::DbResult<std::optional<LogicalPoint>>>> pointFound;
    };

    explicit Impl(DraftArtifactOperationsFactory value) : factory(std::move(value)) {}

    void run() override
    {
        QString error;
        std::unique_ptr<IDraftArtifactOperations> operations;
        try { operations = factory(&error); } catch (...) {
            error = QStringLiteral("草稿工件仓储初始化异常");
        }
        {
            QMutexLocker lock(&mutex);
            if (!operations || stopping) {
                initializationError = error.isEmpty()
                    ? QStringLiteral("草稿工件仓储初始化失败") : error;
                initialized = true;
                ready.wakeAll();
                return;
            }
            running = true;
            initialized = true;
            ready.wakeAll();
        }
        for (;;) {
            Pending item;
            {
                QMutexLocker lock(&mutex);
                while (!stopping && pending.empty()) work.wait(&mutex);
                if (stopping) break;
                item = std::move(pending.front());
                pending.pop_front();
            }
            try {
                if (item.versions) {
                    item.versions->addResult(authorized(item.session, item.projectId,
                            u"project.edit")
                        ? (item.bundle ? operations->prepareBundle(item.saveRequest, item.session)
                                             : operations->versions(item.projectId, item.revisionId, item.nodeId))
                        : denied<DraftArtifactVersions>());
                    item.versions->finish();
                } else if (item.revisionList) {
                    item.revisionList->addResult(authorized(item.session,
                            item.revisionListRequest.projectId, u"project.edit")
                        ? operations->listDrafts(item.revisionListRequest)
                        : denied<DraftRevisionPage>());
                    item.revisionList->finish();
                } else if (item.found) {
                    item.found->addResult(authorized(item.session, item.projectId,
                            item.readScope == DraftReadScope::ChannelEdit
                                ? u"channel.edit"
                                : item.readScope == DraftReadScope::PointEdit
                                    ? u"point.edit" : u"project.edit")
                        ? operations->findDraft(item.projectId, item.revisionId)
                        : denied<std::optional<ProjectRevision>>());
                    item.found->finish();
                } else if (item.channelFound) {
                    item.channelFound->addResult(authorized(item.session,
                            item.projectId, u"channel.edit")
                        ? operations->findChannel(item.projectId, item.revisionId,
                                                  item.channelRequest.channel.channelId)
                        : denied<std::optional<Channel>>());
                    item.channelFound->finish();
                } else if (item.channelList) {
                    item.channelList->addResult(authorized(item.session,
                            item.channelListRequest.projectId, u"channel.edit")
                        ? operations->listChannels(item.channelListRequest)
                        : denied<DraftChannelPage>());
                    item.channelList->finish();
                } else if (item.channelDeleted) {
                    item.channelDeleted->addResult(authorized(item.session,
                            item.channelDeleteRequest.projectId, u"channel.edit")
                        ? operations->deleteChannel(item.channelDeleteRequest)
                        : denied<quint64>());
                    item.channelDeleted->finish();
                } else if (item.channelCreated) {
                    item.channelCreated->addResult(authorized(item.session,
                            item.channelRequest.channel.projectId, u"channel.edit")
                        ? (item.channelUpdate ? operations->updateChannel(item.channelRequest)
                                              : operations->createChannel(item.channelRequest))
                        : denied<Channel>());
                    item.channelCreated->finish();
                } else if (item.pointFound) {
                    item.pointFound->addResult(authorized(item.session,
                            item.projectId, u"point.edit")
                        ? operations->findPoint(item.projectId, item.revisionId,
                                                item.pointRequest.point.pointId)
                        : denied<std::optional<LogicalPoint>>());
                    item.pointFound->finish();
                } else if (item.pointList) {
                    item.pointList->addResult(authorized(item.session,
                            item.pointListRequest.projectId, u"point.edit")
                        ? operations->listPoints(item.pointListRequest)
                        : denied<DraftPointPage>());
                    item.pointList->finish();
                } else if (item.pointDeleted) {
                    item.pointDeleted->addResult(authorized(item.session,
                            item.pointDeleteRequest.projectId, u"point.edit")
                        ? operations->deletePoint(item.pointDeleteRequest,[&item]{return authorized(item.session,item.pointDeleteRequest.projectId,u"point.edit");}) : denied<quint64>());
                    item.pointDeleted->finish();
                } else if (item.pointCreated) {
                    item.pointCreated->addResult(authorized(item.session,
                            item.pointRequest.point.projectId, u"point.edit")
                        ? (item.pointUpdate ? operations->updatePoint(item.pointRequest)
                                            : operations->createPoint(item.pointRequest))
                        : denied<LogicalPoint>());
                    item.pointCreated->finish();
                } else if (item.created) {
                    item.created->addResult(authorized(item.session,
                            item.createRequest.projectId, u"project.edit")
                        ? operations->createDraft(item.createRequest)
                        : denied<ProjectRevision>());
                    item.created->finish();
                } else {
                    item.saved->addResult(authorized(item.session,
                            item.saveRequest.projectId, u"project.edit")
                        ? operations->save(item.saveRequest)
                        : denied<NodeRuntimeArtifact>());
                    item.saved->finish();
                }
            } catch (...) {
                if (item.versions) {
                    item.versions->addResult(unavailable<DraftArtifactVersions>());
                    item.versions->finish();
                } else if (item.revisionList) {
                    item.revisionList->addResult(unavailable<DraftRevisionPage>());
                    item.revisionList->finish();
                } else if (item.found) {
                    item.found->addResult(unavailable<std::optional<ProjectRevision>>());
                    item.found->finish();
                } else if (item.channelFound) {
                    item.channelFound->addResult(unavailable<std::optional<Channel>>());
                    item.channelFound->finish();
                } else if (item.channelList) {
                    item.channelList->addResult(unavailable<DraftChannelPage>());
                    item.channelList->finish();
                } else if (item.channelDeleted) {
                    item.channelDeleted->addResult(unavailable<quint64>());
                    item.channelDeleted->finish();
                } else if (item.channelCreated) {
                    item.channelCreated->addResult(unavailable<Channel>());
                    item.channelCreated->finish();
                } else if (item.pointFound) {
                    item.pointFound->addResult(unavailable<std::optional<LogicalPoint>>());
                    item.pointFound->finish();
                } else if (item.pointList) {
                    item.pointList->addResult(unavailable<DraftPointPage>());
                    item.pointList->finish();
                } else if (item.pointDeleted) {
                    item.pointDeleted->addResult(unavailable<quint64>());
                    item.pointDeleted->finish();
                } else if (item.pointCreated) {
                    item.pointCreated->addResult(unavailable<LogicalPoint>());
                    item.pointCreated->finish();
                } else if (item.created) {
                    item.created->addResult(unavailable<ProjectRevision>());
                    item.created->finish();
                } else {
                    item.saved->addResult(unavailable<NodeRuntimeArtifact>());
                    item.saved->finish();
                }
            }
            QMutexLocker lock(&mutex);
            --inFlight;
            ++processed;
        }
        std::deque<Pending> rejected;
        {
            QMutexLocker lock(&mutex);
            rejected.swap(pending);
            rejectedShutdown += rejected.size();
            inFlight = 0;
            running = false;
        }
        for (auto &item : rejected) {
            if (item.versions) {
                item.versions->addResult(unavailable<DraftArtifactVersions>());
                item.versions->finish();
            } else if (item.revisionList) {
                item.revisionList->addResult(unavailable<DraftRevisionPage>());
                item.revisionList->finish();
            } else if (item.found) {
                item.found->addResult(unavailable<std::optional<ProjectRevision>>());
                item.found->finish();
            } else if (item.channelFound) {
                item.channelFound->addResult(unavailable<std::optional<Channel>>());
                item.channelFound->finish();
            } else if (item.channelList) {
                item.channelList->addResult(unavailable<DraftChannelPage>());
                item.channelList->finish();
            } else if (item.channelDeleted) {
                item.channelDeleted->addResult(unavailable<quint64>());
                item.channelDeleted->finish();
            } else if (item.channelCreated) {
                item.channelCreated->addResult(unavailable<Channel>());
                item.channelCreated->finish();
            } else if (item.pointFound) {
                item.pointFound->addResult(unavailable<std::optional<LogicalPoint>>());
                item.pointFound->finish();
            } else if (item.pointList) {
                item.pointList->addResult(unavailable<DraftPointPage>());
                item.pointList->finish();
            } else if (item.pointDeleted) {
                item.pointDeleted->addResult(unavailable<quint64>());
                item.pointDeleted->finish();
            } else if (item.pointCreated) {
                item.pointCreated->addResult(unavailable<LogicalPoint>());
                item.pointCreated->finish();
            } else if (item.created) {
                item.created->addResult(unavailable<ProjectRevision>());
                item.created->finish();
            } else {
                item.saved->addResult(unavailable<NodeRuntimeArtifact>());
                item.saved->finish();
            }
        }
        operations.reset();
    }

    DraftArtifactOperationsFactory factory;
    QMutex mutex;
    QWaitCondition ready;
    QWaitCondition work;
    std::deque<Pending> pending;
    qsizetype inFlight = 0;
    quint64 processed = 0;
    quint64 rejectedCapacity = 0;
    quint64 rejectedShutdown = 0;
    bool initialized = false;
    bool running = false;
    bool stopping = false;
    QString initializationError;
};

BoundedDraftArtifactWorker::BoundedDraftArtifactWorker(
    DraftArtifactOperationsFactory factory)
    : m_impl(std::make_unique<Impl>(std::move(factory))) {}

BoundedDraftArtifactWorker::~BoundedDraftArtifactWorker()
{
    if (!stop() && m_impl->isRunning()) m_impl->wait();
}

bool BoundedDraftArtifactWorker::start(QString *error)
{
    if (!m_impl->factory) {
        if (error) *error = QStringLiteral("草稿工件仓储工厂缺失");
        return false;
    }
    QMutexLocker lock(&m_impl->mutex);
    if (m_impl->isRunning()) {
        if (error) *error = QStringLiteral("草稿工件工作线程已启动");
        return false;
    }
    m_impl->initialized = false;
    m_impl->stopping = false;
    m_impl->initializationError.clear();
    m_impl->start();
    while (!m_impl->initialized) {
        if (!m_impl->ready.wait(&m_impl->mutex, 30000)) {
            m_impl->stopping = true;
            m_impl->work.wakeAll();
            if (error) *error = QStringLiteral("草稿工件仓储初始化超时");
            return false;
        }
    }
    if (!m_impl->running && error) *error = m_impl->initializationError;
    return m_impl->running;
}

bool BoundedDraftArtifactWorker::stop(QString *error)
{
    {
        QMutexLocker lock(&m_impl->mutex);
        m_impl->stopping = true;
        m_impl->work.wakeAll();
    }
    if (m_impl->isRunning() && !m_impl->wait(30000)) {
        if (error) *error = QStringLiteral("草稿工件工作线程未能按时停止");
        return false;
    }
    return true;
}

bool BoundedDraftArtifactWorker::isRunning() const
{
    QMutexLocker lock(&m_impl->mutex);
    return m_impl->running && !m_impl->stopping;
}

DraftArtifactWorkerMetrics BoundedDraftArtifactWorker::metrics() const
{
    QMutexLocker lock(&m_impl->mutex);
    return {m_impl->inFlight, static_cast<qsizetype>(m_impl->pending.size()),
        m_impl->processed, m_impl->rejectedCapacity,
        m_impl->rejectedShutdown};
}

DraftArtifactSubmission<DraftArtifactVersions>
BoundedDraftArtifactWorker::submitVersions(
    QString projectId, QString revisionId, QString nodeId,
    identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<
        QPromise<persistence::DbResult<DraftArtifactVersions>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.projectId = std::move(projectId);
    item.revisionId = std::move(revisionId);
    item.nodeId = std::move(nodeId);
    item.session = std::move(session);
    item.versions = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<DraftArtifactVersions> BoundedDraftArtifactWorker::submitBundle(
    DraftArtifactSaveRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16 ? DraftArtifactSubmitStatus::CapacityExceeded
                                      : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<DraftArtifactVersions>>>();
    completion->start(); auto future = completion->future();
    Impl::Pending item; item.projectId = request.projectId; item.bundle = true;
    item.saveRequest = std::move(request); item.session = std::move(session);
    item.versions = std::move(completion); m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight; m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<NodeRuntimeArtifact> BoundedDraftArtifactWorker::submitSave(
    DraftArtifactSaveRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<
        QPromise<persistence::DbResult<NodeRuntimeArtifact>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.saveRequest = std::move(request);
    item.session = std::move(session);
    item.saved = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<ProjectRevision> BoundedDraftArtifactWorker::submitCreateDraft(
    DraftCreateRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<
        QPromise<persistence::DbResult<ProjectRevision>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.createRequest = std::move(request);
    item.session = std::move(session);
    item.created = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<std::optional<ProjectRevision>>
BoundedDraftArtifactWorker::submitFindDraft(
    QString projectId, QString revisionId,
    identity::CurrentSessionResult session, DraftReadScope scope)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<
        QPromise<persistence::DbResult<std::optional<ProjectRevision>>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.projectId = std::move(projectId);
    item.revisionId = std::move(revisionId);
    item.session = std::move(session);
    item.readScope = scope;
    item.found = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<DraftRevisionPage> BoundedDraftArtifactWorker::submitListDrafts(
    DraftRevisionListRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<DraftRevisionPage>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.revisionListRequest = std::move(request);
    item.session = std::move(session);
    item.revisionList = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<Channel> BoundedDraftArtifactWorker::submitCreateChannel(
    DraftChannelCreateRequest request, identity::CurrentSessionResult session, bool update)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<Channel>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.channelRequest = std::move(request);
    item.channelUpdate = update;
    item.session = std::move(session);
    item.channelCreated = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<quint64> BoundedDraftArtifactWorker::submitDeleteChannel(
    DraftChannelDeleteRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<quint64>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.channelDeleteRequest = std::move(request);
    item.session = std::move(session);
    item.channelDeleted = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<DraftChannelPage> BoundedDraftArtifactWorker::submitListChannels(
    DraftChannelListRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<DraftChannelPage>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.channelListRequest = std::move(request);
    item.session = std::move(session);
    item.channelList = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<std::optional<Channel>>
BoundedDraftArtifactWorker::submitFindChannel(
    QString projectId, QString revisionId, QString channelId,
    identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<
        QPromise<persistence::DbResult<std::optional<Channel>>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.projectId = std::move(projectId);
    item.revisionId = std::move(revisionId);
    item.channelRequest.channel.channelId = std::move(channelId);
    item.session = std::move(session);
    item.channelFound = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<LogicalPoint> BoundedDraftArtifactWorker::submitCreatePoint(
    DraftPointCreateRequest request, identity::CurrentSessionResult session, bool update)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<LogicalPoint>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.pointRequest = std::move(request);
    item.pointUpdate = update;
    item.session = std::move(session);
    item.pointCreated = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<quint64> BoundedDraftArtifactWorker::submitDeletePoint(
    DraftPointDeleteRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16 ? DraftArtifactSubmitStatus::CapacityExceeded
                                      : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<quint64>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.pointDeleteRequest = std::move(request);
    item.session = std::move(session);
    item.pointDeleted = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<DraftPointPage> BoundedDraftArtifactWorker::submitListPoints(
    DraftPointListRequest request, identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<QPromise<persistence::DbResult<DraftPointPage>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.pointListRequest = std::move(request);
    item.session = std::move(session);
    item.pointList = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

DraftArtifactSubmission<std::optional<LogicalPoint>>
BoundedDraftArtifactWorker::submitFindPoint(
    QString projectId, QString revisionId, QString pointId,
    identity::CurrentSessionResult session)
{
    QMutexLocker lock(&m_impl->mutex);
    if (!m_impl->running || m_impl->stopping || m_impl->inFlight >= 16) {
        if (m_impl->inFlight >= 16) ++m_impl->rejectedCapacity;
        else if (m_impl->stopping) ++m_impl->rejectedShutdown;
        return {m_impl->inFlight >= 16
            ? DraftArtifactSubmitStatus::CapacityExceeded
            : DraftArtifactSubmitStatus::NotRunning, {}};
    }
    auto completion = std::make_shared<
        QPromise<persistence::DbResult<std::optional<LogicalPoint>>>>();
    completion->start();
    auto future = completion->future();
    Impl::Pending item;
    item.projectId = std::move(projectId);
    item.revisionId = std::move(revisionId);
    item.pointRequest.point.pointId = std::move(pointId);
    item.session = std::move(session);
    item.pointFound = std::move(completion);
    m_impl->pending.push_back(std::move(item));
    ++m_impl->inFlight;
    m_impl->work.wakeOne();
    return {DraftArtifactSubmitStatus::Accepted, std::move(future)};
}

} // namespace powercommscada::project
