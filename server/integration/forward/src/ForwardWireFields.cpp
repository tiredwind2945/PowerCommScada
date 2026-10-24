#include "ForwardWireFields_p.h"

#include <QRegularExpression>

#include <cmath>
#include <limits>

namespace powercommscada::integration::forward_::wire {

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool exactFields(const QJsonObject &object,
                 std::initializer_list<QString> required)
{
    if (object.size() != static_cast<qsizetype>(required.size())) return false;
    for (const QString &key : required)
        if (!object.contains(key)) return false;
    return true;
}

bool id(const QJsonValue &input, QString *output)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!input.isString() || !pattern.match(input.toString()).hasMatch())
        return false;
    *output = input.toString();
    return true;
}

bool unsigned64(const QJsonValue &input, quint64 *output)
{
    static const QRegularExpression pattern(
        QStringLiteral("^(0|[1-9][0-9]*)$"));
    if (!input.isString() || !pattern.match(input.toString()).hasMatch())
        return false;
    bool valid = false;
    const quint64 parsed = input.toString().toULongLong(&valid);
    if (!valid) return false;
    *output = parsed;
    return true;
}

bool signed64(const QJsonValue &input, qint64 *output)
{
    static const QRegularExpression pattern(
        QStringLiteral("^(0|-?[1-9][0-9]*)$"));
    if (!input.isString() || !pattern.match(input.toString()).hasMatch())
        return false;
    bool valid = false;
    const qint64 parsed = input.toString().toLongLong(&valid);
    if (!valid) return false;
    *output = parsed;
    return true;
}

bool nanos(const QJsonValue &input, quint32 *output)
{
    if (!input.isDouble()) return false;
    const int parsed = input.toInt(-1);
    if (parsed < 0 || parsed > 999999999) return false;
    *output = static_cast<quint32>(parsed);
    return true;
}

bool instant(const QJsonObject &input, UtcInstant *output)
{
    return exactFields(input, {QStringLiteral("seconds"), QStringLiteral("nanos")})
        && signed64(input.value(QStringLiteral("seconds")), &output->seconds)
        && nanos(input.value(QStringLiteral("nanos")), &output->nanos);
}

bool sourceInstant(const QJsonObject &input, SourceInstant *output)
{
    if (!exactFields(input, {QStringLiteral("seconds"), QStringLiteral("nanos"),
                             QStringLiteral("precision"), QStringLiteral("trust")})
        || !signed64(input.value(QStringLiteral("seconds")), &output->instant.seconds)
        || !nanos(input.value(QStringLiteral("nanos")), &output->instant.nanos)) {
        return false;
    }
    const QString precision = input.value(QStringLiteral("precision")).toString();
    if (precision == QStringLiteral("second"))
        output->precision = TimePrecision::Second;
    else if (precision == QStringLiteral("millisecond"))
        output->precision = TimePrecision::Millisecond;
    else if (precision == QStringLiteral("microsecond"))
        output->precision = TimePrecision::Microsecond;
    else if (precision == QStringLiteral("nanosecond"))
        output->precision = TimePrecision::Nanosecond;
    else if (precision == QStringLiteral("unknown"))
        output->precision = TimePrecision::Unknown;
    else
        return false;
    if ((output->precision == TimePrecision::Second
         && output->instant.nanos != 0)
        || (output->precision == TimePrecision::Millisecond
            && output->instant.nanos % 1000000 != 0)
        || (output->precision == TimePrecision::Microsecond
            && output->instant.nanos % 1000 != 0)) {
        return false;
    }
    const QString trust = input.value(QStringLiteral("trust")).toString();
    if (trust != QStringLiteral("trusted") && trust != QStringLiteral("untrusted"))
        return false;
    output->trusted = trust == QStringLiteral("trusted");
    return true;
}

bool quality(const QJsonObject &input, Quality *output)
{
    if (!exactFields(input, {QStringLiteral("validity"),
                             QStringLiteral("freshness"), QStringLiteral("test"),
                             QStringLiteral("substituted"), QStringLiteral("raw")})
        || !input.value(QStringLiteral("test")).isBool()
        || !input.value(QStringLiteral("substituted")).isBool()) {
        return false;
    }
    const QString validity = input.value(QStringLiteral("validity")).toString();
    if (validity == QStringLiteral("good")) output->validity = Validity::Good;
    else if (validity == QStringLiteral("suspect")) output->validity = Validity::Suspect;
    else if (validity == QStringLiteral("bad")) output->validity = Validity::Bad;
    else return false;
    const QString freshness = input.value(QStringLiteral("freshness")).toString();
    if (freshness == QStringLiteral("fresh")) output->freshness = Freshness::Fresh;
    else if (freshness == QStringLiteral("stale")) output->freshness = Freshness::Stale;
    else if (freshness == QStringLiteral("unknown")) output->freshness = Freshness::Unknown;
    else return false;
    output->test = input.value(QStringLiteral("test")).toBool();
    output->substituted = input.value(QStringLiteral("substituted")).toBool();
    const QJsonValue raw = input.value(QStringLiteral("raw"));
    if (raw.isNull()) {
        output->raw.reset();
        return true;
    }
    if (!raw.isObject()) return false;
    const QJsonObject rawObject = raw.toObject();
    RawQuality parsed;
    if (!exactFields(rawObject, {QStringLiteral("protocol"), QStringLiteral("bits")})
        || !id(rawObject.value(QStringLiteral("protocol")), &parsed.protocol)
        || !unsigned64(rawObject.value(QStringLiteral("bits")), &parsed.bits)) {
        return false;
    }
    output->raw = parsed;
    return true;
}

