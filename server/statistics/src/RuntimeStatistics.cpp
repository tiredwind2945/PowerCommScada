#include "powercommscada/statistics/RuntimeStatistics.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QTimeZone>
#include <algorithm>
#include <limits>

namespace powercommscada::statistics {
namespace {
constexpr qint64 Billion = 1000000000;
bool fail(QString *e, const char *code) { if(e) *e = QString::fromLatin1(code); return false; }
bool add(quint64 &a, quint64 b) { if(b > std::numeric_limits<quint64>::max() - a) return false; a += b; return true; }
bool uint(const QJsonValue &v, quint64 *n) {
    bool ok = false; if(!v.isString()) return false;
    *n = v.toString().toULongLong(&ok); return ok && QString::number(*n) == v.toString();
}
bool sint(const QJsonValue &v, qint64 *n) {
    bool ok = false; if(!v.isString()) return false;
    *n = v.toString().toLongLong(&ok); return ok && QString::number(*n) == v.toString();
}
bool good(const realtime::Quality &q) {
    return q.validity == realtime::Validity::Good && q.freshness == realtime::Freshness::Fresh
        && !q.test && !q.substituted;
}
QByteArray digest(const Input &i) {
    const QJsonObject o{{"kind", int(i.kind)}, {"epoch", i.epoch}, {"sequence", QString::number(i.sequence)},
        {"mono", QString::number(i.monotonicNanos)}, {"utc", QString::number(i.utcNanos)},
        {"generation", QString::number(i.sourceGeneration)}, {"value", i.value}, {"reason", i.reason},
        {"validity", int(i.quality.validity)}, {"freshness", int(i.quality.freshness)},
        {"test", i.quality.test}, {"substituted", i.quality.substituted}, {"original", i.original},
        {"raw", i.quality.raw ? QJsonValue(QJsonObject{{"protocol", i.quality.raw->protocol}, {"bits", QString::number(i.quality.raw->bits)}}) : QJsonValue(QJsonValue::Null)}};
    return QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
}
quint64 portion(quint64 duration, quint64 position, quint64 width) {
    // Quotient/remainder avoids float rounding and 64-bit multiplication overflow.
    // Clock-validated intervals have equal monotonic/wall durations, but archived
    // evidence may explicitly retain a bounded mapping with a different duration.
    const quint64 q = duration / width, r = duration % width;
    if (!r) return q * position;
    // Portable exact multiplication/division without compiler-specific int128.
    quint64 quotient = 0, remainder = 0;
    for (int bit = 63; bit >= 0; --bit) {
        const bool overflow = remainder >= width - remainder;
        remainder = overflow ? remainder - (width - remainder) : remainder + remainder;
        quotient = quotient * 2 + (overflow ? 1 : 0);
        if ((position >> bit) & 1) {
            const bool carry = remainder >= width - r;
            remainder = carry ? remainder - (width - r) : remainder + r;
            quotient += carry ? 1 : 0;
        }
    }
    return q * position + quotient;
}
}

QString stateName(State s) { return s == State::Active ? QStringLiteral("active") : s == State::Inactive ? QStringLiteral("inactive") : QStringLiteral("unknown"); }
SignalMachine::SignalMachine(equipment::RuntimeStatisticsSignal mapping, qint64 from)
    : m_mapping(std::move(mapping)) { m_checkpoint.enabledFromNanos = from; m_checkpoint.lastUtcNanos = from; }
SignalMachine::SignalMachine(equipment::RuntimeStatisticsSignal mapping, Checkpoint c)
    : m_mapping(std::move(mapping)), m_checkpoint(std::move(c)) {}

bool SignalMachine::advance(const Input &i, Step *out, QString *error) {
    if (!out || i.epoch.isEmpty() || !i.sequence || i.utcNanos < m_checkpoint.enabledFromNanos
        || i.utcNanos < 0 || i.kind < InputKind::Baseline || i.kind > InputKind::End)
        return fail(error, "STATISTICS_INPUT_INVALID");
    const auto hash = digest(i);
    auto c = m_checkpoint;
    if (c.started && i.epoch == c.epoch && i.sequence == c.lastSequence) {
        if (hash != c.lastInputSha256) return fail(error, "STATISTICS_INPUT_CONFLICT");
        *out = Step{{}, {}, true}; return true;
    }
    if (c.ended) return fail(error, "STATISTICS_SEGMENT_ENDED");
    const bool sameEpoch = c.started && c.epoch == i.epoch;
    if (sameEpoch && (i.sequence <= c.lastSequence || i.monotonicNanos < c.lastMonotonicNanos))
        return fail(error, "STATISTICS_INPUT_ORDER");
    if (sameEpoch && i.sourceGeneration && i.sourceGeneration < c.sourceGeneration)
        return fail(error, "STATISTICS_SOURCE_OLD");
    if (i.utcNanos < c.lastUtcNanos) return fail(error, "STATISTICS_CLOCK_ROLLBACK");
    if (!sameEpoch && i.kind != InputKind::Baseline && i.kind != InputKind::Gap && i.kind != InputKind::End)
        return fail(error, "STATISTICS_BASELINE_REQUIRED");
    const bool generationChanged = c.started && i.sourceGeneration && c.sourceGeneration
        && i.sourceGeneration != c.sourceGeneration;
    const auto wall = quint64(i.utcNanos - c.lastUtcNanos);
    const auto mono = sameEpoch ? i.monotonicNanos - c.lastMonotonicNanos : 0;
    // The adapter presents a shared clock mapping at observations and fences.
    // Unexplained skew cannot turn a calendar interval into known device time.
    const bool clockContinuous = sameEpoch && wall == mono;
    const bool broken = !clockContinuous || generationChanged || i.kind == InputKind::Gap || i.kind == InputKind::Baseline;
    Step result;
    if (wall) {
        Interval span{c.lastUtcNanos, i.utcNanos, clockContinuous ? mono : wall,
                      broken ? State::Unknown : c.state,
                      broken ? (!c.started ? QStringLiteral("awaitingBaseline") : generationChanged ? QStringLiteral("sourceChanged")
                          : i.kind == InputKind::Gap && !i.reason.isEmpty() ? i.reason : i.kind == InputKind::Baseline ? QStringLiteral("awaitingBaseline") : QStringLiteral("clockDiscontinuity")) : c.reason,
                      c.lastSequence, i.sequence};
        result.intervals.append(std::move(span));
    }
    State next = broken ? State::Unknown : c.state;
    QString reason = broken ? QStringLiteral("awaitingBaseline") : c.reason;
    if (i.kind == InputKind::Observation || i.kind == InputKind::Baseline) {
        if (!i.sourceGeneration) return fail(error, "STATISTICS_SOURCE_INVALID");
        const auto mapped = good(i.quality) ? equipment::runtimeStatisticsState(m_mapping, i.value) : std::nullopt;
        next = mapped ? (*mapped ? State::Active : State::Inactive) : State::Unknown;
        reason = mapped ? QString{} : good(i.quality) ? QStringLiteral("unmappedValue") : QStringLiteral("badQuality");
        if (!broken && i.kind == InputKind::Observation && c.state != State::Unknown && next != State::Unknown && c.state != next)
            result.edges.append({i.utcNanos, next == State::Active, i.sequence});
    } else if (i.kind == InputKind::Unavailable || i.kind == InputKind::Gap || i.kind == InputKind::End) {
        next = State::Unknown;
        reason = i.reason.isEmpty() ? QStringLiteral("sourceUnavailable") : i.reason;
    }
    c.started = true; c.ended = i.kind == InputKind::End;
    c.epoch = i.epoch; c.lastSequence = i.sequence; c.lastInputSha256 = hash;
    c.lastUtcNanos = i.utcNanos; c.lastMonotonicNanos = i.monotonicNanos;
    if (!sameEpoch || i.sourceGeneration) c.sourceGeneration = i.sourceGeneration;
    c.state = next; c.reason = std::move(reason);
    m_checkpoint = std::move(c); *out = std::move(result); return true;
}

QJsonObject Totals::toJson() const {
    const auto valid = activeNanos + inactiveNanos, total = valid + unknownNanos;
    QJsonObject reasons; for(auto i = unknownReasons.begin(); i != unknownReasons.end(); ++i) reasons[i.key()] = QString::number(i.value());
    return {{"activeNanos", QString::number(activeNanos)}, {"inactiveNanos", QString::number(inactiveNanos)},
        {"unknownNanos", QString::number(unknownNanos)}, {"activations", QString::number(activations)},
        {"deactivations", QString::number(deactivations)}, {"activeRate", valid ? QJsonValue(double(activeNanos) / double(valid)) : QJsonValue(QJsonValue::Null)},
        {"coverageRate", total ? QJsonValue(double(valid) / double(total)) : QJsonValue(QJsonValue::Null)},
        {"confirmedCountsOnly", unknownNanos != 0}, {"unknownReasons", reasons}};
}
bool aggregate(const QVector<Interval> &intervals, const QVector<Edge> &edges, qint64 from, qint64 through, Totals *out, QString *error) {
    if (!out || from < 0 || through <= from) return fail(error, "STATISTICS_WINDOW_INVALID");
    Totals t; qint64 previous = -1;
    for (const auto &s : intervals) {
        if (s.fromNanos < 0 || s.throughNanos <= s.fromNanos || s.fromNanos < previous
            || s.state < State::Unknown || s.state > State::Active)
            return fail(error, "STATISTICS_INTERVAL_INVALID");
        previous = s.throughNanos;
        const auto begin = std::max(from, s.fromNanos), end = std::min(through, s.throughNanos);
        if (end <= begin) continue;
        const auto width = quint64(s.throughNanos - s.fromNanos);
        const auto n = portion(s.durationNanos, quint64(end - s.fromNanos), width)
            - portion(s.durationNanos, quint64(begin - s.fromNanos), width);
        auto &bucket = s.state == State::Active ? t.activeNanos : s.state == State::Inactive ? t.inactiveNanos : t.unknownNanos;
        if (!add(bucket, n) || (s.state == State::Unknown && !add(t.unknownReasons[s.reason], n))) return fail(error, "STATISTICS_OVERFLOW");
    }
    qint64 edgeTime = -1; quint64 edgeSequence = 0;
    for (const auto &edge : edges) {
        if (edge.utcNanos < 0 || edge.utcNanos < edgeTime || (edge.utcNanos == edgeTime && edge.sequence <= edgeSequence) || !edge.sequence)
            return fail(error, "STATISTICS_EDGE_ORDER");
        edgeTime = edge.utcNanos; edgeSequence = edge.sequence;
        if (edge.utcNanos >= from && edge.utcNanos < through && !add(edge.active ? t.activations : t.deactivations, 1))
            return fail(error, "STATISTICS_OVERFLOW");
    }
    quint64 total = t.activeNanos;
    if (!add(total, t.inactiveNanos) || !add(total, t.unknownNanos)) return fail(error, "STATISTICS_OVERFLOW");
    *out = std::move(t); return true;
}
QMap<QDate, Totals> aggregateDays(const QVector<Interval> &intervals, const QVector<Edge> &edges, qint64 from, qint64 through, QString *error) {
    QMap<QDate, Totals> result;
    if (from < 0 || through <= from || through - from > 31LL * 86400 * Billion) { fail(error, "STATISTICS_WINDOW_INVALID"); return {}; }
    const QTimeZone zone(8 * 3600);
    auto date = QDateTime::fromSecsSinceEpoch(from / Billion, zone).date();
    while (true) {
        const auto start = date.startOfDay(zone).toSecsSinceEpoch() * Billion;
        if (start >= through) break;
        const auto end = date.addDays(1).startOfDay(zone).toSecsSinceEpoch() * Billion;
        Totals t;
        if (!aggregate(intervals, edges, std::max(start, from), std::min(end, through), &t, error)) return {};
        result.insert(date, t); date = date.addDays(1);
    }
    return result;
}
QJsonObject checkpointJson(const Checkpoint &c) {
    return {{"schemaVersion", 1}, {"started", c.started}, {"ended", c.ended}, {"enabledFromNanos", QString::number(c.enabledFromNanos)},
        {"lastUtcNanos", QString::number(c.lastUtcNanos)}, {"lastMonotonicNanos", QString::number(c.lastMonotonicNanos)},
        {"lastSequence", QString::number(c.lastSequence)}, {"sourceGeneration", QString::number(c.sourceGeneration)},
        {"epoch", c.epoch}, {"reason", c.reason}, {"state", stateName(c.state)}, {"lastInputSha256", QString::fromLatin1(c.lastInputSha256.toHex())}};
}
bool decodeCheckpoint(const QJsonObject &o, Checkpoint *out, QString *error) {
    Checkpoint c;
    if (!out || o.size() != 12 || o["schemaVersion"] != QJsonValue(1) || !o["started"].isBool() || !o["ended"].isBool()
        || !sint(o["enabledFromNanos"], &c.enabledFromNanos) || !sint(o["lastUtcNanos"], &c.lastUtcNanos)
        || !uint(o["lastMonotonicNanos"], &c.lastMonotonicNanos) || !uint(o["lastSequence"], &c.lastSequence)
        || !uint(o["sourceGeneration"], &c.sourceGeneration) || !o["epoch"].isString() || !o["reason"].isString() || !o["lastInputSha256"].isString())
        return fail(error, "STATISTICS_CHECKPOINT_INVALID");
    const auto state = o["state"].toString();
    if (state != u"active" && state != u"inactive" && state != u"unknown") return fail(error, "STATISTICS_CHECKPOINT_INVALID");
    c.state = state == u"active" ? State::Active : state == u"inactive" ? State::Inactive : State::Unknown;
    c.started = o["started"].toBool(); c.ended = o["ended"].toBool(); c.epoch = o["epoch"].toString(); c.reason = o["reason"].toString();
    c.lastInputSha256 = QByteArray::fromHex(o["lastInputSha256"].toString().toLatin1());
    if (c.enabledFromNanos < 0 || c.lastUtcNanos < c.enabledFromNanos || c.reason.size() > 128
        || QString::fromLatin1(c.lastInputSha256.toHex()) != o["lastInputSha256"].toString()
        || (c.state != State::Unknown && (!c.sourceGeneration || !c.reason.isEmpty() || c.ended))
        || (c.started && (c.epoch.isEmpty() || !c.lastSequence || c.lastInputSha256.size() != 32
            || QString::fromLatin1(c.lastInputSha256.toHex()) != o["lastInputSha256"].toString()))
        || (!c.started && (c.ended || !c.epoch.isEmpty() || c.lastSequence || c.lastMonotonicNanos || c.sourceGeneration
            || !c.lastInputSha256.isEmpty() || c.state != State::Unknown || c.lastUtcNanos != c.enabledFromNanos || c.reason != u"awaitingBaseline")))
        return fail(error, "STATISTICS_CHECKPOINT_INVALID");
    *out = std::move(c); return true;
}
QJsonObject intervalJson(const Interval &s) {
    return {{"fromNanos", QString::number(s.fromNanos)}, {"throughNanos", QString::number(s.throughNanos)},
        {"durationNanos", QString::number(s.durationNanos)}, {"state", stateName(s.state)}, {"reason", s.reason},
        {"fromSequence", QString::number(s.fromSequence)}, {"throughSequence", QString::number(s.throughSequence)}};
}
} // namespace powercommscada::statistics
