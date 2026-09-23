#pragma once

#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevision.h"

namespace powercommscada::project {

class ProjectRevisionPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 1;

    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const ProjectRevision &revision);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites,
                       ProjectRevision *revision, QString *error = nullptr);
};

}  // namespace powercommscada::project
