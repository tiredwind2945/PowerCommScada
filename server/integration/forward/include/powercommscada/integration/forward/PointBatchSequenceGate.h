#pragma once

#include "powercommscada/integration/forward/PointUpdateBatch.h"

#include <QHash>

namespace powercommscada::integration::forward_ {

struct PointStreamIdentity
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    QString configRevision;
    QString streamId;
};

enum class PointBatchGateOutcome
{
    Accepted,
    Duplicate,
    AwaitingSnapshot,
    ContextMismatch,
    ResyncRequired,
    CapacityExceeded,
};

/// 一条已认证、已核准配置的点值流的内存校验器。调用方必须先从可信快照
/// 设置下一个期望序号和来源代次，再提交解码后的批次。结果为 Accepted 前
/// 不得向实时库应用该批次；本对象不负责身份认证、持久确认或网络重连。
class PointBatchSequenceGate final
{
public:
    static constexpr qsizetype MaximumSourceBindings = 100000;

    bool establishFromSnapshot(
        PointStreamIdentity identity, quint64 nextSequence,
        QHash<QString, quint64> sourceGenerations);
    PointBatchGateOutcome inspect(const PointUpdateBatch &batch);
    void clear();

    bool isAwaitingResync() const { return m_resyncRequired; }
    quint64 nextSequence() const { return m_nextSequence; }

private:
    PointStreamIdentity m_identity;
    QHash<QString, quint64> m_sourceGenerations;
    quint64 m_nextSequence = 0;
    bool m_initialized = false;
    bool m_resyncRequired = false;
    bool m_exhausted = false;
};

}  // namespace powercommscada::integration::forward_
