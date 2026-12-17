#include "powercommscada/history/HistoryRecordSelector.h"

#include <QRegularExpression>

#include <cmath>
#include <limits>
#include <utility>

namespace powercommscada::history {
namespace {

bool validId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.matchView(value).hasMatch();
}

bool validPolicy(const HistoryRecordPolicy &policy)
{
    const auto intervalValid = [](const std::optional<quint64> &interval) {
        return !interval || (*interval > 0
            && *interval <= HistoryRecordSelector::MaximumIntervalMillis);
    };
    return (policy.inputSource == HistoryInputSource::Realtime
            || policy.inputSource == HistoryInputSource::Events)
        && (policy.onValueChange || policy.onQualityChange
            || policy.periodicMillis || policy.maximumGapMillis)
        && intervalValid(policy.periodicMillis)
        && intervalValid(policy.maximumGapMillis)
        && std::isfinite(policy.floatDeadband) && policy.floatDeadband >= 0;
}

bool validPoint(const realtime::PointState &point)
{
    if (!validId(point.pointId) || !validId(point.bindingId)
        || !validId(point.channelId) || point.receivedTime.nanos >= 1000000000
        || point.value.valueless_by_exception()
        || (point.quality.validity != realtime::Validity::Good
            && point.quality.validity != realtime::Validity::Suspect
            && point.quality.validity != realtime::Validity::Bad)
        || (point.quality.freshness != realtime::Freshness::Fresh
            && point.quality.freshness != realtime::Freshness::Stale
            && point.quality.freshness != realtime::Freshness::Unknown)
        || (point.quality.raw && !validId(point.quality.raw->protocol)))
        return false;
    if (const auto *value = std::get_if<double>(&point.value))
        if (!std::isfinite(*value)) return false;
    if (const auto *value = std::get_if<realtime::DecimalValue>(&point.value))
        if (value->scale < 0 || value->scale > 18) return false;
    if (const auto *value = std::get_if<realtime::EnumerationValue>(&point.value))
        if (value->code.isEmpty() || value->code.size() > 128) return false;
    if (const auto *value = std::get_if<QString>(&point.value))
        if (value->size() > 4096) return false;
    if (point.sourceTime) {
        const auto &time = *point.sourceTime;
        if (time.instant.nanos >= 1000000000) return false;
        switch (time.precision) {
        case realtime::TimePrecision::Second:
            if (time.instant.nanos != 0) return false;
            break;
        case realtime::TimePrecision::Millisecond:
            if (time.instant.nanos % 1000000 != 0) return false;
            break;
        case realtime::TimePrecision::Microsecond:
            if (time.instant.nanos % 1000 != 0) return false;
            break;
        case realtime::TimePrecision::Nanosecond:
        case realtime::TimePrecision::Unknown: break;
        default: return false;
        }
    }
    return true;
}

bool sameIdentity(const realtime::PointPartitionIdentity &a,
                  const realtime::PointPartitionIdentity &b)
{
    return a.projectId == b.projectId && a.nodeId == b.nodeId
        && a.instanceId == b.instanceId && a.configRevision == b.configRevision
        && a.streamId == b.streamId;
}

bool sameValue(const realtime::TypedValue &a, const realtime::TypedValue &b,
               double deadband)
{
    if (a.index() != b.index()) return false;
    if (const auto *left = std::get_if<double>(&a))
        return std::fabs(*left - std::get<double>(b)) < deadband
            || (deadband == 0.0 && *left == std::get<double>(b));
    if (const auto *left = std::get_if<bool>(&a)) return *left == std::get<bool>(b);
    if (const auto *left = std::get_if<realtime::DoublePointState>(&a))
        return *left == std::get<realtime::DoublePointState>(b);
    if (const auto *left = std::get_if<qint64>(&a)) return *left == std::get<qint64>(b);
    if (const auto *left = std::get_if<quint64>(&a)) return *left == std::get<quint64>(b);
    if (const auto *left = std::get_if<realtime::DecimalValue>(&a)) {
        const auto &right = std::get<realtime::DecimalValue>(b);
        return left->coefficient == right.coefficient && left->scale == right.scale;
    }
    if (const auto *left = std::get_if<realtime::EnumerationValue>(&a))
        return left->code == std::get<realtime::EnumerationValue>(b).code;
    return std::get<QString>(a) == std::get<QString>(b);
}

bool sameQuality(const realtime::Quality &a, const realtime::Quality &b)
{
    if (a.validity != b.validity || a.freshness != b.freshness
        || a.test != b.test || a.substituted != b.substituted
        || a.raw.has_value() != b.raw.has_value()) return false;
    return !a.raw || (a.raw->protocol == b.raw->protocol
        && a.raw->bits == b.raw->bits);
}

bool elapsed(const realtime::UtcInstant &from,
             const realtime::UtcInstant &to, quint64 thresholdMillis)
{
    if (to.seconds < from.seconds
        || (to.seconds == from.seconds && to.nanos < from.nanos)) return false;
    const quint64 seconds = quint64(to.seconds) - quint64(from.seconds);
    if (seconds > thresholdMillis / 1000 + 1) return true;
    const qint64 nanos = qint64(seconds) * 1000000000
        + qint64(to.nanos) - qint64(from.nanos);
    return nanos >= qint64(thresholdMillis) * 1000000;
}

}  // namespace

