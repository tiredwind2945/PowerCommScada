#pragma once

#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/ProjectPackageCodec.h"

namespace powercommscada::project {

/// Snapshot evidence only. Import and clone cannot reconnect outputs or resume
/// a publication task. SanitizedTemplate needs an explicit network-data policy.
class ForwardingConfigurationPackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const ForwardingConfigurationRecord &record,
                             PackageCoverage coverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites,
                       ForwardingConfigurationRecord *record, QString *error = nullptr);
};

}  // namespace powercommscada::project
