#pragma once

#include "powercommscada/project/Channel.h"
#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/ProjectPackageCodec.h"

#include <QByteArray>

namespace powercommscada::project {

class ChannelPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 2;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(
        const Channel &channel,
        PackageCoverage coverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites, Channel *channel,
                       QString *error = nullptr);
};

}  // namespace powercommscada::project
