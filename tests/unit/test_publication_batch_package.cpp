#include "powercommscada/project/PublicationBatchPackageCodec.h"
#include "powercommscada/project/PublicationBatch.h"
#include "powercommscada/project/PublicationTaskPackageCodec.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada::project;
namespace {
PublicationBatch batch(){
 PublicationBatch b;b.batchId="batch";b.projectId="project";b.revisionId="revision";b.operationId="create-op";b.initiatedBy="actor";b.requestSha256=QByteArray(32,'a');b.sourceRowVersion=2;b.projectRowVersion=1;b.createdAtUtc=b.updatedAtUtc=QDateTime::currentDateTimeUtc();
 for(const auto &node:{QStringLiteral("node-a"),QStringLiteral("node-b")}){PublicationBatchNode n;n.inputCount=1;auto &t=n.task;t.publicationId=publicationBatchTaskId(b.batchId,node,b.nodes.isEmpty());t.projectId=b.projectId;t.revisionId=b.revisionId;t.nodeId=node;t.initiatedBy=b.initiatedBy;t.sourceRowVersion=2;t.artifactRowVersion=1;t.modelSha256=QByteArray(64,'b');t.activationRequired=true;t.rowVersion=1;t.createdAtUtc=t.updatedAtUtc=b.createdAtUtc;b.nodes.append(n);}return b;
}
QJsonObject header(const PublicationBatch &b){auto o=publicationBatchJson(b);o.remove("schemaVersion");o.remove("nodes");QJsonArray nodes;for(const auto &n:b.nodes)nodes.append(n.task.nodeId);o["nodeIds"]=nodes;return o;}
QJsonObject member(const PublicationBatch &b,int index){const auto &n=b.nodes[index];return {{"batchId",b.batchId},{"projectId",b.projectId},{"revisionId",b.revisionId},{"nodeId",n.task.nodeId},{"publicationId",n.task.publicationId},{"inputCount","1"},{"derived",false},{"appliedProof",QJsonValue::Null},{"readyProof",QJsonValue::Null},{"rowVersion","1"},{"sourceRowVersion",QString::number(n.task.sourceRowVersion)},{"artifactRowVersion",QString::number(n.task.artifactRowVersion)},{"modelSha256",QString::fromLatin1(n.task.modelSha256)},{"initiatedBy",n.task.initiatedBy},{"expectedActualRevision",n.task.expectedActualRevision}};}
QJsonObject operation(const PublicationBatch &b){return {{"batchId",b.batchId},{"projectId",b.projectId},{"operationId",b.operationId},{"actorId",b.initiatedBy},{"requestSha256",QString::fromLatin1(b.requestSha256.toHex())},{"action","create"},{"receipt",publicationBatchJson(b)},{"createdAt",b.createdAtUtc.toString(Qt::ISODateWithMs)}};}
}
class PublicationBatchPackageTest:public QObject{
 Q_OBJECT
private slots:
 void configurationProofIsIndependentAndVersioned(){
  const auto b=batch();auto n=member(b,0);QJsonObject p{{"kind","appliedReceipt"},{"schemaVersion",2},{"requiredCapability","pointDependencyIsolationV1"},{"projectId",b.projectId},{"nodeId",b.nodes[0].task.nodeId},{"configRevision",b.revisionId},{"publicationId",b.nodes[0].task.publicationId},{"modelSha256",QString::fromLatin1(b.nodes[0].task.modelSha256)},{"instanceId","instance"},{"sessionEpoch","1"},{"observedAt",b.createdAtUtc.toString(Qt::ISODateWithMs)},{"committed",true}};
  QVERIFY(validateConfigurationAppliedProof(p));
  for(const auto bad:{QJsonValue(1),QJsonValue(3),QJsonValue("2")}){auto corrupt=p;corrupt["schemaVersion"]=bad;n["appliedProof"]=corrupt;QVERIFY(PublicationBatchPackageCodec::encode(u"node",n).isEmpty());}
  auto wrong=p;wrong.remove("schemaVersion");n["appliedProof"]=wrong;QVERIFY(PublicationBatchPackageCodec::encode(u"node",n).isEmpty());
  n["appliedProof"]=p;p["kind"]="configurationApplied";n["readyProof"]=p;QVERIFY(validateConfigurationReadyProof(p));
  const auto bytes=PublicationBatchPackageCodec::encode(u"node",n);QVERIFY(!bytes.isEmpty());QCOMPARE(QJsonDocument::fromJson(bytes).object()["schemaVersion"],QJsonValue(3));std::optional<QJsonObject> decoded;QVERIFY(PublicationBatchPackageCodec::decode(u"node",bytes,ProjectPackageImportMode::BackupRestore,&decoded));QCOMPARE(*decoded,n);
  p["inputCount"]="1";QVERIFY(!validateConfigurationReadyProof(p));p.remove("inputCount");p["committed"]=false;QVERIFY(!validateConfigurationReadyProof(p));
  p["committed"]=true;p["requiredCapability"]="pointDisplaySubsetV1";QVERIFY(!validateConfigurationReadyProof(p));
  p["kind"]="inputSnapshot";p["inputCount"]="1";n["readyProof"]=p;QVERIFY(PublicationBatchPackageCodec::encode(u"node",n).isEmpty());
 }

