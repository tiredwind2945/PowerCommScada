#pragma once

#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/DbContracts.h"

#include <optional>
#include <functional>

namespace powercommscada::equipment {

class IEquipmentRepository
{
public:
    virtual ~IEquipmentRepository() = default;
    virtual persistence::DbResult<std::optional<EquipmentDirectoryRecord>> find(
        QStringView projectId, QStringView revisionId) = 0;
    /// Chooses the project's active revision in a consistent read.
    virtual persistence::DbResult<std::optional<EquipmentDirectoryRecord>> findPublished(
        QStringView projectId) = 0;
    /// Both CAS values, all same-revision point references, and the durable
    /// operation/audit receipt are checked and committed in one transaction.
    /// Replaying the same actor/input returns the original receipt; changing
    /// content under an existing operationId conflicts, even after newer saves.
    virtual persistence::DbResult<EquipmentSaveResult> saveDraft(
        const EquipmentDirectoryRecord &record, quint64 expectedDirectoryRowVersion,
        quint64 expectedRevisionRowVersion, QStringView operationId,
        QStringView actorUserId, std::function<bool()> authorize = {}) = 0;
    virtual persistence::DbResult<std::optional<EquipmentOperationRecord>> findOperation(
        QStringView projectId, QStringView operationId) = 0;
};

}  // namespace powercommscada::equipment
