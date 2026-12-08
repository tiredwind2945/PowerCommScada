#pragma once

#include "powercommscada/alarm/AlarmStateMachine.h"
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/auxiliary/PatrolWire.h"
#include "powercommscada/identity/AuthenticationWorker.h"

#include <QMutex>
#include <QThreadPool>
#include <QTimer>
#include <QTimeZone>
#include <atomic>
#include <chrono>
#include <memory>

namespace powercommscada::app {

class ISecretProvider;
class ScopeRuntime;

class AuxiliaryPatrol final {
public:
    using AlarmPermit = std::function<QString(const alarm::AlarmTransition &)>;

    AuxiliaryPatrol(AppConfig::AuxiliaryPatrolSettings, AppConfig::IdentitySettings,
        identity::BoundedAuthenticationWorker &, AuthenticationHttpPolicy,
        std::shared_ptr<const ISecretProvider>, std::shared_ptr<ScopeRuntime>,
        AlarmPermit, identity::audit::AuditEventRecorder);
    ~AuxiliaryPatrol();

    bool start();
    void stop();
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &);
    void alarmActivated(const alarm::AlarmTransition &);
    QString metrics() const;
    bool healthy() const;

private:
    using Mapping = AppConfig::AuxiliaryPatrolSettings::Mapping;
    struct Run {
        QString operationId, revisionId, equipmentId, actor, source, alarmOccurrenceId;
        QDateTime createdAt, observedAt;
        std::chrono::steady_clock::time_point deadline;
        std::optional<double> value;
        QString status = QStringLiteral("pending");
    };

    bool submit(std::function<void()>);
    void scan();
    void receive(const QByteArray &);
    transport::HttpResponse request(const transport::HttpRequest &, const QJsonObject &, const QString &, bool);
    bool validTarget(QStringView revisionId, QStringView equipmentId) const;
    int dispatch(const Mapping &, Run, auxiliary::PatrolNotice, const transport::OutboundGuard &);
    bool audit(const Run &, QStringView action, QStringView outcome) const;
    static QJsonObject encode(const Run &);

    const AppConfig::AuxiliaryPatrolSettings m_settings;
    const AppConfig::IdentitySettings m_database;
    identity::BoundedAuthenticationWorker &m_auth;
    const AuthenticationHttpPolicy m_policy;
    std::shared_ptr<const ISecretProvider> m_secrets;
    std::shared_ptr<ScopeRuntime> m_scope;
    AlarmPermit m_alarmPermit;
    identity::audit::AuditEventRecorder m_audit;
    const QTimeZone m_timeZone{"Asia/Shanghai"};

    QThreadPool m_pool;
    QTimer m_timer;
    QMutex m_queue;
    int m_inFlight = 0;
    bool m_scanScheduled = false;
    std::atomic_bool m_running{false}, m_degraded{false};
    std::atomic<quint64> m_sent{0}, m_results{0}, m_rejected{0}, m_busy{0};
    // Kept in one bounded FIFO worker for request, timeout and result ordering.
    QDateTime m_startedAt;
    QHash<QString, Run> m_runs;
    QList<QString> m_order;
    QHash<QString, QString> m_pending;
    QHash<QString, QDateTime> m_lastObservation;
    QSet<QString> m_seenFiles;
};

} // namespace powercommscada::app
