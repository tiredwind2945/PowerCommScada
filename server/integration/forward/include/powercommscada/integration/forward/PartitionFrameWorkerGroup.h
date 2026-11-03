#pragma once
#include "powercommscada/integration/forward/PartitionFrameReceiver.h"

namespace powercommscada::integration::forward_ {
struct PartitionFrameWorkerBudget {
    qsizetype partitionItems = 8, nodeItems = 512;
    qsizetype partitionBytes = 8 * 1024 * 1024, nodeBytes = 64 * 1024 * 1024;
    bool valid() const;
};
struct PartitionFrameWorkerResult {
    quint64 ticket = 0;
    QString partitionId;
    PartitionFrameResult result;
    bool nodeProtocolError = false;
    // Protocol failures are asynchronous; these bind the failure to the
    // authenticated session and route that submitted the offending frame.
    quint64 failureSessionEpoch = 0;
    QString failureInstanceId;
    quint64 failureRouteVersion = 0;
};
enum class PartitionFrameSubmitStatus { Accepted, PartitionResyncScheduled, NodeProtocolError, Unavailable };
struct PartitionFrameSubmission { PartitionFrameSubmitStatus status = PartitionFrameSubmitStatus::Unavailable; quint64 ticket = 0; };
struct PartitionFrameWorkerStatus { qsizetype items = 0, bytes = 0, completed = 0; quint64 rejected = 0; };

// Experimental one-route assembly: one decode owner and a private four-owner
// writer pool. It is not a shared multi-node pool and must not be installed as
// the production ingress without replacing that ownership model. No Qt queued
// signals are used. Credits cover queued,
// decoding, writing and uncollected results. The caller polls and performs the
// final current-session/authorization check before sending any response.
class PartitionFrameWorkerGroup final {
public:
    PartitionFrameWorkerGroup(PowerComm::ForwardWire::RuntimePartitionPlan,
        QHash<QString, TrustedSnapshotBinding>, realtime::PartitionWriterRoute,
        std::shared_ptr<realtime::PartitionedPointStore>,
        PartitionFrameWorkerBudget = {}, realtime::GlobalPartitionWriterBudget = {});
    ~PartitionFrameWorkerGroup();
    bool valid() const;
    PartitionFrameSubmission submit(const PartitionFrameSessionSnapshot &, QByteArray frame);
    QVector<PartitionFrameWorkerResult> takeResults(qsizetype maximum = 128);
    PartitionFrameWorkerStatus status() const;
    // Call synchronously on session close or revocation; old queued work is fenced.
    void fence();
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
