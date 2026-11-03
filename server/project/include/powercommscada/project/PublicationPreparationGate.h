#pragma once

#include "powercommscada/identity/SessionService.h"
#include "powercommscada/project/ForwardPublicationWorkflow.h"
#include "powercommscada/project/IPublicationTaskRepository.h"

namespace powercommscada::project {

struct AuthorizedPublicationSource
{
    TrustedForwardPublication publication;
    identity::AuthorizationSnapshot authorization;
    PublicationTaskStatus taskStatus =
        PublicationTaskStatus::PendingAuthorization;
    quint64 taskRowVersion = 0;
    quint64 artifactRowVersion = 0;
    QDateTime authorizationEvaluatedAtUtc;
};

// Preflight after SessionService.currentSession. It creates no durable grant;
// dispatch must independently re-read authorization and source before send.
class PublicationPreparationGate final
{
public:
    explicit PublicationPreparationGate(IPublicationTaskRepository &tasks,
                                        bool allowBundleDispatch = false,
                                        const PowerComm::ForwardWire::RuntimeBundleBudget *bundleBudget = nullptr)
        : m_tasks(tasks), m_allowBundleDispatch(allowBundleDispatch),
          m_bundleBudget(bundleBudget) {}

    persistence::DbResult<AuthorizedPublicationSource> authorize(
        QStringView publicationId,
        const identity::CurrentSessionResult &currentSession,
        const integration::forward_::ForwardWelcome &admittedSession,
        const QSet<QString> &admittedCapabilities,
        const QDateTime &nowUtc,
        PublicationTaskStatus expectedStatus =
            PublicationTaskStatus::PendingAuthorization,
        const AuthorizedPublicationSource *retained = nullptr);

private:
    IPublicationTaskRepository &m_tasks;
    bool m_allowBundleDispatch = false;
    const PowerComm::ForwardWire::RuntimeBundleBudget *m_bundleBudget = nullptr;
};

} // namespace powercommscada::project