bool sourceValue(QStringView protocol, QStringView kind, const TypedValue &value,
                 const Quality &quality, quint8 typeId,
                 const std::optional<SourceInstant> &sourceTime)
{
    if (protocol == u"iec104" && (typeId == 15 || typeId == 37)) {
        const auto *integer = std::get_if<qint64>(&value);
        return kind == u"int64" && integer
            && *integer >= std::numeric_limits<qint32>::min()
            && *integer <= std::numeric_limits<qint32>::max()
            && quality.raw && quality.raw->protocol == u"iec104-bcr"
            && quality.raw->bits <= 255
            && quality.validity == ((quality.raw->bits & 0x80) ? Validity::Bad : Validity::Good)
            && quality.freshness == Freshness::Fresh && !quality.substituted
            && (typeId == 15 ? !sourceTime : sourceTime
                && sourceTime->precision == TimePrecision::Millisecond
                && sourceTime->instant.nanos % 1000000 == 0);
    }
    // BCR is meaningful only for an authoritative counter binding.
    if (quality.raw && quality.raw->protocol == u"iec104-bcr") return false;
    if (protocol.isEmpty()) return true;
    if (quality.raw && quality.raw->protocol!=protocol) return false;
    if (protocol==u"iec61850" && ((quality.raw && quality.raw->bits>8191)
        || (!quality.raw && quality.validity==Validity::Good))) return false;
    if (kind.isEmpty()) return true;
    return (kind==u"singlePoint" && std::holds_alternative<bool>(value))
        || (kind==u"doublePoint" && std::holds_alternative<DoublePointState>(value))
        || (kind==u"int64" && std::holds_alternative<qint64>(value))
        || (kind==u"float64" && std::holds_alternative<double>(value));
}

bool value(const QJsonObject &input, TypedValue *output)
{
    const QString kind = input.value(QStringLiteral("kind")).toString();
    if (kind == QStringLiteral("singlePoint")) {
        if (!exactFields(input, {QStringLiteral("kind"), QStringLiteral("value")})
            || !input.value(QStringLiteral("value")).isBool()) return false;
        *output = input.value(QStringLiteral("value")).toBool();
    } else if (kind == QStringLiteral("doublePoint")) {
        if (!exactFields(input, {QStringLiteral("kind"), QStringLiteral("value")}))
            return false;
        const QString state = input.value(QStringLiteral("value")).toString();
        if (state == QStringLiteral("intermediate")) *output = DoublePointState::Intermediate;
        else if (state == QStringLiteral("off")) *output = DoublePointState::Off;
        else if (state == QStringLiteral("on")) *output = DoublePointState::On;
        else if (state == QStringLiteral("indeterminate")) *output = DoublePointState::Indeterminate;
        else return false;
    } else if (kind == QStringLiteral("int64")) {
        qint64 parsed = 0;
        if (!exactFields(input, {QStringLiteral("kind"), QStringLiteral("value")})
            || !signed64(input.value(QStringLiteral("value")), &parsed)) return false;
        *output = parsed;
    } else if (kind == QStringLiteral("uint64")) {
        quint64 parsed = 0;
        if (!exactFields(input, {QStringLiteral("kind"), QStringLiteral("value")})
            || !unsigned64(input.value(QStringLiteral("value")), &parsed)) return false;
        *output = parsed;
    } else if (kind == QStringLiteral("float64")) {
        const QJsonValue number = input.value(QStringLiteral("value"));
        if (!exactFields(input, {QStringLiteral("kind"), QStringLiteral("value")})
            || !number.isDouble() || !std::isfinite(number.toDouble())) return false;
        *output = number.toDouble();
    } else if (kind == QStringLiteral("decimal")) {
        DecimalValue parsed;
        const QJsonValue scale = input.value(QStringLiteral("scale"));
        if (!exactFields(input, {QStringLiteral("kind"),
                                 QStringLiteral("coefficient"), QStringLiteral("scale")})
            || !signed64(input.value(QStringLiteral("coefficient")), &parsed.coefficient)
            || !scale.isDouble()) return false;
        parsed.scale = scale.toInt(-1);
        if (parsed.scale < 0 || parsed.scale > 18) return false;
        *output = parsed;
    } else if (kind == QStringLiteral("enumeration")) {
        const QJsonValue code = input.value(QStringLiteral("code"));
        if (!exactFields(input, {QStringLiteral("kind"), QStringLiteral("code")})
            || !code.isString() || code.toString().isEmpty()
            || code.toString().size() > 128) return false;
        *output = EnumerationValue{code.toString()};
    } else if (kind == QStringLiteral("text")) {
        const QJsonValue text = input.value(QStringLiteral("value"));
        if (!exactFields(input, {QStringLiteral("kind"), QStringLiteral("value")})
            || !text.isString() || text.toString().size() > 4096) return false;
        *output = text.toString();
    } else {
        return false;
    }
    return true;
}

}  // namespace powercommscada::integration::forward_::wire
