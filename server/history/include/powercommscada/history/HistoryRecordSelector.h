#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"

#include <QHash>
#include <QVector>

#include <optional>

namespace powercommscada::history {

/// 仅决定已验证实时增量是否形成原始历史候选，不负责写库或生成周期样本。
/// 应按有界数据分区分别实例化；仅收到新观测时才可能触发周期/最长间隔判定。
enum class HistoryInputSource { Realtime, Events };

/// Both SCADA businesses count explicitly selected history policies. This is
/// a configuration budget, not an ingest-rate or query limit.
inline constexpr qsizetype MaximumHistoryPoints = 50000;
inline constexpr qsizetype MaximumHistorySelectionChanges = 2 * MaximumHistoryPoints;
inline constexpr qsizetype MaximumHistorySelectionWriteBytes = 32 * 1024 * 1024;
inline bool historyRecordingSupported(qsizetype publishedPointCount)
{ return publishedPointCount <= MaximumHistoryPoints; }

struct HistoryRecordPolicy
{
    bool onValueChange = true;
    bool onQualityChange = true;
    std::optional<quint64> periodicMillis;
    std::optional<quint64> maximumGapMillis;
    // 只应用于 float64；整数、累计量和其他类型保持精确比较。
    double floatDeadband = 0.0;
    HistoryInputSource inputSource = HistoryInputSource::Realtime;

    bool operator==(const HistoryRecordPolicy &other) const
    {
        return onValueChange == other.onValueChange
            && onQualityChange == other.onQualityChange
            && periodicMillis == other.periodicMillis
            && maximumGapMillis == other.maximumGapMillis
            && floatDeadband == other.floatDeadband
            && inputSource == other.inputSource;
    }
    bool operator!=(const HistoryRecordPolicy &other) const
    { return !(*this == other); }
};

bool validateHistoryRecordPolicy(const HistoryRecordPolicy &policy);
bool historyRecordRequired(const realtime::PointState &previous,
                           const realtime::PointState &point,
                           const HistoryRecordPolicy &policy);

enum class HistoryRecordDecision {
    Record,
    Skip,
    DuplicateOrOld,
    Invalid,
    CapacityExceeded,
};

struct HistoryRecordBatchSelection
{
    HistoryRecordDecision decision = HistoryRecordDecision::Invalid;
    QVector<qsizetype> recordIndices;
};

class HistoryRecordSelector final
{
public:
    static constexpr qsizetype MaximumTrackedPoints = 4096;
    static constexpr qsizetype MaximumConfiguredTrackedPoints = MaximumHistoryPoints;
    static constexpr quint64 MaximumIntervalMillis = 30ULL * 24 * 60 * 60 * 1000;

    explicit HistoryRecordSelector(qsizetype maximumTrackedPoints = MaximumTrackedPoints)
        : m_maximumTrackedPoints(maximumTrackedPoints > 0 && maximumTrackedPoints <= MaximumConfiguredTrackedPoints
                                     ? maximumTrackedPoints : 0) {}

    // 单点状态变更；仅对候选副本调用，不能先于历史事务提交安装到运行状态。
    HistoryRecordDecision observe(
        const realtime::PointPartitionIdentity &identity,
        quint64 sequence, const realtime::PointState &point,
        const HistoryRecordPolicy &policy);
    // 输出待提交的候选状态；持久写入成功后调用者才可用它替换当前状态。
    // 任一点无效/容量耗尽均不输出候选；未配置策略的点不参与记录。
    HistoryRecordBatchSelection prepareBatch(
        const realtime::PointPartitionBatch &batch,
        const QHash<QString, HistoryRecordPolicy> &policies,
        HistoryRecordSelector *prepared) const;
    qsizetype trackedPoints() const { return m_states.size(); }
    void clear() { m_states.clear(); }

private:
    struct State {
        realtime::PointPartitionIdentity identity;
        quint64 observedSequence = 0;
        realtime::PointState recordedPoint;
    };
    using States = QHash<QString, State>;
    struct Pending {
        States states;
        qsizetype newPoints = 0;
    };
    friend class HistoryBatchProcessor;
    HistoryRecordDecision observeInto(States &states, const States *baseline, qsizetype *newPoints,
        const realtime::PointPartitionIdentity &, quint64, const realtime::PointState &,
        const HistoryRecordPolicy &) const;
    HistoryRecordBatchSelection stageBatch(const realtime::PointPartitionBatch &,
        const QHash<QString, HistoryRecordPolicy> &, Pending &) const;
    void apply(Pending &&);
    States m_states;
    qsizetype m_maximumTrackedPoints;
};

}  // namespace powercommscada::history
