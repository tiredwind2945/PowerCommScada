#pragma once

#include "powercommscada/project/PublicationPreparationGate.h"
#include "powercommscada/integration/forward/ConfigState.h"

#include <QFuture>

#include <functional>
#include <memory>

namespace powercommscada::project {

struct PublicationPreparationPolicy
{
    qsizetype maximumInFlightRequests = 32;
    unsigned long initializationTimeoutMilliseconds = 30000;
    unsigned long shutdownTimeoutMilliseconds = 30000;
    QSet<QString> startupProjectIds;
    // Enables bounded, SQL-reauthorized inert task creation independently of
    // dispatch/reconciliation. If both paths are enabled their budgets must
    // refer to the same admission controller.
    bool enableBundleTaskCreation = false;
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> taskCreationBudget;
    // Explicit experimental opt-in only. Production remains closed until the
    // full partition publication/readiness path is wired and verified.
    bool enableBundleDispatch = false;
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> bundleBudget;
};

struct PublicationPreparationWorkerMetrics
{
    qsizetype inFlight = 0;
    qsizetype queued = 0;
    quint64 processed = 0;
    quint64 rejectedCapacity = 0;
    quint64 rejectedShutdown = 0;
};

enum class PublicationPreparationSubmitStatus
{
    Accepted,
    CapacityExceeded,
    NotRunning,
    ShuttingDown,
};

struct PublicationPreparationSubmission
{
    PublicationPreparationSubmitStatus status =
        PublicationPreparationSubmitStatus::NotRunning;
    QFuture<persistence::DbResult<AuthorizedPublicationSource>> result;

    bool accepted() const
    {
        return status == PublicationPreparationSubmitStatus::Accepted
            && result.isValid();
    }
};

struct PublicationTaskTransitionSubmission
{
    PublicationPreparationSubmitStatus status =
        PublicationPreparationSubmitStatus::NotRunning;
    QFuture<persistence::DbResult<PublicationTask>> result;

    bool accepted() const
    {
        return status == PublicationPreparationSubmitStatus::Accepted
            && result.isValid();
    }
};

struct PublicationTaskLookupSubmission
{
    PublicationPreparationSubmitStatus status =
        PublicationPreparationSubmitStatus::NotRunning;
    QFuture<persistence::DbResult<std::optional<PublicationTask>>> result;

    bool accepted() const
    {
        return status == PublicationPreparationSubmitStatus::Accepted
            && result.isValid();
    }
};

struct PublicationSourceSubmission
{
    PublicationPreparationSubmitStatus status =
        PublicationPreparationSubmitStatus::NotRunning;
    QFuture<persistence::DbResult<PublicationSourceSummary>> result;
    bool accepted() const
    {
        return status == PublicationPreparationSubmitStatus::Accepted
            && result.isValid();
    }
};

using PublicationTaskRepositoryFactory =
    std::function<std::unique_ptr<IPublicationTaskRepository>(QString *error)>;

// Owns the repository and its database connection on one bounded worker thread.
// No network send occurs here; callers must recheck auth/source before dispatch.
class BoundedPublicationPreparationWorker final
{
public:
    explicit BoundedPublicationPreparationWorker(
        PublicationTaskRepositoryFactory factory,
        PublicationPreparationPolicy policy = {});
    BoundedPublicationPreparationWorker(
        PublicationTaskRepositoryFactory factory,
        PublicationPreparationPolicy policy,
        unsigned long idleTimeoutMilliseconds);
    ~BoundedPublicationPreparationWorker();
    BoundedPublicationPreparationWorker(const BoundedPublicationPreparationWorker &) = delete;
    BoundedPublicationPreparationWorker &operator=(
        const BoundedPublicationPreparationWorker &) = delete;

    bool start(QString *error = nullptr);
    PublicationPreparationSubmission submit(
        QString publicationId, identity::CurrentSessionResult session,
        integration::forward_::ForwardWelcome admittedSession,
        QSet<QString> admittedCapabilities,
        PublicationTaskStatus expectedStatus =
            PublicationTaskStatus::PendingAuthorization,
        std::optional<AuthorizedPublicationSource> retained = std::nullopt);
    PublicationTaskTransitionSubmission submitTransition(
        QString publicationId, PublicationTaskStatus expectedStatus,
        PublicationTaskStatus nextStatus, quint64 expectedTaskRowVersion);
    PublicationTaskTransitionSubmission submitCancelPending(
        PublicationTaskCreationRequest request, identity::CurrentSessionResult session);
    PublicationTaskTransitionSubmission submitCreatePending(
        PublicationTaskCreationRequest request,
        identity::CurrentSessionResult session);
    PublicationTaskTransitionSubmission submitCommitAppliedSingleNode(
        QString publicationId, quint64 expectedTaskRowVersion,
        quint64 expectedProjectRowVersion, QString actualRevisionId);
    PublicationTaskTransitionSubmission submitReconcile(
        QString publicationId, identity::CurrentSessionResult session,
        integration::forward_::ForwardWelcome admittedSession,
        QSet<QString> capabilities, integration::forward_::ConfigState observation,
        QDateTime observedAtUtc);
    PublicationTaskLookupSubmission submitFind(QString publicationId, QString projectId = {});
    PublicationSourceSubmission submitPublicationSource(
        QString projectId, QString revisionId, QString nodeId);
    bool stop(QString *error = nullptr);
    bool isRunning() const;
    PublicationPreparationWorkerMetrics metrics() const;
    PublicationRecoverySummary recoverySummary() const;
    QHash<QString, QString> startupActiveRevisions() const;
    QVector<PublicationTask> startupPartitionTasks() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::project
