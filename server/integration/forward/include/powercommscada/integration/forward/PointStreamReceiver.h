#pragma once

#include "powercommscada/integration/forward/PointBatchApplier.h"

#include <QByteArrayView>

namespace powercommscada::integration::forward_ {

/// 单个已认证会话、单个已发布点值流的接收状态。调用方在同一线程串行调用，
/// 并从 SCADA 已发布配置注入归属表。断线后旧值只允许作为陈旧读视图。
class PointStreamReceiver final
{
public:
    enum class Outcome { SnapshotInstalled, BatchApplied, EvidenceApplied, Duplicate,
                         AwaitingSnapshot, ResyncRequired, Rejected };

    explicit PointStreamReceiver(QHash<QString, TrustedSnapshotBinding> bindings,
        std::shared_ptr<realtime::PointPartitionStore> partition = {});
    Outcome receive(QByteArrayView payload, const ForwardSessionGuard &session,
                    QString *error = nullptr,
                    realtime::PointPartitionBatch *applied = nullptr,
                    realtime::PointEvidenceBatch *evidence = nullptr,
                    const realtime::PointPartitionStore::EvidenceAdmission &admission = {});
    void disconnect();
    bool displayOnly() const { return bool(m_displayPartition); }
    realtime::PointPartitionView readView() const;
    std::shared_ptr<const realtime::PointPartitionSnapshot> readSnapshot() const;

private:
    QHash<QString, TrustedSnapshotBinding> m_bindings;
    PointSnapshotStaging m_staging;
    PointSnapshotCursor m_cursor;
    bool m_hasCursor = false;
    std::shared_ptr<realtime::PointPartitionStore> m_partition;
    std::shared_ptr<realtime::PointPartitionStore> m_displayPartition;
    PointBatchSequenceGate m_gate;
};

}  // namespace powercommscada::integration::forward_
