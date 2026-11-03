#include "PackageSnapshotPrivate.h"

namespace powercommscada::persistence::mysql::package_snapshot {
void captureForwardNodes(Context &c) {
    QString after=QStringLiteral("");
    for (;;) {
        int n=0;
        c.scanPrepared(QStringLiteral("SELECT node_id,machine_identity_id,certificate_sha256,enabled,managed,row_version,authz_version,DATE_FORMAT(created_at,'%Y-%m-%dT%H:%i:%s.%fZ'),DATE_FORMAT(updated_at,'%Y-%m-%dT%H:%i:%s.%fZ') FROM forward_node_credentials WHERE node_id>? ORDER BY node_id LIMIT 500"), {after}, [&](QSqlQuery &q){
            ++n; after=q.value(0).toString();
            const auto o=QJsonObject{{"schemaVersion",1},{"nodeId",after},{"machineIdentityId",q.value(1).toString()},
                {"certificateSha256",q.value(2).toString()},{"enabled",q.value(3).toBool()}, {"managed",q.value(4).toBool()},
                {"rowVersion",QString::number(number(q.value(5)))},{"authzVersion",QString::number(number(q.value(6)))},
                {"createdAt",q.value(7).toString()},{"updatedAt",q.value(8).toString()}};
            c.write(u"forward.credentials",QJsonDocument(o).toJson(QJsonDocument::Compact));
        });
        if(n<500) break;
    }
    QString node=QStringLiteral(""),project=QStringLiteral("");
    for (;;) {
        int n=0;
        c.scanPrepared(QStringLiteral("SELECT node_id,project_id,enabled,row_version,DATE_FORMAT(created_at,'%Y-%m-%dT%H:%i:%s.%fZ'),DATE_FORMAT(updated_at,'%Y-%m-%dT%H:%i:%s.%fZ') FROM forward_node_project_grants WHERE (node_id,project_id)>(?,?) ORDER BY node_id,project_id LIMIT 500"), {node,project}, [&](QSqlQuery &q){
            ++n; node=q.value(0).toString(); project=q.value(1).toString();
            const auto o=QJsonObject{{"schemaVersion",1},{"nodeId",node},{"projectId",project},{"enabled",q.value(2).toBool()},
                {"rowVersion",QString::number(number(q.value(3)))},{"createdAt",q.value(4).toString()},{"updatedAt",q.value(5).toString()}};
            c.write(u"forward.projectGrants",QJsonDocument(o).toJson(QJsonDocument::Compact));
        });
        if(n<500) break;
    }
}
}
