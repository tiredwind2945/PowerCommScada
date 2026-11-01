#include "powercommscada/app/PublicationReconciliation.h"
#include <QFutureWatcher>
#include <QUuid>
#include <QThread>

namespace powercommscada::app {
namespace {
template<typename T, typename F>
void observe(QObject *context, QFuture<T> future, F callback) {
    auto *watcher = new QFutureWatcher<T>(context);
    QObject::connect(watcher, &QFutureWatcher<T>::finished, context,
        [watcher, callback = std::move(callback)]() mutable {
            auto result = watcher->result(); watcher->deleteLater(); callback(std::move(result));
        });
    watcher->setFuture(std::move(future));
}
}
PublicationReconciliation::PublicationReconciliation(identity::BoundedAuthenticationWorker &identity,
    project::BoundedPublicationPreparationWorker &publications, ForwardIngress &ingress, QObject *parent)
    : QObject(parent), m_identity(identity), m_publications(publications), m_ingress(ingress) {
    m_deadline.setSingleShot(true);
    m_deadline.setInterval(10000);
    connect(&m_deadline, &QTimer::timeout, this, [this] { fail(QStringLiteral("PUBLICATION_RECONCILE_TIMEOUT")); });
}
PublicationReconciliation::~PublicationReconciliation() {
    if (m_session && m_started && !m_finished) m_session->revoke();
    clearToken();
}
bool PublicationReconciliation::begin(project::PublicationTask task, QString token,
    integration::forward_::ForwardTlsSession *session) {
    if (m_started || QThread::currentThread() != thread() || !session || !session->welcome()
        || token.isEmpty() || task.status != project::PublicationTaskStatus::ActualUnknown) return false;
    m_started = true; m_task = std::move(task); m_token = std::move(token); m_session = session;
    connect(session, &integration::forward_::ForwardTlsSession::closed, this,
        [this] { fail(QStringLiteral("PUBLICATION_RECONCILE_SESSION_LOST")); });
    connect(session, &integration::forward_::ForwardTlsSession::configStateReceived, this,
        [this](const integration::forward_::ConfigState &state) {
            if (m_finished) return;
            if (!state.committed && !(state.empty && m_task.activationRequired && m_task.expectedActualRevision.isEmpty())) { fail(QStringLiteral("PUBLICATION_NODE_STATE_UNKNOWN")); return; }
            m_observation = state; m_observedAt = QDateTime::currentDateTimeUtc();
            authorize(true);
        });
    m_deadline.start(); authorize(false); return true;
}
void PublicationReconciliation::authorize(bool record) {
    if (m_finished || !m_session || !m_session->welcome()) return;
    auto submission = m_identity.submit(identity::CurrentSessionRequest{m_token, {}, false});
    if (!submission.accepted()) { fail(QStringLiteral("PUBLICATION_RECONCILE_IDENTITY_BUSY")); return; }
    observe(this, std::move(submission.result), [this, record](identity::CurrentSessionResult current) {
        if (m_finished) return;
        if (!current.succeeded() || !m_session || !m_session->welcome()
            || m_ingress.activeSession(m_task.nodeId) != m_session) {
            fail(QStringLiteral("PUBLICATION_RECONCILE_AUTHORIZATION_DENIED")); return;
        }
        if (record) {
            auto result = m_publications.submitReconcile(m_task.publicationId, std::move(current),
                *m_session->welcome(), m_session->capabilities(), m_observation, m_observedAt);
            if (!result.accepted()) { fail(QStringLiteral("PUBLICATION_RECONCILE_WORKER_BUSY")); return; }
            m_commitPending = true;
            observe(this, std::move(result.result), [this](persistence::DbResult<project::PublicationTask> result) {
                m_commitPending = false;
                if (m_finished) return;
                if (result) finish(result.value()); else fail(result.error().diagnosticCode);
            });
        } else {
            auto result = m_publications.submit(m_task.publicationId, std::move(current),
                *m_session->welcome(), m_session->capabilities(), project::PublicationTaskStatus::ActualUnknown);
            if (!result.accepted()) { fail(QStringLiteral("PUBLICATION_RECONCILE_WORKER_BUSY")); return; }
            observe(this, std::move(result.result), [this](persistence::DbResult<project::AuthorizedPublicationSource> result) {
                if (m_finished) return;
                if (!result || !m_session || !m_session->welcome()) {
                    fail(result ? QStringLiteral("PUBLICATION_RECONCILE_SESSION_LOST") : result.error().diagnosticCode); return;
                }
                const auto &source = result.value();
                const auto now = QDateTime::currentDateTimeUtc();
                if (source.taskRowVersion != m_task.rowVersion || !source.authorizationEvaluatedAtUtc.isValid()
                    || source.authorizationEvaluatedAtUtc > now || source.authorizationEvaluatedAtUtc.msecsTo(now) > 2000) {
                    fail(QStringLiteral("PUBLICATION_RECONCILE_SOURCE_CHANGED")); return;
                }
                const auto &welcome = *m_session->welcome();
                integration::forward_::ConfigStateQuery query{QUuid::createUuid().toString(QUuid::WithoutBraces),
                    m_task.projectId, welcome.nodeId, welcome.instanceId, welcome.sessionEpoch};
                if (!m_session->queryConfigState(query)) fail(QStringLiteral("PUBLICATION_RECONCILE_QUERY_REJECTED"));
            });
        }
    });
}
void PublicationReconciliation::fail(QString code) {
    if (m_finished) return;
    if (m_commitPending) {
        // Once queued, SQL may commit even after the transport closes. Keep the
        // coordinator alive to adopt the durable result before releasing its node slot.
        m_deadline.stop(); clearToken();
        if (!m_interrupted) {
            m_interrupted = true;
            if (m_session) m_session->revoke();
        }
        return;
    }
    m_finished = true; m_deadline.stop(); clearToken();
    if (m_session) m_session->revoke();
    emit blocked(code);
}
void PublicationReconciliation::finish(const project::PublicationTask &task) {
    if (m_finished) return;
    m_finished = true; m_deadline.stop(); clearToken();
    if (task.status == project::PublicationTaskStatus::Completed && !m_ingress.adoptCommittedSingleNode(task)) {
        if (m_session) m_session->revoke();
        emit blocked(QStringLiteral("PUBLICATION_TRUSTED_REVISION_REFRESH_FAILED")); return;
    }
    if (m_session) m_session->revoke();
    emit terminal(task);
}
void PublicationReconciliation::clearToken() {
    m_token.detach(); for (QChar &c : m_token) c = QChar{}; m_token.clear();
}
}
