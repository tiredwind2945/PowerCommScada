#pragma once
#include "PackageRecoveryMaintenancePrivate.h"
#include "PackageRecoveryLockedSourcePrivate.h"

namespace powercommscada::persistence::mysql::package_recovery {
struct ProjectInstallationProgress {
    quint64 insertedProjects=0,insertedRevisions=0,verifiedRows=0,insertedChannels=0,insertedPoints=0;
    quint64 insertedEquipment=0,insertedScreens=0,insertedEngineering=0,insertedForwarding=0;
    quint64 insertedAlarmRules=0;
    quint64 insertedControlTargets=0,insertedControlCommands=0,insertedControlOperations=0,insertedControlRecovery=0;
};
struct ProjectInstallationRehearsal {
    QString planId,generationId;
    quint64 insertedProjects=0,insertedRevisions=0,keptProjects=0,keptRevisions=0,verifiedRows=0,runtimeArtifactsOmitted=0;
    quint64 insertedChannels=0,insertedPoints=0,keptChannels=0,keptPoints=0;
    quint64 insertedEquipment=0,insertedScreens=0,insertedEngineering=0,insertedForwarding=0;
    quint64 keptEquipment=0,keptScreens=0,keptEngineering=0,keptForwarding=0;
    quint64 insertedAlarmRules=0,keptAlarmRules=0;
    quint64 insertedControlTargets=0,keptControlTargets=0;
    quint64 insertedControlCommands=0,keptControlCommands=0,insertedControlOperations=0,keptControlOperations=0;
    quint64 insertedControlRecovery=0,keptControlRecovery=0;
    QStringList blockers;
    bool rolledBack=false,executionEligible=false,activationEligible=false,pendingRegistrationComplete=false;
};
// Owns its maintenance transaction and ALWAYS rolls it back. No handle escapes;
// a partial participant implementation can never be committed by the caller.
DbResult<ProjectInstallationRehearsal> rehearseProjectInstallation(
    const MySqlProbeConfig &,QStringView password,std::shared_ptr<const project::IPackageRecoveryRuntimeGuard>,
    const project::PackageRecoveryTargetBinding &,const project::PackageOperationAuthorizationRequest &,
    project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader,QString expectedGrantId,
    const project::PackageRecoveryStoredPlan &,project::IPackageRecoveryDependencyProvider &,
    project::IPackageRecoveryIsolationKeyProvider &,const project::PackageCaptureControl &,
    const project::PackageCancellationToken * = nullptr,const project::PackageRecoveryCatalogLimits & = {},
    std::function<QDateTime()> clock = {},std::function<void(const ProjectInstallationProgress &)> progress = {});
}