 void largeLegacyMemberArchiveRoundTrip(){
  auto n=member(batch(),0);n["inputCount"]="200000";const auto bytes=PublicationBatchPackageCodec::encode(u"node",n);QVERIFY(!bytes.isEmpty());
  std::optional<QJsonObject> decoded;QVERIFY(PublicationBatchPackageCodec::decode(u"node",bytes,ProjectPackageImportMode::BackupRestore,&decoded));QCOMPARE(*decoded,n);
  n["inputCount"]="200001";QVERIFY(PublicationBatchPackageCodec::encode(u"node",n).isEmpty());
 }
 void partitionVectorArchiveKeepsEveryPartition(){
  const auto b=batch();auto n=member(b,0);n["artifactFormat"]="bundle_v1";n["inputCount"]="200000";
  QJsonArray parts;for(int i=0;i<80;++i)parts.append(QJsonArray{QString("partition-%1").arg(i,3,10,QChar('0')),"1","stream","snapshot","1","2500"});
  QJsonObject p{{"kind","partitionVector"},{"projectId",b.projectId},{"nodeId",b.nodes[0].task.nodeId},{"configRevision",b.revisionId},{"publicationId",b.nodes[0].task.publicationId},{"modelSha256",QString::fromLatin1(b.nodes[0].task.modelSha256)},{"instanceId","instance"},{"sessionEpoch","1"},{"observedAt",b.createdAtUtc.toString(Qt::ISODateWithMs)},{"committed",true},{"inputCount","200000"},{"planSha256",QString(64,'a')},{"partitions",parts}};
  n["readyProof"]=p;const auto bytes=PublicationBatchPackageCodec::encode(u"node",n);QVERIFY(!bytes.isEmpty());std::optional<QJsonObject> decoded;
  QVERIFY(PublicationBatchPackageCodec::decode(u"node",bytes,ProjectPackageImportMode::BackupRestore,&decoded));QCOMPARE(*decoded,n);
  parts.removeLast();p["partitions"]=parts;n["readyProof"]=p;QVERIFY(PublicationBatchPackageCodec::encode(u"node",n).isEmpty());
 }
 void threeNonemptyKindsRoundTripAndCloneDropsExecution(){
  const auto b=batch();QVERIFY(validatePublicationBatch(b));
  for(const auto &entry:{qMakePair(QStringLiteral("batch"),header(b)),qMakePair(QStringLiteral("node"),member(b,0)),qMakePair(QStringLiteral("operation"),operation(b))}){
   const auto bytes=PublicationBatchPackageCodec::encode(entry.first,entry.second);QVERIFY(!bytes.isEmpty());QVERIFY(QJsonDocument::fromJson(bytes).object()["executionEligible"]==QJsonValue(false));
   std::optional<QJsonObject> decoded;QString why;QVERIFY2(PublicationBatchPackageCodec::decode(entry.first,bytes,ProjectPackageImportMode::BackupRestore,&decoded,&why),qPrintable(why));QCOMPARE(*decoded,entry.second);
   QVERIFY(PublicationBatchPackageCodec::decode(entry.first,bytes,ProjectPackageImportMode::Clone,&decoded));QVERIFY(!decoded);
   auto changed=QJsonDocument::fromJson(bytes).object();changed["executionEligible"]=true;QVERIFY(!PublicationBatchPackageCodec::decode(entry.first,QJsonDocument(changed).toJson(),ProjectPackageImportMode::BackupRestore,&decoded));
  }
 }
 void strictTypedFieldsRejectCorruptOrUnknownRecords(){
  const auto b=batch();auto h=header(b);h["nodeIds"]=QJsonArray{"node-a","node-a"};QVERIFY(PublicationBatchPackageCodec::encode(u"batch",h).isEmpty());h=header(b);h["rowVersion"]="01";QVERIFY(PublicationBatchPackageCodec::encode(u"batch",h).isEmpty());
  auto n=member(b,0);n["inputCount"]="0";QVERIFY(PublicationBatchPackageCodec::encode(u"node",n).isEmpty());n=member(b,0);n["derived"]="false";QVERIFY(PublicationBatchPackageCodec::encode(u"node",n).isEmpty());
  auto op=operation(b);op["action"]="resumeEverything";QVERIFY(PublicationBatchPackageCodec::encode(u"operation",op).isEmpty());op=operation(b);auto receipt=op["receipt"].toObject();receipt["projectId"]="other";op["receipt"]=receipt;QVERIFY(PublicationBatchPackageCodec::encode(u"operation",op).isEmpty());
 }
 void sourceCatalogRequiresExactMembersAndOriginalTaskIdentity(){
  const auto b=batch();PackageParticipantRegistry registry;QString why;QVERIFY(registerProductionPackageParticipants(&registry,&why));
  for(const auto &scenario:{QStringLiteral("complete"),QStringLiteral("missing-member"),QStringLiteral("wrong-task")}){
   PackageRecoveryCatalogProjector projector(registry);QVERIFY2(projector.appendValidatedRecord(PublicationBatchPackageCodec::descriptor(u"batch").participantId,PublicationBatchPackageCodec::encode(u"batch",header(b)),&why),qPrintable(why));
   for(int i=0;i<2;++i){auto task=b.nodes[i].task;if(scenario==u"wrong-task"&&i==1)task.nodeId="another-node";QVERIFY(projector.appendValidatedRecord(PublicationTaskPackageCodec::descriptor().participantId,PublicationTaskPackageCodec::encode(task),&why));if(scenario==u"missing-member"&&i==1)continue;QVERIFY(projector.appendValidatedRecord(PublicationBatchPackageCodec::descriptor(u"node").participantId,PublicationBatchPackageCodec::encode(u"node",member(b,i)),&why));}
   PackageRecoveryCatalog catalog;const auto complete=projector.finish(43,true,&catalog,&why);if(scenario==u"complete")QVERIFY2(complete,qPrintable(why));else QVERIFY(!complete);
  }
 }
};
QTEST_GUILESS_MAIN(PublicationBatchPackageTest)
#include "test_publication_batch_package.moc"
