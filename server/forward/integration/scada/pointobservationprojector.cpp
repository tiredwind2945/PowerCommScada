#include "pointobservationprojector.h"

#include <QDateTime>
#include <QJsonValue>
#include <QRegularExpression>
#include <powercomm/iec61850/iec61850types.h>

#include <cmath>
#include <limits>

namespace PowerCommForwarder::Scada {
namespace {

using namespace PowerComm::App;

bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

bool validId(const QString &id)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(id).hasMatch();
}

QJsonObject timeFields(const QDateTime &utc)
{
    const qint64 milliseconds = utc.toMSecsSinceEpoch();
    qint64 seconds = milliseconds / 1000;
    qint64 remainder = milliseconds % 1000;
    if (remainder < 0) {
        --seconds;
        remainder += 1000;
    }
    return {{QStringLiteral("seconds"), QString::number(seconds)},
            {QStringLiteral("nanos"), int(remainder * 1000000)}};
}

bool valueFields(const Value &value, int typeId, QJsonObject *fields,
                 QString *error)
{
    if (typeId == 1 || typeId == 2 || typeId == 30) {
        if (!std::holds_alternative<bool>(value))
            return fail(error, QStringLiteral("IEC104_SINGLE_POINT_TYPE_MISMATCH"));
        *fields = {{QStringLiteral("kind"), QStringLiteral("singlePoint")},
                   {QStringLiteral("value"), std::get<bool>(value)}};
        return true;
    }
    if (typeId == 3 || typeId == 4 || typeId == 31) {
        if (!std::holds_alternative<qint64>(value))
            return fail(error, QStringLiteral("IEC104_DOUBLE_POINT_TYPE_MISMATCH"));
        static const char *const states[] = {
            "intermediate", "off", "on", "indeterminate"};
        const qint64 state = std::get<qint64>(value);
        if (state < 0 || state > 3)
            return fail(error, QStringLiteral("IEC104_DOUBLE_POINT_OUT_OF_RANGE"));
        *fields = {{QStringLiteral("kind"), QStringLiteral("doublePoint")},
                   {QStringLiteral("value"), QString::fromLatin1(states[state])}};
        return true;
    }
    if (typeId == 15 || typeId == 37) {
        const auto *integer = std::get_if<qint64>(&value);
        if (!integer || *integer < std::numeric_limits<qint32>::min()
            || *integer > std::numeric_limits<qint32>::max())
            return fail(error, QStringLiteral("IEC104_COUNTER_TYPE_OR_RANGE_INVALID"));
        *fields = {{QStringLiteral("kind"), QStringLiteral("int64")},
                   {QStringLiteral("value"), QString::number(*integer)}};
        return true;
    }
    if (typeId == 11 || typeId == 12 || typeId == 35) {
        if (!std::holds_alternative<qint64>(value))
            return fail(error, QStringLiteral("IEC104_INTEGER_TYPE_MISMATCH"));
        *fields = {{QStringLiteral("kind"), QStringLiteral("int64")},
                   {QStringLiteral("value"), QString::number(std::get<qint64>(value))}};
        return true;
    }
    if (typeId == 9 || typeId == 10 || typeId == 13 || typeId == 14
        || typeId == 34 || typeId == 36) {
        if (!std::holds_alternative<double>(value)
            || !std::isfinite(std::get<double>(value)))
            return fail(error, QStringLiteral("IEC104_REAL_TYPE_MISMATCH"));
        *fields = {{QStringLiteral("kind"), QStringLiteral("float64")},
                   {QStringLiteral("value"), std::get<double>(value)}};
        return true;
    }
    return fail(error, QStringLiteral("IEC104_TYPE_UNSUPPORTED"));
}

} // namespace

bool PointObservationProjector::projectUpdate(const PointStoreEvent &event,
    const PointBinding &binding, quint64 sequence, QJsonObject *update, QString *error)
{
    if (std::holds_alternative<Iec61850Address>(binding.address))
        return projectIec61850Update(event, binding, sequence, update, error);
    return projectIec104Update(event, binding, sequence, update, error);
}

