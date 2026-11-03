#pragma once

#include "powercommscada/integration/forward/ConfigPublication.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/identity/AuthorizationModels.h"
#include "powercommscada/project/RuntimeBundleArtifact.h"

#include <QSet>

#include <optional>

namespace powercommscada::project {

// Supplied only by the project service after repository reads and same-binding
// authorization. It is a snapshot of the source rows, not client input.
struct TrustedForwardPublication
{
    QString publicationId;
    QString projectId;
    QString nodeId;
    QString revisionId;
    QString initiatedBy;
    QString expectedActualRevision;
    QByteArray projectModelJson;
    QSet<QString> requiredCapabilities;
    bool activationRequired = false;
    quint64 projectRowVersion = 0;
    quint64 revisionRowVersion = 0;
    // An authorized, validated bundle; projectModelJson must be empty when set.
    std::optional<RuntimeBundleArtifact> runtimeBundle;
};

enum class ForwardPublicationState
{
    Idle,
    Preparing,
    AwaitingReauthorization,
    Activating,
    NodeAppliedPendingCommit,
    Completed,
    Rejected,
    Failed,
    ActualUnknown,
};

// One node, one publication attempt. The caller persists the job and performs
// all repository/auth checks outside the socket callback. This object never
// treats a node reply as a committed SCADA revision.
class ForwardPublicationWorkflow final
{
public:
    explicit ForwardPublicationWorkflow(
        const integration::forward_::IRuntimeModelValidator &validator)
        : m_validator(validator) {}
    bool begin(const TrustedForwardPublication &source,
               const integration::forward_::ForwardWelcome &session,
               const identity::AuthorizationSnapshot &authorization,
               integration::forward_::PrepareForwardConfig *prepare);
    bool receive(const integration::forward_::ForwardConfigResult &result);
    bool reauthorizeAndActivate(
        const TrustedForwardPublication &freshSource,
        const integration::forward_::ForwardWelcome &currentSession,
        const identity::AuthorizationSnapshot &freshAuthorization,
        integration::forward_::ForwardConfigContext *activate);
    bool recordCommitOutcome(bool committed);
    void sessionClosed();
    void timedOut();

    ForwardPublicationState state() const { return m_state; }
    const integration::forward_::ForwardConfigContext &context() const
    { return m_context; }
    QString actualRevision() const { return m_actualRevision; }

private:
    const integration::forward_::IRuntimeModelValidator &m_validator;
    TrustedForwardPublication m_source;
    integration::forward_::ForwardConfigContext m_context;
    ForwardPublicationState m_state = ForwardPublicationState::Idle;
    QString m_actualRevision;
    quint64 m_authzVersion = 0;
};

} // namespace powercommscada::project
