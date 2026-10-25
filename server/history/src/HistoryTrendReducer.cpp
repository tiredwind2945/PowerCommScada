#include "powercommscada/history/HistoryTrendReducer.h"

#include <QSet>
#include <QStringList>
#include <limits>

#include <algorithm>
#include <array>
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
    if(left.calculated.has_value()!=right.calculated.has_value())return true;
    if(left.calculated&&((*left.calculated)["executionId"]!=(*right.calculated)["executionId"]||(*left.calculated)["definitionSha256"]!=(*right.calculated)["definitionSha256"]||(*left.calculated)["errorCode"]!=(*right.calculated)["errorCode"]||(*left.calculated)["dependencies"]!=(*right.calculated)["dependencies"]))return true;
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

namespace {
bool aggregateNumeric(const realtime::TypedValue &value) { return value.index() >= 2 && value.index() <= 5; }
bool aggregateNumericSample(const HistorySample &sample) {return (!sample.calculated||!(*sample.calculated)["value"].isNull())&&aggregateNumeric(sample.point.value);}
int exactNumericCompare(const realtime::TypedValue &a, const realtime::TypedValue &b)
{
    if (a.index() == 2) { auto x=std::get<qint64>(a),y=std::get<qint64>(b); return x<y?-1:x>y?1:0; }
    if (a.index() == 3) { auto x=std::get<quint64>(a),y=std::get<quint64>(b); return x<y?-1:x>y?1:0; }
    if (a.index() == 4) { auto x=std::get<double>(a),y=std::get<double>(b); return x<y?-1:x>y?1:0; }
    const auto x=std::get<realtime::DecimalValue>(a),y=std::get<realtime::DecimalValue>(b);
    if (x.coefficient<0 && y.coefficient>=0) return -1;
    if (y.coefficient<0 && x.coefficient>=0) return 1;
    auto left=QString::number(x.coefficient),right=QString::number(y.coefficient);
    if (left.startsWith('-')) left.remove(0,1);
    if (right.startsWith('-')) right.remove(0,1);
    const auto scale=std::max(x.scale,y.scale);
    left+=QString(scale-x.scale,QChar('0')); right+=QString(scale-y.scale,QChar('0'));
    while(left.size()>1 && left.startsWith('0')) left.remove(0,1);
    while(right.size()>1 && right.startsWith('0')) right.remove(0,1);
    const int result=left.size()!=right.size()?(left.size()<right.size()?-1:1):QString::compare(left,right);
    return x.coefficient<0?-result:result;
}
bool aggregateBreak(const HistorySample &a,const HistorySample &b,quint32 maximumGap)
{
    if(a.calculated.has_value()!=b.calculated.has_value())return true;
    if(a.calculated&&((*a.calculated)["executionId"]!=(*b.calculated)["executionId"]||(*a.calculated)["definitionSha256"]!=(*b.calculated)["definitionSha256"]||(*a.calculated)["errorCode"]!=(*b.calculated)["errorCode"]||(*a.calculated)["dependencies"]!=(*b.calculated)["dependencies"]))return true;
    if (!sameQuality(a.point.quality,b.point.quality) || a.identity.nodeId!=b.identity.nodeId
        ||a.identity.instanceId!=b.identity.instanceId||a.identity.streamId!=b.identity.streamId
        ||a.identity.configRevision!=b.identity.configRevision||a.sessionEpoch!=b.sessionEpoch
        ||a.point.bindingId!=b.point.bindingId||a.point.channelId!=b.point.channelId
        ||a.point.sourceGeneration!=b.point.sourceGeneration||a.point.value.index()!=b.point.value.index()
        ||a.point.sourceTime.has_value()!=b.point.sourceTime.has_value()) return true;
    if(a.point.sourceTime && (a.point.sourceTime->trusted!=b.point.sourceTime->trusted
        ||a.point.sourceTime->precision!=b.point.sourceTime->precision)) return true;
    const auto delta=b.point.receivedTime.seconds-a.point.receivedTime.seconds;
    if(delta>maximumGap || (delta==maximumGap&&b.point.receivedTime.nanos>a.point.receivedTime.nanos))return true;
    return !aggregateNumeric(a.point.value)&&!sameDiscreteValue(a.point.value,b.point.value);
}
}
TrendReductionOutcome HistoryTrendReducer::aggregate(const QVector<HistorySample> &samples,
    realtime::UtcInstant from,realtime::UtcInstant through,quint32 bucketSeconds,
    quint32 maximumGapSeconds,QVector<HistoryAggregateBucket> *output)
{
    if(!output) return TrendReductionOutcome::InvalidInput;
    output->clear();
    constexpr qint64 maximumSeconds=MaximumAggregateWindowSeconds;
    if(!bucketSeconds||bucketSeconds>MaximumAggregateBucketSeconds||!maximumGapSeconds||maximumGapSeconds>maximumSeconds
        ||from.nanos>=1000000000||through.nanos>=1000000000||!before(from,through)
        ||through.seconds<std::numeric_limits<qint64>::min()+maximumSeconds
        ||from.seconds<through.seconds-maximumSeconds
        ||(through.seconds-from.seconds==maximumSeconds&&through.nanos>from.nanos)||samples.size()>MaximumAggregateInputSamples)
        return TrendReductionOutcome::InvalidInput;
    const qint64 seconds=through.seconds-from.seconds;
    const qint64 count=seconds/bucketSeconds+((seconds%bucketSeconds||through.nanos>from.nanos)?1:0);
    if(count<1||count>MaximumAggregateBuckets)return TrendReductionOutcome::InsufficientBudget;
    QVector<HistoryAggregateBucket> buckets;
    buckets.reserve(count);
    for(qint64 i=0;i<count;++i) {
        const realtime::UtcInstant start{from.seconds+i*bucketSeconds,from.nanos};
        const auto end=i+1==count?through:realtime::UtcInstant{from.seconds+(i+1)*bucketSeconds,from.nanos};
        buckets.append({start,end,0,{}});
    }
    // Only the count and four representative positions are consumed below.
    // Keeping every input position duplicated the raw window for no semantic gain.
    struct Work { quint64 count=0; qsizetype first=0,last=0,minimum=0,maximum=0; };
    QVector<QVector<Work>> work(count);
    qsizetype segments=0;
    for(qsizetype i=0;i<samples.size();++i) {
        const auto &sample=samples[i];const auto time=sample.point.receivedTime;
        if(time.nanos>=1000000000||before(time,from)||!before(time,through)
            ||(i&&before(time,samples[i-1].point.receivedTime))
            ||(i&&(sample.identity.projectId!=samples[0].identity.projectId||sample.point.pointId!=samples[0].point.pointId))
            ||(sample.point.value.index()==4&&!std::isfinite(std::get<double>(sample.point.value))))return TrendReductionOutcome::InvalidInput;
        if(sample.point.value.index()==5) {auto d=std::get<realtime::DecimalValue>(sample.point.value);if(d.scale<0||d.scale>18)return TrendReductionOutcome::InvalidInput;}
        qint64 relative=time.seconds-from.seconds;
        if(time.nanos<from.nanos)--relative;
        const auto bucket=relative/qint64(bucketSeconds);
        if(bucket<0||bucket>=count)return TrendReductionOutcome::InvalidInput;
        auto &rows=work[bucket];
        if(rows.isEmpty()||aggregateBreak(samples[rows.last().last],sample,maximumGapSeconds)) {
            if(++segments>MaximumAggregateSegments)return TrendReductionOutcome::InsufficientBudget;
            rows.append({0,i,i,i,i});
        }
        auto &current=rows.last();current.last=i;++current.count;
        if(aggregateNumericSample(sample)) {
            if(exactNumericCompare(sample.point.value,samples[current.minimum].point.value)<0)current.minimum=i;
            if(exactNumericCompare(sample.point.value,samples[current.maximum].point.value)>0)current.maximum=i;
        }
        ++buckets[bucket].count;
    }
    for(qsizetype i=0;i<buckets.size();++i) {
        buckets[i].segments.reserve(work[i].size());
        for(const auto &row:work[i]) {
            const bool numeric=aggregateNumericSample(samples[row.first]);
            std::array<qsizetype,4> selected{row.first,row.last,row.minimum,row.maximum};
            const auto end=selected.begin()+(numeric?4:2);
            std::sort(selected.begin(),end);
            const auto uniqueEnd=std::unique(selected.begin(),end);
            HistoryAggregateSegment segment;segment.count=row.count;segment.numeric=numeric;
            segment.representatives.reserve(uniqueEnd-selected.begin());
            if(numeric){segment.minimum=samples[row.minimum];segment.maximum=samples[row.maximum];}
            for(auto it=selected.begin();it!=uniqueEnd;++it)segment.representatives.append(samples[*it]);
            buckets[i].segments.append(std::move(segment));
        }
    }
    *output=std::move(buckets);return TrendReductionOutcome::Reduced;
}

}  // namespace powercommscada::history
