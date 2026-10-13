#pragma once

#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"

namespace powercommscada::project {

class AlarmRulePackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    // SanitizedTemplate is unsupported while point templates omit source
    // bindings; no package record with a dangling source is emitted.
    static QByteArray encode(const alarm::AlarmRuleRecord &record,
                             PackageCoverage coverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites, alarm::AlarmRuleRecord *record,
                       QString *error = nullptr);
};
} // namespace powercommscada::project
