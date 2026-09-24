#pragma once

#include "powercommscada/project/NodeRuntimeArtifact.h"
#include "powercommscada/project/ProjectPackageCodec.h"

#include <optional>

namespace powercommscada::project {

class NodeRuntimeArtifactPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const NodeRuntimeArtifact &artifact);
    // Import and clone validate the untrusted record, then discard derived
    // physical-node bytes. Full backup restore preserves the record.
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<NodeRuntimeArtifact> *artifact,
                       QString *error = nullptr);
};

} // namespace powercommscada::project
