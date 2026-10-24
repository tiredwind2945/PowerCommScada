#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/ForwardNodeConnectionMonitor.h"
#include "powercommscada/identity/audit/AuditEvent.h"
#include <QMutex>
#include <QThreadPool>
#include <QWaitCondition>
#include <deque>
#include <functional>

namespace powercommscada::app {
// Runtime observations use the existing shared audit archive, never alarm state.
class ForwardConnectionJournal final {
public:
    using Sink = std::function<bool(const identity::audit::AuditEvent &)>;
    using Factory = std::function<Sink()>;
    struct Stats { quint64 pending=0, committed=0, failed=0, rejected=0; bool stopped=false; };
    static constexpr qsizetype MaximumPending = 1024;
    explicit ForwardConnectionJournal(Factory factory);
    ~ForwardConnectionJournal();
    bool observe(const QString &project, const QString &revision, const QString &node,
                 const ForwardNodeConnectionObservation &observation);
    void stop();
    Stats stats() const;
    QString generation() const { return m_generation; }
    static identity::audit::AuditEvent event(const QString &generation, const QString &project,
        const QString &revision, const QString &node, const ForwardNodeConnectionObservation &observation);
private:
    identity::audit::AuditEvent marker(const QString &phase, quint64 lost=0) const;
    void drain(Factory factory);
    QString m_generation;
    mutable QMutex m_mutex;
    QWaitCondition m_ready;
    QThreadPool m_pool;
    std::deque<identity::audit::AuditEvent> m_queue;
    Stats m_stats;
    bool m_stopping=false, m_broken=false;
};
std::unique_ptr<ForwardConnectionJournal> createForwardConnectionJournal(
    AppConfig::IdentitySettings settings, std::shared_ptr<const ISecretProvider> secrets);
}
