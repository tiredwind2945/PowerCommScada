#pragma once

#include "powercommscada/integration/forward/PointBatchApplier.h"

#include <QByteArrayView>
#include <QQueue>

namespace powercommscada::integration::forward_ {

namespace wire { class ParsedFrame; }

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
    friend class ForwardTlsSession;
    Outcome receiveFrame(const wire::ParsedFrame &frame, const ForwardSessionGuard &session, QString *error,
                         realtime::PointPartitionBatch *applied, realtime::PointEvidenceBatch *evidence,
                         const realtime::PointPartitionStore::EvidenceAdmission &admission);
    Outcome beginSnapshot(const wire::ParsedFrame &frame, const ForwardSessionGuard &session, QString *error);
    bool applyPreview(const wire::ParsedFrame &, const ForwardSessionGuard &, realtime::PointPartitionBatch *);
    realtime::PointPartitionView previewView() const;
    bool previewing() const { return bool(m_preview); }
    struct HandoffPreview {
        std::shared_ptr<realtime::PointPartitionStore> partition;
        PointBatchSequenceGate gate;
        QQueue<QByteArray> digests;
        int updates = 0, batches = 0;
    };
    std::unique_ptr<HandoffPreview> m_preview;
    // An online window is opened by the receiver only after admitting the
    // exact preceding business batch. It cannot be opened by a preview frame.
    enum class PreviewWindow { Closed, Handoff, DeferredAck };
    PreviewWindow m_previewWindow = PreviewWindow::Closed;
    bool allowDeferredPreview(const ForwardWelcome &welcome);
    enum class RecoveryDisplay { Eligible, Disabled, Receiving, Showing, Switching, Complete };
    RecoveryDisplay m_recovery = RecoveryDisplay::Eligible;
    QHash<QString, TrustedSnapshotBinding> m_bindings;
    PointSnapshotStaging m_staging;
    PointSnapshotCursor m_cursor;
    bool m_hasCursor = false;
    std::shared_ptr<realtime::PointPartitionStore> m_partition;
    std::shared_ptr<realtime::PointPartitionStore> m_displayPartition;
    PointBatchSequenceGate m_gate;
};

}  // namespace powercommscada::integration::forward_
