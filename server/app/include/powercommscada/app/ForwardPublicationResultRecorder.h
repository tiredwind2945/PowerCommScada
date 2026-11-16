#pragma once

#include "powercommscada/app/ForwardPublicationDispatch.h"
#include "powercommscada/project/PublicationPreparationWorker.h"

#include <QObject>
#include <QPointer>

namespace powercommscada::app {

// Persists one dispatch's node result without doing SQL in a TLS callback.
// The owner must keep the worker alive and may adopt an Activating reservation
// only after a fresh authorization and the Prepared -> Activating CAS succeed.
class ForwardPublicationResultRecorder final : public QObject
{
    Q_OBJECT
public:
    ForwardPublicationResultRecorder(
        ForwardPublicationDispatch &dispatch,
        project::BoundedPublicationPreparationWorker &worker,
        project::PublicationTask preparingTask, quint64 projectRowVersion,
        QObject *parent = nullptr,bool deferCommit=false);

    bool adoptActivatingTask(const project::PublicationTask &task);
    bool reserveActivatingTask();
    project::PublicationTask durableTask() const { return m_task; }

signals:
    void prepared(const project::PublicationTask &task);
    void activatingReserved(const project::PublicationTask &task);
    void terminal(const project::PublicationTask &task);
    void persistenceUncertain(QString diagnosticCode);

private:
    enum class Operation { None, Transition, ReserveActivating, Commit };
    void onStateChanged(project::ForwardPublicationState state);
    void drive();
    void transition(project::PublicationTaskStatus next);
    void commit();
    void watch(project::PublicationTaskTransitionSubmission submission,
               Operation operation,
               project::PublicationTaskStatus expectedNext);
    void uncertain(QString diagnosticCode);

    QPointer<ForwardPublicationDispatch> m_dispatch;
    project::BoundedPublicationPreparationWorker &m_worker;
    project::PublicationTask m_task;
    quint64 m_projectRowVersion = 0;
    project::ForwardPublicationState m_desired =
        project::ForwardPublicationState::Preparing;
    Operation m_operation = Operation::None;
    bool m_uncertain = false;
    bool m_deferCommit=false;
};

} // namespace powercommscada::app
