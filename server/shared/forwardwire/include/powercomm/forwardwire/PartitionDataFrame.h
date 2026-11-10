#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <optional>

namespace PowerComm::ForwardWire {

// The payload is an independently validated point-stream message. This
// envelope never creates a partition; the receiver must look up the identity
// in an already-published plan before accepting it.
struct PartitionDataIdentity {
    QString projectId, revisionId, nodeId, instanceId, partitionId;
    QByteArray planSha256;
    quint64 sessionEpoch = 0, incarnation = 0;
    bool operator==(const PartitionDataIdentity &) const;
};
enum class PartitionDataKind {
    SnapshotBegin, SnapshotChunk, SnapshotCursor, SnapshotEnd, Delta,
    SnapshotAck, DeltaAck, SyncBarrier, SyncBarrierAck, Resync, ResyncAck, SnapshotProgressAck
};
struct PartitionDataFrame {
    PartitionDataIdentity identity;
    PartitionDataKind kind = PartitionDataKind::SnapshotBegin;
    // Snapshot boundary / first delta / next expected sequence as applicable.
    quint64 sequence = 0;
    QByteArray payload;
    // Required for a synchronization barrier and its acknowledgement.
    QString streamId, snapshotId;
    // SHA-256 of the accepted snapshot end or delta, hex encoded. ACK means
    // in-memory application only; it is not a durable-history receipt.
    QByteArray receiptSha256;
};
struct PartitionDataFrameLimits {
    static constexpr qsizetype PayloadBytes = 700 * 1024;
    static constexpr qsizetype CompleteFrameBytes = 1024 * 1024;
};

QByteArray encodePartitionDataFrame(const PartitionDataFrame &);
// Reads only the bounded routing prefix. The result is not authorization and
// the worker must compare it with the authenticated, fully decoded frame.
std::optional<QString> peekPartitionDataFramePartition(QByteArrayView);
std::optional<PartitionDataFrame> decodePartitionDataFrame(QByteArrayView);
}
