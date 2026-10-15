#pragma once
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {
class EngineeringSetupPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const EngineeringSetupRecord &,PackageCoverage coverage=PackageCoverage::FullProject);
    static bool decode(QByteArrayView,ProjectPackageImportMode,const ReferenceRewriteMap &,
                       EngineeringSetupRecord *,QString *error=nullptr);
};
class EngineeringOperationPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const EngineeringOperationRecord &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,
                       std::optional<EngineeringOperationRecord> *,QString *error=nullptr);
};
}