bool PointObservationProjector::projectSoe(const PointStoreEvent &event,
    const PointBinding &binding, QStringView eventId, QStringView revision,
    quint64 sequence, QJsonObject *projected, QString *error)
{
    if (std::holds_alternative<Iec61850Address>(binding.address))
        return projectIec61850Soe(event, binding, eventId, revision, sequence, projected, error);
    return projectIec104Soe(event, binding, eventId, revision, sequence, projected, error);
}

bool PointObservationProjector::projectIec61850Update(const PointStoreEvent &event,
    const PointBinding &binding, quint64 sequence, QJsonObject *update, QString *error)
{
    if (!update || !sequence)
        return fail(error, QStringLiteral("INVALID_STREAM_SEQUENCE"));
    if (event.current.eventKind != PointEventKind::CurrentValue)
        return fail(error, QStringLiteral("SOE_REQUIRES_EVENT_STREAM"));
    if (!binding.enabled || binding.mode != BindingMode::DataInput
        || event.current.pointId != binding.pointId
        || event.propagation.originBindingId != binding.id
        || event.propagation.originChannelId != binding.channelId
        || !event.propagation.originGeneration
        || !validId(binding.id.value) || !validId(binding.pointId.value)
        || !validId(binding.channelId.value))
        return fail(error, QStringLiteral("SOURCE_BINDING_MISMATCH"));
    const auto *address = std::get_if<Iec61850Address>(&binding.address);
    if (!address || address->access != Iec61850Access::Observe
        || address->domain.isEmpty() || address->valueReference.isEmpty())
        return fail(error, QStringLiteral("IEC61850_OBSERVE_BINDING_REQUIRED"));

    QJsonObject value;
    if (address->doublePoint) {
        const auto *state = std::get_if<qint64>(&event.current.value);
        if (!state || *state < 0 || *state > 3)
            return fail(error, QStringLiteral("IEC61850_DBPOS_INVALID"));
        static const char *const names[]{"intermediate","off","on","indeterminate"};
        value = {{"kind","doublePoint"},{"value",QString::fromLatin1(names[*state])}};
    } else if (const auto *boolean = std::get_if<bool>(&event.current.value))
        value = {{QStringLiteral("kind"), QStringLiteral("singlePoint")},
                 {QStringLiteral("value"), *boolean}};
    else if (const auto *integer = std::get_if<qint64>(&event.current.value))
        value = {{QStringLiteral("kind"), QStringLiteral("int64")},
                 {QStringLiteral("value"), QString::number(*integer)}};
    else if (const auto *real = std::get_if<double>(&event.current.value);
             real && std::isfinite(*real))
        value = {{QStringLiteral("kind"), QStringLiteral("float64")},
                 {QStringLiteral("value"), *real}};
    else return fail(error, QStringLiteral("IEC61850_VALUE_INVALID"));

    const auto &quality = event.current.quality;
    if (quality.validity == Validity::Good
        && (quality.overflow || quality.outOfRange || quality.badReference || quality.oscillatory
            || quality.failure || quality.oldData || quality.inconsistent || quality.inaccurate
            || quality.blocked || quality.substituted))
        return fail(error, QStringLiteral("IEC61850_QUALITY_NOT_NORMALIZED"));
    QJsonValue raw(QJsonValue::Null);
    if (!quality.protocolRawCode.isEmpty()) {
        const auto decoded = PowerComm::Iec61850::decodeQuality(quality.protocolRawCode);
        if (!decoded || (quint8(quality.protocolRawCode.back()) & 0x07))
            return fail(error, QStringLiteral("IEC61850_QUALITY_RAW_INVALID"));
        using CoreValidity = PowerComm::Iec61850::QualityValidity;
        const auto originalValidity = decoded->validity == CoreValidity::Invalid
                || decoded->validity == CoreValidity::Reserved ? Validity::Bad
            : decoded->validity == CoreValidity::Questionable ? Validity::Suspect : Validity::Good;
        if (int(quality.validity) < int(originalValidity)
            || quality.overflow != decoded->overflow || quality.outOfRange != decoded->outOfRange
            || quality.badReference != decoded->badReference || quality.oscillatory != decoded->oscillatory
            || quality.failure != decoded->failure || quality.inconsistent != decoded->inconsistent
            || quality.inaccurate != decoded->inaccurate || quality.blocked != decoded->operatorBlocked
            || quality.substituted != decoded->substituted || quality.test != decoded->test
            || (decoded->oldData && !quality.oldData))
            return fail(error, QStringLiteral("IEC61850_QUALITY_RAW_MISMATCH"));
        raw = QJsonObject{{QStringLiteral("protocol"), QStringLiteral("iec61850")},
                         {QStringLiteral("bits"), QString::number(
                              PowerComm::Iec61850::encodeQuality(*decoded))}};
    } else if (quality.validity == Validity::Good) {
        return fail(error, QStringLiteral("IEC61850_QUALITY_MISSING"));
    }
    const QString validity = quality.validity == Validity::Good ? QStringLiteral("good")
        : quality.validity == Validity::Bad ? QStringLiteral("bad") : QStringLiteral("suspect");
    QJsonObject encodedQuality{{QStringLiteral("validity"), validity},
        {QStringLiteral("freshness"), quality.oldData ? QStringLiteral("stale") : QStringLiteral("fresh")},
        {QStringLiteral("test"), quality.test}, {QStringLiteral("substituted"), quality.substituted},
        {QStringLiteral("raw"), raw}};
    if (event.current.receiveTimestamp.kind != TimestampKind::AbsoluteUtc
        || !event.current.receiveTimestamp.isValid())
        return fail(error, QStringLiteral("RECEIVED_TIME_INVALID"));
    QJsonValue sourceTime(QJsonValue::Null);
    if (event.current.sourceTimestamp) {
        const auto &source = *event.current.sourceTimestamp;
        if (source.kind != TimestampKind::AbsoluteUtc || !source.isValid())
            return fail(error, QStringLiteral("SOURCE_TIME_UNRESOLVED"));
        QJsonObject encoded = timeFields(source.absoluteUtc.toUTC());
        // The raw IEC61850 fraction retains finer resolution than QDateTime's milliseconds.
        if (!source.quality.protocolRawCode.isEmpty()) {
            const auto native = PowerComm::Iec61850::decodeUtcTime(source.quality.protocolRawCode);
            if (!native || native->absoluteUtc != source.absoluteUtc.toUTC()
                || native->clockFailure != source.quality.clockFailure
                || native->clockNotSynchronized != source.quality.clockNotSynchronized
                || native->leapSecondKnown != source.quality.leapSecondKnown
                || int(native->accuracy) != source.quality.accuracy)
                return fail(error, QStringLiteral("IEC61850_TIME_RAW_MISMATCH"));
            const auto bytes = source.quality.protocolRawCode;
            quint32 seconds = 0;
            for (int i = 0; i < 4; ++i) seconds = (seconds << 8) | quint8(bytes.at(i));
            encoded.insert(QStringLiteral("seconds"), QString::number(seconds));
            encoded.insert(QStringLiteral("nanos"), int((quint64(native->fraction24) * 1000000000) >> 24));
        }
        encoded.insert(QStringLiteral("precision"), source.precisionBits == 10
            ? QStringLiteral("millisecond") : QStringLiteral("unknown"));
        encoded.insert(QStringLiteral("trust"), source.quality.clockFailure
            || source.quality.clockNotSynchronized ? QStringLiteral("untrusted") : QStringLiteral("trusted"));
        sourceTime = encoded;
    }
    *update = {{QStringLiteral("pointId"), binding.pointId.value},
        {QStringLiteral("bindingId"), binding.id.value},
        {QStringLiteral("channelId"), binding.channelId.value},
        {QStringLiteral("sourceGeneration"), QString::number(event.propagation.originGeneration)},
        {QStringLiteral("sequence"), QString::number(sequence)},
        {QStringLiteral("value"), value}, {QStringLiteral("quality"), encodedQuality},
        {QStringLiteral("sourceTime"), sourceTime},
        {QStringLiteral("receivedTime"), timeFields(event.current.receiveTimestamp.absoluteUtc.toUTC())}};
    if (error) error->clear();
    return true;
}

