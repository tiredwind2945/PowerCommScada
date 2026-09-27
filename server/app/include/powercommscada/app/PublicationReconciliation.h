#pragma once
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/PublicationPreparationWorker.h"
#include <QPointer>
#include <QTimer>

namespace powercommscada::app {
class PublicationReconciliation final : public QObject {
    Q_OBJECT
public:
    PublicationReconciliation(identity::BoundedAuthenticationWorker &,
        project::BoundedPublicationPreparationWorker &, ForwardIngress &, QObject *parent = nullptr);
    ~PublicationReconciliation() override;
    bool begin(project::PublicationTask, QString token, integration::forward_::ForwardTlsSession *);
 signals:
    void terminal(const project::PublicationTask &);
    void blocked(const QString &diagnosticCode);
private:
    void authorize(bool record);
    void fail(QString code);
    void finish(const project::PublicationTask &task);
    void clearToken();
    identity::BoundedAuthenticationWorker &m_identity;
    project::BoundedPublicationPreparationWorker &m_publications;
    ForwardIngress &m_ingress;
    project::PublicationTask m_task;
    QString m_token;
    QPointer<integration::forward_::ForwardTlsSession> m_session;
    integration::forward_::ConfigState m_observation;
    QDateTime m_observedAt;
    QTimer m_deadline;
    bool m_commitPending = false;
    bool m_interrupted = false;
    bool m_finished = false;
    bool m_started = false;
};
}
