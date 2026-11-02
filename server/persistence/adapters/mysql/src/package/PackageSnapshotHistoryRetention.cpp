#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/HistoryRetentionPackageCodec.h"
namespace powercommscada::persistence::mysql::package_snapshot {
void captureHistoryRetention(Context &c) {
    const auto capture=[&](const QString &table,const QString &sql,const QString &kind) {
        c.scan(sql,[&](QSqlQuery &q) {
            history::HistoryRetentionRecord record;
            require(history::decodeHistoryRetentionRecord(q.value(0).toByteArray(),&record)&&record.tableKind==kind,
                QStringLiteral("PACKAGE_SNAPSHOT_RETENTION_INVALID"));
            require((record.projectId.isEmpty()?QStringLiteral("instance-retention-guard"):record.projectId)==q.value(1).toString(),QStringLiteral("PACKAGE_SNAPSHOT_RETENTION_INDEX_INVALID"));
            if(kind==u"pin")require(record.recordId==q.value(2).toString()&&record.payload["state"]==q.value(3).toString(),QStringLiteral("PACKAGE_SNAPSHOT_RETENTION_INDEX_INVALID"));
            else if(kind==u"operation")require(record.recordId==q.value(2).toString()&&record.payload["actorId"]==q.value(3).toString()&&record.payload["state"]==q.value(4).toString(),QStringLiteral("PACKAGE_SNAPSHOT_RETENTION_INDEX_INVALID"));
            else {require((record.projectId.isEmpty()?QStringLiteral("retention-guard"):record.pointId)==q.value(2).toString()&&record.kind==q.value(3).toString(),QStringLiteral("PACKAGE_SNAPSHOT_RETENTION_INDEX_INVALID"));
                if(kind==u"head")require(record.payload["rowVersion"].toString().toULongLong()==number(q.value(4)),QStringLiteral("PACKAGE_SNAPSHOT_RETENTION_INDEX_INVALID"));}
            if(!record.projectId.isEmpty())require(c.projectIndex.contains(record.projectId),QStringLiteral("PACKAGE_SNAPSHOT_PROJECT_REFERENCE_INVALID"));
            c.write(project::HistoryRetentionPackageCodec::descriptor().participantId,project::HistoryRetentionPackageCodec::encode(record));
            ++c.observedTableRows[table];
        });
    };
    capture("history_retention_heads","SELECT record_bytes,project_id,point_id,kind,row_version FROM history_retention_heads ORDER BY project_id,point_id,kind","head");
    capture("history_retention_pins","SELECT record_bytes,project_id,pin_id,pin_state FROM history_retention_pins ORDER BY pin_id","pin");
    capture("history_retention_operations","SELECT record_bytes,project_id,operation_id,actor_id,operation_state FROM history_retention_operations ORDER BY project_id,operation_id","operation");
    capture("history_retention_baselines","SELECT record_bytes,project_id,point_id,kind FROM history_retention_baselines ORDER BY project_id,point_id,kind","baseline");
}
}
