#pragma once

#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/screens/ScreenScene.h"
#include <optional>

namespace powercommscada::project {

/// Versioned scenes include every raster byte in project packages and backups.
/// Clone mappings use screen and screenResource object types, plus the existing
/// project, projectRevision, equipment, scoped equipmentSlot and logicalPoint types. Physical node assignments are
/// cleared for project import/clone/template, requiring engineering review.
class ScreenScenePackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const screens::ScreenSceneRecord &record,
                             PackageCoverage coverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites,
                       screens::ScreenSceneRecord *record, QString *error = nullptr);
};

class ScreenOperationPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const screens::ScreenBatchOperation &);
    static bool decode(QByteArrayView, ProjectPackageImportMode, std::optional<screens::ScreenBatchOperation> *, QString *error = nullptr);
};

}  // namespace powercommscada::project
