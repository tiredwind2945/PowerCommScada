#pragma once
#include "PackageRecoveryProjectInstallationPrivate.h"
#include <QSqlDatabase>
#include <QSet>

namespace powercommscada::persistence::mysql::package_recovery {
struct ControlInstallationRow {
    control::ControlTargetSet value;
    QByteArray envelope;
    bool insert=false;
};
struct ControlInstallation { QVector<ControlInstallationRow> rows; };
// Source configuration only, on the caller's held maintenance transaction.
// No commands, subject installation, dispatch, activation or commit handle.
DbResult<ControlInstallation> prepareControlInstallation(QSqlDatabase &,
    const project::PackageRecoveryProjectRecords &,const project::PackageRecoveryPlan &,
    const QSet<QString> &newRevisions,ProjectInstallationRehearsal &,const std::function<void()> &gate);
DbResult<void> writeControlInstallation(QSqlDatabase &,const ControlInstallation &,
    ProjectInstallationRehearsal &,const std::function<void()> &gate,const std::function<void()> &progress);
}
