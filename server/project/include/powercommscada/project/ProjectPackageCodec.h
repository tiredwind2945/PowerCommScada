#pragma once

#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <QByteArray>

namespace powercommscada::project {

enum class ProjectPackageImportMode
{
    ProjectImport,
    BackupRestore,
    Clone,
};

class ProjectPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 1;

    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const Project &project);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites, Project *project,
                       QString *error = nullptr);
};

}  // namespace powercommscada::project
