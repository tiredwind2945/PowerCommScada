#include "powercommscada/app/ForwardConnectionJournal.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include <QMutexLocker>
#include <QUuid>
#include <algorithm>

namespace powercommscada::app {
namespace { using Event = identity::audit::AuditEvent; }
Event ForwardConnectionJournal::event(const QString &generation, const QString &project,
    const QString &revision, const QString &node, const ForwardNodeConnectionObservation &o)
{
    Event e;
    if (project.isEmpty() || node.isEmpty() || generation.isEmpty() || !o.sessionEpoch
        || !o.observedTime.isValid() || o.status==ForwardNodeConnectionObservation::Status::Unknown) return e;
    e.projectId=project; e.actorId="scada-runtime"; e.moduleId="integration.forward";
    e.action="forward.connection.observed"; e.subjectType="node"; e.subjectId=node;
    e.outcome="success"; e.occurredAtUtc=o.observedTime.toUTC();
    e.context.sourceId=generation; e.context.configRevision=revision;
    e.context.requestId="epoch:"+QString::number(o.sessionEpoch);
    const bool connected=o.status==ForwardNodeConnectionObservation::Status::Connected;
    e.context.reasonCode=connected?QStringLiteral("admitted")
        :integration::forward_::forwardSessionCloseReasonName(o.disconnectReason);
    if (!connected && e.context.reasonCode.isEmpty()) e.context.reasonCode="unknown";
    e.details={{"nodeId",node},{"phase",connected?"connected":"disconnected"}};
    return e;
}
Event ForwardConnectionJournal::marker(const QString &phase, quint64 lost) const
{
    Event e; e.actorId="scada-runtime"; e.moduleId="integration.forward";
    e.action="forward.connection.journal"; e.subjectType="audit"; e.subjectId=m_generation;
    e.outcome="success"; e.occurredAtUtc=QDateTime::currentDateTimeUtc();
    e.context.sourceId=m_generation; e.details={{"phase",phase},{"count",int(std::min<quint64>(lost,1000000))}};
    return e;
}
ForwardConnectionJournal::ForwardConnectionJournal(Factory factory)
    :m_generation(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    m_pool.setMaxThreadCount(1);
    m_queue.push_back(marker("started")); m_stats.pending=1;
    m_pool.start([this,factory=std::move(factory)] { drain(factory); });
}
ForwardConnectionJournal::~ForwardConnectionJournal() { stop(); }
bool ForwardConnectionJournal::observe(const QString &project, const QString &revision,
    const QString &node, const ForwardNodeConnectionObservation &o)
{
    auto e=event(m_generation,project,revision,node,o);
    const bool valid=identity::audit::validateAuditEvent(e);
    QMutexLocker lock(&m_mutex);
    if (!valid || m_stopping || m_broken || m_stats.pending>=MaximumPending) { ++m_stats.rejected; return false; }
    m_queue.push_back(std::move(e)); ++m_stats.pending; m_ready.wakeOne(); return true;
}
ForwardConnectionJournal::Stats ForwardConnectionJournal::stats() const
{ QMutexLocker lock(&m_mutex); return m_stats; }
void ForwardConnectionJournal::stop()
{
    { QMutexLocker lock(&m_mutex); m_stopping=true; m_ready.wakeOne(); }
    m_pool.waitForDone();
}
void ForwardConnectionJournal::drain(Factory factory)
{
    Sink sink;
    try { if (factory) sink=factory(); } catch (...) { }
    for (;;) {
        Event e; bool final=false;
        {
            QMutexLocker lock(&m_mutex);
            if (!sink) {
                m_broken=true; m_stats.failed+=m_stats.pending; m_stats.pending=0;
                m_queue.clear(); m_stats.stopped=true; return;
            }
            while (m_queue.empty() && !m_stopping) m_ready.wait(&m_mutex);
            if (m_queue.empty()) {
                final=true; e=marker("stopped",m_stats.failed+m_stats.rejected); ++m_stats.pending;
            } else { e=std::move(m_queue.front()); m_queue.pop_front(); }
        }
        bool committed=false;
        try { committed=sink(e); } catch (...) { }
        QMutexLocker lock(&m_mutex);
        --m_stats.pending;
        if (committed) ++m_stats.committed;
        else {
            m_broken=true; m_stats.failed+=1+m_stats.pending; m_stats.pending=0;
            m_queue.clear(); m_stats.stopped=true; return;
        }
        if (final) { m_stats.stopped=true; return; }
    }
}
std::unique_ptr<ForwardConnectionJournal> createForwardConnectionJournal(
    AppConfig::IdentitySettings settings, std::shared_ptr<const ISecretProvider> secrets)
{
    return std::make_unique<ForwardConnectionJournal>([settings=std::move(settings),secrets=std::move(secrets)]() -> ForwardConnectionJournal::Sink {
        if (!settings.enabled || !secrets) return {};
        QString password;
        if (!settings.mysql.allowEmptyPassword) {
            const auto resolved=secrets->resolve(settings.mysql.passwordSecretRef);
            if (!resolved.succeeded()) return {};
            password=QString::fromUtf8(resolved.value->bytes());
        }
        persistence::mysql::MySqlProbeConfig config;
        config.host=settings.mysql.host; config.port=settings.mysql.port;
        config.databaseName=settings.mysql.databaseName; config.username=settings.mysql.username;
        config.connectOptions=settings.mysql.connectOptions;
        for (const auto &option:{QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=3"),QStringLiteral("MYSQL_OPT_READ_TIMEOUT=5"),QStringLiteral("MYSQL_OPT_WRITE_TIMEOUT=5")})
            if (!config.connectOptions.contains(option.section('=',0,0))) config.connectOptions+=';'+option;
        auto connected=persistence::mysql::MySqlAuditRepository::connect(config,password); password.fill(QChar{});
        if (!connected) return {};
        auto repository=std::shared_ptr<persistence::mysql::MySqlAuditRepository>(connected.takeValue());
        return [repository=std::move(repository)](const Event &e) { return bool(repository->append(e)); };
    });
}
}
