#include "powercommscada/app/ForwardPublicationCoordinator.h"
#include "powercommscada/app/ForwardIngress.h"

#include <QFutureWatcher>
#include <QThread>

#include <utility>

namespace powercommscada::app {
namespace {

template<typename T, typename F>
void observe(QObject *context, QFuture<T> future, F callback)
{
    auto *watcher = new QFutureWatcher<T>(context);
    QObject::connect(watcher, &QFutureWatcher<T>::finished, context,
                     [watcher, callback = std::move(callback)]() mutable {
        auto result = watcher->result();
        watcher->deleteLater();
        callback(std::move(result));
    });
    watcher->setFuture(std::move(future));
}

} // namespace

using namespace project;

ForwardPublicationCoordinator::ForwardPublicationCoordinator(
    identity::BoundedAuthenticationWorker &identity,
    BoundedPublicationPreparationWorker &publications,
    const integration::forward_::IRuntimeModelValidator &validator,
    ForwardIngress *ingress,
    QObject *parent,bool deferCommit)
    : QObject(parent), m_identity(identity), m_publications(publications),
      m_validator(validator), m_ingress(ingress),m_deferCommit(deferCommit) {}

ForwardPublicationCoordinator::~ForwardPublicationCoordinator()
{
    if (m_session && m_phase != Phase::Idle && m_phase != Phase::Finished)
        m_session->revoke();
    clearToken();
}

bool ForwardPublicationCoordinator::begin(
    QString publicationId, QString rawSessionToken,
    integration::forward_::ForwardTlsSession *session)
{
    if (QThread::currentThread() != thread() || m_phase != Phase::Idle
        || publicationId.isEmpty() || rawSessionToken.isEmpty() || !session
        || session->thread() != thread() || !session->welcome()) return false;
    m_publicationId = std::move(publicationId);
    m_rawSessionToken = std::move(rawSessionToken);
    m_session = session;
    check(Phase::PendingCheck);
    return true;
}

void ForwardPublicationCoordinator::check(Phase phase)
{
    if (m_phase == Phase::Finished) return;
    m_phase = phase;
    if (!m_session || !m_session->welcome()) {
        fail(QStringLiteral("PUBLICATION_NODE_SESSION_GONE"));
        return;
    }
    auto submission = m_identity.submit(identity::CurrentSessionRequest{
        m_rawSessionToken, {}, false});
    if (!submission.accepted()) {
        fail(QStringLiteral("PUBLICATION_IDENTITY_WORKER_UNAVAILABLE"));
        return;
    }
    observe(this, std::move(submission.result),
            [this, phase](identity::CurrentSessionResult current) {
        if (m_phase == phase) authorize(phase, std::move(current));
    });
}

void ForwardPublicationCoordinator::authorize(
    Phase phase, identity::CurrentSessionResult current)
{
    if (!current.succeeded() || !m_session || !m_session->welcome()) {
        fail(QStringLiteral("PUBLICATION_CURRENT_SESSION_DENIED"));
        return;
    }
    const auto status = phase == Phase::PendingCheck
        ? PublicationTaskStatus::PendingAuthorization
        : phase == Phase::PreparingCheck
            ? PublicationTaskStatus::Preparing
            : phase == Phase::PreparedCheck
                ? PublicationTaskStatus::Prepared
                : PublicationTaskStatus::Activating;
    auto submission = m_publications.submit(
        m_publicationId, std::move(current), *m_session->welcome(),
        m_session->capabilities(), status, m_retainedBundle);
    if (!submission.accepted()) {
        fail(QStringLiteral("PUBLICATION_SOURCE_WORKER_UNAVAILABLE"));
        return;
    }
    observe(this, std::move(submission.result),
            [this, phase](persistence::DbResult<AuthorizedPublicationSource> result) {
        if (m_phase == phase) onAuthorized(phase, std::move(result));
    });
}

void ForwardPublicationCoordinator::onAuthorized(
    Phase phase, persistence::DbResult<AuthorizedPublicationSource> result)
{
    if (!result || !m_session || !m_session->welcome()) {
        fail(result ? QStringLiteral("PUBLICATION_NODE_SESSION_GONE")
                    : result.error().diagnosticCode);
        return;
    }
    const auto &source = result.value();
    if (source.publication.runtimeBundle) m_retainedBundle = source;
    else m_retainedBundle.reset();
    if (phase == Phase::PendingCheck && !m_deferCommit && !source.publication.runtimeBundle
        && m_session->publicationRecoveryPending(source.publication.projectId)
        && !m_session->publicationQuiescedFor(source.publication.projectId, m_publicationId)) {
        m_phase = Phase::Quiescing;
        connect(m_session, &integration::forward_::ForwardTlsSession::publicationQuiesced,
                this, [this](const QString &project, const QString &publication) {
            if (m_phase == Phase::Quiescing && publication == m_publicationId
                && m_session && m_session->publicationQuiescedFor(project, publication))
                check(Phase::PendingCheck); // Fresh authorization and source after the fence.
        });
        connect(m_session, &integration::forward_::ForwardTlsSession::closed,
                this, [this] { if (m_phase == Phase::Quiescing) fail(QStringLiteral("PUBLICATION_QUIESCE_SESSION_CLOSED")); });
        if (!m_session->requestPublicationQuiesce(source.publication.projectId, m_publicationId)) {
            fail(QStringLiteral("PUBLICATION_QUIESCE_UNAVAILABLE"));
            return;
        }
        m_quiesceStarted = true;
        return;
    }
    if (phase == Phase::PendingCheck) reservePrepare(source);
    else if (phase == Phase::PreparingCheck) sendPrepare(source);
    else if (phase == Phase::PreparedCheck) reserveActivate(source);
    else if (phase == Phase::ActivatingCheck) sendActivate(source);
}

void ForwardPublicationCoordinator::reservePrepare(
    const AuthorizedPublicationSource &source)
{
    m_phase = Phase::ReservingPrepare;
    auto submission = m_publications.submitTransition(
        m_publicationId, PublicationTaskStatus::PendingAuthorization,
        PublicationTaskStatus::Preparing, source.taskRowVersion);
    if (!submission.accepted()) {
        fail(QStringLiteral("PUBLICATION_RESERVE_PREPARE_UNAVAILABLE"));
        return;
    }
    observe(this, std::move(submission.result),
            [this](persistence::DbResult<PublicationTask> result) {
        if (m_phase == Phase::ReservingPrepare)
            onPrepareReserved(std::move(result));
    });
}

void ForwardPublicationCoordinator::onPrepareReserved(
    persistence::DbResult<PublicationTask> result)
{
    if (!result) {
        fail(result.error().diagnosticCode);
        return;
    }
    m_reserved = result.value();
    if (m_reserved.status != PublicationTaskStatus::Preparing) {
        failReserved(QStringLiteral("PUBLICATION_PREPARE_RESERVATION_INVALID"));
        return;
    }
    check(Phase::PreparingCheck);
}

void ForwardPublicationCoordinator::sendPrepare(
    const AuthorizedPublicationSource &source)
{
    if (source.taskStatus != PublicationTaskStatus::Preparing
        || source.taskRowVersion != m_reserved.rowVersion
        || !m_session || !m_session->welcome()) {
        failReserved(QStringLiteral("PUBLICATION_PREPARE_SOURCE_CHANGED"));
        return;
    }
    m_dispatch = std::make_unique<ForwardPublicationDispatch>(m_validator);
    m_recorder = std::make_unique<ForwardPublicationResultRecorder>(
        *m_dispatch, m_publications, m_reserved,
        source.publication.projectRowVersion,nullptr,m_deferCommit);
    connect(m_recorder.get(), &ForwardPublicationResultRecorder::prepared,
            this, [this](const PublicationTask &) {
        if (m_phase == Phase::WaitingPrepared) check(Phase::PreparedCheck);
    });
    connect(m_recorder.get(), &ForwardPublicationResultRecorder::terminal,
            this, &ForwardPublicationCoordinator::finish);
    connect(m_recorder.get(), &ForwardPublicationResultRecorder::persistenceUncertain,
            this, [this](QString diagnosticCode) {
        if (m_phase == Phase::Finished) return;
        m_phase = Phase::Finished;
        clearToken();
        if (m_session) m_session->revoke();
        emit blocked(std::move(diagnosticCode));
    });
    m_phase = Phase::WaitingPrepared;
    if (!m_dispatch->sendPrepare(source, m_reserved, m_session)) {
        if (m_dispatch->state() == ForwardPublicationState::Idle) {
            m_recorder.reset();
            m_dispatch.reset();
            failReserved(QStringLiteral("PUBLICATION_PREPARE_SEND_REJECTED"));
        } else if (m_session) {
            m_session->revoke();
        }
    }
}

void ForwardPublicationCoordinator::reserveActivate(
    const AuthorizedPublicationSource &source)
{
    if (!m_recorder || source.taskStatus != PublicationTaskStatus::Prepared
        || source.taskRowVersion != m_recorder->durableTask().rowVersion) {
        fail(QStringLiteral("PUBLICATION_PREPARED_SOURCE_CHANGED"));
        return;
    }
    emit aboutToActivate(source.publication.projectId);
    m_phase = Phase::ReservingActivate;
    auto submission = m_publications.submitTransition(
        m_publicationId, PublicationTaskStatus::Prepared,
        PublicationTaskStatus::Activating, source.taskRowVersion);
    if (!submission.accepted()) {
        fail(QStringLiteral("PUBLICATION_RESERVE_ACTIVATE_UNAVAILABLE"));
        return;
    }
    observe(this, std::move(submission.result),
            [this](persistence::DbResult<PublicationTask> result) {
        if (m_phase == Phase::ReservingActivate)
            onActivateReserved(std::move(result));
    });
}

void ForwardPublicationCoordinator::onActivateReserved(
    persistence::DbResult<PublicationTask> result)
{
    if (!result || !m_recorder || !m_recorder->adoptActivatingTask(result.value())) {
        fail(result ? QStringLiteral("PUBLICATION_ACTIVATE_RESERVATION_INVALID")
                    : result.error().diagnosticCode);
        return;
    }
    m_reserved = result.value();
    check(Phase::ActivatingCheck);
}

void ForwardPublicationCoordinator::sendActivate(
    const AuthorizedPublicationSource &source)
{
    if (!m_dispatch || !m_recorder || !m_session
        || source.taskStatus != PublicationTaskStatus::Activating
        || source.taskRowVersion != m_reserved.rowVersion) {
        fail(QStringLiteral("PUBLICATION_ACTIVATE_SOURCE_CHANGED"));
        return;
    }
    m_phase = Phase::WaitingApplied;
    if (!m_dispatch->sendActivate(source, m_reserved) && m_session)
        m_session->revoke();
}

void ForwardPublicationCoordinator::failReserved(QString diagnosticCode)
{
    if (m_phase == Phase::Finished) return;
    if (m_reserved.status != PublicationTaskStatus::Preparing) {
        fail(std::move(diagnosticCode));
        return;
    }
    m_phase = Phase::Finished;
    clearToken();
    if (m_quiesceStarted && m_session) m_session->revoke();
    auto submission = m_publications.submitTransition(
        m_publicationId, PublicationTaskStatus::Preparing,
        PublicationTaskStatus::Failed, m_reserved.rowVersion);
    if (!submission.accepted()) {
        emit blocked(std::move(diagnosticCode));
        return;
    }
    observe(this, std::move(submission.result),
            [this, diagnosticCode = std::move(diagnosticCode)](
                persistence::DbResult<PublicationTask> result) {
        if (result) emit terminal(result.value());
        else emit blocked(diagnosticCode + QStringLiteral(":")
                          + result.error().diagnosticCode);
    });
}

void ForwardPublicationCoordinator::fail(QString diagnosticCode)
{
    if (m_phase == Phase::Finished) return;
    qWarning() << "PUBLICATION_COORDINATOR_REJECTED" << m_publicationId << diagnosticCode;
    if (m_recorder) {
        if (m_session) m_session->revoke();
        // The recorder owns the durable terminal transition after revocation.
        return;
    }
    if (m_reserved.status == PublicationTaskStatus::Preparing) {
        failReserved(std::move(diagnosticCode));
        return;
    }
    m_phase = Phase::Finished;
    clearToken();
    if (m_quiesceStarted && m_session) m_session->revoke();
    emit blocked(std::move(diagnosticCode));
}

void ForwardPublicationCoordinator::finish(const PublicationTask &task)
{
    if (m_phase == Phase::Finished) return;
    m_phase = Phase::Finished;
    clearToken();
    if(m_deferCommit&&task.status==PublicationTaskStatus::NodeAppliedPendingCommit){
        if(!m_session||!m_session->welcome()||m_dispatch->actualRevision()!=task.revisionId){emit blocked(QStringLiteral("PUBLICATION_BATCH_APPLIED_SESSION_LOST"));return;}
        const auto &w=*m_session->welcome();
        const QJsonObject proof{{"kind","appliedReceipt"},{"projectId",task.projectId},{"nodeId",task.nodeId},{"instanceId",w.instanceId},{"sessionEpoch",QString::number(w.sessionEpoch)},{"configRevision",task.revisionId},{"publicationId",task.publicationId},{"modelSha256",QString::fromLatin1(task.modelSha256)},{"committed",true},{"observedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
        emit batchMemberApplied(task,proof);m_session->revoke();emit terminal(task);return;
    }
    if (task.status == PublicationTaskStatus::Completed && m_ingress
        && !m_ingress->adoptCommittedSingleNode(task)) {
        if (m_session) m_session->revoke();
        emit blocked(QStringLiteral("PUBLICATION_TRUSTED_REVISION_REFRESH_FAILED"));
        return;
    }
    // End the publication session after a terminal failure as well: discard
    // staged state on the node and require a fresh snapshot of the old revision.
    if (task.status != PublicationTaskStatus::Completed && m_session)
        m_session->revoke();
    emit terminal(task);
}

void ForwardPublicationCoordinator::clearToken()
{
    m_rawSessionToken.detach();
    for (QChar &character : m_rawSessionToken) character = QChar{};
    m_rawSessionToken.clear();
    m_retainedBundle.reset();
}

} // namespace powercommscada::app
