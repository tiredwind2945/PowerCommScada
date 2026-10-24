#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/CalculationConfigurationPackageCodec.h"
#include "powercommscada/project/CalculationOperationPackageCodec.h"
namespace powercommscada::persistence::mysql::package_snapshot {
void captureCalculations(Context &c) {
    c.scan(QStringLiteral("SELECT r.project_id,c.revision_id,c.row_version,c.configuration_json FROM project_calculation_configs c JOIN project_revisions r ON r.revision_id=c.revision_id ORDER BY c.revision_id"),[&](QSqlQuery &q){
        project::CalculationConfigurationRecord record{q.value(0).toString(),q.value(1).toString(),number(q.value(2)),q.value(3).toByteArray(),{}};
        record.sha256=QCryptographicHash::hash(record.configurationJson,QCryptographicHash::Sha256);
        c.write(project::CalculationConfigurationPackageCodec::descriptor().participantId,
            project::CalculationConfigurationPackageCodec::encode(record,project::PackageCoverage::FullBackup),record.projectId,true);
    });
    c.scan(QStringLiteral("SELECT project_id,revision_id,operation_id,actor_user_id,request_sha256,content_sha256,saved_config_row_version,saved_revision_row_version,created_at FROM project_calculation_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
        project::CalculationOperationRecord record{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),
            binaryDigest(q.value(4)),binaryDigest(q.value(5)),number(q.value(6)),number(q.value(7)),utc(q.value(8))};
        c.write(project::CalculationOperationPackageCodec::descriptor().participantId,project::CalculationOperationPackageCodec::encode(record));
    });
}
}
