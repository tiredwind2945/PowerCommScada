#pragma once

#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/project/PublicationTask.h"

#include <QFuture>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPromise>

#include <atomic>
#include <memory>

namespace powercommscada::identity { class BoundedAuthenticationWorker; }
namespace powercommscada::project { class BoundedPublicationPreparationWorker; }
namespace powercommscada::app {

class ForwardIngress;
class ForwardPublicationCoordinator;

enum class PublicationDispatchStartResult {
    Accepted, Unavailable, NodeOffline, NodeRecovering, Conflict, Busy,
};

struct PublicationDispatchMetrics
{
    qsizetype pendingRequests = 0;
    qsizetype activeNodes = 0;
    quint64 accepted = 0;
    quint64 rejectedCapacity = 0;
    quint64 rejectedNodeBusy = 0;
    quint64 rejectedOffline = 0;
    quint64 terminal = 0;
    quint64 blocked = 0;
};

// Owns bounded, per-node publication attempts on the Forward ingress thread.
// The HTTP boundary has already checked the current user's project permission;
// the coordinator repeats authorization and source checks before each send.
class PublicationDispatchService final : public QObject
{
    Q_OBJECT
public:
    PublicationDispatchService(
        identity::BoundedAuthenticationWorker &identity,
        project::BoundedPublicationPreparationWorker &publications,
        ForwardIngress &ingress, QObject *parent = nullptr);
    ~PublicationDispatchService() override;

    QFuture<PublicationDispatchStartResult> start(
        project::PublicationTask task, QString rawSessionToken);
    QFuture<PublicationDispatchStartResult> reconcile(
        project::PublicationTask task, QString rawSessionToken);
    QFuture<PublicationDispatchStartResult> startBatchMember(project::PublicationTask task,QString rawSessionToken);
    QFuture<bool> nodeOnline(QString projectId, QString nodeId);
    void stop();
    void resume();
    PublicationDispatchMetrics metrics() const;

signals:
    void aboutToActivate(const QString &projectId);
    void batchMemberApplied(const project::PublicationTask &,const QJsonObject &proof);
    void batchMemberBlocked(const QString &publicationId,const QString &diagnostic);

private:
    QFuture<PublicationDispatchStartResult> enqueue(
        project::PublicationTask task, QString rawSessionToken, bool reconcile,bool deferCommit=false);
    PublicationDispatchStartResult startOnThread(
        const project::PublicationTask &task, QString rawSessionToken, bool reconcile,bool deferCommit=false);

    identity::BoundedAuthenticationWorker &m_identity;
    project::BoundedPublicationPreparationWorker &m_publications;
    ForwardIngress &m_ingress;
    integration::forward_::FrameworkAppRuntimeModelValidator m_validator;
    QHash<QString, QObject *> m_activeNodes;
    mutable QMutex m_pendingMutex;
    QHash<quint64, std::shared_ptr<QPromise<PublicationDispatchStartResult>>> m_pending;
    quint64 m_nextRequestId = 0;
    quint64 m_accepted = 0;
    quint64 m_rejectedNodeBusy = 0;
    quint64 m_rejectedOffline = 0;
    quint64 m_terminal = 0;
    quint64 m_blocked = 0;
    std::atomic<quint64> m_rejectedCapacity{0};
    bool m_stopped = false;
};

} // namespace powercommscada::app
