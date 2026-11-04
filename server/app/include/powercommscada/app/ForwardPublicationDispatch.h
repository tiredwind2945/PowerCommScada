#pragma once

#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include "powercommscada/project/ForwardPublicationWorkflow.h"
#include "powercommscada/project/PublicationTask.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <memory>

namespace powercommscada::project {
struct AuthorizedPublicationSource;
struct PublicationTask;
}

namespace powercommscada::app {

// One internal publication attempt. The caller must persist the supplied
// Preparing/Activating task transition before each method is called.
class ForwardPublicationDispatch final : public QObject
{
    Q_OBJECT
public:
    explicit ForwardPublicationDispatch(
        const integration::forward_::IRuntimeModelValidator &validator,
        QObject *parent = nullptr);
    ~ForwardPublicationDispatch() override;

    bool sendPrepare(const project::AuthorizedPublicationSource &authorized,
                     const project::PublicationTask &reservedTask,
                     integration::forward_::ForwardTlsSession *session);
    bool sendActivate(const project::AuthorizedPublicationSource &authorized,
                      const project::PublicationTask &reservedTask);
    // Call only after the durable task/project transaction has completed or
    // its result has been classified as unknown.
    bool recordCommitOutcome(bool committed);
    project::ForwardPublicationState state() const;
    QString actualRevision() const;

signals:
    void stateChanged(project::ForwardPublicationState state);

private:
    void onResult(const integration::forward_::ForwardConfigResult &result);
    void onClosed();
    void onTimeout();
    bool trustedReservation(
        const project::AuthorizedPublicationSource &authorized,
        const project::PublicationTask &reservedTask,
        project::PublicationTaskStatus requiredStatus) const;

    QPointer<integration::forward_::ForwardTlsSession> m_session;
    std::unique_ptr<project::ForwardPublicationWorkflow> m_workflow;
    const integration::forward_::IRuntimeModelValidator &m_validator;
    QTimer m_deadline;
    int m_reauthorizationTimeoutMs = 30000;
};

} // namespace powercommscada::app
