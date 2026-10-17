#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/HistoryQueryHttpApi.h"
#include "powercommscada/event/IEventConsumerRepository.h"
#include <QThreadPool>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>

namespace powercommscada::app {
struct EventHistoryRecoveryPoll {
    quint64 processed = 0, recorded = 0, failures = 0;
    std::optional<event::EventStreamId> after;
};
class EventHistoryRecoveryService final : public QObject {
public:
    using Poll = std::function<EventHistoryRecoveryPoll(std::optional<event::EventStreamId>)>;
    // Construct and release repository-owning polls inside one synchronous
    // worker loop, including idle waits and failure-driven reconnection.
    using PollFactory = std::function<Poll()>;
    explicit EventHistoryRecoveryService(Poll poll, QObject *parent = nullptr);
    explicit EventHistoryRecoveryService(PollFactory factory, QObject *parent = nullptr);
    ~EventHistoryRecoveryService() override;
    void start();
    void stop();
    quint64 processedEvents() const { return m_processed.load(); }
    quint64 recordedSamples() const { return m_recorded.load(); }
    quint64 failureCount() const { return m_failures.load(); }
    bool healthy() const { return m_healthy.load(); }
private:
    void run();
    PollFactory m_factory;
    QThreadPool m_pool;
    QMutex m_mutex;
    QWaitCondition m_wake;
    std::optional<event::EventStreamId> m_after;
    std::atomic_bool m_stopping{true}, m_healthy{true};
    std::atomic<quint64> m_processed{0}, m_recorded{0}, m_failures{0};
};
std::unique_ptr<EventHistoryRecoveryService> createMySqlEventHistoryRecovery(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
HistoryQueryHttpApi::EventReader createMySqlEventHistoryReader(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
}
