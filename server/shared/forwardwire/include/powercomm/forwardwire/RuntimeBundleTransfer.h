#pragma once
#include <powercomm/forwardwire/RuntimeBundle.h>
#include <QSet>
namespace PowerComm::ForwardWire {
struct RuntimeTransferIdentity {
    QString projectId,nodeId,instanceId,publicationId,revisionId;
    quint64 sessionEpoch=0;
    QByteArray manifestSha256;
    bool operator==(const RuntimeTransferIdentity &) const;
};
enum class RuntimeBundleMessageKind { Begin, Block, Ack };
struct RuntimeBundleMessage {
    RuntimeBundleMessageKind kind=RuntimeBundleMessageKind::Begin;
    RuntimeTransferIdentity identity;
    RuntimeBundleManifest manifest;
    QString expectedActualRevision,initiatedBy;
    QSet<QString> requiredCapabilities;
    qsizetype blockIndex=-1;
    QByteArray block,ackSha256;
};
// Includes the transport's four-byte length prefix in the one-MiB budget.
QByteArray encodeRuntimeBundleMessage(const RuntimeBundleMessage &);
std::optional<RuntimeBundleMessage> decodeRuntimeBundleMessage(QByteArrayView);
// Exact encoded block frame length, including the transport prefix, without
// materializing or base64-encoding the block. Returns -1 for invalid input or
// a frame above the protocol limit.
qsizetype runtimeBundleBlockFrameBytes(const RuntimeTransferIdentity &, qsizetype blockIndex,
                                      qsizetype blockBytes);
}
