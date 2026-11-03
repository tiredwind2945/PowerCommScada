#include "powercommscada/project/RuntimeBundlePackageCodec.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
namespace powercommscada::project {
using namespace PowerComm::ForwardWire;
PackageParticipantDescriptor RuntimeBundlePackageCodec::descriptor() {
    return {"project.runtimeBundles","project",1,{"project.revisions","project.channels","project.logicalPoints"},{PackageCoverage::FullBackup},50};
}
PackageParticipantDescriptor RuntimeBundlePackageCodec::blockDescriptor() {
    return {"project.runtimeBundleBlocks","project",1,{"project.runtimeBundles"},{PackageCoverage::FullBackup},50};
}
PackageParticipantDescriptor RuntimeBundlePackageCodec::bindingDescriptor() {
    return {"project.publicationBundleBindings","project",1,{"project.publicationTasks","project.runtimeBundles"},{PackageCoverage::FullBackup},50};
}
QByteArray RuntimeBundlePackageCodec::encodeBinding(const PublicationBundleBindingRecord &b) {
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"), sha("^[0-9a-f]{64}$");
    if(!id.match(b.publicationId).hasMatch()||!id.match(b.projectId).hasMatch()||!id.match(b.revisionId).hasMatch()||!id.match(b.nodeId).hasMatch()
        ||!sha.match(QString::fromLatin1(b.manifestSha256)).hasMatch()||!sha.match(QString::fromLatin1(b.planSha256)).hasMatch())return {};
    return QJsonDocument(QJsonObject{{"schemaVersion",1},{"recordType","publicationBundleBinding"},{"publicationId",b.publicationId},
        {"projectId",b.projectId},{"revisionId",b.revisionId},{"nodeId",b.nodeId},
        {"manifestSha256",QString::fromLatin1(b.manifestSha256)},{"planSha256",QString::fromLatin1(b.planSha256)}}).toJson(QJsonDocument::Compact);
}
bool RuntimeBundlePackageCodec::decodeBinding(QByteArrayView bytes,std::optional<PublicationBundleBindingRecord> *out,ProjectPackageImportMode mode) {
    if(!out||bytes.isEmpty()||bytes.size()>4096)return false;
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    PublicationBundleBindingRecord b{o["publicationId"].toString(),o["projectId"].toString(),o["revisionId"].toString(),o["nodeId"].toString(),o["manifestSha256"].toString().toLatin1(),o["planSha256"].toString().toLatin1()};
    if(encodeBinding(b)!=bytes)return false;
    if(mode==ProjectPackageImportMode::BackupRestore)*out=std::move(b);else out->reset();
    return true;
}
QByteArray RuntimeBundlePackageCodec::encode(const RuntimeBundleArtifact &a) {
    const auto plan=encodeRuntimePartitionPlan(a.plan),manifest=encodeRuntimeBundleManifest(a.bundle.manifest);
    const auto &m=a.bundle.manifest;
    if(!a.rowVersion||plan.isEmpty()||manifest.isEmpty()||runtimePartitionPlanDigest(a.plan)!=m.planSha256
        ||a.plan.projectId!=m.projectId||a.plan.revisionId!=m.revisionId||a.plan.nodeId!=m.nodeId
        ||a.plan.sourceRowVersion!=m.sourceRowVersion||a.plan.partitions.size()!=m.partitions.size())return {};
    for(qsizetype i=0;i<m.partitions.size();++i) {
        const auto &p=a.plan.partitions[i];const auto &b=m.partitions[i];
        if(p.partitionId!=b.partitionId||p.channelId!=b.channelId||p.points.size()!=b.pointCount)return {};
    }
    return QJsonDocument(QJsonObject{{"schemaVersion",1},{"recordType","runtimeBundle"},
        {"projectId",m.projectId},{"revisionId",m.revisionId},{"nodeId",m.nodeId},
        {"rowVersion",QString::number(a.rowVersion)},
        {"planBase64",QString::fromLatin1(plan.toBase64())},{"manifestBase64",QString::fromLatin1(manifest.toBase64())}}).toJson(QJsonDocument::Compact);
}
bool RuntimeBundlePackageCodec::decode(QByteArrayView bytes,RuntimeBundleArtifact *out) {
    if(!out||bytes.isEmpty()||bytes.size()>46*1024*1024)return false;
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    const auto plan=decodeRuntimePartitionPlan(QByteArray::fromBase64(o["planBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors));
    const auto manifest=decodeRuntimeBundleManifest(QByteArray::fromBase64(o["manifestBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors));
    if(!plan||!manifest)return false;
    RuntimeBundleArtifact a;a.plan=*plan;a.bundle.manifest=*manifest;a.rowVersion=o["rowVersion"].toString().toULongLong();
    if(encode(a)!=bytes)return false;*out=std::move(a);return true;
}
QByteArray RuntimeBundlePackageCodec::encodeBlock(const RuntimeBundleBlockRecord &b) {
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    if(!id.match(b.projectId).hasMatch()||!id.match(b.revisionId).hasMatch()||!id.match(b.nodeId).hasMatch()
        ||b.index<0||b.index>=RuntimeBundleLimits::Blocks||b.bytes.isEmpty()||b.bytes.size()>RuntimeBundleLimits::BlockBytes)return {};
    return QJsonDocument(QJsonObject{{"schemaVersion",1},{"recordType","runtimeBundleBlock"},
        {"projectId",b.projectId},{"revisionId",b.revisionId},{"nodeId",b.nodeId},{"index",int(b.index)},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(b.bytes,QCryptographicHash::Sha256).toHex())},
        {"blockBase64",QString::fromLatin1(b.bytes.toBase64())}}).toJson(QJsonDocument::Compact);
}
bool RuntimeBundlePackageCodec::decodeBlock(QByteArrayView bytes,RuntimeBundleBlockRecord *out) {
    if(!out||bytes.isEmpty()||bytes.size()>1024*1024)return false;
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    RuntimeBundleBlockRecord b{o["projectId"].toString(),o["revisionId"].toString(),o["nodeId"].toString(),o["index"].toInt(-1),
        QByteArray::fromBase64(o["blockBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors)};
    if(encodeBlock(b)!=bytes)return false;*out=std::move(b);return true;
}
}
