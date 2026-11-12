#include "powercommscada/app/PublicationDispatchService.h"

#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/ForwardPublicationCoordinator.h"
#include "powercommscada/app/PublicationReconciliation.h"

#include <QMetaObject>
#include <QMutexLocker>
#include <QThread>
#include <QLoggingCategory>

#include <memory>
#include <limits>
#include <utility>

namespace powercommscada::app {

Q_LOGGING_CATEGORY(lcPublicationDispatch, "scada.publication.dispatch")

PublicationDispatchService::PublicationDispatchService(
    identity::BoundedAuthenticationWorker &identity,
    project::BoundedPublicationPreparationWorker &publications,
    ForwardIngress &ingress, QObject *parent)
    : QObject(parent), m_identity(identity), m_publications(publications),
      m_ingress(ingress) {}

PublicationDispatchService::~PublicationDispatchService()
{
    stop();
}

QFuture<bool> PublicationDispatchService::nodeOnline(QString projectId, QString nodeId)
{
    // Observe the authenticated session on its owning thread. This is only a
    // preflight hint; startOnThread still checks the live session before dispatch.
    return QtFuture::makeReadyValueFuture(true).then(this,
        [this, projectId = std::move(projectId), nodeId = std::move(nodeId)](bool) {
            if (m_stopped) return false;
            const auto session = m_ingress.activeSession(nodeId);
            return session && session->welcome()
                && session->welcome()->expectedConfigRevisions.contains(projectId);
        });
}

QFuture<PublicationDispatchStartResult> PublicationDispatchService::start(
    project::PublicationTask task, QString rawSessionToken)
{
    return enqueue(std::move(task), std::move(rawSessionToken), false);
}
QFuture<PublicationDispatchStartResult> PublicationDispatchService::reconcile(
    project::PublicationTask task, QString rawSessionToken)
{
    return enqueue(std::move(task), std::move(rawSessionToken), true);
}
QFuture<PublicationDispatchStartResult> PublicationDispatchService::startBatchMember(project::PublicationTask task,QString token){return enqueue(std::move(task),std::move(token),false,true);}
QFuture<PublicationDispatchStartResult> PublicationDispatchService::enqueue(
    project::PublicationTask task, QString rawSessionToken, bool reconcile,bool deferCommit)
{
    auto promise = std::make_shared<QPromise<PublicationDispatchStartResult>>();
    promise->start();
    auto future = promise->future();
    quint64 requestId = 0;
    PublicationDispatchStartResult immediate = PublicationDispatchStartResult::Accepted;
    {
        QMutexLocker lock(&m_pendingMutex);
        if (m_stopped || m_nextRequestId == std::numeric_limits<quint64>::max()) {
            immediate = PublicationDispatchStartResult::Unavailable;
        } else if (m_pending.size() >= 16) {
            ++m_rejectedCapacity;
            immediate = PublicationDispatchStartResult::Busy;
        } else {
            requestId = ++m_nextRequestId;
            m_pending.insert(requestId, promise);
        }
    }
    if (requestId == 0) {
        promise->addResult(immediate);
        promise->finish();
        return future;
    }
    const bool queued = QMetaObject::invokeMethod(this,
        [this, task = std::move(task), token = std::move(rawSessionToken),
         promise, requestId, reconcile,deferCommit]() mutable {
            {
                QMutexLocker lock(&m_pendingMutex);
                if (!m_pending.remove(requestId)) return;
            }
            promise->addResult(startOnThread(task, std::move(token), reconcile,deferCommit));
            promise->finish();
        }, Qt::QueuedConnection);
    if (!queued) {
        bool removed = false;
        {
            QMutexLocker lock(&m_pendingMutex);
            removed = m_pending.remove(requestId) != 0;
        }
        if (removed) {
            promise->addResult(PublicationDispatchStartResult::Unavailable);
            promise->finish();
        }
    }
    return future;
}

PublicationDispatchStartResult PublicationDispatchService::startOnThread(
    const project::PublicationTask &task, QString rawSessionToken, bool reconcile,bool deferCommit)
{
    if (QThread::currentThread() != thread() || m_stopped
        || !project::validatePublicationTask(task) || rawSessionToken.isEmpty()
        || (task.artifactFormat==u"bundle_v1"&&!deferCommit))
        return PublicationDispatchStartResult::Unavailable;
    if (task.status != (reconcile ? project::PublicationTaskStatus::ActualUnknown
                                 : project::PublicationTaskStatus::PendingAuthorization))
        return PublicationDispatchStartResult::Conflict;
    if (!reconcile && !m_validator.available())
        return PublicationDispatchStartResult::Unavailable;
    if (m_activeNodes.contains(task.nodeId)) {
        ++m_rejectedNodeBusy;
        return PublicationDispatchStartResult::Busy;
    }
    if (m_activeNodes.size() >= 16) {
        ++m_rejectedCapacity;
        return PublicationDispatchStartResult::Busy;
    }
    auto session = m_ingress.activeSession(task.nodeId);
    if (!session) {
        ++m_rejectedOffline;
        return PublicationDispatchStartResult::NodeOffline;
    }
    const QString capability = reconcile ? QStringLiteral("configStateQuery") : task.expectedActualRevision.isEmpty()
        ? QStringLiteral("configFirstApply") : QStringLiteral("configReplace");
    const auto *welcome = session->welcome();
    if (!welcome || !welcome->expectedConfigRevisions.contains(task.projectId)
        || welcome->expectedConfigRevisions.value(task.projectId)
            != task.expectedActualRevision
        || (!reconcile && session->reportedActualRevision() != task.expectedActualRevision)
        || !session->capabilities().contains(capability))
        return PublicationDispatchStartResult::Conflict;
    // Do not consume the original task or disconnect a healthy session while
    // its current point snapshot and recovery boundary are still incomplete.
    // Batch dispatch has a separate durable recovery protocol and must not be
    // left blocked with an undispatched member by the single-task response.
    if (!reconcile && !deferCommit && session->publicationRecoveryPending(task.projectId)
        && !(task.artifactFormat == QStringLiteral("legacy") && session->canQuiescePublication()))
        return PublicationDispatchStartResult::NodeRecovering;
    if (reconcile) {
        auto *recovery = new PublicationReconciliation(m_identity, m_publications, m_ingress, this);
        const QString node = task.nodeId;
        connect(recovery, &PublicationReconciliation::terminal, this,
            [this, recovery, node](const project::PublicationTask &resolved) {
                if (m_activeNodes.value(node) == recovery) m_activeNodes.remove(node);
                ++m_terminal;
                qCInfo(lcPublicationDispatch) << "Publication reconciled" << resolved.publicationId
                    << project::publicationTaskStatusName(resolved.status);
                recovery->deleteLater();
            });
        connect(recovery, &PublicationReconciliation::blocked, this,
            [this, recovery, node](const QString &code) {
                if (m_activeNodes.value(node) == recovery) m_activeNodes.remove(node);
                ++m_blocked;
                qCWarning(lcPublicationDispatch) << "Publication reconciliation blocked" << node << code;
                recovery->deleteLater();
            });
        m_activeNodes.insert(node, recovery);
        if (!recovery->begin(task, std::move(rawSessionToken), session)) {
            m_activeNodes.remove(node); delete recovery; return PublicationDispatchStartResult::Unavailable;
        }
        ++m_accepted; return PublicationDispatchStartResult::Accepted;
    }
    auto *coordinator = new ForwardPublicationCoordinator(
        m_identity, m_publications, m_validator, &m_ingress, this,deferCommit);
    if(deferCommit){
        connect(coordinator,&ForwardPublicationCoordinator::batchMemberApplied,this,&PublicationDispatchService::batchMemberApplied);
        connect(coordinator,&ForwardPublicationCoordinator::blocked,this,[this,id=task.publicationId](const QString &code){emit batchMemberBlocked(id,code);});
        connect(coordinator,&ForwardPublicationCoordinator::terminal,this,[this](const project::PublicationTask &t){if(t.status!=project::PublicationTaskStatus::NodeAppliedPendingCommit)emit batchMemberBlocked(t.publicationId,project::publicationTaskStatusName(t.status));});
    }
    connect(coordinator,&ForwardPublicationCoordinator::aboutToActivate,this,&PublicationDispatchService::aboutToActivate);
    const QString nodeId = task.nodeId;
    connect(coordinator, &ForwardPublicationCoordinator::terminal,
            this, [this, coordinator, nodeId](const project::PublicationTask &completed) {
        if (m_activeNodes.value(nodeId) == coordinator)
            m_activeNodes.remove(nodeId);
        ++m_terminal;
        qCInfo(lcPublicationDispatch).noquote()
            << QStringLiteral("任务 %1 节点 %2 结束：%3")
                   .arg(completed.publicationId, nodeId,
                        project::publicationTaskStatusName(completed.status));
        coordinator->deleteLater();
    });
    connect(coordinator, &ForwardPublicationCoordinator::blocked,
            this, [this, coordinator, nodeId](const QString &diagnosticCode) {
        if (m_activeNodes.value(nodeId) == coordinator)
            m_activeNodes.remove(nodeId);
        ++m_blocked;
        qCWarning(lcPublicationDispatch).noquote()
            << QStringLiteral("节点 %1 发布受阻：%2")
                   .arg(nodeId, diagnosticCode);
        coordinator->deleteLater();
    });
    m_activeNodes.insert(nodeId, coordinator);
    if (!coordinator->begin(task.publicationId, std::move(rawSessionToken), session)) {
        m_activeNodes.remove(nodeId);
        delete coordinator;
        return PublicationDispatchStartResult::Unavailable;
    }
    ++m_accepted;
    return PublicationDispatchStartResult::Accepted;
}

void PublicationDispatchService::stop()
{
    if (QThread::currentThread() != thread()) return;
    QHash<quint64, std::shared_ptr<QPromise<PublicationDispatchStartResult>>> pending;
    {
        QMutexLocker lock(&m_pendingMutex);
        m_stopped = true;
        pending.swap(m_pending);
    }
    for (auto &promise : pending) {
        promise->addResult(PublicationDispatchStartResult::Unavailable);
        promise->finish();
    }
    const auto coordinators = m_activeNodes.values();
    m_activeNodes.clear();
    for (auto *coordinator : coordinators) delete coordinator;
}

void PublicationDispatchService::resume()
{
    if (QThread::currentThread() != thread()) return;
    QMutexLocker lock(&m_pendingMutex);
    m_stopped = false;
}

PublicationDispatchMetrics PublicationDispatchService::metrics() const
{
    PublicationDispatchMetrics result;
    if (QThread::currentThread() != thread()) return result;
    {
        QMutexLocker lock(&m_pendingMutex);
        result.pendingRequests = m_pending.size();
    }
    result.activeNodes = m_activeNodes.size();
    result.accepted = m_accepted;
    result.rejectedCapacity = m_rejectedCapacity.load();
    result.rejectedNodeBusy = m_rejectedNodeBusy;
    result.rejectedOffline = m_rejectedOffline;
    result.terminal = m_terminal;
    result.blocked = m_blocked;
    return result;
}

} // namespace powercommscada::app
