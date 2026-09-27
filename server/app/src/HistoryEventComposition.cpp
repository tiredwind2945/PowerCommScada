#include "powercommscada/app/HistoryEventComposition.h"
#include "powercommscada/app/EventHistoryConsumer.h"
#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"

namespace powercommscada::app {
namespace {
struct Connection {
    persistence::mysql::MySqlProbeConfig config;
    QString password;
    ~Connection() { password.fill(QChar{}); password.clear(); }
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
    out->config.host = settings.mysql.host;
    out->config.port = settings.mysql.port;
    out->config.databaseName = settings.mysql.databaseName;
    out->config.username = settings.mysql.username;
    out->config.connectOptions = settings.mysql.connectOptions;
    return true;
}
}
EventHistoryRecoveryService::EventHistoryRecoveryService(Poll poll, QObject *parent)
    : QObject(parent), m_poll(std::move(poll))
{
    m_pool.setMaxThreadCount(1);
    m_pool.setExpiryTimeout(-1);
    m_timer.setInterval(250);
    connect(&m_timer, &QTimer::timeout, this, [this] { this->poll(); });
}
EventHistoryRecoveryService::~EventHistoryRecoveryService() { stop(); }
void EventHistoryRecoveryService::start()
{
    m_stopping = false;
    m_timer.start();
    poll();
}
void EventHistoryRecoveryService::stop()
{
    m_stopping = true;
    m_timer.stop();
    m_pool.waitForDone();
}
void EventHistoryRecoveryService::poll()
{
    if (m_stopping || m_busy.exchange(true)) return;
    m_pool.start([this] {
        struct BusyReset {
            std::atomic_bool &busy;
            ~BusyReset() { busy = false; }
        } reset{m_busy};
        try {
            const auto result = m_poll ? m_poll(m_after)
                : EventHistoryRecoveryPoll{0, 0, 1, m_after};
            m_after = result.after;
            m_processed += result.processed;
            m_recorded += result.recorded;
            m_failures += result.failures;
            m_healthy = result.failures == 0;
        } catch (...) {
            // Keep the scan cursor; report failure without exposing details.
            // An adapter exception must not disable future recovery polls.
            ++m_failures;
            m_healthy = false;
        }
    });
}
std::unique_ptr<EventHistoryRecoveryService> createMySqlEventHistoryRecovery(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets)
{
    return std::make_unique<EventHistoryRecoveryService>(
        [settings, secrets = std::move(secrets)](std::optional<event::EventStreamId> after) {
            EventHistoryRecoveryPoll result{0, 0, 0, after};
            Connection conn;
            if (!connection(settings, secrets, &conn)) { ++result.failures; return result; }
            auto checkpoints = persistence::mysql::MySqlEventConsumerRepository::connect(conn.config, conn.password);
            auto samples = persistence::mysql::MySqlEventHistorySampleRepository::connect(conn.config, conn.password);
            auto points = persistence::mysql::MySqlLogicalPointRepository::connect(conn.config, conn.password);
            if (!checkpoints || !samples || !points) { ++result.failures; return result; }
            auto streams = checkpoints.value()->pendingStreams(EventHistoryConsumer::consumerId(), after, 16);
            if (!streams) { ++result.failures; return result; }
            EventHistoryConsumer consumer(*checkpoints.value(), *samples.value(),
                [&points](QStringView project, QStringView revision, QStringView node)
                    -> std::optional<QHash<QString, history::HistoryRecordPolicy>> {
                    auto policies = points.value()->publishedHistoryPolicies(project, revision, node, true);
                    return policies ? std::optional{policies.takeValue()} : std::nullopt;
                });
            for (const auto &stream : streams.value()) {
                const auto consumed = consumer.process(stream);
                if (!consumed) ++result.failures;
                else {
                    result.processed += consumed.value().processed;
                    result.recorded += consumed.value().recorded;
                }
                result.after = stream;
            }
            if (streams.value().size() < 16) result.after.reset();
            return result;
        });
}
HistoryQueryHttpApi::EventReader createMySqlEventHistoryReader(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings, secrets = std::move(secrets)](const HistoryQuery &query)
        -> persistence::DbResult<QVector<history::EventHistorySample>> {
        using Result = persistence::DbResult<QVector<history::EventHistorySample>>;
        Connection conn;
        if (!connection(settings, secrets, &conn)) return Result::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("事件历史数据库未配置"),
            QStringLiteral("EVENT_HISTORY_UNAVAILABLE"), true});
        auto repository = persistence::mysql::MySqlEventHistorySampleRepository::connect(conn.config, conn.password);
        if (!repository) return Result::failure(repository.error());
        return repository.value()->query(query.projectId, query.pointId, query.from,
            query.through, query.limit, query.eventAfter);
    };
}
}
