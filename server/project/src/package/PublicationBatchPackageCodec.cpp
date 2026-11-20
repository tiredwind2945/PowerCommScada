#include "powercommscada/project/PublicationBatchPackageCodec.h"
#include "powercommscada/project/PublicationBatch.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
namespace powercommscada::project {
namespace {
bool id(const QJsonValue &v){static const QRegularExpression p(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));return v.isString()&&p.match(v.toString()).hasMatch();}
bool number(const QJsonValue &v,bool positive=true){if(!v.isString())return false;bool ok=false;auto n=v.toString().toULongLong(&ok);return ok&&(!positive||n)&&v==QJsonValue(QString::number(n));}
bool hash(const QJsonValue &v){static const QRegularExpression p(QStringLiteral("\\A[a-f0-9]{64}\\z"));return v.isString()&&p.match(v.toString()).hasMatch();}
bool keys(const QJsonObject &o,const QStringList &names){if(o.size()!=names.size())return false;for(const auto &name:names)if(!o.contains(name))return false;return true;}
bool date(const QJsonValue &v){return v.isString()&&v.toString().endsWith(u'Z')&&QDateTime::fromString(v.toString(),Qt::ISODateWithMs).isValid();}
bool proof(const QJsonValue &v,const QJsonObject &r,bool ready){
 if(v.isNull())return true;if(!v.isObject())return false;const auto p=v.toObject();
 if(p.size()>16||QJsonDocument(p).toJson(QJsonDocument::Compact).size()>65536||p["projectId"]!=r["projectId"]||p["nodeId"]!=r["nodeId"]||p["configRevision"]!=r["revisionId"]||p["publicationId"]!=r["publicationId"]||!id(p["instanceId"])||!number(p["sessionEpoch"])||p["modelSha256"]!=r["modelSha256"]||!date(p["observedAt"]))return false;
 if(!ready){
  if(p.contains("schemaVersion")||p.contains("requiredCapability"))return r["artifactFormat"].isUndefined()&&validateConfigurationAppliedProof(p);
  return QStringList{"appliedReceipt","configState"}.contains(p["kind"].toString())&&p["committed"]==QJsonValue(true);
 }
 if(r["appliedProof"].toObject()["requiredCapability"]==QJsonValue("pointDependencyIsolationV1"))return r["artifactFormat"].isUndefined()&&validateConfigurationReadyProof(p);
 if(p.contains("schemaVersion")||p.contains("requiredCapability"))return false;
 if(r["artifactFormat"]==QJsonValue("bundle_v1"))return validatePartitionReadyProof(p,r["inputCount"].toString().toULongLong());
 if(r["inputCount"]==QJsonValue("0"))return p["kind"]==QJsonValue("outputState")&&p["committed"]==QJsonValue(true)&&p["derivedCapability"]==QJsonValue(true);
 return p["kind"]==QJsonValue("inputSnapshot")&&p["inputCount"]==r["inputCount"];
}
int archiveVersion(const QJsonObject &r){
 if(r["appliedProof"].toObject()["schemaVersion"]==QJsonValue(2)||r["readyProof"].toObject()["schemaVersion"]==QJsonValue(2))return 3;
 for(const auto &n:r["receipt"].toObject()["nodes"].toArray())if(n.toObject()["appliedProof"].toObject()["schemaVersion"]==QJsonValue(2))return 3;
 return r.contains("artifactFormat")?2:1;
}
bool valid(QStringView kind,const QJsonObject &r){
 if(!id(r["projectId"])||!id(r["batchId"]))return false;
 if(kind==u"batch"){
  if(!keys(r,{"batchId","projectId","revisionId","operationId","initiatedBy","expectedActualRevision","requestSha256","sourceRowVersion","projectRowVersion","rowVersion","status","createdAt","updatedAt","nodeIds"})||!id(r["revisionId"])||!id(r["operationId"])||!id(r["initiatedBy"])||(!r["expectedActualRevision"].toString().isEmpty()&&!id(r["expectedActualRevision"]))||!r["expectedActualRevision"].isString()||!hash(r["requestSha256"])||!number(r["sourceRowVersion"])||!number(r["projectRowVersion"])||!number(r["rowVersion"])||!QStringList{"pending_authorization","applying","blocked","committed_waiting_ready","ready"}.contains(r["status"].toString())||!date(r["createdAt"])||!date(r["updatedAt"])||!r["nodeIds"].isArray())return false;
  const auto nodes=r["nodeIds"].toArray();if(nodes.isEmpty()||nodes.size()>MaximumPublicationBatchNodes)return false;QString previous;for(const auto &node:nodes){if(!id(node)||node.toString()<=previous)return false;previous=node.toString();}return true;
 }
 if(kind==u"node"){auto legacy=r;const auto format=legacy.take("artifactFormat");if(!format.isUndefined()&&format!=QJsonValue("bundle_v1"))return false;return keys(legacy,{"batchId","projectId","revisionId","nodeId","publicationId","inputCount","derived","appliedProof","readyProof","rowVersion","sourceRowVersion","artifactRowVersion","modelSha256","initiatedBy","expectedActualRevision"})&&id(r["revisionId"])&&id(r["nodeId"])&&id(r["publicationId"])&&id(r["initiatedBy"])&&number(r["sourceRowVersion"])&&number(r["artifactRowVersion"])&&hash(r["modelSha256"])&&r["expectedActualRevision"].isString()&&(r["expectedActualRevision"]==QJsonValue("")||id(r["expectedActualRevision"]))&&number(r["inputCount"],false)&&r["inputCount"].toString().toULongLong()<=200000&&r["derived"].isBool()&&(format!=QJsonValue("bundle_v1")||(r["derived"]==QJsonValue(false)&&r["inputCount"]!=QJsonValue("0")))&&(r["inputCount"]!=QJsonValue("0")||r["derived"]==QJsonValue(true))&&number(r["rowVersion"])&&proof(r["appliedProof"],r,false)&&proof(r["readyProof"],r,true);}
 if(kind==u"operation"){
  PublicationBatch receipt;
  return keys(r,{"batchId","projectId","operationId","actorId","requestSha256","action","receipt","createdAt"})&&id(r["operationId"])&&id(r["actorId"])&&hash(r["requestSha256"])&&QStringList{"create","begin","applied","readyProof","retryKnownOld","commit","ready","block"}.contains(r["action"].toString())&&date(r["createdAt"])&&r["receipt"].isObject()&&decodePublicationBatch(r["receipt"].toObject(),&receipt)&&receipt.batchId==r["batchId"].toString()&&receipt.projectId==r["projectId"].toString();
 }
 return false;
}
}
PackageParticipantDescriptor PublicationBatchPackageCodec::descriptor(QStringView kind){
 if(kind==u"batch")return {"project.publicationBatches","project",1,{"project.publicationTasks"},{PackageCoverage::FullBackup},43};
 if(kind==u"node")return {"project.publicationBatchNodes","project",1,{"project.publicationBatches","project.publicationTasks"},{PackageCoverage::FullBackup},43};
 if(kind==u"operation")return {"project.publicationBatchOperations","project",1,{"project.publicationBatches"},{PackageCoverage::FullBackup},43};return {};
}
QByteArray PublicationBatchPackageCodec::encode(QStringView kind,const QJsonObject &r){if(!valid(kind,r))return {};return QJsonDocument(QJsonObject{{"schemaVersion",archiveVersion(r)},{"recordType","publicationBatchArchive"},{"kind",kind.toString()},{"executionEligible",false},{"record",r}}).toJson(QJsonDocument::Compact);}
bool PublicationBatchPackageCodec::decode(QStringView kind,QByteArrayView bytes,ProjectPackageImportMode mode,std::optional<QJsonObject> *out,QString *error){
 const auto fail=[&]{if(error)*error=QStringLiteral("PUBLICATION_BATCH_ARCHIVE_INVALID");return false;};
 if(!out||bytes.isEmpty()||bytes.size()>1024*1024)return fail();QJsonParseError e;const auto d=QJsonDocument::fromJson(bytes.toByteArray(),&e);const auto o=d.object();
 if(e.error!=QJsonParseError::NoError||!d.isObject()||!keys(o,{"schemaVersion","recordType","kind","executionEligible","record"})||(o["schemaVersion"]!=QJsonValue(1)&&o["schemaVersion"]!=QJsonValue(2)&&o["schemaVersion"]!=QJsonValue(3))||o["recordType"]!=QJsonValue("publicationBatchArchive")||o["kind"]!=QJsonValue(kind.toString())||o["executionEligible"]!=QJsonValue(false)||!o["record"].isObject()||!valid(kind,o["record"].toObject()))return fail();
 if(o["schemaVersion"]!=QJsonValue(archiveVersion(o["record"].toObject())))return fail();
 if(mode==ProjectPackageImportMode::BackupRestore)*out=o["record"].toObject();else out->reset();if(error)error->clear();return true;
}
}