bool PointObservationProjector::projectIec61850Soe(const PointStoreEvent &event,
    const PointBinding &binding, QStringView eventId, QStringView revision,
    quint64 sequence, QJsonObject *projected, QString *error)
{
    if (!projected || !validId(eventId.toString()) || !validId(revision.toString())
        || event.current.eventKind != PointEventKind::SequenceOfEvents)
        return fail(error, QStringLiteral("IEC61850_SOE_CONTEXT_INVALID"));
    PointStoreEvent current = event;
    current.current.eventKind = PointEventKind::CurrentValue;
    QJsonObject value;
    if (!projectIec61850Update(current, binding, sequence, &value, error)) return false;
    value.insert(QStringLiteral("eventId"), eventId.toString());
    value.insert(QStringLiteral("eventKind"), QStringLiteral("pointTransition"));
    value.insert(QStringLiteral("sourceEventId"), QJsonValue::Null);
    value.insert(QStringLiteral("sourceSequence"), QJsonValue::Null);
    value.insert(QStringLiteral("effectiveConfigRevision"), revision.toString());
    value.insert(QStringLiteral("origin"), QStringLiteral("live"));
    *projected = std::move(value);
    if (error) error->clear();
    return true;
}

bool PointObservationProjector::projectIec104Update(
    const PointStoreEvent &event, const PointBinding &binding,
    quint64 streamSequence, QJsonObject *update, QString *error)
{
    if (!update || !streamSequence)
        return fail(error, QStringLiteral("INVALID_STREAM_SEQUENCE"));
    if (event.current.eventKind != PointEventKind::CurrentValue)
        return fail(error, QStringLiteral("SOE_REQUIRES_EVENT_STREAM"));
    if (!binding.enabled || binding.mode != BindingMode::DataInput
        || event.current.pointId != binding.pointId
        || event.propagation.originBindingId != binding.id
        || event.propagation.originChannelId != binding.channelId
        || !event.propagation.originGeneration
        || !validId(binding.id.value) || !validId(binding.pointId.value)
        || !validId(binding.channelId.value))
        return fail(error, QStringLiteral("SOURCE_BINDING_MISMATCH"));
    const auto *address = std::get_if<Iec104Address>(&binding.address);
    if (!address)
        return fail(error, QStringLiteral("IEC104_BINDING_REQUIRED"));

    QJsonObject value;
    if (!valueFields(event.current.value, address->typeId, &value, error))
        return false;

    const Quality &quality = event.current.quality;
    if (quality.protocolRawCode.size() != 1 || quality.outOfRange
        || quality.badReference || quality.oscillatory || quality.failure
        || quality.inaccurate || quality.inconsistent)
        return fail(error, QStringLiteral("IEC104_QUALITY_UNREPRESENTABLE"));
    const auto rawBits = quint8(quality.protocolRawCode.at(0));
    const bool counter = address->typeId == 15 || address->typeId == 37;
    if (counter && (quality.overflow || quality.blocked || quality.substituted
        || quality.oldData || quality.validity != ((rawBits & 0x80) ? Validity::Bad : Validity::Good)))
        return fail(error, QStringLiteral("IEC104_BCR_QUALITY_RAW_MISMATCH"));
    if (!counter && (quality.overflow != bool(rawBits & 0x01)
        || quality.blocked != bool(rawBits & 0x10)
        || quality.substituted != bool(rawBits & 0x20)
        || quality.oldData != bool(rawBits & 0x40)
        || (bool(rawBits & 0x80) != (quality.validity == Validity::Bad))
        || ((rawBits & 0x71) && quality.validity == Validity::Good)))
        return fail(error, QStringLiteral("IEC104_QUALITY_RAW_MISMATCH"));
    QString validity;
    switch (quality.validity) {
    case Validity::Good: validity = QStringLiteral("good"); break;
    case Validity::Suspect: validity = QStringLiteral("suspect"); break;
    case Validity::Bad: validity = QStringLiteral("bad"); break;
    }
    QJsonObject encodedQuality{
        {QStringLiteral("validity"), validity},
        {QStringLiteral("freshness"), quality.oldData
             ? QStringLiteral("stale") : QStringLiteral("fresh")},
        {QStringLiteral("test"), quality.test},
        {QStringLiteral("substituted"), quality.substituted},
        {QStringLiteral("raw"), QJsonObject{
             {QStringLiteral("protocol"), counter ? QStringLiteral("iec104-bcr") : QStringLiteral("iec104")},
             {QStringLiteral("bits"), QString::number(rawBits)}}}};

    if (event.current.receiveTimestamp.kind != TimestampKind::AbsoluteUtc
        || !event.current.receiveTimestamp.isValid())
        return fail(error, QStringLiteral("RECEIVED_TIME_INVALID"));
    const QDateTime received = event.current.receiveTimestamp.absoluteUtc.toUTC();
    QJsonValue sourceTime(QJsonValue::Null);
    if (address->typeId == 37 && (!event.current.sourceTimestamp
        || event.current.sourceTimestamp->precisionBits != 10))
        return fail(error, QStringLiteral("IEC104_COUNTER_SOURCE_TIME_REQUIRED"));
    if (address->typeId == 15 && event.current.sourceTimestamp)
        return fail(error, QStringLiteral("IEC104_COUNTER_UNEXPECTED_SOURCE_TIME"));
    if (event.current.sourceTimestamp) {
        const Timestamp &source = *event.current.sourceTimestamp;
        if (source.kind != TimestampKind::AbsoluteUtc || !source.isValid())
            return fail(error, QStringLiteral("SOURCE_TIME_UNRESOLVED"));
        QJsonObject encoded = timeFields(source.absoluteUtc.toUTC());
        encoded.insert(QStringLiteral("precision"), source.precisionBits == 10
            ? QStringLiteral("millisecond") : QStringLiteral("unknown"));
        encoded.insert(QStringLiteral("trust"),
            source.quality.clockFailure || source.quality.clockNotSynchronized
                ? QStringLiteral("untrusted") : QStringLiteral("trusted"));
        sourceTime = encoded;
    }

    *update = {
        {QStringLiteral("pointId"), binding.pointId.value},
        {QStringLiteral("bindingId"), binding.id.value},
        {QStringLiteral("channelId"), binding.channelId.value},
        {QStringLiteral("sourceGeneration"),
         QString::number(event.propagation.originGeneration)},
        {QStringLiteral("sequence"), QString::number(streamSequence)},
        {QStringLiteral("value"), value},
        {QStringLiteral("quality"), encodedQuality},
        {QStringLiteral("sourceTime"), sourceTime},
        {QStringLiteral("receivedTime"), timeFields(received)}};
    if (error) error->clear();
    return true;
}

