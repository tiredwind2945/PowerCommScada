#pragma once

#include "powercommscada/app/HistoryEventComposition.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/AlarmPipeline.h"

namespace powercommscada::app {

// Reuses the bounded single-worker polling lifecycle. This consumer writes
// isolated historical evidence; it has no reference to the live alarm pipeline.
std::unique_ptr<EventHistoryRecoveryService> createMySqlAlarmEventRecovery(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>);
ForwardIngress::AlarmAnchorPersister createMySqlAlarmAnchorPersister(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>,
    std::function<QFuture<persistence::DbResult<AlarmBoundaryCapture>>(
        std::shared_ptr<const realtime::PointPartitionSnapshot>)> capture = {});

ForwardIngress::AlarmAnchorPersister createMySqlAlarmAnchorPersister(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>,
    std::function<QFuture<persistence::DbResult<AlarmBoundaryCapture>>(
        const integration::forward_::AlarmRecoveryAnchor &,std::shared_ptr<const realtime::PointPartitionSnapshot>)> capture);

} // namespace powercommscada::app
