#pragma once

#include "powercommscada/history/HistorySample.h"

#include <QVector>

namespace powercommscada::history {

enum class TrendReductionOutcome { Reduced, InvalidInput, InsufficientBudget };

/// 对已按接收时间排序的单点原始样本选择代表项。保留首尾、每个连续质量/来源
/// 区间的浮点极值及区间两侧、剩余预算分桶的局部峰谷；离散值变化也保留两侧。
/// 预算不足则不输出不完整摘要。
class HistoryTrendReducer final
{
public:
    static constexpr qsizetype MaximumInputSamples = 999;
    static constexpr qsizetype MaximumOutputSamples = 200;

    static TrendReductionOutcome select(const QVector<HistorySample> &samples,
                                        qsizetype maximumOutput,
                                        QVector<qsizetype> *indices);
};

}  // namespace powercommscada::history
