#include "powercommscada/app/HistoryEventComposition.h"
#include "powercommscada/app/EventHistoryConsumer.h"
#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include <QMutexLocker>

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
    : EventHistoryRecoveryService(PollFactory{[poll = std::move(poll)] { return poll; }}, parent)
{}
EventHistoryRecoveryService::EventHistoryRecoveryService(PollFactory factory, QObject *parent)
    : QObject(parent), m_factory(std::move(factory))
{
    m_pool.setMaxThreadCount(1);
    m_pool.setExpiryTimeout(-1);
}
EventHistoryRecoveryService::~EventHistoryRecoveryService() { stop(); }
void EventHistoryRecoveryService::start()
{
    QMutexLocker lock(&m_mutex);
    if (!m_stopping.exchange(false)) return;
    m_pool.start([this] { run(); });
}
void EventHistoryRecoveryService::stop()
{
    { QMutexLocker lock(&m_mutex); m_stopping = true; m_wake.wakeAll(); }
    m_pool.waitForDone();
}
void EventHistoryRecoveryService::run()
{
    Poll poll;
    while (!m_stopping) {
        try {
            if (!poll && m_factory) poll = m_factory();
            const auto result = poll ? poll(m_after)
                : EventHistoryRecoveryPoll{0, 0, 1, m_after};
            m_after = result.after;
            m_processed += result.processed;
            m_recorded += result.recorded;
            m_failures += result.failures;
            m_healthy = result.failures == 0;
            if (result.failures) poll = {};
        } catch (...) {
            // Keep the scan cursor; report failure without exposing details.
            // An adapter exception must not disable future recovery polls.
            ++m_failures;
            m_healthy = false;
            poll = {};
        }
        QMutexLocker lock(&m_mutex);
        if (!m_stopping) m_wake.wait(&m_mutex, 250);
    }
}
std::unique_ptr<EventHistoryRecoveryService> createMySqlEventHistoryRecovery(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets)
{
    return std::make_unique<EventHistoryRecoveryService>(EventHistoryRecoveryService::PollFactory{
        [settings, secrets = std::move(secrets)]() -> EventHistoryRecoveryService::Poll {
            Connection conn;
            if (!connection(settings, secrets, &conn)) return {};
            auto connectedCheckpoints = persistence::mysql::MySqlEventConsumerRepository::connect(conn.config, conn.password);
            auto connectedSamples = persistence::mysql::MySqlEventHistorySampleRepository::connect(conn.config, conn.password);
            auto connectedPoints = persistence::mysql::MySqlLogicalPointRepository::connect(conn.config, conn.password);
            if (!connectedCheckpoints || !connectedSamples || !connectedPoints) return {};
            std::shared_ptr<persistence::mysql::MySqlEventConsumerRepository> checkpoints = connectedCheckpoints.takeValue();
            std::shared_ptr<persistence::mysql::MySqlEventHistorySampleRepository> samples = connectedSamples.takeValue();
            std::shared_ptr<persistence::mysql::MySqlLogicalPointRepository> points = connectedPoints.takeValue();
            return [checkpoints, samples, points](std::optional<event::EventStreamId> after) {
                EventHistoryRecoveryPoll result{0, 0, 0, after};
                auto streams = checkpoints->pendingStreams(EventHistoryConsumer::consumerId(), after, 16);
                if (!streams) { ++result.failures; return result; }
                EventHistoryConsumer consumer(*checkpoints, *samples,
                    [&points](QStringView project, QStringView revision, QStringView node, const QStringList &ids)
                        -> std::optional<QHash<QString, history::HistoryRecordPolicy>> {
                        auto policies = points->publishedHistoryPolicies(project, revision, node, true, ids, true);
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
            };
        }});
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
