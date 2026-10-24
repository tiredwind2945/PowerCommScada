#pragma once
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/project/ProjectPackageCodec.h"
namespace powercommscada::project {
class CalculationConfigurationPackageCodec final {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const CalculationConfigurationRecord &, PackageCoverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView, ProjectPackageImportMode, const ReferenceRewriteMap &,
        CalculationConfigurationRecord *, QString *error = nullptr);
};
}
