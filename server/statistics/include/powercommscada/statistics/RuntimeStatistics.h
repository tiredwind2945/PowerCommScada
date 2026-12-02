#pragma once

#include "powercommscada/equipment/RuntimeStatisticsConfig.h"
#include "powercommscada/realtime/PointValue.h"
#include <QDate>
#include <QMap>
#include <QVector>

namespace powercommscada::statistics {
inline constexpr qsizetype MaximumStatisticsPoints = 4000;
inline constexpr qsizetype MaximumStatisticsPage = 100;
enum class State { Unknown, Inactive, Active };
enum class InputKind { Baseline, Observation, Fence, Unavailable, Gap, End, Skip };

/// Passed only by the authenticated, contiguous raw-evidence consumer. Sequence
/// is the raw stream position; unrelated points may occupy intervening positions.
struct Input {
    InputKind kind = InputKind::Gap;
    QString epoch;
    quint64 sequence = 0;
    quint64 monotonicNanos = 0;
    qint64 utcNanos = 0;
    quint64 sourceGeneration = 0;
    QJsonObject value;
    realtime::Quality quality;
    QString reason;
    QJsonObject original;
};
struct Interval {
    qint64 fromNanos = 0, throughNanos = 0;
    quint64 durationNanos = 0;
    State state = State::Unknown;
    QString reason;
    quint64 fromSequence = 0, throughSequence = 0;
};
struct Edge { qint64 utcNanos = 0; bool active = false; quint64 sequence = 0; };
struct Step { QVector<Interval> intervals; QVector<Edge> edges; bool replayed = false; };
struct Checkpoint {
    bool started = false, ended = false;
    qint64 enabledFromNanos = 0, lastUtcNanos = 0;
    quint64 lastMonotonicNanos = 0, lastSequence = 0, sourceGeneration = 0;
    QString epoch, reason = QStringLiteral("awaitingBaseline");
    State state = State::Unknown;
    QByteArray lastInputSha256;
};

/// Pure per-signal reducer. A caller commits the returned step and checkpoint in
/// the same transaction; rejecting input leaves both unchanged.
class SignalMachine final {
public:
    explicit SignalMachine(equipment::RuntimeStatisticsSignal mapping, qint64 enabledFromNanos);
    SignalMachine(equipment::RuntimeStatisticsSignal mapping, Checkpoint checkpoint);
    bool advance(const Input &, Step *, QString *error = nullptr);
    const Checkpoint &checkpoint() const { return m_checkpoint; }
private:
    equipment::RuntimeStatisticsSignal m_mapping;
    Checkpoint m_checkpoint;
};
struct Totals {
    quint64 activeNanos = 0, inactiveNanos = 0, unknownNanos = 0;
    quint64 activations = 0, deactivations = 0;
    QMap<QString, quint64> unknownReasons;
    QJsonObject toJson() const;
};
/// One query window, independently clipped. Durations are exact integer ns;
/// the view ratio is deliberately a presentation value.
bool aggregate(const QVector<Interval> &, const QVector<Edge> &, qint64 fromNanos,
               qint64 throughNanos, Totals *, QString *error = nullptr);
QMap<QDate, Totals> aggregateDays(const QVector<Interval> &, const QVector<Edge> &,
                                qint64 fromNanos, qint64 throughNanos, QString *error = nullptr);
QString stateName(State);
QJsonObject checkpointJson(const Checkpoint &);
bool decodeCheckpoint(const QJsonObject &, Checkpoint *, QString *error = nullptr);
QJsonObject intervalJson(const Interval &);
} // namespace powercommscada::statistics
