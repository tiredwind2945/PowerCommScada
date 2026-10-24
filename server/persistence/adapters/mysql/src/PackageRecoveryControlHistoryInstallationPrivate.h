#pragma once
#include "PackageRecoveryProjectInstallationPrivate.h"
#include <QSet>

namespace powercommscada::persistence::mysql::package_recovery {
struct ControlHistoryInstallation {
    QVector<control::ControlCommand> commands;
    QVector<project::ControlTargetOperationRecord> operations;
    QVector<control::ControlRecoveryRecord> recovery;
};
// Only append historical evidence to new projects, or keep exact existing
// archives. The owner always rolls back; no control service is invoked.
DbResult<ControlHistoryInstallation> prepareControlHistoryInstallation(QSqlDatabase &,
    const project::PackageRecoveryProjectRecords &,const project::PackageRecoveryPlan &,
    const QSet<QString> &newProjects,ProjectInstallationRehearsal &,const std::function<void()> &gate);
DbResult<void> writeControlHistoryInstallation(QSqlDatabase &,const ControlHistoryInstallation &,
    ProjectInstallationRehearsal &,const std::function<void()> &gate,const std::function<void()> &progress);
}
