#pragma once

#include "powercommscada/app/ForwardPublicationResultRecorder.h"
#include "powercommscada/identity/AuthenticationWorker.h"

#include <QObject>
#include <QPointer>

#include <memory>

namespace powercommscada::app {

class ForwardIngress;

// One existing PendingAuthorization task, one admitted node session. All
// identity and repository work is asynchronous; every node send uses a new
// current-session evaluation and current publication-source read. The owner
// retains this object until terminal/blocked; interrupted jobs need durable
// restart reconciliation before this can be exposed as a production API.
class ForwardPublicationCoordinator final : public QObject
{
    Q_OBJECT
public:
    ForwardPublicationCoordinator(
        identity::BoundedAuthenticationWorker &identity,
        project::BoundedPublicationPreparationWorker &publications,
        const integration::forward_::IRuntimeModelValidator &validator,
        ForwardIngress *ingress = nullptr,
        QObject *parent = nullptr,bool deferCommit=false);
    ~ForwardPublicationCoordinator() override;

    bool begin(QString publicationId, QString rawSessionToken,
               integration::forward_::ForwardTlsSession *session);

signals:
    void aboutToActivate(const QString &projectId);
    void terminal(const project::PublicationTask &task);
    void blocked(QString diagnosticCode);
    void batchMemberApplied(const project::PublicationTask &,const QJsonObject &proof);

private:
    enum class Phase {
        Idle, PendingCheck, Quiescing, ReservingPrepare, PreparingCheck, WaitingPrepared,
        PreparedCheck, ReservingActivate, ActivatingCheck, WaitingApplied,
        Finished,
    };
    void check(Phase phase);
    void authorize(Phase phase, identity::CurrentSessionResult current);
    void onAuthorized(Phase phase,
                      persistence::DbResult<project::AuthorizedPublicationSource> result);
    void reservePrepare(const project::AuthorizedPublicationSource &source);
    void reserveActivate(const project::AuthorizedPublicationSource &source);
    void onPrepareReserved(persistence::DbResult<project::PublicationTask> result);
    void onActivateReserved(persistence::DbResult<project::PublicationTask> result);
    void sendPrepare(const project::AuthorizedPublicationSource &source);
    void sendActivate(const project::AuthorizedPublicationSource &source);
    void fail(QString diagnosticCode);
    void failReserved(QString diagnosticCode);
    void finish(const project::PublicationTask &task);
    void clearToken();

    identity::BoundedAuthenticationWorker &m_identity;
    project::BoundedPublicationPreparationWorker &m_publications;
    const integration::forward_::IRuntimeModelValidator &m_validator;
    QPointer<ForwardIngress> m_ingress;
    QPointer<integration::forward_::ForwardTlsSession> m_session;
    std::unique_ptr<ForwardPublicationDispatch> m_dispatch;
    std::unique_ptr<ForwardPublicationResultRecorder> m_recorder;
    project::PublicationTask m_reserved;
    // A bundle reservation is held throughout one task, while every phase
    // obtains a fresh session and rechecks the current SQL version stamp.
    std::optional<project::AuthorizedPublicationSource> m_retainedBundle;
    QString m_publicationId;
    QString m_rawSessionToken;
    Phase m_phase = Phase::Idle;
    bool m_deferCommit=false;
    bool m_quiesceStarted=false;
};

} // namespace powercommscada::app
