#pragma once

#include "powercommscada/history/HistorySample.h"

#include <QVector>

namespace powercommscada::history {

struct HistoryAggregateSegment {
    quint64 count = 0;
    bool numeric = false;
    std::optional<HistorySample> minimum, maximum;
    QVector<HistorySample> representatives; // first/min/max/last, in original order
};
struct HistoryAggregateBucket {
    realtime::UtcInstant from, through;
    quint64 count = 0;
    QVector<HistoryAggregateSegment> segments;
};
enum class TrendReductionOutcome { Reduced, InvalidInput, InsufficientBudget };

/// 对已按接收时间排序的单点原始样本选择代表项。保留首尾、每个连续质量/来源
/// 区间的浮点极值及区间两侧、剩余预算分桶的局部峰谷；离散值变化也保留两侧。
/// 预算不足则不输出不完整摘要。
class HistoryTrendReducer final
{
public:
    static constexpr qsizetype MaximumInputSamples = 999;
    static constexpr qsizetype MaximumOutputSamples = 200;

    static constexpr quint32 MaximumAggregateWindowSeconds = 3650U * 86400U;
    static constexpr quint32 MaximumAggregateBucketSeconds = 31U * 86400U;
    static constexpr qsizetype MaximumAggregateInputSamples = 32000;
    static constexpr qsizetype MaximumAggregateBuckets = 512;
    static constexpr qsizetype MaximumAggregateSegments = 1024;
    static TrendReductionOutcome aggregate(const QVector<HistorySample> &samples,
        realtime::UtcInstant from, realtime::UtcInstant through, quint32 bucketSeconds,
        quint32 maximumGapSeconds, QVector<HistoryAggregateBucket> *buckets);

    static TrendReductionOutcome select(const QVector<HistorySample> &samples,
                                        qsizetype maximumOutput,
                                        QVector<qsizetype> *indices);
};

}  // namespace powercommscada::history
