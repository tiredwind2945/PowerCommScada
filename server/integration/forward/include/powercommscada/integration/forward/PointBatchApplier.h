#pragma once

#include "powercommscada/integration/forward/PointSnapshotInstaller.h"

namespace powercommscada::integration::forward_ {

enum class PointBatchApplyOutcome
{
    Applied,
    Duplicate,
    AwaitingSnapshot,
    Rejected,
    ResyncRequired,
};

/// 单流、串行调用的内存增量接收适配。先由已认证会话和闸门验证，
/// 再以整批替换实时分区版本；只有分区写入成功才推进闸门。
/// 网络线程、持久检查点和订阅通知由上层编排，不能据此发送持久 DataAck。
class PointBatchApplier final
{
public:
    static PointBatchApplyOutcome apply(
        QByteArrayView payload, const ForwardSessionGuard &session,
        const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
        realtime::PointPartitionStore *partition,
        PointBatchSequenceGate *sequenceGate,
        QString *error = nullptr,
        realtime::PointPartitionBatch *applied = nullptr);
};

}  // namespace powercommscada::integration::forward_
