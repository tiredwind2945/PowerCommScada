#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageRecoveryIsolation.h"

#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryPackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentOperationPackageCodec.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include "powercommscada/project/ForwardingOperationPackageCodec.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/PackageJobPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/PublicationTaskPackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"

namespace powercommscada::project {

QVector<PackageParticipantDescriptor> productionPackageParticipantDescriptors()
{
    auto inputs = EventInputPackageCodec::descriptor();
    return {
        ProjectPackageCodec::descriptor(), ProjectRevisionPackageCodec::descriptor(),
        EngineeringSetupPackageCodec::descriptor(), EngineeringOperationPackageCodec::descriptor(),
        ChannelPackageCodec::descriptor(), LogicalPointPackageCodec::descriptor(),
        NodeRuntimeArtifactPackageCodec::descriptor(), PublicationTaskPackageCodec::descriptor(),
        ForwardingConfigurationPackageCodec::descriptor(), ForwardingOperationPackageCodec::descriptor(),
        EquipmentDirectoryPackageCodec::descriptor(), EquipmentOperationPackageCodec::descriptor(),
        PointAssignmentPackageCodec::descriptor(), EquipmentScopeSecurityPackageCodec::descriptor(),
        EquipmentScopePlanPackageCodec::descriptor(), EquipmentScopeOperationPackageCodec::descriptor(),
        ScreenScenePackageCodec::descriptor(), IdentityPackageCodec::descriptor(),
        AuthorizationPackageCodec::descriptor(), SystemSubjectPackageCodec::descriptor(),
        IdentityDirectoryPackageCodec::descriptor(), IdentityAuditPackageCodec::descriptor(),
        PointCheckpointPackageCodec::descriptor(), HistorySamplePackageCodec::descriptor(),
        EventInputStreamPackageCodec::descriptor(),
        inputs, EventConsumerCheckpointPackageCodec::descriptor(), EventHistorySamplePackageCodec::descriptor(),
        AlarmRulePackageCodec::descriptor(), AlarmRuntimePackageCodec::stateDescriptor(),
        AlarmRuntimePackageCodec::transitionDescriptor(), AlarmRecoveryPackageCodec::descriptor(),
        AlarmRecoveryAnchorPackageCodec::descriptor(), AlarmRecoveryCheckpointPackageCodec::descriptor(),
        ControlTargetPackageCodec::descriptor(), ControlCommandPackageCodec::descriptor(),
        ControlTargetOperationPackageCodec::descriptor(),
        PackageJobPackageCodec::descriptor(), PackageRecoveryGenerationPackageCodec::descriptor(),
    };
}

bool registerProductionPackageParticipants(PackageParticipantRegistry *registry, QString *error)
{
    if (!registry) {
        if (error) *error = QStringLiteral("生产参与器注册输出不能为空");
        return false;
    }
    auto candidate = *registry;
    for (const auto &descriptor : productionPackageParticipantDescriptors())
        if (!candidate.add(descriptor, error)) return false;
    QVector<PackageParticipantDescriptor> ordered;
    if (!candidate.resolveOrder(PackageCoverage::FullBackup, &ordered, error)) return false;
    *registry = std::move(candidate);
    return true;
}

quint32 productionPackageParticipantSchemaVersion(const PackageParticipantDescriptor &descriptor,
                                                 quint32 sourceSchemaVersion)
{
    if (descriptor.participantId == u"identity.authorization" && sourceSchemaVersion && sourceSchemaVersion < 37)
        return 2;
    return descriptor.schemaVersion;
}

} // namespace powercommscada::project
