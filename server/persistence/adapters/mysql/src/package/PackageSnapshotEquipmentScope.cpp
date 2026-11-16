#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/identity/ScopeGraph.h"

namespace powercommscada::persistence::mysql::package_snapshot {
using namespace project;
void captureEquipmentScope(Context &c)
{
    QVector<equipment::PointAssignmentRecord> assignmentHeaders;
    c.scan(QStringLiteral("SELECT project_revisions_r.project_id,project_point_assignment_sets.revision_id,project_point_assignment_sets.row_version FROM project_point_assignment_sets JOIN project_revisions project_revisions_r ON project_revisions_r.revision_id=project_point_assignment_sets.revision_id ORDER BY project_point_assignment_sets.revision_id"), [&](QSqlQuery &q) {
        equipment::PointAssignmentRecord a{q.value(0).toString(),q.value(1).toString(),number(q.value(2)),{}};
        require(assignmentHeaders.size()<10000,"PACKAGE_SCOPE_ASSIGNMENT_HEADER_LIMIT");assignmentHeaders.append(a);
    });
    for(auto a:assignmentHeaders) {
        ++c.observedTableRows["project_point_assignment_sets"];
        quint64 total=0;
        c.scanPrepared(QStringLiteral("SELECT COUNT(*) FROM project_point_assignments WHERE revision_id=?"),{a.revisionId},[&](QSqlQuery &q){total=number(q.value(0));});
        require(total<=equipment::MaximumPublishedScopePoints,"PACKAGE_SCOPE_ASSIGNMENT_LIMIT");
        if(total<=quint64(equipment::MaximumPointAssignments)) {
            c.scanPrepared(QStringLiteral("SELECT point_id,owner_type,owner_id,row_version FROM project_point_assignments WHERE revision_id=? ORDER BY point_id"),{a.revisionId},[&](QSqlQuery &row) {
                require(a.assignments.size()<equipment::MaximumPointAssignments,"PACKAGE_SCOPE_ASSIGNMENT_LIMIT");
                a.assignments.append({row.value(0).toString(),row.value(1).toString(),row.value(2).toString(),number(row.value(3))});++c.observedTableRows["project_point_assignments"];
            });
            require(quint64(a.assignments.size())==total,"PACKAGE_SCOPE_ASSIGNMENT_COUNT");
            c.write(u"equipment.pointAssignments",PointAssignmentPackageCodec::encode(a,PackageCoverage::FullBackup),a.projectId,true);
        } else {
            QString after=QStringLiteral("");int seen=0,index=0;
            while(seen<int(total)) {
                a.assignments.clear();
                c.scanPrepared(QStringLiteral("SELECT point_id,owner_type,owner_id,row_version FROM project_point_assignments WHERE revision_id=? AND point_id>? ORDER BY point_id LIMIT 500"),{a.revisionId,after},[&](QSqlQuery &row) {
                    after=row.value(0).toString();a.assignments.append({after,row.value(1).toString(),row.value(2).toString(),number(row.value(3))});++c.observedTableRows["project_point_assignments"];
                });
                require(a.assignments.size()==qMin(500,int(total)-seen),"PACKAGE_SCOPE_ASSIGNMENT_COUNT");seen+=a.assignments.size();
                c.write(u"equipment.pointAssignments",PointAssignmentSegmentPackageCodec::encode({a,index++,int(total)},PackageCoverage::FullBackup),a.projectId,true);
            }
        }
    }
    QVector<EquipmentScopeSecurityArchive> heads;
    c.scan(QStringLiteral("SELECT project_id,revision_id,graph_version,iam_version,content_sha256,pending_publication_id FROM project_scope_security_heads ORDER BY project_id"),[&](QSqlQuery &q) {
        EquipmentScopeSecurityArchive a{"head",q.value(0).toString(),{{"revisionId",q.value(1).toString()},{"graphVersion",QString::number(number(q.value(2)))},{"iamVersion",QString::number(number(q.value(3)))},{"contentSha256",q.value(4).toString()},{"pendingPublicationId",q.value(5).toString()}}};
        require(heads.size()<4096,"PACKAGE_SCOPE_HEAD_LIMIT");heads.append(a);
    });
    for(const auto &a:heads) {
        c.write(u"equipment.scopeSecurity",EquipmentScopeSecurityPackageCodec::encode(a));++c.observedTableRows["project_scope_security_heads"];
        const auto version=a.record["graphVersion"].toString().toULongLong();quint64 matched=0;
        if(version) c.scanPrepared(QStringLiteral("SELECT revision_id,content_sha256 FROM project_scope_graphs WHERE project_id=? AND graph_version=?"),{a.projectId,QVariant::fromValue(version)},[&](QSqlQuery &graph) {
            ++matched;require(graph.value(0).toString()==a.record["revisionId"].toString()&&graph.value(1).toString()==a.record["contentSha256"].toString(),"PACKAGE_SCOPE_HEAD_MISMATCH");
        });
        if(version)require(matched==1,"PACKAGE_SCOPE_GRAPH_MISSING");
    }
    c.scan(QStringLiteral("SELECT project_id,graph_version,revision_id,content_sha256,graph_json,created_at FROM project_scope_graphs ORDER BY project_id,graph_version"),[&](QSqlQuery &q) {
        const auto graphJson=object(q.value(4).toByteArray());identity::ScopeGraph graph;
        require(identity::decodeScopeGraph(QJsonDocument(graphJson).toJson(QJsonDocument::Compact),&graph)&&graph.projectId==q.value(0).toString()&&graph.revisionId==q.value(2).toString()&&graph.graphVersion==number(q.value(1)),"PACKAGE_SCOPE_GRAPH_INDEX_MISMATCH");
        EquipmentScopeSecurityArchive a{"graph",graph.projectId,{{"graph",graphJson},{"contentSha256",q.value(3).toString()},{"createdAt",utc(q.value(5)).toString(Qt::ISODateWithMs)}}};
        c.write(u"equipment.scopeSecurity",EquipmentScopeSecurityPackageCodec::encode(a));++c.observedTableRows["project_scope_graphs"];
    });
    c.scan(QStringLiteral("SELECT project_id,point_id,graph_version,owner_type,owner_id,tombstone FROM project_scope_security_points ORDER BY project_id,point_id"),[&](QSqlQuery &q) {
        EquipmentScopeSecurityArchive a{"point",q.value(0).toString(),{{"pointId",q.value(1).toString()},{"graphVersion",QString::number(number(q.value(2)))},{"ownerType",q.value(3).toString()},{"ownerId",q.value(4).toString()},{"tombstone",boolean(q.value(5))}}};
        c.write(u"equipment.scopeSecurity",EquipmentScopeSecurityPackageCodec::encode(a));++c.observedTableRows["project_scope_security_points"];
    });
    c.scan(QStringLiteral("SELECT project_id,plan_id,revision_id,publication_id,row_version,plan_json,created_at,expires_at FROM project_scope_plans ORDER BY project_id,plan_id"),[&](QSqlQuery &q) {
        EquipmentScopePlanArchive a;require(equipment::scopePlanFromJson(object(q.value(5).toByteArray()),&a.plan));a.publicationId=q.value(3).toString();
        require(a.plan.projectId==q.value(0).toString()&&a.plan.planId==q.value(1).toString()&&a.plan.revisionId==q.value(2).toString()&&a.plan.rowVersion==number(q.value(4))&&a.plan.createdAtUtc==utc(q.value(6))&&a.plan.expiresAtUtc==utc(q.value(7)),"PACKAGE_SCOPE_PLAN_INDEX_MISMATCH");
        c.write(u"equipment.scopePlans",EquipmentScopePlanPackageCodec::encode(a));++c.observedTableRows["project_scope_plans"];
    });
    c.scan(QStringLiteral("SELECT project_id,operation_id,revision_id,actor_user_id,request_sha256,receipt_json,created_at FROM project_scope_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q) {
        equipment::EquipmentScopeOperation operation;require(equipment::scopeOperationFromJson(object(q.value(5).toByteArray()),&operation));
        require(operation.projectId==q.value(0).toString()&&operation.operationId==q.value(1).toString()&&operation.revisionId==q.value(2).toString()&&operation.actorUserId==q.value(3).toString()&&operation.requestSha256==binaryDigest(q.value(4))&&operation.createdAtUtc==utc(q.value(6)),"PACKAGE_SCOPE_OPERATION_INDEX_MISMATCH");
        c.write(u"equipment.scopeOperations",EquipmentScopeOperationPackageCodec::encode(operation));++c.observedTableRows["project_scope_operations"];
    });
}
}
