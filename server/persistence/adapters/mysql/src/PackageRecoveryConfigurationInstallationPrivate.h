#pragma once
#include "PackageRecoveryProjectInstallationPrivate.h"
#include <QSqlDatabase>
#include <QSet>

namespace powercommscada::persistence::mysql::package_recovery {
enum class ConfigurationKind { Equipment, PointAssignments, Screen, Engineering, Forwarding };
struct ConfigurationRow {
    ConfigurationKind kind;
    QString projectId,revisionId,localId;
    quint64 rowVersion=0;
    QByteArray payload,envelope,sourceSha256;
    bool insert=false;
};
struct ConfigurationInstallation { QVector<ConfigurationRow> rows; };
// Adapter-private fixed-table operations, using the caller's existing lock and
// transaction only. No commit, second connection, arbitrary table or SQL sink.
DbResult<ConfigurationInstallation> prepareConfigurationInstallation(QSqlDatabase &,
    const project::PackageRecoveryProjectRecords &,const project::PackageRecoveryPlan &,
    const QSet<QString> &newRevisions,ProjectInstallationRehearsal &,const std::function<void()> &gate);
DbResult<void> writeConfigurationInstallation(QSqlDatabase &,const ConfigurationInstallation &,
    ProjectInstallationRehearsal &,const std::function<void()> &gate,const std::function<void()> &progress);
}
