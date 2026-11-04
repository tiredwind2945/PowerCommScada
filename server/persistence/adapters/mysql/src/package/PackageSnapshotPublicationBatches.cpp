#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/PublicationBatchPackageCodec.h"
#include <QJsonArray>
#include <algorithm>
namespace powercommscada::persistence::mysql::package_snapshot {
void capturePublicationBatches(Context &c){
 const auto writeRecord=[&](QStringView kind,const QJsonObject &record){require(c.projectIndex.contains(record["projectId"].toString()),QStringLiteral("PACKAGE_SNAPSHOT_PROJECT_REFERENCE_INVALID"));c.write(project::PublicationBatchPackageCodec::descriptor(kind).participantId,project::PublicationBatchPackageCodec::encode(kind,record));};
 c.scan(QStringLiteral("SELECT b.batch_id,b.project_id,b.revision_id,b.operation_id,b.initiated_by,b.expected_actual_revision,b.request_sha256,b.source_row_version,b.project_row_version,b.batch_status,b.row_version,b.created_at,b.updated_at,(SELECT JSON_ARRAYAGG(n.node_id) FROM project_publication_batch_nodes n WHERE n.batch_id=b.batch_id) FROM project_publication_batches b ORDER BY b.batch_id"),[&](QSqlQuery &q){
  QJsonParseError error;const auto array=QJsonDocument::fromJson(q.value(13).toByteArray(),&error);require(error.error==QJsonParseError::NoError&&array.isArray(),QStringLiteral("PACKAGE_SNAPSHOT_BATCH_MEMBERS_INVALID"));QStringList nodes;for(const auto &node:array.array())nodes.append(node.toString());nodes.sort();
  QJsonObject r{{"batchId",q.value(0).toString()},{"projectId",q.value(1).toString()},{"revisionId",q.value(2).toString()},{"operationId",q.value(3).toString()},{"initiatedBy",q.value(4).toString()},{"expectedActualRevision",q.value(5).toString()},{"requestSha256",QString::fromLatin1(binaryDigest(q.value(6)).toHex())},{"sourceRowVersion",QString::number(number(q.value(7)))},{"projectRowVersion",QString::number(number(q.value(8)))},{"status",q.value(9).toString()},{"rowVersion",QString::number(number(q.value(10)))},{"createdAt",utc(q.value(11)).toString(Qt::ISODateWithMs)},{"updatedAt",utc(q.value(12)).toString(Qt::ISODateWithMs)},{"nodeIds",QJsonArray::fromStringList(nodes)}};
  writeRecord(u"batch",r);++c.observedTableRows["project_publication_batches"];
 });
 c.scan(QStringLiteral("SELECT n.batch_id,b.project_id,b.revision_id,n.node_id,n.publication_id,COALESCE(n.partition_input_count,n.input_count),n.derived,n.applied_proof,n.ready_proof,n.row_version,t.source_row_version,t.artifact_row_version,t.model_sha256,t.initiated_by,t.expected_actual_revision,t.artifact_format FROM project_publication_batch_nodes n JOIN project_publication_batches b ON b.batch_id=n.batch_id JOIN project_publication_tasks t ON t.publication_id=n.publication_id ORDER BY n.batch_id,n.node_id"),[&](QSqlQuery &q){
  QJsonObject r{{"batchId",q.value(0).toString()},{"projectId",q.value(1).toString()},{"revisionId",q.value(2).toString()},{"nodeId",q.value(3).toString()},{"publicationId",q.value(4).toString()},{"inputCount",QString::number(number(q.value(5)))},{"derived",boolean(q.value(6))},{"appliedProof",q.value(7).isNull()?QJsonValue(QJsonValue::Null):QJsonValue(object(q.value(7).toByteArray()))},{"readyProof",q.value(8).isNull()?QJsonValue(QJsonValue::Null):QJsonValue(object(q.value(8).toByteArray()))},{"rowVersion",QString::number(number(q.value(9)))}};
  r["sourceRowVersion"]=QString::number(number(q.value(10)));r["artifactRowVersion"]=QString::number(number(q.value(11)));r["modelSha256"]=QString::fromLatin1(binaryDigest(q.value(12)).toHex());r["initiatedBy"]=q.value(13).toString();r["expectedActualRevision"]=q.value(14).toString();
  if(q.value(15).toString()==u"bundle_v1")r["artifactFormat"]="bundle_v1";
  writeRecord(u"node",r);++c.observedTableRows["project_publication_batch_nodes"];
 });
 c.scan(QStringLiteral("SELECT project_id,operation_id,batch_id,actor_id,request_sha256,action,receipt_json,created_at FROM project_publication_batch_operations ORDER BY project_id,operation_id"),[&](QSqlQuery &q){
  QJsonObject r{{"projectId",q.value(0).toString()},{"operationId",q.value(1).toString()},{"batchId",q.value(2).toString()},{"actorId",q.value(3).toString()},{"requestSha256",QString::fromLatin1(binaryDigest(q.value(4)).toHex())},{"action",q.value(5).toString()},{"receipt",object(q.value(6).toByteArray())},{"createdAt",utc(q.value(7)).toString(Qt::ISODateWithMs)}};
  writeRecord(u"operation",r);++c.observedTableRows["project_publication_batch_operations"];
 });
}
}
