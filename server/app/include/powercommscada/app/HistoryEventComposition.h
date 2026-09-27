#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/HistoryQueryHttpApi.h"
#include "powercommscada/event/IEventConsumerRepository.h"
#include <QThreadPool>
#include <QTimer>
#include <atomic>

namespace powercommscada::app {
struct EventHistoryRecoveryPoll {
    quint64 processed = 0, recorded = 0, failures = 0;
    std::optional<event::EventStreamId> after;
};
class EventHistoryRecoveryService final : public QObject {
public:
    using Poll = std::function<EventHistoryRecoveryPoll(std::optional<event::EventStreamId>)>;
    explicit EventHistoryRecoveryService(Poll poll, QObject *parent = nullptr);
    ~EventHistoryRecoveryService() override;
    void start();
    void stop();
    quint64 processedEvents() const { return m_processed.load(); }
    quint64 recordedSamples() const { return m_recorded.load(); }
    quint64 failureCount() const { return m_failures.load(); }
    bool healthy() const { return m_healthy.load(); }
private:
    void poll();
    Poll m_poll;
    QThreadPool m_pool;
    QTimer m_timer;
    std::optional<event::EventStreamId> m_after;
    std::atomic_bool m_busy{false}, m_stopping{true}, m_healthy{true};
    std::atomic<quint64> m_processed{0}, m_recorded{0}, m_failures{0};
};
std::unique_ptr<EventHistoryRecoveryService> createMySqlEventHistoryRecovery(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
HistoryQueryHttpApi::EventReader createMySqlEventHistoryReader(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
}
