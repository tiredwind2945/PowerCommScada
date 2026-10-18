#include "powercommscada/app/AlarmPipeline.h"

#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"

#include <QDateTime>
#include <QMutexLocker>
#include <QPromise>
#include <chrono>
#include <algorithm>

namespace powercommscada::app {
namespace {
using persistence::DbResult;
persistence::DbError unavailable()
{
    return {persistence::DbErrorCode::Unavailable, QStringLiteral("告警处理不可用，需重新同步"),
            QStringLiteral("ALARM_PIPELINE_UNAVAILABLE"), true};
}
QString sourceKey(QStringView project, QStringView node)
{ return project.toString() + QChar(0x1f) + node.toString(); }
qsizetype pointBudget(const realtime::PointState &point)
{
    qsizetype bytes = 512;
    if (const auto *text = std::get_if<QString>(&point.value)) bytes += text->size() * 2;
    if (const auto *value = std::get_if<realtime::EnumerationValue>(&point.value)) bytes += value->code.size() * 2;
    return bytes;
}
struct Connection {
    persistence::mysql::MySqlProbeConfig config;
    QString password;
    ~Connection() { password.fill(QChar{}); }
};
bool connection(const AppConfig::IdentitySettings &settings,
                const std::shared_ptr<const ISecretProvider> &secrets, Connection *out)
{
    if (!settings.enabled || !secrets) return false;
    if (!settings.mysql.allowEmptyPassword) {
        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded()) return false;
        out->password = QString::fromUtf8(secret.value->bytes());
    }
    out->config.host = settings.mysql.host; out->config.port = settings.mysql.port;
    out->config.databaseName = settings.mysql.databaseName; out->config.username = settings.mysql.username;
    out->config.connectOptions = settings.mysql.connectOptions;
    for (const auto &option : {QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=3"),
                              QStringLiteral("MYSQL_OPT_READ_TIMEOUT=5"), QStringLiteral("MYSQL_OPT_WRITE_TIMEOUT=5")})
        if (!out->config.connectOptions.contains(option.section('=', 0, 0)))
            out->config.connectOptions += QLatin1Char(';') + option;
    return true;
}
}
AlarmPipeline::AlarmPipeline(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets, FailureHandler failure, QObject *parent, alarm::AlarmRuntimeProcessor::LiveObserver observer)
    : QObject(parent), m_settings(std::move(settings)), m_secrets(std::move(secrets)), m_failure(std::move(failure)), m_observer(std::move(observer))
{
    m_pool.setMaxThreadCount(1); m_pool.setExpiryTimeout(-1);
}
AlarmPipeline::~AlarmPipeline() { stop(); }
bool AlarmPipeline::submit(Work work)
{
    QMutexLocker lock(&m_mutex);
    if (m_stopping || !work.execute || work.bytes < 0 || work.bytes > MaximumPendingBytes
        || m_jobs >= MaximumPendingJobs || m_bytes + work.bytes > MaximumPendingBytes
        || m_updates + work.updates > MaximumPendingUpdates) { ++m_rejected; return false; }
    work.generation = m_generations.value(sourceKey(work.projectId, work.nodeId));
    m_bytes += work.bytes; m_updates += work.updates; ++m_jobs;
    m_pending.push_back(std::move(work));
    if (!m_running) { m_running = true; m_pool.start([this] { drain(); }); }
    m_workAvailable.wakeOne();
    return true;
}
bool AlarmPipeline::boundary(std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot)
{
    if (!snapshot || snapshot->availability != realtime::PartitionAvailability::Current
        || !snapshot->sessionEpoch || !snapshot->nextSequence || snapshot->sequenceExhausted) return false;
    qsizetype bytes = 512;
    for (const auto &point : snapshot->points) bytes += pointBudget(point);
    Work work; work.projectId = snapshot->identity.projectId; work.nodeId = snapshot->identity.nodeId;
    work.revisionId = snapshot->identity.configRevision; work.bytes = bytes; work.boundary = true;
    work.execute = [snapshot](alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &rules) {
        const auto result = processor.processBoundary(*snapshot, rules);
        return result ? DbResult<void>::success() : DbResult<void>::failure(result.error());
    };
    invalidate(work.projectId, work.nodeId);
    return submit(std::move(work));
}
bool AlarmPipeline::live(realtime::PointPartitionBatch batch)
{
    if (!batch.sessionEpoch || batch.updates.isEmpty() || batch.updates.size() > 1024) return false;
    Work work; work.projectId = batch.identity.projectId; work.nodeId = batch.identity.nodeId;
    work.revisionId = batch.identity.configRevision; work.updates = batch.updates.size(); work.bytes = 512;
    for (const auto &update : batch.updates) work.bytes += pointBudget(update.point);
    work.execute = [batch = std::move(batch)](alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &rules) {
        const auto now = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch();
        const auto result = processor.processBatch(batch, rules, {now / 1000, quint32(now % 1000) * 1000000});
        return result ? DbResult<void>::success() : DbResult<void>::failure(result.error());
    };
    return submit(std::move(work));
}
bool AlarmPipeline::stale(QString projectId, QString nodeId)
{
    invalidate(projectId, nodeId);
    Work work; work.projectId = projectId; work.nodeId = nodeId; work.bytes = 256; work.stale = true;
    work.execute = [projectId, nodeId](alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &) {
        return processor.markStale(projectId, nodeId);
    };
    return submit(std::move(work));
}
QFuture<DbResult<AlarmBoundaryCapture>> AlarmPipeline::captureBoundary(
    std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot)
{
    using Result = DbResult<AlarmBoundaryCapture>;
    auto promise = std::make_shared<QPromise<Result>>();
    promise->start(); auto future = promise->future();
    auto cancel = [promise] { promise->addResult(Result::failure(unavailable())); promise->finish(); };
    if (!snapshot || snapshot->availability != realtime::PartitionAvailability::Current
        || !snapshot->sessionEpoch || !snapshot->nextSequence || snapshot->sequenceExhausted) {
        cancel(); return future;
    }
    Work work; work.projectId = snapshot->identity.projectId;
    work.nodeId = snapshot->identity.nodeId; work.revisionId = snapshot->identity.configRevision;
    // Complete capture, including checkpoint encodings, has a declared budget.
    work.bytes = 256 * 128 * 1024;
    for (const auto &point : snapshot->points) work.bytes += pointBudget(point);
    work.cancel = cancel;
    work.execute = [this, snapshot, promise](alarm::AlarmRuntimeProcessor &processor,
        const QVector<alarm::AlarmRule> &rules) {
        auto records = processor.captureBoundary(*snapshot, rules);
        bool available = false;
        {
            QMutexLocker lock(&m_mutex);
            const auto source = sourceKey(snapshot->identity.projectId, snapshot->identity.nodeId);
            available = !m_stopping && m_availableSources.contains(source) && !m_faulted.contains(source);
        }
        if (!records || !available) {
            const auto reason = records ? unavailable() : records.error();
            promise->addResult(Result::failure(reason)); promise->finish();
            return DbResult<void>::failure(reason);
        }
        const auto now = QDateTime::currentDateTimeUtc();
        promise->addResult(Result::success({records.takeValue(),
            {now.toSecsSinceEpoch(), quint32(now.time().msec()) * 1000000U}}));
        promise->finish(); return DbResult<void>::success();
    };
    if (!submit(std::move(work))) cancel();
    return future;
}
QFuture<DbResult<alarm::AlarmRuntimeRecord>> AlarmPipeline::acknowledge(alarm::AlarmRule rule,
    alarm::AlarmAcknowledgement ack, quint64 expected, std::function<bool()> authorize)
{
    using Result = DbResult<alarm::AlarmRuntimeRecord>;
    auto promise = std::make_shared<QPromise<Result>>(); promise->start(); auto future = promise->future();
    Work work; work.projectId = rule.projectId; work.nodeId = rule.nodeId;
    work.revisionId = rule.configRevision; work.bytes = 8192; work.acknowledgement = true;
    work.cancel = [promise] { promise->addResult(Result::failure(unavailable())); promise->finish(); };
    work.execute = [rule, ack, expected, authorize = std::move(authorize), promise](
        alarm::AlarmRuntimeProcessor &processor, const QVector<alarm::AlarmRule> &rules) {
        const bool trusted = std::any_of(rules.cbegin(), rules.cend(), [&rule](const alarm::AlarmRule &current) {
            return alarm::alarmRuleFingerprint(current) == alarm::alarmRuleFingerprint(rule);
        });
        auto result = trusted ? processor.acknowledge(rule, ack, expected, authorize) : Result::failure(unavailable());
        promise->addResult(result); promise->finish();
        // A denied/stale human request does not fault the point stream.
        if (!result && (result.error().code == persistence::DbErrorCode::Unavailable
            || result.error().code == persistence::DbErrorCode::CommitResultUnknown
            || result.error().code == persistence::DbErrorCode::Internal))
            return DbResult<void>::failure(result.error());
        return DbResult<void>::success();
    };
    const auto cancel = work.cancel;
    if (!submit(std::move(work))) cancel();
    return future;
}
void AlarmPipeline::invalidate(const QString &projectId, const QString &nodeId)
{
    QMutexLocker lock(&m_mutex);
    const auto source = sourceKey(projectId, nodeId);
    ++m_generations[source]; m_availableSources.remove(source);
    for (auto it = m_current.begin(); it != m_current.end();)
        if (it.value() == source) it = m_current.erase(it); else ++it;
}
void AlarmPipeline::failed(const QString &projectId, const QString &nodeId)
{
    invalidate(projectId, nodeId);
    for (auto it = m_state.machines.begin(); it != m_state.machines.end();)
        if (it->second->rule().projectId == projectId && it->second->rule().nodeId == nodeId)
            it = m_state.machines.erase(it); else ++it;
    { QMutexLocker lock(&m_mutex); ++m_failures; m_faulted.insert(sourceKey(projectId, nodeId)); }
    QMetaObject::invokeMethod(this, [this, projectId, nodeId] {
        if (m_failure) m_failure(projectId, nodeId);
    }, Qt::QueuedConnection);
}
void AlarmPipeline::drain()
{
    // Keep connections on this one worker, including across idle periods.
    // Reconnecting three repositories for every incoming point batch can fill
    // the bounded FIFO even when the published project has no alarm rules.
    // The repositories are destroyed here, on their owning thread, at stop.
    std::unique_ptr<persistence::mysql::MySqlAlarmRuntimeRepository> runtime;
    std::unique_ptr<persistence::mysql::MySqlAlarmRuleRepository> definitions;
    std::unique_ptr<persistence::mysql::MySqlProjectRepository> projects;
    auto stoppingSince = std::chrono::steady_clock::time_point{};
    while (true) {
        Work work;
        {
            QMutexLocker lock(&m_mutex);
            while (m_pending.empty() && !m_stopping)
                m_workAvailable.wait(&m_mutex);
            if (m_stopping && stoppingSince == std::chrono::steady_clock::time_point{})
                stoppingSince = std::chrono::steady_clock::now();
            if (m_pending.empty()) { m_running = false; return; }
            work = std::move(m_pending.front()); m_pending.pop_front();
        }
        bool success = false, cancelled = false;
        try {
            bool faulted = false;
            { QMutexLocker lock(&m_mutex); faulted = m_faulted.contains(sourceKey(work.projectId, work.nodeId)); }
            if ((faulted && !work.boundary && !work.stale && !work.acknowledgement)
                || (stoppingSince != std::chrono::steady_clock::time_point{}
                    && std::chrono::steady_clock::now() - stoppingSince > std::chrono::seconds(10))) {
                if (work.cancel) work.cancel(); cancelled = true;
            } else {
                if (!runtime || !definitions || !projects) {
                    Connection conn;
                    if (connection(m_settings, m_secrets, &conn)) {
                        auto connectedRuntime = persistence::mysql::MySqlAlarmRuntimeRepository::connect(conn.config, conn.password);
                        auto connectedDefinitions = persistence::mysql::MySqlAlarmRuleRepository::connect(conn.config, conn.password);
                        auto connectedProjects = persistence::mysql::MySqlProjectRepository::connect(conn.config, conn.password);
                        if (connectedRuntime && connectedDefinitions && connectedProjects) {
                            runtime = connectedRuntime.takeValue();
                            definitions = connectedDefinitions.takeValue();
                            projects = connectedProjects.takeValue();
                        }
                    }
                }
                if (runtime && definitions && projects) {
                    QVector<alarm::AlarmRule> rules;
                    bool trusted = work.stale;
                    if (runtime && definitions && projects && !work.stale) {
                        const auto project = projects->findById(work.projectId);
                        const auto loaded = definitions->list(work.projectId, work.revisionId);
                        trusted = project && project.value() && project.value()->activeRevisionId == work.revisionId
                            && project.value()->status == project::ProjectStatus::Active && loaded;
                        if (trusted) for (const auto &record : loaded.value())
                            if (record.enabled && record.rule.nodeId == work.nodeId) rules.push_back(record.rule);
                    }
                    if (runtime && trusted) {
                        alarm::AlarmRuntimeProcessor processor(*runtime, m_state, m_observer);
                        const auto result = work.execute(processor, rules);
                        success = bool(result);
                        if (success) {
                            QMutexLocker lock(&m_mutex);
                            const auto source = sourceKey(work.projectId, work.nodeId);
                            if (work.boundary && work.generation == m_generations.value(source)) {
                                m_faulted.remove(source); m_availableSources.insert(source);
                            }
                            for (const auto &entry : m_state.machines) {
                                const auto &machine = *entry.second;
                                if (machine.rule().projectId != work.projectId || machine.rule().nodeId != work.nodeId) continue;
                                const auto fingerprint = QString::fromLatin1(alarm::alarmRuleFingerprint(machine.rule()));
                                if (machine.state().synchronized && m_availableSources.contains(source)
                                    && !m_faulted.contains(source))
                                    m_current.insert(fingerprint, sourceKey(work.projectId, work.nodeId));
                                else m_current.remove(fingerprint);
                            }
                        }
                    } else if (work.cancel) { work.cancel(); cancelled = true; }
                } else if (work.cancel) { work.cancel(); cancelled = true; }
            }
        } catch (...) { if (work.cancel) { work.cancel(); cancelled = true; } }
        // A failed operation must not keep a broken connection for recovery.
        if (!success) { projects.reset(); definitions.reset(); runtime.reset(); }
        if (!success && !cancelled) failed(work.projectId, work.nodeId);
        QMutexLocker lock(&m_mutex);
        if (success) ++m_committed;
        m_bytes -= work.bytes; m_updates -= work.updates; --m_jobs;
    }
}
bool AlarmPipeline::current(const alarm::AlarmRule &rule) const
{
    QMutexLocker lock(&m_mutex);
    return !m_stopping && m_current.contains(QString::fromLatin1(alarm::alarmRuleFingerprint(rule)));
}
void AlarmPipeline::stop()
{
    { QMutexLocker lock(&m_mutex); m_stopping = true; m_current.clear(); m_workAvailable.wakeAll(); }
    m_pool.waitForDone();
    m_state.machines.clear();
}
qsizetype AlarmPipeline::pendingJobs() const { QMutexLocker lock(&m_mutex); return m_jobs; }
quint64 AlarmPipeline::committedCount() const { QMutexLocker lock(&m_mutex); return m_committed; }
quint64 AlarmPipeline::rejectedCount() const { QMutexLocker lock(&m_mutex); return m_rejected; }
quint64 AlarmPipeline::failureCount() const { QMutexLocker lock(&m_mutex); return m_failures; }
} // namespace powercommscada::app
