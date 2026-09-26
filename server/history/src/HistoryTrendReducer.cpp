#include "powercommscada/history/HistoryTrendReducer.h"

#include <QSet>

#include <algorithm>
#include <cmath>
#include <optional>
#include <variant>

namespace powercommscada::history {
namespace {

bool before(realtime::UtcInstant left, realtime::UtcInstant right)
{
    return left.seconds < right.seconds
        || (left.seconds == right.seconds && left.nanos < right.nanos);
}

bool sameQuality(const realtime::Quality &left, const realtime::Quality &right)
{
    if (left.validity != right.validity || left.freshness != right.freshness
        || left.test != right.test || left.substituted != right.substituted
        || left.raw.has_value() != right.raw.has_value()) return false;
    return !left.raw || (left.raw->protocol == right.raw->protocol
                         && left.raw->bits == right.raw->bits);
}

bool sameDiscreteValue(const realtime::TypedValue &left,
                       const realtime::TypedValue &right)
{
    if (left.index() != right.index()) return false;
    switch (left.index()) {
    case 0: return std::get<bool>(left) == std::get<bool>(right);
    case 1: return std::get<realtime::DoublePointState>(left)
        == std::get<realtime::DoublePointState>(right);
    case 2: return std::get<qint64>(left) == std::get<qint64>(right);
    case 3: return std::get<quint64>(left) == std::get<quint64>(right);
    case 4: return true; // 浮点变化由本区间极值表示。
    case 5: {
        const auto &a = std::get<realtime::DecimalValue>(left);
        const auto &b = std::get<realtime::DecimalValue>(right);
        return a.coefficient == b.coefficient && a.scale == b.scale;
    }
    case 6: return std::get<realtime::EnumerationValue>(left).code
        == std::get<realtime::EnumerationValue>(right).code;
    case 7: return std::get<QString>(left) == std::get<QString>(right);
    default: return false;
    }
}

bool boundary(const HistorySample &left, const HistorySample &right)
{
    return !sameQuality(left.point.quality, right.point.quality)
        || left.identity.nodeId != right.identity.nodeId
        || left.identity.instanceId != right.identity.instanceId
        || left.identity.streamId != right.identity.streamId
        || left.identity.configRevision != right.identity.configRevision
        || left.point.bindingId != right.point.bindingId
        || left.point.channelId != right.point.channelId
        || left.point.sourceGeneration != right.point.sourceGeneration
        || !sameDiscreteValue(left.point.value, right.point.value);
}

}  // namespace

TrendReductionOutcome HistoryTrendReducer::select(
    const QVector<HistorySample> &samples, qsizetype maximumOutput,
    QVector<qsizetype> *indices)
{
    if (!indices) return TrendReductionOutcome::InvalidInput;
    indices->clear();
    if (maximumOutput < 1 || maximumOutput > MaximumOutputSamples
        || samples.size() > MaximumInputSamples)
        return TrendReductionOutcome::InvalidInput;
    if (samples.isEmpty()) return TrendReductionOutcome::Reduced;
    const auto &first = samples.first();
    QSet<qsizetype> mandatory{0, samples.size() - 1};
    QVector<qsizetype> runStarts{0};
    for (qsizetype i = 0; i < samples.size(); ++i) {
        const auto &sample = samples.at(i);
        if (sample.identity.projectId != first.identity.projectId
            || sample.point.pointId != first.point.pointId
            || sample.point.receivedTime.nanos >= 1000000000
            || (std::holds_alternative<double>(sample.point.value)
                && !std::isfinite(std::get<double>(sample.point.value))))
            return TrendReductionOutcome::InvalidInput;
        if (i == 0) continue;
        const auto &previous = samples.at(i - 1);
        if (before(sample.point.receivedTime, previous.point.receivedTime))
            return TrendReductionOutcome::InvalidInput;
        if (boundary(previous, sample)) {
            mandatory.insert(i - 1);
            mandatory.insert(i);
            runStarts.push_back(i);
        }
    }
    runStarts.push_back(samples.size());
    for (qsizetype run = 0; run + 1 < runStarts.size(); ++run) {
        const qsizetype begin = runStarts.at(run);
        const qsizetype end = runStarts.at(run + 1);
        if (!std::holds_alternative<double>(samples.at(begin).point.value)) continue;
        qsizetype minimum = begin;
        qsizetype maximum = begin;
        for (qsizetype i = begin + 1; i < end; ++i) {
            const double value = std::get<double>(samples.at(i).point.value);
            if (value < std::get<double>(samples.at(minimum).point.value)) minimum = i;
            if (value > std::get<double>(samples.at(maximum).point.value)) maximum = i;
        }
        mandatory.insert(minimum);
        mandatory.insert(maximum);
    }
    if (mandatory.size() > maximumOutput)
        return TrendReductionOutcome::InsufficientBudget;
    // 用剩余预算覆盖局部峰谷，避免只保留全窗极值而漏掉其他短时尖峰。
    const qsizetype bucketCount = std::min(samples.size(),
        (maximumOutput - mandatory.size()) / 2);
    for (qsizetype bucket = 0; bucket < bucketCount; ++bucket) {
        const qsizetype begin = bucket * samples.size() / bucketCount;
        const qsizetype end = (bucket + 1) * samples.size() / bucketCount;
        std::optional<qsizetype> minimum;
        std::optional<qsizetype> maximum;
        for (qsizetype i = begin; i < end; ++i) {
            if (!std::holds_alternative<double>(samples.at(i).point.value)) continue;
            const double value = std::get<double>(samples.at(i).point.value);
            if (!minimum || value < std::get<double>(samples.at(*minimum).point.value))
                minimum = i;
            if (!maximum || value > std::get<double>(samples.at(*maximum).point.value))
                maximum = i;
        }
        if (minimum) mandatory.insert(*minimum);
        if (maximum) mandatory.insert(*maximum);
    }
    QVector<qsizetype> remaining;
    remaining.reserve(samples.size() - mandatory.size());
    for (qsizetype i = 0; i < samples.size(); ++i)
        if (!mandatory.contains(i)) remaining.push_back(i);
    const qsizetype freeSlots = std::min(maximumOutput - mandatory.size(),
                                       remaining.size());
    for (qsizetype slot = 0; slot < freeSlots; ++slot) {
        const qsizetype rank = (slot + 1) * (remaining.size() + 1) / (freeSlots + 1);
        mandatory.insert(remaining.at(rank - 1));
    }
    indices->reserve(mandatory.size());
    for (qsizetype i = 0; i < samples.size(); ++i)
        if (mandatory.contains(i)) indices->push_back(i);
    return TrendReductionOutcome::Reduced;
}

}  // namespace powercommscada::history
