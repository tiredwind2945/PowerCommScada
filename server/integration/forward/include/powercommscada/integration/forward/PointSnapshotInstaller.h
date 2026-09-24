#pragma once

#include "powercommscada/integration/forward/PointSnapshotStaging.h"
#include "powercommscada/realtime/PointPartitionStore.h"

namespace powercommscada::integration::forward_ {

/// 把经隔离校验的 Forward 映像转换为实时领域快照。调用方必须串行化本流的
/// 安装与增量处理，并从当前已认证会话/已发布配置传入 Welcome 和归属表。
/// 成功时先替换整份分区快照，再启用对应的内存序号闸门；失败不改变旧状态。
/// 尚不提供数据库检查点或跨进程恢复承诺。
class PointSnapshotInstaller final
{
public:
    static bool install(PointSnapshotImage image,
                        const ForwardWelcome &currentWelcome,
                        const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
                        realtime::PointPartitionStore *partition,
                        PointBatchSequenceGate *sequenceGate,
                        QString *error = nullptr);
};

}  // namespace powercommscada::integration::forward_
