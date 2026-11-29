#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/HistoryQueryHttpApi.h"
namespace powercommscada::app {
HistoryQueryHttpApi::Reader createMySqlHistoryReader(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
HistoryQueryHttpApi::SnapshotReaderFactory createMySqlHistorySnapshotReader(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
HistoryQueryHttpApi::SnapshotEventReaderFactory createMySqlEventHistorySnapshotReader(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
HistoryQueryHttpApi::RetentionFactory createMySqlHistoryRetentionBackend(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
HistoryQueryHttpApi::RetentionTaskFactory createMySqlHistoryRetentionTaskBackend(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
HistoryQueryHttpApi::ExportAuditor createMySqlHistoryExportAuditor(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
}
