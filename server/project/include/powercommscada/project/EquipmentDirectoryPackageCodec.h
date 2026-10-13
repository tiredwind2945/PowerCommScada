#pragma once

#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/project/ProjectPackageCodec.h"

namespace powercommscada::project {

/// FullProject/FullBackup only; SanitizedTemplate is refused until an explicit
/// field sanitization policy exists. Equipment references logical points, never
/// physical node/protocol bindings.
/// Clone maps station, area, equipment, equipmentBinding and logicalPoint IDs.
/// equipmentAttribute/equipmentSlot source keys use scopedLocalId because these
/// definition IDs are local to each manual equipment instance.
class EquipmentDirectoryPackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QString scopedLocalId(QStringView equipmentId, QStringView definitionId);
    static QByteArray encode(const equipment::EquipmentDirectoryRecord &record,
                             PackageCoverage coverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites,
                       equipment::EquipmentDirectoryRecord *record, QString *error = nullptr);
};

}  // namespace powercommscada::project
