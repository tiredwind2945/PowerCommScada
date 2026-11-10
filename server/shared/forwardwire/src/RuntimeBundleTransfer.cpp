#include <powercomm/forwardwire/RuntimeBundleTransfer.h>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <algorithm>
namespace PowerComm::ForwardWire {
bool RuntimeTransferIdentity::operator==(const RuntimeTransferIdentity &o) const {
    return projectId==o.projectId&&nodeId==o.nodeId&&instanceId==o.instanceId&&publicationId==o.publicationId
        &&revisionId==o.revisionId&&sessionEpoch==o.sessionEpoch&&manifestSha256==o.manifestSha256;
}
QByteArray encodeRuntimeBundleMessage(const RuntimeBundleMessage &m) {
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"),sha("^[0-9a-f]{64}$");
    const auto &c=m.identity;
    for(const auto &v:{c.projectId,c.nodeId,c.instanceId,c.publicationId,c.revisionId})if(!id.match(v).hasMatch())return {};
    if(!c.sessionEpoch||!sha.match(QString::fromLatin1(c.manifestSha256)).hasMatch())return {};
    QJsonObject o{{"protocolVersion","1"},{"schemaVersion",1},{"projectId",c.projectId},{"nodeId",c.nodeId},
        {"instanceId",c.instanceId},{"publicationId",c.publicationId},{"configRevision",c.revisionId},
        {"sessionEpoch",QString::number(c.sessionEpoch)},{"modelSha256",QString::fromLatin1(c.manifestSha256)}};
    if(m.kind==RuntimeBundleMessageKind::Begin) {
        const auto bytes=encodeRuntimeBundleManifest(m.manifest);
        if(bytes.isEmpty()||m.manifest.projectId!=c.projectId||m.manifest.nodeId!=c.nodeId||m.manifest.revisionId!=c.revisionId
            ||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=c.manifestSha256
            ||!id.match(m.initiatedBy).hasMatch()||(!m.expectedActualRevision.isEmpty()&&!id.match(m.expectedActualRevision).hasMatch())
            ||m.requiredCapabilities.size()>32||!m.requiredCapabilities.contains("runtimeBundleV1")
            ||!m.requiredCapabilities.contains("partitionedPointStreamV1")
            ||(m.manifest.schemaVersion==2&&!m.requiredCapabilities.contains("pointSnapshotCompactV2")))return {};
        auto caps=m.requiredCapabilities.values();std::sort(caps.begin(),caps.end());QJsonArray required;
        for(const auto &cap:caps){if(!id.match(cap).hasMatch())return {};required.append(cap);}
        o["messageType"]="PrepareRuntimeBundle";o["manifest"]=QJsonDocument::fromJson(bytes).object();
        o["expectedActualRevision"]=m.expectedActualRevision.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(m.expectedActualRevision);
        o["initiatedBy"]=m.initiatedBy;o["requiredCapabilities"]=required;
    } else if(m.kind==RuntimeBundleMessageKind::Block) {
        if(m.blockIndex<0||m.blockIndex>=RuntimeBundleLimits::Blocks||m.block.isEmpty()||m.block.size()>RuntimeBundleLimits::BlockBytes)return {};
        o["messageType"]="RuntimeBundleBlock";o["blockIndex"]=int(m.blockIndex);o["blockBase64"]=QString::fromLatin1(m.block.toBase64());
    } else if(m.kind==RuntimeBundleMessageKind::Ack) {
        if(m.blockIndex< -1||m.blockIndex>=RuntimeBundleLimits::Blocks||!sha.match(QString::fromLatin1(m.ackSha256)).hasMatch())return {};
        o["messageType"]="RuntimeBundleAck";o["blockIndex"]=int(m.blockIndex);o["blockSha256"]=QString::fromLatin1(m.ackSha256);
    } else return {};
    const auto bytes=QJsonDocument(o).toJson(QJsonDocument::Compact);
    return bytes.size()+4<=RuntimePartitionLimits::FrameBytes?bytes:QByteArray{};
}
std::optional<RuntimeBundleMessage> decodeRuntimeBundleMessage(QByteArrayView bytes) {
    if(bytes.isEmpty()||bytes.size()+4>RuntimePartitionLimits::FrameBytes)return std::nullopt;
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();RuntimeBundleMessage m;
    auto &c=m.identity;c.projectId=o["projectId"].toString();c.nodeId=o["nodeId"].toString();c.instanceId=o["instanceId"].toString();
    c.publicationId=o["publicationId"].toString();c.revisionId=o["configRevision"].toString();c.sessionEpoch=o["sessionEpoch"].toString().toULongLong();c.manifestSha256=o["modelSha256"].toString().toLatin1();
    const auto kind=o["messageType"].toString();
    if(kind=="PrepareRuntimeBundle") {
        const auto manifest=decodeRuntimeBundleManifest(QJsonDocument(o["manifest"].toObject()).toJson(QJsonDocument::Compact));if(!manifest)return std::nullopt;
        m.manifest=*manifest;m.expectedActualRevision=o["expectedActualRevision"].toString();m.initiatedBy=o["initiatedBy"].toString();
        for(const auto &cap:o["requiredCapabilities"].toArray())m.requiredCapabilities.insert(cap.toString());
    } else if(kind=="RuntimeBundleBlock") {
        m.kind=RuntimeBundleMessageKind::Block;m.blockIndex=o["blockIndex"].toInt(-2);
        m.block=QByteArray::fromBase64(o["blockBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    } else if(kind=="RuntimeBundleAck") {
        m.kind=RuntimeBundleMessageKind::Ack;m.blockIndex=o["blockIndex"].toInt(-2);m.ackSha256=o["blockSha256"].toString().toLatin1();
    } else return std::nullopt;
    if(encodeRuntimeBundleMessage(m)!=bytes)return std::nullopt;return m;
}
qsizetype runtimeBundleBlockFrameBytes(const RuntimeTransferIdentity &identity, qsizetype index,
                                      qsizetype blockBytes) {
    if(blockBytes<=0||blockBytes>RuntimeBundleLimits::BlockBytes)return -1;
    RuntimeBundleMessage probe;probe.kind=RuntimeBundleMessageKind::Block;
    probe.identity=identity;probe.blockIndex=index;probe.block=QByteArray(1,'x');
    const auto encoded=encodeRuntimeBundleMessage(probe);
    if(encoded.isEmpty())return -1;
    // The probe contains four base64 bytes and the frame prefix is four
    // bytes, so they cancel. Base64 uses no characters escaped by JSON.
    const auto total=encoded.size()+4*((blockBytes+2)/3);
    return total<=RuntimePartitionLimits::FrameBytes?total:-1;
}
}