bool PointObservationProjector::projectIec104Soe(
    const PointStoreEvent &event, const PointBinding &binding,
    QStringView eventId, QStringView effectiveConfigRevision,
    quint64 eventSequence, QJsonObject *projected, QString *error)
{
    if (!projected || !validId(eventId.toString())
        || !validId(effectiveConfigRevision.toString())
        || event.current.eventKind != PointEventKind::SequenceOfEvents)
        return fail(error, QStringLiteral("IEC104_SOE_CONTEXT_INVALID"));
    const auto *address = std::get_if<Iec104Address>(&binding.address);
    if (address && (address->typeId == 15 || address->typeId == 16 || address->typeId == 37))
        return fail(error, QStringLiteral("IEC104_COUNTER_NOT_SOE"));
    PointStoreEvent current = event;
    current.current.eventKind = PointEventKind::CurrentValue;
    QJsonObject value;
    if (!projectIec104Update(current, binding, eventSequence, &value, error))
        return false;
    value.remove(QStringLiteral("sequence"));
    value.insert(QStringLiteral("eventId"), eventId.toString());
    value.insert(QStringLiteral("eventKind"), QStringLiteral("pointTransition"));
    value.insert(QStringLiteral("sequence"), QString::number(eventSequence));
    value.insert(QStringLiteral("sourceEventId"), QJsonValue::Null);
    value.insert(QStringLiteral("sourceSequence"), QJsonValue::Null);
    value.insert(QStringLiteral("effectiveConfigRevision"),
                 effectiveConfigRevision.toString());
    value.insert(QStringLiteral("origin"), QStringLiteral("live"));
    *projected = std::move(value);
    if (error) error->clear();
    return true;
}

} // namespace PowerCommForwarder::Scada
