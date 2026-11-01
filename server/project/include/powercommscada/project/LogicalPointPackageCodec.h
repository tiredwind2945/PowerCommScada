#pragma once

#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/ProjectPackageCodec.h"

#include <QByteArray>

namespace powercommscada::project {

class LogicalPointPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 4;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(
        const LogicalPoint &point,
        PackageCoverage coverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites, LogicalPoint *point,
                       QString *error = nullptr);
};

}  // namespace powercommscada::project
