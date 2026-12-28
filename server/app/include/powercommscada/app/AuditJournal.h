#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/AuditSpool.h"
#include "powercommscada/identity/audit/AuditEvent.h"
#include <QMutex>
#include <QThreadPool>
#include <QWaitCondition>
#include <deque>
#include <functional>

namespace powercommscada::app {
// Async operational evidence only. Critical mutations retain transactional audit.
// append() acknowledges bounded memory admission, never durable storage.
class AuditJournal {
public:
    using Sink = std::function<bool(const identity::audit::AuditEvent &)>;
    using Factory = std::function<Sink()>;
    enum class Delivery { Committed, Retry, Conflict };
    using ReliableSink=std::function<Delivery(const identity::audit::PreparedAuditEvent &)>;
    using ReliableFactory=std::function<ReliableSink()>;
    // Explicit opt-in. A boolean Sink has no support for stable-ID replay.
    struct ReplayableMemory { ReliableFactory factory; };
    struct Stats {
        quint64 pending=0, committed=0, failed=0, rejected=0;
        quint64 durablePending=0, spoolBytes=0, retries=0, conflicts=0, oldestPendingMs=0;
        bool stopped=false,durable=false,storageError=false,deliveryBlocked=false,spoolFull=false;
        bool healthy() const {return !stopped&&!failed&&!rejected&&!storageError&&!deliveryBlocked&&!spoolFull&&!conflicts;}
        QString description() const;
    };
    static constexpr qsizetype MaximumPending = 1024;
    explicit AuditJournal(Factory factory,QString moduleId=QStringLiteral("diagnostics"),
        QString lifecycleAction=QStringLiteral("audit.journal"));
    explicit AuditJournal(ReplayableMemory delivery,QString moduleId=QStringLiteral("diagnostics"),
        QString lifecycleAction=QStringLiteral("audit.journal"));
    AuditJournal(ReliableFactory factory,AuditSpool::Options options,
        QString moduleId=QStringLiteral("diagnostics"),QString lifecycleAction=QStringLiteral("audit.journal"));
    virtual ~AuditJournal();
    bool append(identity::audit::AuditEvent event);
    void stop();
    Stats stats() const;
    QString generation() const { return m_generation; }
private:
    identity::audit::AuditEvent marker(const QString &phase,quint64 lost=0) const;
    AuditJournal(Factory factory,ReliableFactory replay,QString moduleId,QString lifecycleAction);
    void drain(Factory factory,ReliableFactory replay);
    bool deliverMemory(const identity::audit::AuditEvent &event,const ReliableFactory &factory,ReliableSink &sink);
    void drainDurable(ReliableFactory factory,AuditSpool::Options options);
    QString m_generation,m_moduleId,m_lifecycleAction;
    mutable QMutex m_mutex;
    QWaitCondition m_ready;
    QThreadPool m_pool;
    std::deque<identity::audit::AuditEvent> m_queue;
    std::deque<identity::audit::PreparedAuditEvent> m_durableQueue;
    QDateTime m_oldestQueuedAt;
    Stats m_stats;
    bool m_stopping=false,m_broken=false;
};
AuditJournal::ReplayableMemory createMySqlAuditSinkFactory(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets);
AuditJournal::ReliableFactory createMySqlReliableAuditSinkFactory(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets);
}
