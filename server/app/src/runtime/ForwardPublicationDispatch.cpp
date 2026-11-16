#include "powercommscada/app/ForwardPublicationDispatch.h"

#include "powercommscada/project/PublicationPreparationGate.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QThread>
#include <QDebug>

namespace powercommscada::app {

using namespace integration::forward_;
using namespace project;

ForwardPublicationDispatch::ForwardPublicationDispatch(
    const IRuntimeModelValidator &validator, QObject *parent)
    : QObject(parent), m_validator(validator)
{
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout,
            this, &ForwardPublicationDispatch::onTimeout);
}

ForwardPublicationDispatch::~ForwardPublicationDispatch()
{
    if (m_session && m_workflow
        && (state() == ForwardPublicationState::Preparing
            || state() == ForwardPublicationState::AwaitingReauthorization
            || state() == ForwardPublicationState::Activating))
        m_session->revoke();
}

bool ForwardPublicationDispatch::trustedReservation(
    const AuthorizedPublicationSource &authorized,
    const PublicationTask &reservedTask,
    PublicationTaskStatus requiredStatus) const
{
    const auto &source = authorized.publication;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    return authorized.taskRowVersion > 0
        && authorized.artifactRowVersion > 0
        && authorized.authorizationEvaluatedAtUtc.isValid()
        && authorized.authorizationEvaluatedAtUtc.timeSpec() == Qt::UTC
        && authorized.authorizationEvaluatedAtUtc <= now
        && authorized.authorizationEvaluatedAtUtc.msecsTo(now) <= 2000
        && validatePublicationTask(reservedTask)
        && reservedTask.status == requiredStatus
        && authorized.taskStatus == requiredStatus
        && reservedTask.rowVersion == authorized.taskRowVersion
        && reservedTask.publicationId == source.publicationId
        && reservedTask.projectId == source.projectId
        && reservedTask.nodeId == source.nodeId
        && reservedTask.revisionId == source.revisionId
        && reservedTask.initiatedBy == source.initiatedBy
        && reservedTask.expectedActualRevision == source.expectedActualRevision
        && reservedTask.activationRequired == source.activationRequired
        && reservedTask.sourceRowVersion == source.revisionRowVersion
        && reservedTask.artifactRowVersion == authorized.artifactRowVersion
        && (source.runtimeBundle
            ? (reservedTask.artifactFormat == QStringLiteral("bundle_v1")
               && bool(source.runtimeBundle->publicationLease))
            : reservedTask.artifactFormat == QStringLiteral("legacy"))
        && reservedTask.modelSha256 == QCryptographicHash::hash(
            source.runtimeBundle
                ? PowerComm::ForwardWire::encodeRuntimeBundleManifest(
                    source.runtimeBundle->bundle.manifest)
                : source.projectModelJson, QCryptographicHash::Sha256).toHex();
}

bool ForwardPublicationDispatch::sendPrepare(
    const AuthorizedPublicationSource &authorized,
    const PublicationTask &reservedTask, ForwardTlsSession *session)
{
    if (QThread::currentThread() != thread() || m_workflow || !session
        || session->thread() != thread() || !session->welcome())
        return false;
    if (!trustedReservation(authorized, reservedTask, PublicationTaskStatus::Preparing)) {
        qWarning() << "PUBLICATION_PREPARE_RESERVATION_REJECTED"
                   << authorized.publication.publicationId
                   << authorized.authorizationEvaluatedAtUtc.msecsTo(QDateTime::currentDateTimeUtc());
        return false;
    }
    for (const auto &capability : authorized.publication.requiredCapabilities)
        if (!session->capabilities().contains(capability)) {
            qWarning() << "PUBLICATION_PREPARE_CAPABILITY_REJECTED"
                       << authorized.publication.publicationId << capability;
            return false;
        }
    auto workflow = std::make_unique<ForwardPublicationWorkflow>(m_validator);
    PrepareForwardConfig request;
    if (!workflow->begin(authorized.publication, *session->welcome(),
                         authorized.authorization, &request)) {
        qWarning() << "PUBLICATION_PREPARE_WORKFLOW_REJECTED"
                   << authorized.publication.publicationId;
        return false;
    }
    const bool largeModel = authorized.publication.projectModelJson.size() > 16 * 1024 * 1024;
    m_reauthorizationTimeoutMs = authorized.publication.runtimeBundle || largeModel ? 120000 : 30000;
    m_session = session;
    m_workflow = std::move(workflow);
    connect(session, &ForwardTlsSession::configResultReceived,
            this, &ForwardPublicationDispatch::onResult);
    connect(session, &ForwardTlsSession::closed,
            this, &ForwardPublicationDispatch::onClosed);
    const bool sent = authorized.publication.runtimeBundle
        ? session->sendPrepareBundle(request, authorized.publication.runtimeBundle->bundle)
        : session->sendPrepare(request);
    if (!sent) {
        session->revoke();
        return false;
    }
    m_deadline.start(authorized.publication.runtimeBundle || largeModel ? 120000 : 15000);
    emit stateChanged(state());
    return true;
}

