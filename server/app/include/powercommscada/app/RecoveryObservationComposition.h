#pragma once
#include "AppConfig.h"
#include "SecretProvider.h"
#include "powercommscada/alarm/IRecoveryObservationRepository.h"
#include <functional>
#include <memory>
namespace powercommscada::app {
using RecoveryObservationInputPersister=std::function<std::optional<alarm::RecoveryObservationReceipt>(const QByteArray &)>;
// Repositories and SQL connections are created/used/released on the ingress
// worker that calls this function. No live state or notifications are invoked.
RecoveryObservationInputPersister createMySqlRecoveryObservationPersister(const AppConfig::IdentitySettings &,std::shared_ptr<const ISecretProvider>,std::function<bool(const QJsonObject &)> committed={});
using RecoveryObservationBoundaryPersister=std::function<persistence::DbResult<bool>(const QJsonObject &)>;
RecoveryObservationBoundaryPersister createMySqlRecoveryObservationBoundaryPersister(const AppConfig::IdentitySettings &,std::shared_ptr<const ISecretProvider>);
}
