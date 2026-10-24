#pragma once
#include "PackageRecoveryProjectInstallationPrivate.h"
#include <QSqlDatabase>
#include <QSet>

namespace powercommscada::persistence::mysql::package_recovery {
struct AlarmInstallationRow {
    alarm::AlarmRuleRecord value;
    QByteArray envelope;
    bool insert=false;
};
struct AlarmInstallation { QVector<AlarmInstallationRow> rows; };
// Uses only the caller's held maintenance connection; never commits or runs
// the alarm engine. Preflight completes before any business INSERT.
DbResult<AlarmInstallation> prepareAlarmInstallation(QSqlDatabase &,
    const project::PackageRecoveryProjectRecords &,const project::PackageRecoveryPlan &,
    const QSet<QString> &newRevisions,ProjectInstallationRehearsal &,const std::function<void()> &gate);
DbResult<void> writeAlarmInstallation(QSqlDatabase &,const AlarmInstallation &,
    ProjectInstallationRehearsal &,const std::function<void()> &gate,const std::function<void()> &progress);
}
