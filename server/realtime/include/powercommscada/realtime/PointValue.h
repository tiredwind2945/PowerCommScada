#pragma once

#include <QString>

#include <optional>
#include <variant>

namespace powercommscada::realtime {

enum class DoublePointState { Intermediate, Off, On, Indeterminate };
enum class Validity { Good, Suspect, Bad };
enum class Freshness { Fresh, Stale, Unknown };
enum class TimePrecision { Second, Millisecond, Microsecond, Nanosecond, Unknown };

struct DecimalValue
{
    qint64 coefficient = 0;
    int scale = 0;
};

struct EnumerationValue
{
    QString code;
};

using TypedValue = std::variant<bool, DoublePointState, qint64, quint64,
                                double, DecimalValue, EnumerationValue, QString>;

struct RawQuality
{
    QString protocol;
    quint64 bits = 0;
};

struct Quality
{
    Validity validity = Validity::Bad;
    Freshness freshness = Freshness::Unknown;
    bool test = false;
    bool substituted = false;
    std::optional<RawQuality> raw;
};

struct UtcInstant
{
    qint64 seconds = 0;
    quint32 nanos = 0;
};

struct SourceInstant
{
    UtcInstant instant;
    TimePrecision precision = TimePrecision::Unknown;
    bool trusted = false;
};

}  // namespace powercommscada::realtime
