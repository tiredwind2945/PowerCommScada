#include "powercommscada/project/EngineeringReview.h"
#include <QCryptographicHash>
#include <QJsonDocument>
namespace powercommscada::project {
namespace {
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QByteArray chain(const QByteArray &prior,const QJsonObject &o){return QCryptographicHash::hash(prior+bytes(o),QCryptographicHash::Sha256);}
bool sha(const QJsonValue &v){const auto s=v.toString().toLatin1();return s.size()==64&&QByteArray::fromHex(s).toHex()==s;}
}
bool validateEngineeringCommit(const QJsonObject &v,const EngineeringStagingTask &t){
    const QStringList fields{"schemaVersion","taskRowVersion","setupRowVersion","revisionRowVersion","preparedSha256","committedAt"};
    if(v.size()!=fields.size())return false;for(const auto &f:fields)if(!v.contains(f))return false;
    const auto time=QDateTime::fromString(v["committedAt"].toString(),Qt::ISODateWithMs);
    return v["schemaVersion"]==1&&(t.state=="completed"||t.state=="purging"||t.state=="purged")
        &&(t.state!="completed"||!t.verification.isEmpty())
        &&v["taskRowVersion"].isString()&&v["taskRowVersion"].toString().toULongLong()>1
        &&v["taskRowVersion"].toString()==QString::number(v["taskRowVersion"].toString().toULongLong())
        &&v["taskRowVersion"].toString().toULongLong()<=t.rowVersion
        &&v["setupRowVersion"]==QString::number(t.setupRowVersion+1)
        &&v["revisionRowVersion"]==QString::number(t.revisionRowVersion+1)
        &&sha(v["preparedSha256"])&&(t.preparation.isEmpty()||v["preparedSha256"]==t.preparation["preparedSha256"])
        &&time.isValid()&&time.toUTC().toString(Qt::ISODateWithMs)==v["committedAt"].toString()
        &&time>=t.createdAt&&time<=t.updatedAt
        &&(t.verification.isEmpty()||time>=QDateTime::fromString(t.verification["verifiedAt"].toString(),Qt::ISODateWithMs));
}
bool validateEngineeringVerification(const QJsonObject &v,const EngineeringStagingTask &t){
    const QStringList fields{"schemaVersion","verifiedTaskRowVersion","planTaskRowVersion","rowCount","pointCount","draftCommitted","verifiedAt","sourceSha256","preparedSha256","structureSha256","assignmentsSha256"};
    if(v.size()!=fields.size())return false;for(const auto &f:fields)if(!v.contains(f))return false;
    if(t.state!="completed"||t.preparation.value("state")!="completed"||v["schemaVersion"]!=1||v["verifiedTaskRowVersion"]!=QString::number(t.commit.isEmpty()?t.rowVersion:t.commit["taskRowVersion"].toString().toULongLong()-1)||v["planTaskRowVersion"]!=t.preparation.value("planTaskRowVersion")||v["rowCount"]!=t.rowCount||v["pointCount"]!=t.preparation.value("pointCount")||v["draftCommitted"]!=false||v["sourceSha256"]!=t.preparation.value("sourceSha256")||v["preparedSha256"]!=t.preparation.value("preparedSha256"))return false;
    for(const auto *f:{"sourceSha256","preparedSha256","structureSha256","assignmentsSha256"})if(!sha(v[f]))return false;
    const auto time=QDateTime::fromString(v["verifiedAt"].toString(),Qt::ISODateWithMs);
    return time.isValid()&&time.toUTC().toString(Qt::ISODateWithMs)==v["verifiedAt"].toString()&&time>=QDateTime::fromString(t.preparation.value("startedAt").toString(),Qt::ISODateWithMs)&&time<=t.updatedAt;
}
EngineeringPreparedVerificationBuilder::EngineeringPreparedVerificationBuilder(EngineeringStagingTask task,EngineeringReviewContext context)
    :m_task(std::move(task)),m_review(context),m_preparedHash(engineeringReviewSeed(context)),m_assignmentsHash(m_preparedHash){
    m_failed=context.projectId!=m_task.projectId||context.directory.projectId!=m_task.projectId||EngineeringStagingPackageCodec::encode(m_task).isEmpty()||m_task.preparation.value("state")!="completed";
}
bool EngineeringPreparedVerificationBuilder::append(const QJsonObject &input,const std::optional<LogicalPoint> &current){
    if(m_failed||m_after>=m_task.rowCount||!validateEngineeringStagedRow(input))return m_failed=true,false;
    auto row=input;const auto prepared=row.take("prepared").toObject();const auto decision=row.value("decision").toObject();
    if(row.value("projectId")!=m_task.projectId||row.value("revisionId")!=m_task.revisionId||row.value("taskId")!=m_task.taskId||row.value("sequence")!=m_after+1||prepared.value("planTaskRowVersion")!=m_task.preparation.value("planTaskRowVersion")||(!decision.isEmpty()&&(decision.value("actorUserId")!=m_task.actorUserId||decision.value("taskRowVersion").toString().toULongLong()>m_task.preparation.value("planTaskRowVersion").toString().toULongLong())))return m_failed=true,false;
    // Rebuilding from the current point catches altered history/state semantics
    // even if someone recomputed a valid per-row checksum.
    if(prepareEngineeringRow(row,current,m_task.preparation.value("planTaskRowVersion").toString().toULongLong())!=prepared||!m_review.append(row))return m_failed=true,false;
    m_preparedHash=chain(m_preparedHash,prepared);
    if(!prepared.value("point").isNull()){
        ++m_points;
        m_assignmentsHash=chain(m_assignmentsHash,{{"pointId",row.value("pointId")},{"ownerEquipmentId",m_review.resolvedOwner()}});
    }
    ++m_after;return true;
}
QJsonObject EngineeringPreparedVerificationBuilder::finish(quint64 version,const QDateTime &now){
    if(m_failed||m_after!=m_task.rowCount||version!=m_task.rowVersion+1||m_points!=m_task.preparation.value("pointCount").toInt()||QString::fromLatin1(m_preparedHash.toHex())!=m_task.preparation.value("preparedSha256"))return {};
    const auto plan=m_review.finish(m_task.preparation.value("planTaskRowVersion").toString().toULongLong(),now);
    if(plan.value("readyForGeneration")!=true||plan.value("contentSha256")!=m_task.reviewPlan.value("contentSha256")||plan.value("counts")!=m_task.reviewPlan.value("counts")||plan.value("pointCount")!=m_task.reviewPlan.value("pointCount"))return {};
    const auto structure=m_review.structureEvidence();if(structure.isEmpty())return {};
    QJsonObject receipt{{"schemaVersion",1},{"verifiedTaskRowVersion",QString::number(version)},{"planTaskRowVersion",m_task.preparation.value("planTaskRowVersion")},{"rowCount",m_after},{"pointCount",m_points},{"draftCommitted",false},{"verifiedAt",now.toUTC().toString(Qt::ISODateWithMs)},{"sourceSha256",plan.value("contentSha256")},{"preparedSha256",QString::fromLatin1(m_preparedHash.toHex())},{"structureSha256",QString::fromLatin1(QCryptographicHash::hash(bytes(structure),QCryptographicHash::Sha256).toHex())},{"assignmentsSha256",QString::fromLatin1(m_assignmentsHash.toHex())}};
    auto result=m_task;result.rowVersion=version;result.updatedAt=now;
    return validateEngineeringVerification(receipt,result)?receipt:QJsonObject{};
}
}
