#pragma once

#include "powercommscada/integration/forward/PointSnapshotStaging.h"
#include "powercommscada/realtime/GlobalPartitionWriterPool.h"
#include <powercomm/forwardwire/PartitionDataFrame.h>
#include <memory>
#include <functional>

namespace powercommscada::integration::forward_ {

struct PartitionFrameBudget {
    qsizetype partitionBytes = 16 * 1024 * 1024;
    qsizetype nodeBytes = 64 * 1024 * 1024;
    qint64 snapshotTimeoutMs = 30000;
    bool valid() const;
};
struct PartitionFrameResult {
    enum class Outcome { Accepted, Pending, Duplicate, ResyncRequired, Rejected, ConsumerRetry, ConsumerFailed };
    Outcome outcome = Outcome::Rejected;
    // For ResyncRequired this may contain the authoritative ResyncAck, not
    // a data acceptance; no response means the session must be re-established.
    std::optional<PowerComm::ForwardWire::PartitionDataFrame> ack;
    std::optional<quint64> writerTicket;
};

// Construct on the TLS/session owner thread after authentication. It owns an
// implicit-sharing value copy and must be enqueued with bounded credits; a
// worker never reads the mutable session guard owned by the TLS thread.
class PartitionFrameSessionSnapshot final {
public:
    explicit PartitionFrameSessionSnapshot(const ForwardSessionGuard &guard) : m_guard(guard) {}
    const ForwardWelcome *welcome() const { return m_guard.welcome(); }
    bool allows(const PointStreamIdentity &identity) const { return m_guard.allowsPointStream(identity); }
private:
    friend class PartitionFrameReceiver;
    ForwardSessionGuard m_guard;
};

// A single authenticated node/revision route. Construction receives only the
// frozen publication plan and bindings. Calls must be serialized on an owned
// worker, never on the TLS event thread. The caller performs bounded admission
// before invoking receive(), routes global writer completions to completed(),
// and rechecks current authorization/session immediately before emitting ACK.
// This component is inert until explicitly assembled by the host.
class PartitionFrameReceiver final {
public:
    // Owned decoder thread; immutable published policies are captured by the host.
    // False retains the exact batch and its admission credit for bounded retry.
    using DeltaConsumer = std::function<bool(QStringView, const realtime::PointPartitionBatch &)>;
    using BoundaryConsumer = std::function<bool(QStringView, const realtime::PointPartitionSnapshot &)>;
    PartitionFrameReceiver(PowerComm::ForwardWire::RuntimePartitionPlan,
        QHash<QString, TrustedSnapshotBinding>, realtime::PartitionWriterRoute,
        std::shared_ptr<realtime::PartitionedPointStore>, realtime::GlobalPartitionWriterPool &,
        PartitionFrameBudget = {}, DeltaConsumer = {}, BoundaryConsumer = {});
    ~PartitionFrameReceiver();
    bool valid() const;
    PartitionFrameResult receive(const PowerComm::ForwardWire::PartitionDataFrame &,
                                 const PartitionFrameSessionSnapshot &, qint64 monotonicMs);
    PartitionFrameResult completed(const realtime::GlobalPartitionWriteResult &,
                                   const PartitionFrameSessionSnapshot &);
    PartitionFrameResult requestResync(QStringView partitionId, const PartitionFrameSessionSnapshot &, qint64 monotonicMs);
    QVector<PowerComm::ForwardWire::PartitionDataFrame> expire(qint64 monotonicMs);
    qsizetype stagedBytes() const;
    // Decoder-owner scheduling hint only; never grants admission or readiness.
    bool awaitingSynchronization(QStringView partitionId) const;
    // Called only after all prior-session work and results have drained.
    // Retains the trusted binding index while discarding stream state.
    bool resetForNewSession();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::integration::forward_
