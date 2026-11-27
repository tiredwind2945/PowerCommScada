#pragma once

#include "powercommscada/project/EngineeringPointBaseline.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/control/Control.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/equipment/EquipmentScope.h"

namespace powercommscada::project {

struct AuxiliaryBackupConfiguration {
    QList<screens::ScreenSceneRecord> screens;
    QList<alarm::AlarmRuleRecord> alarms;
    std::optional<control::ControlTargetSet> controls;
    std::optional<CalculationConfigurationRecord> calculations;
};

// A single revision already read by the caller from one consistent snapshot.
// This is a domain inventory check, not an authenticated backup, an exhaustive
// snapshot reader, or permission to restore or publish.
struct ForwardBackupInventory {
    Project project;
    ProjectRevision revision;
    EngineeringSetupRecord setup;
    QList<Channel> channels;
    QList<LogicalPoint> points;
    QList<EngineeringPointBaseline> baselines;
    std::optional<ForwardingConfigurationRecord> forwarding;
    std::optional<equipment::EquipmentDirectoryRecord> directory;
    std::optional<equipment::PointAssignmentRecord> assignments;
    std::optional<AuxiliaryBackupConfiguration> auxiliary;
};

// Checks the supplied records and their direct references. The caller must
// independently establish snapshot consistency and inventory completeness.
bool validateForwardBackupInventory(const ForwardBackupInventory &, QString *error = nullptr);

} // namespace powercommscada::project
