#pragma once
#include "powercommscada/equipment/EquipmentScope.h"
#include "powercommscada/project/ProjectPackageCodec.h"

namespace powercommscada::project {
class PointAssignmentPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const equipment::PointAssignmentRecord &, PackageCoverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView, ProjectPackageImportMode, const ReferenceRewriteMap &,
        equipment::PointAssignmentRecord *, QString *error = nullptr);
};
// A bounded archive segment; it never represents a complete live assignment set.
struct PointAssignmentSegment { equipment::PointAssignmentRecord record; int index=0,totalCount=0; };
class PointAssignmentSegmentPackageCodec final {
public:
    static QByteArray encode(const PointAssignmentSegment &, PackageCoverage = PackageCoverage::FullProject);
    static bool decode(QByteArrayView, ProjectPackageImportMode, const ReferenceRewriteMap &,
        PointAssignmentSegment *, QString *error = nullptr);
};
/// Current trust and publication receipts are historical backup facts only.
/// Decoding never authorizes or installs them into a live deployment.
struct EquipmentScopeSecurityArchive { QString kind, projectId; QJsonObject record; };
class EquipmentScopeSecurityPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const EquipmentScopeSecurityArchive &);
    static bool decode(QByteArrayView, ProjectPackageImportMode,
        std::optional<EquipmentScopeSecurityArchive> *, QString *error = nullptr);
};
struct EquipmentScopePlanArchive { equipment::EquipmentScopePlan plan; QString publicationId; };
class EquipmentScopePlanPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const EquipmentScopePlanArchive &);
    static bool decode(QByteArrayView, ProjectPackageImportMode,
        std::optional<EquipmentScopePlanArchive> *, QString *error = nullptr);
};
class EquipmentScopeOperationPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const equipment::EquipmentScopeOperation &);
    static bool decode(QByteArrayView, ProjectPackageImportMode,
        std::optional<equipment::EquipmentScopeOperation> *, QString *error = nullptr);
};
}
