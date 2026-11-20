#include "powercommscada/project/PublicationBatch.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/identity/Authorization.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <limits>
namespace powercommscada::project {
namespace {
bool id(QStringView value){static const QRegularExpression p(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));return p.match(value.toString()).hasMatch();}
bool failure(QString *error){if(error)*error=QStringLiteral("PUBLICATION_BATCH_INVALID");return false;}
}
bool validatePartitionReadyProof(const QJsonObject &p,quint64 count) {
    static const QRegularExpression sha(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    if(p["kind"]!=QJsonValue("partitionVector")||p["committed"]!=QJsonValue(true)
        ||p["inputCount"]!=QJsonValue(QString::number(count))||!count||count>200000
        ||!sha.match(p["planSha256"].toString()).hasMatch()||!p["partitions"].isArray())return false;
    const auto rows=p["partitions"].toArray();if(rows.isEmpty()||rows.size()>128)return false;
    QString previous;quint64 total=0;
    for(const auto &row:rows){if(!row.isArray())return false;const auto a=row.toArray();
        if(a.size()!=6||!a[0].isString()||!id(a[0].toString())||a[0].toString()<=previous
            ||!a[2].isString()||!id(a[2].toString())||!a[3].isString()||!id(a[3].toString()))return false;
        for(const auto i:{1,4,5}){bool ok=false;const auto n=a[i].toString().toULongLong(&ok);
            if(!ok||!n||a[i]!=QJsonValue(QString::number(n)))return false;}
        const auto points=a[5].toString().toULongLong();if(points>count)return false;
        total+=points;previous=a[0].toString();
    }
    return total==count;
}
bool pointDependencyPublication(const PublicationBatchNode &n){
    return n.task.artifactFormat==u"legacy"&&n.appliedProof["schemaVersion"]==QJsonValue(2)
        &&n.appliedProof["requiredCapability"]==QJsonValue("pointDependencyIsolationV1");
}
bool validateConfigurationReadyProof(const QJsonObject &p){
    if(p.size()!=12||p["schemaVersion"]!=QJsonValue(2)||p["kind"]!=QJsonValue("configurationApplied")
        ||p["requiredCapability"]!=QJsonValue("pointDependencyIsolationV1")||p["committed"]!=QJsonValue(true))return false;
    for(const auto key:{"projectId","nodeId","instanceId","configRevision","publicationId"})if(!p[key].isString()||!id(p[key].toString()))return false;
    const auto epoch=p["sessionEpoch"].toString().toULongLong();if(!epoch||p["sessionEpoch"]!=QJsonValue(QString::number(epoch)))return false;
    const auto sha=p["modelSha256"].toString().toLatin1();if(sha.size()!=64||QByteArray::fromHex(sha).toHex()!=sha)return false;
    return p["observedAt"].toString().endsWith(u'Z')&&QDateTime::fromString(p["observedAt"].toString(),Qt::ISODateWithMs).isValid();
}
bool validateConfigurationAppliedProof(const QJsonObject &p){
    if(p["kind"]!=QJsonValue("appliedReceipt")&&p["kind"]!=QJsonValue("configState"))return false;
    auto ready=p;ready["kind"]="configurationApplied";return validateConfigurationReadyProof(ready);
}
QString publicationBatchTaskId(QStringView batch,QStringView node,bool first){return first?batch.toString():QStringLiteral("batch-node-")+QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(QJsonArray{batch.toString(),node.toString()}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex().left(48));}
bool publicationBatchAuthorized(const identity::CurrentSessionResult &current,QStringView projectId,bool activation){
    const auto now=QDateTime::currentDateTimeUtc();if(!current.succeeded()||!current.evaluatedAtUtc.isValid()||current.evaluatedAtUtc>now||current.evaluatedAtUtc.msecsTo(now)>2000)return false;
    const auto &s=*current.success;if(!s.user.authzVersion||s.authorization.authzVersion!=s.user.authzVersion||identity::SessionTokenService{}.evaluate(s.session,s.user,now)!=identity::SessionState::Active)return false;
    identity::ResourceContext resource;resource.projectId=projectId.toString();identity::AuthorizationEvaluator evaluator;
    for(const auto &binding:s.authorization.bindings){const QVector<identity::RoleBinding> one{binding};if(evaluator.allows(s.user.userId,one,QStringLiteral("workspace.engineering.enter"),resource,now)&&evaluator.allows(s.user.userId,one,QStringLiteral("project.publish"),resource,now)&&(!activation||evaluator.allows(s.user.userId,one,QStringLiteral("project.activate"),resource,now)))return true;}return false;
}
QByteArray publicationBatchRequestDigest(const PublicationBatchCreate &r,QStringView actor){QJsonArray nodes;for(const auto &n:r.nodes)nodes.append(QJsonObject{{"nodeId",n.nodeId},{"artifactRowVersion",QString::number(n.artifactRowVersion)}});return QCryptographicHash::hash(QJsonDocument(QJsonObject{{"projectId",r.projectId},{"revisionId",r.revisionId},{"batchId",r.batchId},{"operationId",r.operationId},{"actor",actor.toString()},{"projectVersion",QString::number(r.expectedProjectRowVersion)},{"revisionVersion",QString::number(r.expectedRevisionRowVersion)},{"nodes",nodes}}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);}
bool validatePublicationBatch(const PublicationBatch &b,QString *error){
    if(!id(b.batchId)||!id(b.projectId)||!id(b.revisionId)||!id(b.operationId)||!id(b.initiatedBy)||(!b.expectedActualRevision.isEmpty()&&!id(b.expectedActualRevision))||b.requestSha256.size()!=32||!b.sourceRowVersion||!b.projectRowVersion||!b.rowVersion||b.nodes.isEmpty()||b.nodes.size()>MaximumPublicationBatchNodes||!b.createdAtUtc.isValid()||!b.updatedAtUtc.isValid()||b.updatedAtUtc<b.createdAtUtc||b.createdAtUtc.timeSpec()!=Qt::UTC||b.updatedAtUtc.timeSpec()!=Qt::UTC||!QStringList{"pending_authorization","applying","blocked","committed_waiting_ready","ready"}.contains(b.status))return failure(error);
    QString previous;QSet<QString>tasks;for(const auto &n:b.nodes){if(!validatePublicationTask(n.task)||n.task.projectId!=b.projectId||n.task.revisionId!=b.revisionId||n.task.initiatedBy!=b.initiatedBy||n.task.expectedActualRevision!=b.expectedActualRevision||n.task.publicationId!=publicationBatchTaskId(b.batchId,n.task.nodeId,previous.isEmpty())||n.task.sourceRowVersion!=b.sourceRowVersion||n.task.nodeId<=previous||tasks.contains(n.task.publicationId)||!n.rowVersion||n.inputCount>200000||(n.task.artifactFormat==u"bundle_v1"&&(!n.inputCount||n.derived))||(!n.inputCount&&!n.derived))return failure(error);
        const bool versioned=n.appliedProof.contains("schemaVersion")||n.appliedProof.contains("requiredCapability");
        if(versioned&&(!pointDependencyPublication(n)||!validateConfigurationAppliedProof(n.appliedProof)))return failure(error);
        if((versioned&&!n.readyProof.isEmpty())||n.readyProof.contains("schemaVersion")||n.readyProof.contains("requiredCapability"))
            if(!versioned||!validateConfigurationReadyProof(n.readyProof))return failure(error);
        if(versioned)for(const auto &p:{n.appliedProof,n.readyProof}){
            if(p.isEmpty())continue;
            if(p["projectId"]!=QJsonValue(b.projectId)||p["nodeId"]!=QJsonValue(n.task.nodeId)||p["configRevision"]!=QJsonValue(b.revisionId)
                ||p["publicationId"]!=QJsonValue(n.task.publicationId)||p["modelSha256"]!=QJsonValue(QString::fromLatin1(n.task.modelSha256)))return failure(error);
        }
        previous=n.task.nodeId;tasks.insert(n.task.publicationId);}return true;
}
QJsonObject publicationBatchJson(const PublicationBatch &b){const bool v2=std::any_of(b.nodes.cbegin(),b.nodes.cend(),[](const auto &n){return n.task.artifactFormat==u"bundle_v1";});QJsonArray nodes;for(const auto &n:b.nodes){QJsonObject member{{"nodeId",n.task.nodeId},{"publicationId",n.task.publicationId},{"artifactRowVersion",QString::number(n.task.artifactRowVersion)},{"modelSha256",QString::fromLatin1(n.task.modelSha256)},{"inputCount",QString::number(n.inputCount)},{"derived",n.derived},{"taskStatus",publicationTaskStatusName(n.task.status)},{"taskRowVersion",QString::number(n.task.rowVersion)},{"rowVersion",QString::number(n.rowVersion)},{"appliedProof",n.appliedProof.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(n.appliedProof)},{"readyProof",n.readyProof.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(n.readyProof)}};if(v2)member.insert("artifactFormat",n.task.artifactFormat);nodes.append(member);}return {{"schemaVersion",v2?2:1},{"batchId",b.batchId},{"projectId",b.projectId},{"revisionId",b.revisionId},{"operationId",b.operationId},{"initiatedBy",b.initiatedBy},{"expectedActualRevision",b.expectedActualRevision},{"requestSha256",QString::fromLatin1(b.requestSha256.toHex())},{"sourceRowVersion",QString::number(b.sourceRowVersion)},{"projectRowVersion",QString::number(b.projectRowVersion)},{"rowVersion",QString::number(b.rowVersion)},{"status",b.status},{"createdAt",b.createdAtUtc.toString(Qt::ISODateWithMs)},{"updatedAt",b.updatedAtUtc.toString(Qt::ISODateWithMs)},{"nodes",nodes}};}
bool decodePublicationBatch(const QJsonObject &o,PublicationBatch *out,QString *error){
    if(!out||o.size()!=15||(o["schemaVersion"]!=QJsonValue(1)&&o["schemaVersion"]!=QJsonValue(2))||!o["nodes"].isArray())return failure(error);PublicationBatch b;b.batchId=o["batchId"].toString();b.projectId=o["projectId"].toString();b.revisionId=o["revisionId"].toString();b.operationId=o["operationId"].toString();b.initiatedBy=o["initiatedBy"].toString();b.expectedActualRevision=o["expectedActualRevision"].toString();b.requestSha256=QByteArray::fromHex(o["requestSha256"].toString().toLatin1());b.sourceRowVersion=o["sourceRowVersion"].toString().toULongLong();b.projectRowVersion=o["projectRowVersion"].toString().toULongLong();b.rowVersion=o["rowVersion"].toString().toULongLong();b.status=o["status"].toString();b.createdAtUtc=QDateTime::fromString(o["createdAt"].toString(),Qt::ISODateWithMs).toUTC();b.updatedAtUtc=QDateTime::fromString(o["updatedAt"].toString(),Qt::ISODateWithMs).toUTC();
    for(const auto &v:o["nodes"].toArray()){const auto n=v.toObject();if(n.size()!=(o["schemaVersion"]==QJsonValue(2)?12:11))return failure(error);PublicationBatchNode member;auto &t=member.task;t.artifactFormat=o["schemaVersion"]==QJsonValue(2)?n["artifactFormat"].toString():QStringLiteral("legacy");t.projectId=b.projectId;t.revisionId=b.revisionId;t.nodeId=n["nodeId"].toString();t.publicationId=n["publicationId"].toString();t.initiatedBy=b.initiatedBy;t.expectedActualRevision=b.expectedActualRevision;t.sourceRowVersion=b.sourceRowVersion;t.artifactRowVersion=n["artifactRowVersion"].toString().toULongLong();t.modelSha256=n["modelSha256"].toString().toLatin1();t.activationRequired=b.expectedActualRevision.isEmpty();t.rowVersion=n["taskRowVersion"].toString().toULongLong();t.createdAtUtc=b.createdAtUtc;t.updatedAtUtc=b.updatedAtUtc;if(!parsePublicationTaskStatus(n["taskStatus"].toString(),&t.status))return failure(error);member.rowVersion=n["rowVersion"].toString().toULongLong();member.inputCount=n["inputCount"].toString().toULongLong();member.derived=n["derived"].toBool();member.appliedProof=n["appliedProof"].toObject();member.readyProof=n["readyProof"].toObject();b.nodes.append(member);}if(!validatePublicationBatch(b,error)||publicationBatchJson(b)!=o)return failure(error);*out=std::move(b);return true;
}
}
