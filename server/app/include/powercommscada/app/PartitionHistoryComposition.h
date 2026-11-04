#pragma once
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/SecretProvider.h"
#include <atomic>
namespace powercommscada::app {
struct PartitionHistoryMetrics {
    std::atomic<quint64> batches{0}, samples{0}, failures{0};
};
ForwardIngress::PartitionHistoryFactory createMySqlPartitionHistoryFactory(
    AppConfig::IdentitySettings, std::shared_ptr<const ISecretProvider>,
    std::shared_ptr<PartitionHistoryMetrics>);
}
