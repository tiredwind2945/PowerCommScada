#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/project/PublicationPreparationWorker.h"

#include <QSet>

#include <memory>

namespace powercommscada::app {

std::unique_ptr<project::BoundedPublicationPreparationWorker>
createMySqlPublicationPreparationWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets,
    QSet<QString> startupProjectIds,
    QString *error = nullptr,
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> partitionBudget = {});

project::PublicationTaskRepositoryFactory createMySqlPublicationTaskRepositoryFactory(
    AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>);

} // namespace powercommscada::app
