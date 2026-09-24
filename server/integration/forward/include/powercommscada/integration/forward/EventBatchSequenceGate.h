#pragma once

#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/integration/forward/PointBatchSequenceGate.h"

#include <QHash>
#include <QVector>

namespace powercommscada::integration::forward_ {

enum class EventReceivePhase { Recovering, Live };

/// 由可信且可恢复的事件消费检查点建立；快照点值不能充当事件检查点。
/// AcceptedCandidate 的 proposedCheckpoint 只在原始事件与去重记录提交后安装；
/// ResyncRequired/CapacityExceeded 的 gapLocked 应立即装入受信接收状态。
struct EventSequenceCheckpoint
{
    PointStreamIdentity identity;
    quint64 nextSequence = 0;
    QHash<QString, quint64> sourceGenerations;
    bool gapLocked = false;
    bool sequenceExhausted = false;
};

enum class EventBatchGateOutcome
{
    AcceptedCandidate,
    HistoricalLookupRequired,
    ContextMismatch,
    ResyncRequired,
    CapacityExceeded,
    InvalidCheckpoint,
};

struct EventBatchGateDecision
{
    EventBatchGateOutcome outcome = EventBatchGateOutcome::InvalidCheckpoint;
    EventSequenceCheckpoint proposedCheckpoint;
    /// 与 batch.events 一一对应。true 表示仅可进入隔离历史路径；
    /// false 仍须通过规则版本、权限、质量及恢复阶段的后续校验。
    QVector<bool> historicalOnly;
};

/// 对已解码、已认证的事件批次做纯连续性判定。不执行持久去重、确认或动作。
class EventBatchSequenceGate
{
public:
    static constexpr qsizetype MaximumSourceKeys = 4096;

    static EventBatchGateDecision inspect(
        const EventSequenceCheckpoint &trustedCheckpoint,
        const EventBatch &batch, EventReceivePhase phase);
};

}  // namespace powercommscada::integration::forward_
