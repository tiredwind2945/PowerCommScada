#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/ReportPackageCodec.h"
namespace powercommscada::persistence::mysql::package_snapshot {
void captureReports(Context &c){
 QString p=QStringLiteral(""),op=QStringLiteral("");
 for(;;){bool found=false;QJsonObject task;
  c.scanPrepared("SELECT project_id,operation_id,actor_user_id,state,task_bytes FROM report_tasks WHERE (project_id,operation_id)>(?,?) ORDER BY project_id,operation_id LIMIT 1",{p,op},[&](QSqlQuery &q){found=true;p=q.value(0).toString();op=q.value(1).toString();auto b=q.value(4).toByteArray();task=QJsonDocument::fromJson(b).object();require(task["projectId"]==p&&task["operationId"]==op&&task["actorUserId"]==q.value(2).toString()&&task["state"]==q.value(3).toString());c.write(u"report.tasks",b);});if(!found)break;
  int index=0,count=0;QCryptographicHash digest(QCryptographicHash::Sha256);
  for(;;){int read=0;c.scanPrepared("SELECT chunk_index,row_count,chunk_hash,chunk_bytes FROM report_chunks WHERE project_id=? AND operation_id=? AND chunk_index>=? ORDER BY chunk_index LIMIT 500",{p,op,index},[&](QSqlQuery &q){++read;require(q.value(0).toInt()==index++);auto b=q.value(3).toByteArray();require(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex()==q.value(2).toByteArray());digest.addData(b);count+=q.value(1).toInt();c.write(u"report.chunks",QJsonDocument(QJsonObject{{"projectId",p},{"operationId",op},{"chunkIndex",q.value(0).toInt()},{"rowCount",q.value(1).toInt()},{"sha256",q.value(2).toString()},{"contentBase64",QString::fromLatin1(b.toBase64())}}).toJson(QJsonDocument::Compact));});if(read<500)break;}
  if(task["state"]=="completed")require(count==task["rowCount"].toInt()&&QString::fromLatin1(digest.result().toHex())==task["resultSha256"],QStringLiteral("REPORT_BACKUP_RESULT_MISMATCH"));
 }
 QString after=QStringLiteral("");for(;;){int read=0;c.scanPrepared("SELECT audit_id,project_id,operation_id,actor_user_id,action,created_at FROM report_audit WHERE audit_id>? ORDER BY audit_id LIMIT 500",{after},[&](QSqlQuery &q){++read;after=q.value(0).toString();c.write(u"report.audit",QJsonDocument(QJsonObject{{"auditId",after},{"projectId",q.value(1).toString()},{"operationId",q.value(2).toString()},{"actorUserId",q.value(3).toString()},{"action",q.value(4).toString()},{"createdAt",q.value(5).toString()}}).toJson(QJsonDocument::Compact));});if(read<500)break;}
}
}
