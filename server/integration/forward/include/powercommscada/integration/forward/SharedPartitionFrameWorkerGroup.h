#pragma once
#include "powercommscada/integration/forward/PartitionFrameWorkerGroup.h"

namespace powercommscada::integration::forward_ {
// All pipeline byte limits are checked together. The total includes maximum
// raw queue/result credits, staged snapshots, writer credits, and fixed
// per-node decode/control headroom. Immutable published Stores are separate.
struct SharedPartitionFrameBudget {
    int decoderWorkers = 4;
    qsizetype maximumNodes = 16;
    qsizetype globalRawItems = 4096;
    qsizetype globalRawBytes = 256 * 1024 * 1024;
    qsizetype nodeTotalBytes = 224 * 1024 * 1024;
    qsizetype globalTotalBytes = qsizetype(1792) * 1024 * 1024;
    PartitionFrameWorkerBudget raw;
    PartitionFrameBudget staging;
    realtime::GlobalPartitionWriterBudget writers;
    bool valid() const;
    // Version 2 snapshots can contain the full supported point model in one
    // partition. Credits remain bounded for every configured node.
    static SharedPartitionFrameBudget extendedSnapshots(qsizetype maximumNodes = 16);
};
struct SharedPartitionFrameResult {
    QString nodeId;
    PartitionFrameWorkerResult value;
};
struct SharedPartitionFrameStatus {
    qsizetype nodes=0,items=0,bytes=0,completed=0;
    quint64 rejected=0;
};
// Fixed central decoder/writer threads. Only one realtime project route per
// node is accepted; ambiguous ownership must be rejected before activation.
// Registration receives the frozen plan; no frame can add a route. Disabled
// until explicitly installed by a future trusted publication composition.
class SharedPartitionFrameWorkerGroup final {
public:
    explicit SharedPartitionFrameWorkerGroup(SharedPartitionFrameBudget = {});
    ~SharedPartitionFrameWorkerGroup();
    bool valid() const;
    bool registerRoute(PowerComm::ForwardWire::RuntimePartitionPlan,
        QHash<QString, TrustedSnapshotBinding>, realtime::PartitionWriterRoute,
        std::shared_ptr<realtime::PartitionedPointStore>, PartitionFrameReceiver::DeltaConsumer = {}, PartitionFrameReceiver::BoundaryConsumer = {});
    PartitionFrameSubmission submit(const PartitionFrameSessionSnapshot &, QByteArray);
    QVector<SharedPartitionFrameResult> takeResults(qsizetype maximum=128);
    SharedPartitionFrameStatus status() const;
    bool isCurrentRoute(QStringView nodeId, quint64 version) const;
    // Fence immediately on disconnect/revocation. Old credits remain charged
    // until callers drain results; stale acknowledgements are suppressed.
    void fenceNode(QStringView nodeId);
    // A replacement session may reuse the same immutable route and stale
    // values only after every prior frame and result has drained. Returns
    // false while draining, so the caller closes and retries the session.
    bool prepareRouteForSession(QStringView nodeId);
    // After fencing, retire only when all work/results and controls have
    // drained. Registration of this node then requires a higher route version
    // and a distinct Store with a newly authenticated session.
    bool retireFencedRoute(QStringView nodeId);
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
