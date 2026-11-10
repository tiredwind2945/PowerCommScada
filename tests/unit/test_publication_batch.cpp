#include "powercommscada/project/PublicationBatch.h"
#include <QJsonArray>
#include <QTest>
using namespace powercommscada;
namespace {
project::PublicationBatch batch(){project::PublicationBatch b;b.batchId="batch";b.projectId="project";b.revisionId="draft";b.operationId="create";b.initiatedBy="engineer";b.requestSha256=QByteArray(32,char(0xab));b.sourceRowVersion=4;b.projectRowVersion=2;b.createdAtUtc=b.updatedAtUtc=QDateTime::currentDateTimeUtc();for(const auto &id:{QString("input-a"),QString("input-b")}){project::PublicationBatchNode n;n.inputCount=1;auto &t=n.task;t.projectId=b.projectId;t.revisionId=b.revisionId;t.initiatedBy=b.initiatedBy;t.nodeId=id;t.publicationId=project::publicationBatchTaskId(b.batchId,id,b.nodes.isEmpty());t.sourceRowVersion=b.sourceRowVersion;t.artifactRowVersion=1;t.modelSha256=QByteArray(64,'a');t.activationRequired=true;t.createdAtUtc=t.updatedAtUtc=b.createdAtUtc;b.nodes.append(n);}return b;}
identity::CurrentSessionResult current(){identity::CurrentSessionResult c;c.outcome=identity::CurrentSessionOutcome::Success;c.evaluatedAtUtc=QDateTime::currentDateTimeUtc();identity::CurrentSessionSuccess s;s.user.userId="engineer";s.user.username=s.user.normalizedUsername="engineer";s.user.displayName="工程师";s.user.createdAtUtc=s.user.updatedAtUtc=c.evaluatedAtUtc;const auto issued=identity::SessionTokenService{}.issue(s.user,c.evaluatedAtUtc);if(issued)s.session=issued->record;s.authorization.authzVersion=s.user.authzVersion;c.success=s;return c;}
}
class PublicationBatchTest final:public QObject{Q_OBJECT
private slots:
void partitionFormatAndCompleteVectorRequired(){
    auto b=batch();b.nodes.resize(1);b.nodes[0].inputCount=100000;
    QVERIFY(project::validatePublicationBatch(b));b.nodes[0].inputCount=100001;QVERIFY(!project::validatePublicationBatch(b));b.nodes[0].inputCount=100000;b.nodes[0].task.artifactFormat="bundle_v1";
    QVERIFY(project::validatePublicationBatch(b));project::PublicationBatch decoded;
    const auto wire=project::publicationBatchJson(b);QCOMPARE(wire["schemaVersion"],QJsonValue(2));QVERIFY(project::decodePublicationBatch(wire,&decoded));QCOMPARE(decoded.nodes[0].task.artifactFormat,QString("bundle_v1"));
    QJsonArray rows;for(int i=0;i<80;++i)rows.append(QJsonArray{QString("partition-%1").arg(i,3,10,QChar('0')),"1","stream","snapshot","1","1250"});
    QJsonObject p{{"kind","partitionVector"},{"committed",true},{"inputCount","100000"},{"planSha256",QString(64,'a')},{"partitions",rows}};
    QVERIFY(project::validatePartitionReadyProof(p,100000));
    QJsonObject single{{"kind","partitionVector"},{"committed",true},{"inputCount","100000"},{"planSha256",QString(64,'a')},
        {"partitions",QJsonArray{QJsonArray{"partition-0","1","stream","snapshot","1","100000"}}}};
    QVERIFY(project::validatePartitionReadyProof(single,100000));
    auto tooLarge=single;tooLarge["partitions"]=QJsonArray{QJsonArray{"partition-0","1","stream","snapshot","1","100001"}};
    QVERIFY(!project::validatePartitionReadyProof(tooLarge,100000));
    auto missing=p;auto fewer=rows;fewer.removeLast();missing["partitions"]=fewer;QVERIFY(!project::validatePartitionReadyProof(missing,100000));
    auto duplicate=p;auto repeated=rows;repeated[79]=repeated[0];duplicate["partitions"]=repeated;QVERIFY(!project::validatePartitionReadyProof(duplicate,100000));
    auto malformed=p;auto changed=rows;auto row=changed[0].toArray();row[4]="01";changed[0]=row;malformed["partitions"]=changed;QVERIFY(!project::validatePartitionReadyProof(malformed,100000));
}
void typedRoundTripAndStableAnchor(){const auto b=batch();QVERIFY(project::validatePublicationBatch(b));QCOMPARE(b.nodes.first().task.publicationId,b.batchId);QVERIFY(b.nodes.last().task.publicationId!=b.batchId);QCOMPARE(project::publicationBatchTaskId(b.batchId,u"input-b",false),b.nodes.last().task.publicationId);project::PublicationBatch decoded;const auto object=project::publicationBatchJson(b);QVERIFY(project::decodePublicationBatch(object,&decoded));QCOMPARE(project::publicationBatchJson(decoded),object);}
void rejectsIncompleteNodesAndForgedAnchor(){for(int mode=0;mode<7;++mode){auto b=batch();if(mode==0)b.nodes.clear();if(mode==1)b.nodes[1].task.nodeId=b.nodes[0].task.nodeId;if(mode==2)b.nodes[0].inputCount=0;if(mode==3)b.nodes[0].task.publicationId="unrelated";if(mode==4)b.nodes[1].task.expectedActualRevision="other";if(mode==5)b.requestSha256.clear();if(mode==6)b.nodes[1].task.sourceRowVersion=2;QVERIFY(!project::validatePublicationBatch(b));}auto pure=batch();pure.nodes[1].inputCount=0;pure.nodes[1].derived=true;QVERIFY(project::validatePublicationBatch(pure));}
void rejectsNonCanonicalAndUnexpectedWire(){for(int mode=0;mode<5;++mode){auto o=project::publicationBatchJson(batch());if(mode==0)o["rowVersion"]=1;if(mode==1)o["rowVersion"]="01";if(mode==2)o["runtimeReady"]=true;if(mode==3)o["requestSha256"]=o["requestSha256"].toString().toUpper();if(mode==4){auto nodes=o["nodes"].toArray();auto n=nodes[0].toObject();n["derived"]="false";nodes[0]=n;o["nodes"]=nodes;}project::PublicationBatch decoded;QVERIFY(!project::decodePublicationBatch(o,&decoded));}}
void sameBindingActionsAndCurrentSessionRequired(){auto c=current();identity::RoleBinding a;a.subjectId="engineer";a.roleId="publisher";a.projectId=a.scopeId="project";a.permissions={"workspace.engineering.enter","project.publish"};c.success->authorization.bindings={a};QVERIFY(project::publicationBatchAuthorized(c,u"project",false));QVERIFY(!project::publicationBatchAuthorized(c,u"project",true));auto activation=a;activation.roleId="activate-only";activation.permissions={"project.activate"};c.success->authorization.bindings.append(activation);QVERIFY(!project::publicationBatchAuthorized(c,u"project",true));c.success->authorization.bindings[0].permissions.insert("project.activate");QVERIFY(project::publicationBatchAuthorized(c,u"project",true));QVERIFY(!project::publicationBatchAuthorized(c,u"foreign",true));c.evaluatedAtUtc=c.evaluatedAtUtc.addSecs(-3);QVERIFY(!project::publicationBatchAuthorized(c,u"project",false));}
};
QTEST_GUILESS_MAIN(PublicationBatchTest)
#include "test_publication_batch.moc"
