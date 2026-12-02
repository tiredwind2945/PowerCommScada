#include "powercommscada/realtime/PointStateJson.h"
#include <type_traits>
namespace powercommscada::realtime {
namespace {
QJsonObject instant(const realtime::UtcInstant &time)
{
    return {{QStringLiteral("seconds"), QString::number(time.seconds)},
            {QStringLiteral("nanos"), static_cast<int>(time.nanos)}};
}

}  // namespace

QJsonObject pointValueJson(const realtime::TypedValue &input)
{
    return std::visit([](const auto &item) -> QJsonObject {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, bool>)
            return {{QStringLiteral("kind"), QStringLiteral("singlePoint")},
                    {QStringLiteral("value"), item}};
        else if constexpr (std::is_same_v<T, realtime::DoublePointState>) {
            const char *names[] = {"intermediate", "off", "on", "indeterminate"};
            return {{QStringLiteral("kind"), QStringLiteral("doublePoint")},
                    {QStringLiteral("value"), QString::fromLatin1(names[static_cast<int>(item)])}};
        } else if constexpr (std::is_same_v<T, qint64>)
            return {{QStringLiteral("kind"), QStringLiteral("int64")},
                    {QStringLiteral("value"), QString::number(item)}};
        else if constexpr (std::is_same_v<T, quint64>)
            return {{QStringLiteral("kind"), QStringLiteral("uint64")},
                    {QStringLiteral("value"), QString::number(item)}};
        else if constexpr (std::is_same_v<T, double>)
            return {{QStringLiteral("kind"), QStringLiteral("float64")},
                    {QStringLiteral("value"), item}};
        else if constexpr (std::is_same_v<T, realtime::DecimalValue>)
            return {{QStringLiteral("kind"), QStringLiteral("decimal")},
                    {QStringLiteral("coefficient"), QString::number(item.coefficient)},
                    {QStringLiteral("scale"), item.scale}};
        else if constexpr (std::is_same_v<T, realtime::EnumerationValue>)
            return {{QStringLiteral("kind"), QStringLiteral("enumeration")},
                    {QStringLiteral("code"), item.code}};
        else
            return {{QStringLiteral("kind"), QStringLiteral("text")},
                    {QStringLiteral("value"), item}};
    }, input);
}

QJsonObject pointStateJson(const realtime::PointState &point)
{
    const char *validity[] = {"good", "suspect", "bad"};
    const char *freshness[] = {"fresh", "stale", "unknown"};
    const char *precision[] = {"second", "millisecond", "microsecond", "nanosecond", "unknown"};
    QJsonObject quality{{QStringLiteral("validity"), QString::fromLatin1(validity[static_cast<int>(point.quality.validity)])},
                        {QStringLiteral("freshness"), QString::fromLatin1(freshness[static_cast<int>(point.quality.freshness)])},
                        {QStringLiteral("test"), point.quality.test},
                        {QStringLiteral("substituted"), point.quality.substituted},
                        {QStringLiteral("raw"), QJsonValue::Null}};
    if (point.quality.raw)
        quality.insert(QStringLiteral("raw"), QJsonObject{
            {QStringLiteral("protocol"), point.quality.raw->protocol},
            {QStringLiteral("bits"), QString::number(point.quality.raw->bits)}});
    QJsonValue sourceTime = QJsonValue::Null;
    if (point.sourceTime) {
        QJsonObject source = instant(point.sourceTime->instant);
        source.insert(QStringLiteral("precision"),
                      QString::fromLatin1(precision[static_cast<int>(point.sourceTime->precision)]));
        source.insert(QStringLiteral("trust"), point.sourceTime->trusted
                          ? QStringLiteral("trusted") : QStringLiteral("untrusted"));
        sourceTime = source;
    }
    return {{QStringLiteral("pointId"), point.pointId},
            {QStringLiteral("bindingId"), point.bindingId},
            {QStringLiteral("channelId"), point.channelId},
            {QStringLiteral("sourceGeneration"), QString::number(point.sourceGeneration)},
            {QStringLiteral("value"), pointValueJson(point.value)},
            {QStringLiteral("quality"), quality},
            {QStringLiteral("sourceTime"), sourceTime},
            {QStringLiteral("receivedTime"), instant(point.receivedTime)}};
}

}
