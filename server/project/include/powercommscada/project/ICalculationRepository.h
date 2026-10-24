#pragma once

#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/persistence/DbContracts.h"
#include <functional>
#include <optional>

namespace powercommscada::project {

class ICalculationRepository {
public:
    virtual ~ICalculationRepository() = default;
    virtual persistence::DbResult<std::optional<CalculationConfigurationRecord>> find(
        QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<CalculationConfigurationRecord>> findPublished(
        QStringView projectId) = 0;
    virtual persistence::DbResult<CalculationSaveResult> saveDraft(
        const CalculationConfigurationRecord &record, quint64 expectedConfigurationRowVersion,
        quint64 expectedRevisionRowVersion, QStringView operationId,
        QStringView actorUserId, std::function<bool()> authorize = {}) = 0;
    virtual persistence::DbResult<std::optional<CalculationOperationRecord>> findOperation(
        QStringView projectId, QStringView operationId) = 0;
};

} // namespace powercommscada::project
