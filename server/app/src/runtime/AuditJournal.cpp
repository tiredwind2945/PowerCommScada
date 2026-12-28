#include "powercommscada/app/AuditJournal.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include <QMutexLocker>
#include <QUuid>
#include <QElapsedTimer>
#include <QDeadlineTimer>
#include <QLoggingCategory>
#include <algorithm>
namespace powercommscada::app {
namespace {
using Event = identity::audit::AuditEvent;
Q_LOGGING_CATEGORY(auditDelivery,"powercommscada.audit.delivery",QtWarningMsg)
}
QString AuditJournal::Stats::description() const
{
    return QStringLiteral("mode=%1; memoryCapacity=1024; memoryPending=%2; durablePending=%3; spoolBytes=%4; committed=%5; failed=%6; rejected=%7; retries=%8; conflicts=%9; oldestPendingMs=%10; storageError=%11; deliveryBlocked=%12; spoolFull=%13")
        .arg(durable?"durable":"memory").arg(pending-durablePending).arg(durablePending).arg(spoolBytes)
        .arg(committed).arg(failed).arg(rejected).arg(retries).arg(conflicts).arg(oldestPendingMs)
        .arg(storageError).arg(deliveryBlocked).arg(spoolFull);
}
Event AuditJournal::marker(const QString &phase, quint64 lost) const
{
    Event e; e.actorId="scada-runtime"; e.moduleId=m_moduleId;
    e.action=m_lifecycleAction; e.subjectType="audit"; e.subjectId=m_generation;
    e.outcome="success"; e.occurredAtUtc=QDateTime::currentDateTimeUtc();
    e.context.sourceId=m_generation; e.details={{"phase",phase},{"count",int(std::min<quint64>(lost,1000000))}};
    return e;
}
AuditJournal::AuditJournal(Factory factory,QString moduleId,QString lifecycleAction)
    :AuditJournal(std::move(factory),{},std::move(moduleId),std::move(lifecycleAction)) {}
AuditJournal::AuditJournal(ReplayableMemory delivery,QString moduleId,QString lifecycleAction)
    :AuditJournal({},std::move(delivery.factory),std::move(moduleId),std::move(lifecycleAction)) {}
AuditJournal::AuditJournal(Factory factory,ReliableFactory replay,QString moduleId,QString lifecycleAction)
    :m_generation(QUuid::createUuid().toString(QUuid::WithoutBraces)),m_moduleId(std::move(moduleId)),m_lifecycleAction(std::move(lifecycleAction))
{
    m_pool.setMaxThreadCount(1);
    m_queue.push_back(marker("started")); m_stats.pending=1;
    m_pool.start([this,factory=std::move(factory),replay=std::move(replay)] { drain(factory,replay); });
}
AuditJournal::~AuditJournal() { stop(); }
AuditJournal::AuditJournal(ReliableFactory factory,AuditSpool::Options options,QString moduleId,QString lifecycleAction)
    :m_generation(QUuid::createUuid().toString(QUuid::WithoutBraces)),m_moduleId(std::move(moduleId)),m_lifecycleAction(std::move(lifecycleAction))
{
    m_pool.setMaxThreadCount(1);m_stats.durable=true;
    identity::audit::PreparedAuditEvent prepared;
    if(identity::audit::AuditWriter::prepare(marker("started"),&prepared)){
        m_durableQueue.push_back(std::move(prepared));m_stats.pending=1;
    }
    m_pool.start([this,factory=std::move(factory),options=std::move(options)] {drainDurable(factory,options);});
}
bool AuditJournal::append(Event e)
{
    identity::audit::PreparedAuditEvent prepared;
    const bool valid=m_stats.durable?identity::audit::AuditWriter::prepare(std::move(e),&prepared):identity::audit::validateAuditEvent(e);
    QMutexLocker lock(&m_mutex);
    const auto memoryPending=m_stats.pending-m_stats.durablePending;
    if (!valid || m_stopping || m_broken || memoryPending>=MaximumPending) { ++m_stats.rejected; return false; }
    if(m_stats.durable)m_durableQueue.push_back(std::move(prepared));else m_queue.push_back(std::move(e));
    ++m_stats.pending; m_ready.wakeOne(); return true;
}
AuditJournal::Stats AuditJournal::stats() const
{
    QMutexLocker lock(&m_mutex);auto result=m_stats;
    if(m_oldestQueuedAt.isValid())result.oldestPendingMs=quint64(std::max<qint64>(0,m_oldestQueuedAt.msecsTo(QDateTime::currentDateTimeUtc())));
    return result;
}
void AuditJournal::stop()
{
    { QMutexLocker lock(&m_mutex); m_stopping=true; m_ready.wakeOne(); }
    m_pool.waitForDone();
}
bool AuditJournal::deliverMemory(const Event &event,const ReliableFactory &factory,ReliableSink &sink)
{
    identity::audit::PreparedAuditEvent record;
    if (!identity::audit::AuditWriter::prepare(event,&record)) return false;
    // Keep the in-flight event charged to the queue. A retry (including an
    // ambiguous commit) must use exactly the same ID, body and timestamp.
    const auto queuedAt = QDateTime::currentDateTimeUtc();
    constexpr int maximumRetries = 2;
    for (int attempt = 0; ; ++attempt) {
        Delivery outcome = Delivery::Retry;
        try {
            if (!sink) sink = factory();
            if (sink) outcome = sink(record);
        } catch (...) { }
        if (outcome == Delivery::Committed) return true;
        sink = {}; // Drop the old connection on its owning thread.
        QMutexLocker lock(&m_mutex);
        m_stats.deliveryBlocked = true;
        m_oldestQueuedAt = queuedAt;
        if (outcome == Delivery::Conflict) { ++m_stats.conflicts; return false; }
        if (attempt == maximumRetries || (m_stopping && attempt > 0)) return false;
        ++m_stats.retries;
        const QDeadlineTimer retryAfter(100 << attempt);
        while (!m_stopping && !retryAfter.hasExpired()) m_ready.wait(&m_mutex,retryAfter);
    }
}
void AuditJournal::drain(Factory factory,ReliableFactory replay)
{
    Sink sink;
    ReliableSink replaySink;
    try { if (factory) sink=factory(); } catch (...) { }
    for (;;) {
        Event e; bool final=false;
        {
            QMutexLocker lock(&m_mutex);
            if (!sink && !replay) {
                m_broken=true; m_stats.failed+=m_stats.pending; m_stats.pending=0;
                m_queue.clear(); m_stats.stopped=true; return;
            }
            while (m_queue.empty() && !m_stopping) m_ready.wait(&m_mutex);
            if (m_queue.empty()) {
                final=true; e=marker("stopped",m_stats.failed+m_stats.rejected); ++m_stats.pending;
            } else { e=std::move(m_queue.front()); m_queue.pop_front(); }
        }
        bool committed=false;
        try { committed=replay ? deliverMemory(e,replay,replaySink) : sink(e); } catch (...) { }
        QMutexLocker lock(&m_mutex);
        --m_stats.pending;
        if (committed) {
            ++m_stats.committed;
            m_stats.deliveryBlocked=false;
            m_oldestQueuedAt={};
        }
        else {
            m_broken=true; m_stats.failed+=1+m_stats.pending; m_stats.pending=0;
            m_queue.clear(); m_oldestQueuedAt={}; m_stats.stopped=true; return;
        }
        if (final) { m_stats.stopped=true; return; }
    }
}
void AuditJournal::drainDurable(ReliableFactory factory,AuditSpool::Options options)
{
    AuditSpool spool(std::move(options));
    auto update=[&] {
        m_stats.durablePending=quint64(spool.entries().size());m_stats.spoolBytes=spool.bytes();
        m_oldestQueuedAt=spool.entries().empty()?QDateTime{}:spool.entries().front().queuedAt;
    };
    auto finish=[&](bool storageError) {
        QMutexLocker lock(&m_mutex);m_broken=true;m_stats.storageError|=storageError;
        m_stats.failed+=quint64(m_durableQueue.size());m_stats.pending-=quint64(m_durableQueue.size());
        m_durableQueue.clear();m_stats.stopped=true;
    };
    if(!spool.open()){finish(true);return;}
    {QMutexLocker lock(&m_mutex);m_stats.pending+=quint64(spool.entries().size());update();}
    ReliableSink sink;QElapsedTimer timer;timer.start();qint64 due=0;int backoff=100;
    bool finalQueued=false,conflict=false;
    for(;;){
        {
            QMutexLocker lock(&m_mutex);
            if(m_stopping&&!finalQueued){
                identity::audit::PreparedAuditEvent prepared;
                if(identity::audit::AuditWriter::prepare(marker("stopped",m_stats.failed+m_stats.rejected),&prepared)){
                    m_durableQueue.push_back(std::move(prepared));++m_stats.pending;
                }
                finalQueued=true;
            }
        }
        for(;;){
            identity::audit::PreparedAuditEvent record;
            {QMutexLocker lock(&m_mutex);if(m_durableQueue.empty())break;record=m_durableQueue.front();}
            const auto stored=spool.put(record);
            if(stored==AuditSpool::PutResult::Failed){finish(true);return;}
            QMutexLocker lock(&m_mutex);m_stats.spoolFull=stored==AuditSpool::PutResult::Full;
            if(m_stats.spoolFull)break;
            m_durableQueue.pop_front();update();
        }
        if(conflict){finish(false);return;}
        if(!spool.entries().empty()&&timer.elapsed()>=due){
            Delivery delivered=Delivery::Retry;
            try{if(!sink&&factory)sink=factory();if(sink)delivered=sink(spool.entries().front().record);}catch(...){ }
            if(delivered==Delivery::Committed){
                if(!spool.acknowledge()){finish(true);return;}
                QMutexLocker lock(&m_mutex);--m_stats.pending;++m_stats.committed;
                m_stats.deliveryBlocked=false;m_stats.spoolFull=false;update();backoff=100;due=0;
                continue;
            }
            sink={};
            QMutexLocker lock(&m_mutex);m_stats.deliveryBlocked=true;
            if(delivered==Delivery::Conflict){++m_stats.conflicts;m_broken=true;m_stopping=true;conflict=true;continue;}
            ++m_stats.retries;due=timer.elapsed()+backoff;backoff=std::min(backoff*2,5000);
        }
        QMutexLocker lock(&m_mutex);
        if(m_stopping){
            // Persist every admitted memory record before exit, subject to the declared disk budget.
            if(!finalQueued)continue;
            m_stats.failed+=quint64(m_durableQueue.size());m_stats.pending-=quint64(m_durableQueue.size());
            m_durableQueue.clear();m_stats.stopped=true;return;
        }
        if(!m_durableQueue.empty()&&!m_stats.spoolFull)continue;
        const auto wait=spool.entries().empty()?5000:std::clamp<qint64>(due-timer.elapsed(),1,5000);
        m_ready.wait(&m_mutex,static_cast<unsigned long>(wait));
    }
}
namespace {
std::shared_ptr<persistence::mysql::MySqlAuditRepository> connectAuditRepository(
    const AppConfig::IdentitySettings &settings,const std::shared_ptr<const ISecretProvider> &secrets)
{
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
        if (!connected) {
            qCWarning(auditDelivery) << "AUDIT_DELIVERY_CONNECT_FAILED" << connected.error().diagnosticCode;
            return {};
        }
        return std::shared_ptr<persistence::mysql::MySqlAuditRepository>(connected.takeValue());
}
}
AuditJournal::ReplayableMemory createMySqlAuditSinkFactory(
    AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets)
{
    return {createMySqlReliableAuditSinkFactory(std::move(settings),std::move(secrets))};
}
AuditJournal::ReliableFactory createMySqlReliableAuditSinkFactory(
    AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings=std::move(settings),secrets=std::move(secrets)]()->AuditJournal::ReliableSink {
        auto repository=connectAuditRepository(settings,secrets);if(!repository)return {};
        return [repository=std::move(repository)](const identity::audit::PreparedAuditEvent &record){
            const auto result=repository->appendPrepared(record);if(result)return AuditJournal::Delivery::Committed;
            const auto code=result.error().code;
            qCWarning(auditDelivery) << "AUDIT_DELIVERY_WRITE_FAILED" << result.error().diagnosticCode;
            if(code==persistence::DbErrorCode::Conflict||code==persistence::DbErrorCode::InvalidData
                ||code==persistence::DbErrorCode::ThreadViolation||code==persistence::DbErrorCode::Internal)
                return AuditJournal::Delivery::Conflict;
            return AuditJournal::Delivery::Retry;
        };
    };
}
}