bool ForwardPublicationDispatch::sendActivate(
    const AuthorizedPublicationSource &authorized,
    const PublicationTask &reservedTask)
{
    if (QThread::currentThread() != thread() || !m_session || !m_workflow
        || !m_session->welcome()
        || state() != ForwardPublicationState::AwaitingReauthorization
        || !trustedReservation(authorized, reservedTask,
                               PublicationTaskStatus::Activating))
    {
        qWarning() << "PUBLICATION_ACTIVATE_RESERVATION_REJECTED"
                   << authorized.publication.publicationId
                   << authorized.authorizationEvaluatedAtUtc.msecsTo(QDateTime::currentDateTimeUtc());
        return false;
    }
    ForwardConfigContext context;
    if (!m_workflow->reauthorizeAndActivate(
            authorized.publication, *m_session->welcome(),
            authorized.authorization, &context))
    {
        qWarning() << "PUBLICATION_ACTIVATE_REAUTHORIZATION_REJECTED" << authorized.publication.publicationId;
        return false;
    }
    if (!m_session->sendActivate(context)) {
        qWarning() << "PUBLICATION_ACTIVATE_SEND_REJECTED" << context.publicationId;
        m_session->revoke();
        return false;
    }
    // Give the node time to report its own bounded activation outcome before
    // the center treats the result as unknown.
    const int activationTimeout = authorized.publication.runtimeBundle
        ? PowerComm::ForwardWire::runtimeBundleActivationTimeoutMs(
              authorized.publication.runtimeBundle->bundle.manifest) + 30000
        : authorized.publication.projectModelJson.size() > 16 * 1024 * 1024 ? 120000 : 15000;
    m_deadline.start(activationTimeout);
    emit stateChanged(state());
    return true;
}

ForwardPublicationState ForwardPublicationDispatch::state() const
{
    return m_workflow ? m_workflow->state() : ForwardPublicationState::Idle;
}

QString ForwardPublicationDispatch::actualRevision() const
{
    return m_workflow ? m_workflow->actualRevision() : QString{};
}

bool ForwardPublicationDispatch::recordCommitOutcome(bool committed)
{
    if (QThread::currentThread() != thread() || !m_workflow
        || !m_workflow->recordCommitOutcome(committed)) return false;
    emit stateChanged(state());
    return true;
}

void ForwardPublicationDispatch::onResult(const ForwardConfigResult &result)
{
    if (!m_workflow || !m_workflow->receive(result)) {
        qWarning() << "PUBLICATION_RESULT_CONTEXT_REJECTED" << result.context.publicationId
                   << int(result.phase) << result.errorCode;
        if (m_session) m_session->revoke();
        return;
    }
    if (state() == ForwardPublicationState::Failed || state() == ForwardPublicationState::Rejected)
        qWarning() << "PUBLICATION_NODE_RESULT" << result.context.publicationId
                   << int(result.phase) << result.errorCode;
    if (state() == ForwardPublicationState::AwaitingReauthorization)
        m_deadline.start(m_reauthorizationTimeoutMs);
    else
        m_deadline.stop();
    emit stateChanged(state());
}

void ForwardPublicationDispatch::onClosed()
{
    m_deadline.stop();
    if (!m_workflow) return;
    const auto before = state();
    m_workflow->sessionClosed();
    if (state() != before) emit stateChanged(state());
}

void ForwardPublicationDispatch::onTimeout()
{
    if (!m_workflow) return;
    const auto before = state();
    qWarning() << "PUBLICATION_DISPATCH_DEADLINE" << int(before);
    m_workflow->timedOut();
    if (m_session) m_session->revoke();
    if (state() != before) emit stateChanged(state());
}

} // namespace powercommscada::app