bool validateHistoryRecordPolicy(const HistoryRecordPolicy &policy)
{
    return validPolicy(policy);
}

bool historyRecordRequired(const realtime::PointState &previous,
                           const realtime::PointState &point,
                           const HistoryRecordPolicy &policy)
{
    return point.sourceGeneration != previous.sourceGeneration
        || (policy.onQualityChange && !sameQuality(point.quality,
                                                   previous.quality))
        || (policy.onValueChange && !sameValue(point.value,
                                               previous.value,
                                               policy.floatDeadband))
        || (policy.periodicMillis && elapsed(previous.receivedTime,
            point.receivedTime, *policy.periodicMillis))
        || (policy.maximumGapMillis && elapsed(previous.receivedTime,
            point.receivedTime, *policy.maximumGapMillis));
}

HistoryRecordDecision HistoryRecordSelector::observe(
    const realtime::PointPartitionIdentity &identity, quint64 sequence,
    const realtime::PointState &point, const HistoryRecordPolicy &policy)
{
    return observeInto(m_states, nullptr, nullptr, identity, sequence, point, policy);
}

HistoryRecordDecision HistoryRecordSelector::observeInto(
    States &states, const States *baseline, qsizetype *newPoints,
    const realtime::PointPartitionIdentity &identity, quint64 sequence,
    const realtime::PointState &point, const HistoryRecordPolicy &policy) const
{
    if (!validId(identity.projectId) || !validId(identity.nodeId)
        || !validId(identity.instanceId) || !validId(identity.configRevision)
        || !validId(identity.streamId) || !validPoint(point)
        || !validPolicy(policy)) return HistoryRecordDecision::Invalid;
    const QString key = identity.projectId + QChar{0x1f} + point.pointId;
    auto it = states.find(key);
    if (it == states.end() && baseline) {
        const auto prior = baseline->constFind(key);
        if (prior != baseline->constEnd()) it = states.insert(key, prior.value());
    }
    if (it == states.end()) {
        if ((baseline ? baseline->size() + *newPoints : states.size()) >= m_maximumTrackedPoints)
            return HistoryRecordDecision::CapacityExceeded;
        states.insert(key, State{identity, sequence, point});
        if (newPoints) ++*newPoints;
        return HistoryRecordDecision::Record;
    }
    State &state = it.value();
    if (!sameIdentity(state.identity, identity)) {
        state = State{identity, sequence, point};
        return HistoryRecordDecision::Record;
    }
    if (sequence <= state.observedSequence)
        return HistoryRecordDecision::DuplicateOrOld;
    state.observedSequence = sequence;
    const bool record = historyRecordRequired(state.recordedPoint, point, policy);
    if (!record) return HistoryRecordDecision::Skip;
    state.recordedPoint = point;
    return HistoryRecordDecision::Record;
}

HistoryRecordBatchSelection HistoryRecordSelector::prepareBatch(
    const realtime::PointPartitionBatch &batch,
    const QHash<QString, HistoryRecordPolicy> &policies,
    HistoryRecordSelector *prepared) const
{
    if (!prepared || prepared == this) return {};
    prepared->clear();
    Pending pending;
    const auto result = stageBatch(batch, policies, pending);
    if (result.decision == HistoryRecordDecision::Record || result.decision == HistoryRecordDecision::Skip) {
        *prepared = *this;
        prepared->apply(std::move(pending));
    }
    return result;
}

HistoryRecordBatchSelection HistoryRecordSelector::stageBatch(
    const realtime::PointPartitionBatch &batch,
    const QHash<QString, HistoryRecordPolicy> &policies, Pending &pending) const
{
    HistoryRecordBatchSelection result;
    if (batch.sessionEpoch == 0 || batch.updates.isEmpty()
        || batch.updates.size() > 1024
        || !validId(batch.identity.projectId) || !validId(batch.identity.nodeId)
        || !validId(batch.identity.instanceId)
        || !validId(batch.identity.configRevision)
        || !validId(batch.identity.streamId))
        return result;
    quint64 previous = 0;
    bool first = true;
    for (qsizetype index = 0; index < batch.updates.size(); ++index) {
        const auto &update = batch.updates.at(index);
        if ((!first && (previous == std::numeric_limits<quint64>::max()
                         || update.sequence != previous + 1))
            || !validPoint(update.point)) {
            result.recordIndices.clear();
            return result;
        }
        first = false;
        previous = update.sequence;
        const auto policy = policies.constFind(update.point.pointId);
        if (policy == policies.cend()
            || policy->inputSource != HistoryInputSource::Realtime) continue;
        const auto decision = observeInto(pending.states, &m_states, &pending.newPoints,
                                          batch.identity, update.sequence, update.point, policy.value());
        if (decision == HistoryRecordDecision::Record)
            result.recordIndices.push_back(index);
        else if (decision != HistoryRecordDecision::Skip) {
            result.decision = decision;
            result.recordIndices.clear();
            return result;
        }
    }
    result.decision = result.recordIndices.isEmpty()
        ? HistoryRecordDecision::Skip : HistoryRecordDecision::Record;
    return result;
}

void HistoryRecordSelector::apply(Pending &&pending)
{
    for (auto it = pending.states.begin(); it != pending.states.end(); ++it)
        m_states.insert(it.key(), std::move(it.value()));
}

}  // namespace powercommscada::history
