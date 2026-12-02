#pragma once
#include "AppConfig.h"
#include "SecretProvider.h"
#include "RecoveryObservationInput.h"
#include <functional>
#include <memory>
namespace powercommscada::app {
using RecoveryObservationInputPersister=std::function<RecoveryObservationInputResult(const QByteArray &)>;
// Repositories are created/used/released on the calling worker, with at most
// three thread-local connections per factory/worker. Stop the worker before
// releasing its factory. Calls are synchronous; no SQL handle enters a callback.
// Secrets and published provenance are checked on every call; a failure evicts
// the worker's connections without retrying an unconfirmed transaction.
RecoveryObservationInputPersister createMySqlRecoveryObservationPersister(const AppConfig::IdentitySettings &,std::shared_ptr<const ISecretProvider>,std::function<bool(const QJsonObject &)> committed={});
ValidatedRecoveryObservationPersister createMySqlValidatedRecoveryObservationPersister(const AppConfig::IdentitySettings &,std::shared_ptr<const ISecretProvider>,std::function<bool(const QJsonObject &)> committed={});
ValidatedRecoveryObservationGroupPersister createMySqlRecoveryObservationGroupPersister(const AppConfig::IdentitySettings &,std::shared_ptr<const ISecretProvider>,std::function<bool(const QJsonObject &)> committed={},bool pumpStatistics=false);
using RecoveryObservationBoundaryPersister=std::function<persistence::DbResult<bool>(const QJsonObject &)>;
RecoveryObservationBoundaryPersister createMySqlRecoveryObservationBoundaryPersister(const AppConfig::IdentitySettings &,std::shared_ptr<const ISecretProvider>);
}
