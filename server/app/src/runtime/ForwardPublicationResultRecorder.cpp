#include "powercommscada/app/ForwardPublicationResultRecorder.h"

#include <QFutureWatcher>
#include <QThread>
#include <QTimer>

namespace powercommscada::app {

using namespace project;
using TaskResult = persistence::DbResult<PublicationTask>;

ForwardPublicationResultRecorder::ForwardPublicationResultRecorder(
    ForwardPublicationDispatch &dispatch,
    BoundedPublicationPreparationWorker &worker,
    PublicationTask preparingTask, quint64 projectRowVersion, QObject *parent,bool deferCommit)
    : QObject(parent), m_dispatch(&dispatch), m_worker(worker),
      m_task(std::move(preparingTask)), m_projectRowVersion(projectRowVersion),m_deferCommit(deferCommit)
{
    m_uncertain = !validatePublicationTask(m_task)
        || m_task.status != PublicationTaskStatus::Preparing
        || m_projectRowVersion == 0
        || dispatch.thread() != thread();
    connect(&dispatch, &ForwardPublicationDispatch::stateChanged,
            this, &ForwardPublicationResultRecorder::onStateChanged);
    connect(&dispatch, &QObject::destroyed, this, [this] {
        m_desired = m_task.status == PublicationTaskStatus::Activating
            || m_task.status == PublicationTaskStatus::NodeAppliedPendingCommit
            ? ForwardPublicationState::ActualUnknown
            : ForwardPublicationState::Failed;
        drive();
    });
    if (m_uncertain)
        QTimer::singleShot(0, this, [this] {
            emit persistenceUncertain(
                QStringLiteral("PUBLICATION_RESULT_RESERVATION_INVALID"));
        });
}

bool ForwardPublicationResultRecorder::adoptActivatingTask(
    const PublicationTask &task)
{
    if (QThread::currentThread() != thread() || m_uncertain
        || m_operation != Operation::None || !m_dispatch
        || m_dispatch->state() != ForwardPublicationState::AwaitingReauthorization
        || m_desired != ForwardPublicationState::AwaitingReauthorization
        || m_task.status != PublicationTaskStatus::Prepared
        || !validatePublicationTask(task)
        || task.status != PublicationTaskStatus::Activating
        || task.rowVersion != m_task.rowVersion + 1
        || task.publicationId != m_task.publicationId
        || task.projectId != m_task.projectId
        || task.revisionId != m_task.revisionId
        || task.nodeId != m_task.nodeId
        || task.initiatedBy != m_task.initiatedBy
        || task.expectedActualRevision != m_task.expectedActualRevision
        || task.sourceRowVersion != m_task.sourceRowVersion
        || task.artifactRowVersion != m_task.artifactRowVersion
        || task.modelSha256 != m_task.modelSha256
        || task.activationRequired != m_task.activationRequired)
        return false;
    m_task = task;
    return true;
}

bool ForwardPublicationResultRecorder::reserveActivatingTask()
{
    if (QThread::currentThread() != thread() || m_uncertain
        || m_operation != Operation::None || !m_dispatch
        || m_dispatch->state() != ForwardPublicationState::AwaitingReauthorization
        || m_desired != ForwardPublicationState::AwaitingReauthorization
        || m_task.status != PublicationTaskStatus::Prepared)
        return false;
    auto submission = m_worker.submitTransition(m_task.publicationId,
        PublicationTaskStatus::Prepared, PublicationTaskStatus::Activating,
        m_task.rowVersion);
    if (!submission.accepted()) return false;
    watch(std::move(submission), Operation::ReserveActivating,
          PublicationTaskStatus::Activating);
    return true;
}

void ForwardPublicationResultRecorder::onStateChanged(
    ForwardPublicationState state)
{
    if (QThread::currentThread() != thread() || m_uncertain) return;
    m_desired = state;
    drive();
}

void ForwardPublicationResultRecorder::drive()
{
    if (m_uncertain || m_operation != Operation::None) return;
    const auto status = m_task.status;
    if (m_desired == ForwardPublicationState::AwaitingReauthorization
        && status == PublicationTaskStatus::Preparing) {
        transition(PublicationTaskStatus::Prepared);
    } else if (m_desired == ForwardPublicationState::NodeAppliedPendingCommit
               && status == PublicationTaskStatus::Activating) {
        transition(PublicationTaskStatus::NodeAppliedPendingCommit);
    } else if (m_desired == ForwardPublicationState::NodeAppliedPendingCommit
               && status == PublicationTaskStatus::NodeAppliedPendingCommit) {
        if (!m_dispatch || m_dispatch->actualRevision() != m_task.revisionId)
            uncertain(QStringLiteral("PUBLICATION_RESULT_REVISION_MISMATCH"));
        else if(m_deferCommit){m_uncertain=true;emit terminal(m_task);}
        else
            commit();
    } else if (m_desired == ForwardPublicationState::Rejected
               || m_desired == ForwardPublicationState::Failed
               || m_desired == ForwardPublicationState::ActualUnknown) {
        const auto target = m_desired == ForwardPublicationState::Rejected
            ? PublicationTaskStatus::Rejected
            : m_desired == ForwardPublicationState::Failed
                ? PublicationTaskStatus::Failed
                : PublicationTaskStatus::ActualUnknown;
        if (canTransitionPublicationTask(status, target)) transition(target);
        else if (status != target && status != PublicationTaskStatus::Completed)
            uncertain(QStringLiteral("PUBLICATION_RESULT_TRANSITION_INVALID"));
    }
}

void ForwardPublicationResultRecorder::transition(PublicationTaskStatus next)
{
    watch(m_worker.submitTransition(m_task.publicationId, m_task.status,
                                    next, m_task.rowVersion), Operation::Transition,
          next);
}

void ForwardPublicationResultRecorder::commit()
{
    watch(m_worker.submitCommitAppliedSingleNode(
        m_task.publicationId, m_task.rowVersion, m_projectRowVersion,
        m_task.revisionId), Operation::Commit,
        PublicationTaskStatus::Completed);
}

void ForwardPublicationResultRecorder::watch(
    PublicationTaskTransitionSubmission submission, Operation operation,
    PublicationTaskStatus expectedNext)
{
    if (!submission.accepted()) {
        uncertain(QStringLiteral("PUBLICATION_RESULT_WORKER_UNAVAILABLE"));
        return;
    }
    m_operation = operation;
    auto *watcher = new QFutureWatcher<TaskResult>(this);
    connect(watcher, &QFutureWatcher<TaskResult>::finished, this,
            [this, watcher, operation, expectedNext] {
        const auto result = watcher->result();
        watcher->deleteLater();
        m_operation = Operation::None;
        if (!result) {
            if (operation == Operation::Commit
                && result.error().code
                    != persistence::DbErrorCode::CommitResultUnknown) {
                if (m_dispatch) m_dispatch->recordCommitOutcome(false);
                m_desired = ForwardPublicationState::ActualUnknown;
                drive();
            } else {
                uncertain(result.error().diagnosticCode);
            }
            return;
        }
        if (result.value().status != expectedNext
            || result.value().rowVersion != m_task.rowVersion + 1
            || result.value().publicationId != m_task.publicationId
            || result.value().projectId != m_task.projectId
            || result.value().revisionId != m_task.revisionId
            || result.value().nodeId != m_task.nodeId) {
            uncertain(QStringLiteral("PUBLICATION_RESULT_ROW_INCONSISTENT"));
            return;
        }
        m_task = result.value();
        if (operation == Operation::Commit) {
            if (m_task.status != PublicationTaskStatus::Completed) {
                uncertain(QStringLiteral("PUBLICATION_RESULT_COMMIT_INCONSISTENT"));
                return;
            }
            if (m_dispatch) m_dispatch->recordCommitOutcome(true);
            emit terminal(m_task);
        } else if (operation == Operation::ReserveActivating) {
            if (m_desired == ForwardPublicationState::AwaitingReauthorization
                && m_dispatch
                && m_dispatch->state() == ForwardPublicationState::AwaitingReauthorization)
                emit activatingReserved(m_task);
            else
                drive();
        } else if (m_task.status == PublicationTaskStatus::Prepared) {
            if (m_desired == ForwardPublicationState::AwaitingReauthorization
                && m_dispatch
                && m_dispatch->state()
                    == ForwardPublicationState::AwaitingReauthorization)
                emit prepared(m_task);
            else
                drive();
        } else if (m_task.status == PublicationTaskStatus::NodeAppliedPendingCommit) {
            drive();
        } else if (m_task.status == PublicationTaskStatus::Rejected
                   || m_task.status == PublicationTaskStatus::Failed
                   || m_task.status == PublicationTaskStatus::ActualUnknown) {
            emit terminal(m_task);
        }
    });
    watcher->setFuture(submission.result);
}

void ForwardPublicationResultRecorder::uncertain(QString diagnosticCode)
{
    if (m_uncertain) return;
    m_uncertain = true;
    emit persistenceUncertain(std::move(diagnosticCode));
}

} // namespace powercommscada::app
