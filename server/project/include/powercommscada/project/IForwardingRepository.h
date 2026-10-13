#pragma once

#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/persistence/DbContracts.h"
#include <functional>
#include <optional>

namespace powercommscada::project {

class IForwardingRepository {
public:
    virtual ~IForwardingRepository() = default;
    virtual persistence::DbResult<std::optional<ForwardingConfigurationRecord>> find(
        QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<ForwardingConfigurationRecord>> findPublished(
        QStringView projectId) = 0;
    virtual persistence::DbResult<ForwardingSaveResult> saveDraft(
        const ForwardingConfigurationRecord &record, quint64 expectedConfigurationRowVersion,
        quint64 expectedRevisionRowVersion, QStringView operationId,
        QStringView actorUserId, std::function<bool()> authorize = {}) = 0;
    virtual persistence::DbResult<std::optional<ForwardingOperationRecord>> findOperation(
        QStringView projectId, QStringView operationId) = 0;
};

} // namespace powercommscada::project
