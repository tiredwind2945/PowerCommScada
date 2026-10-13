#pragma once

#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {

/// FullBackup retains immutable operation evidence. Project import/clone does
/// not restore old receipts as successful operations in the target project.
class EquipmentOperationPackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const equipment::EquipmentOperationRecord &record);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<equipment::EquipmentOperationRecord> *record,
                       QString *error = nullptr);
};

}  // namespace powercommscada::project
