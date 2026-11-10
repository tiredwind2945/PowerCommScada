#include <powercomm/forwardwire/PartitionDataFrame.h>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace PowerComm::ForwardWire {
namespace {
QString kindName(PartitionDataKind k) {
    switch (k) {
    case PartitionDataKind::SnapshotBegin: return "snapshotBegin";
    case PartitionDataKind::SnapshotChunk: return "snapshotChunk";
    case PartitionDataKind::SnapshotCursor: return "snapshotCursor";
    case PartitionDataKind::SnapshotEnd: return "snapshotEnd";
    case PartitionDataKind::Delta: return "delta";
    case PartitionDataKind::SnapshotAck: return "snapshotAck";
    case PartitionDataKind::SnapshotProgressAck: return "snapshotProgressAck";
    case PartitionDataKind::DeltaAck: return "deltaAck";
    case PartitionDataKind::SyncBarrier: return "syncBarrier";
    case PartitionDataKind::SyncBarrierAck: return "syncBarrierAck";
    case PartitionDataKind::Resync: return "resync";
    case PartitionDataKind::ResyncAck: return "resyncAck";
    }
    return {};
}
std::optional<PartitionDataKind> parseKind(const QString &s) {
    for (const auto k : {PartitionDataKind::SnapshotBegin, PartitionDataKind::SnapshotChunk,
            PartitionDataKind::SnapshotCursor, PartitionDataKind::SnapshotEnd, PartitionDataKind::Delta,
            PartitionDataKind::SnapshotAck, PartitionDataKind::DeltaAck, PartitionDataKind::SyncBarrier,
            PartitionDataKind::SyncBarrierAck, PartitionDataKind::Resync, PartitionDataKind::ResyncAck,
            PartitionDataKind::SnapshotProgressAck})
        if (s == kindName(k)) return k;
    return std::nullopt;
}
bool id(const QString &value) {
    static const QRegularExpression pattern("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    return pattern.match(value).hasMatch();
}
bool digest(const QByteArray &value) {
    static const QRegularExpression pattern("^[0-9a-f]{64}$");
    return pattern.match(QString::fromLatin1(value)).hasMatch();
}
}
bool PartitionDataIdentity::operator==(const PartitionDataIdentity &o) const {
    return projectId==o.projectId && revisionId==o.revisionId && nodeId==o.nodeId
        && instanceId==o.instanceId && partitionId==o.partitionId && planSha256==o.planSha256
        && sessionEpoch==o.sessionEpoch && incarnation==o.incarnation;
}
QByteArray encodePartitionDataFrame(const PartitionDataFrame &f) {
    const auto &i=f.identity;
    if (!id(i.projectId)||!id(i.revisionId)||!id(i.nodeId)||!id(i.instanceId)||!id(i.partitionId)
        ||!digest(i.planSha256)||!i.sessionEpoch||!i.incarnation||!f.sequence||kindName(f.kind).isEmpty()) return {};
    const bool barrier=f.kind==PartitionDataKind::SyncBarrier||f.kind==PartitionDataKind::SyncBarrierAck;
    const bool ack=f.kind==PartitionDataKind::SnapshotAck||f.kind==PartitionDataKind::SnapshotProgressAck||f.kind==PartitionDataKind::DeltaAck
        ||f.kind==PartitionDataKind::SyncBarrierAck;
    const bool resync=f.kind==PartitionDataKind::Resync||f.kind==PartitionDataKind::ResyncAck;
    if (resync && f.sequence != 1) return {};
    if (barrier ? (!id(f.streamId)||!id(f.snapshotId)) : (!f.streamId.isEmpty()||!f.snapshotId.isEmpty())) return {};
    if (ack ? (!digest(f.receiptSha256)||!f.payload.isEmpty())
            : (resync||barrier) ? (!f.receiptSha256.isEmpty()||!f.payload.isEmpty())
            : (!f.receiptSha256.isEmpty()||f.payload.isEmpty()||f.payload.size()>PartitionDataFrameLimits::PayloadBytes)) return {};
    QJsonObject object{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","PartitionData"},
        {"kind",kindName(f.kind)},{"projectId",i.projectId},{"configRevision",i.revisionId},
        {"nodeId",i.nodeId},{"instanceId",i.instanceId},{"partitionId",i.partitionId},
        {"planSha256",QString::fromLatin1(i.planSha256)},{"sessionEpoch",QString::number(i.sessionEpoch)},
        {"incarnation",QString::number(i.incarnation)},{"sequence",QString::number(f.sequence)}};
    if (barrier) { object.insert("streamId",f.streamId);object.insert("snapshotId",f.snapshotId); }
    if (ack) object.insert("receiptSha256",QString::fromLatin1(f.receiptSha256));
    else if (!resync&&!barrier) object.insert("payloadBase64",QString::fromLatin1(f.payload.toBase64()));
    const auto partition=i.partitionId.toLatin1();
    QByteArray bytes("PDP1",4);
    bytes.append(char(partition.size()));
    bytes.append(partition);
    bytes.append(QJsonDocument(object).toJson(QJsonDocument::Compact));
    return bytes.size()+4<=PartitionDataFrameLimits::CompleteFrameBytes?bytes:QByteArray{};
}
std::optional<QString> peekPartitionDataFramePartition(QByteArrayView bytes) {
    if (bytes.size()<7||bytes.size()+4>PartitionDataFrameLimits::CompleteFrameBytes
        ||bytes.sliced(0,4)!=QByteArrayView("PDP1",4)) return std::nullopt;
    const auto size=quint8(bytes[4]);
    if (!size||size>64||bytes.size()<=5+size) return std::nullopt;
    const auto raw=bytes.sliced(5,size).toByteArray();
    const auto partition=QString::fromLatin1(raw);
    if (!id(partition)||partition.toLatin1()!=raw) return std::nullopt;
    return partition;
}
std::optional<PartitionDataFrame> decodePartitionDataFrame(QByteArrayView bytes) {
    const auto partition=peekPartitionDataFramePartition(bytes);
    if (!partition) return std::nullopt;
    const auto prefixLength=5+quint8(bytes[4]);
    const auto o=QJsonDocument::fromJson(bytes.sliced(prefixLength).toByteArray()).object();
    const auto kind=parseKind(o["kind"].toString());if(!kind)return std::nullopt;
    PartitionDataFrame f;f.kind=*kind;auto &i=f.identity;
    i.projectId=o["projectId"].toString();i.revisionId=o["configRevision"].toString();
    i.nodeId=o["nodeId"].toString();i.instanceId=o["instanceId"].toString();i.partitionId=o["partitionId"].toString();
    i.planSha256=o["planSha256"].toString().toLatin1();i.sessionEpoch=o["sessionEpoch"].toString().toULongLong();
    i.incarnation=o["incarnation"].toString().toULongLong();f.sequence=o["sequence"].toString().toULongLong();
    f.streamId=o["streamId"].toString();f.snapshotId=o["snapshotId"].toString();
    f.receiptSha256=o["receiptSha256"].toString().toLatin1();
    if(o.contains("payloadBase64")) f.payload=QByteArray::fromBase64(o["payloadBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    if(i.partitionId!=*partition||encodePartitionDataFrame(f)!=bytes)return std::nullopt;
    return f;
}
}
