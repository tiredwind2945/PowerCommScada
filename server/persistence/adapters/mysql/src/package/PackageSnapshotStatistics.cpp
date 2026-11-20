#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/StatisticsPackageCodec.h"
namespace powercommscada::persistence::mysql::package_snapshot {
void captureStatistics(Context &c) {
    // Primary-key keyset scans; no OFFSET and no entire raw-log materialization.
    for(const auto &kind:project::StatisticsPackageCodec::kinds()) {
        const auto columns=project::StatisticsPackageCodec::columns(kind);
        const QStringList keys=kind=="runs"?QStringList{"project_id","run_id"}:kind=="batches"?QStringList{"project_id","run_id","node_id","stream_id","from_sequence"}
            :kind=="intervals"?QStringList{"project_id","run_id","equipment_id","signal_role","from_ns"}:kind=="edges"?QStringList{"project_id","run_id","equipment_id","signal_role","node_id","stream_id","sequence"}
            :QStringList{"project_id","equipment_id","signal_role","day_key"};
        QVariantList after;bool first=true;
        for(;;) {
            QStringList projections;for(const auto &column:columns)projections.append(column.endsWith("_bytes")?column:"CAST("+column+" AS CHAR)");
            QString sql="SELECT "+projections.join(',')+" FROM equipment_statistics_"+kind;
            if(!first){QStringList marks;for(const auto &key:keys){Q_UNUSED(key);marks.append("?");}sql+=" WHERE ("+keys.join(',')+")>("+marks.join(',')+")";}
            sql+=" ORDER BY "+keys.join(',')+" LIMIT 100";int count=0;QVariantList next;
            c.scanPrepared(sql,after,[&](QSqlQuery &q){
                ++count;QJsonObject row;next.clear();
                for(int i=0;i<columns.size();++i)row[columns[i]]=columns[i].endsWith("_bytes")?QJsonValue(QJsonDocument::fromJson(q.value(i).toByteArray()).object()):QJsonValue(q.value(i).toString());
                for(const auto &key:keys)next.append(q.value(columns.indexOf(key)));
                const auto raw=QJsonDocument(QJsonObject{{"schemaVersion",1},{"kind",kind},{"record",row}}).toJson(QJsonDocument::Compact);
                std::optional<QJsonObject> validated;require(project::StatisticsPackageCodec::decode(kind,raw,project::ProjectPackageImportMode::BackupRestore,&validated),QStringLiteral("STATISTICS_BACKUP_INVALID"));
                c.write("statistics."+kind,raw);
            });
            if(count<100)break;after=next;first=false;
        }
    }
}
}
