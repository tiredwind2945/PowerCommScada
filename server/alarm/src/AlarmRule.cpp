#include "powercommscada/alarm/AlarmRule.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QSet>
#include <QRegularExpression>

#include <cmath>

namespace powercommscada::alarm {
namespace {

// Compare int64 to a finite float64 boundary without rounding the sample.
// Check the half-open int64 range before casting (double(max) is 2^63).
int compareInteger(qint64 value, double boundary)
{
    if (boundary >= 0x1p63) return -1;
    if (boundary < -0x1p63) return 1;
    const qint64 whole = static_cast<qint64>(boundary);
    if (value < whole) return -1;
    if (value > whole) return 1;
    const double fraction = boundary - std::trunc(boundary);
    return fraction > 0 ? -1 : fraction < 0 ? 1 : 0;
}

constexpr quint64 MaximumDelayMillis = 24ULL * 60 * 60 * 1000;

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}

bool validDoublePoint(realtime::DoublePointState value)
{
    switch (value) {
    case realtime::DoublePointState::Intermediate:
    case realtime::DoublePointState::Off:
    case realtime::DoublePointState::On:
    case realtime::DoublePointState::Indeterminate: return true;
    }
    return false;
}

bool validValue(const realtime::TypedValue &value)
{
    if (value.valueless_by_exception()) return false;
    if (const auto *number = std::get_if<double>(&value))
        return std::isfinite(*number);
    if (const auto *doublePoint = std::get_if<realtime::DoublePointState>(&value))
        return validDoublePoint(*doublePoint);
    if (const auto *decimal = std::get_if<realtime::DecimalValue>(&value))
        return decimal->scale >= 0 && decimal->scale <= 18;
    if (const auto *enumeration = std::get_if<realtime::EnumerationValue>(&value))
        return !enumeration->code.isEmpty() && enumeration->code.size() <= 128;
    if (const auto *text = std::get_if<QString>(&value))
        return text->size() <= 4096;
    return true;
}

bool validSourceTime(const std::optional<realtime::SourceInstant> &time)
{
    if (!time) return true;
    const quint32 nanos = time->instant.nanos;
    if (nanos > 999999999) return false;
    switch (time->precision) {
    case realtime::TimePrecision::Second: return nanos == 0;
    case realtime::TimePrecision::Millisecond: return nanos % 1000000 == 0;
    case realtime::TimePrecision::Microsecond: return nanos % 1000 == 0;
    case realtime::TimePrecision::Nanosecond:
    case realtime::TimePrecision::Unknown: return true;
    }
    return false;
}

bool validPoint(const AlarmRule &rule, const realtime::PointState &point)
{
    if (point.pointId != rule.pointId || point.bindingId != rule.bindingId
        || point.channelId != rule.channelId || (rule.calculation?point.sourceGeneration!=0:point.sourceGeneration==0)
        || !validValue(point.value) || point.receivedTime.nanos > 999999999
        || !validSourceTime(point.sourceTime))
        return false;
    switch (point.quality.validity) {
    case realtime::Validity::Good:
    case realtime::Validity::Suspect:
    case realtime::Validity::Bad: break;
    default: return false;
    }
    switch (point.quality.freshness) {
    case realtime::Freshness::Fresh:
    case realtime::Freshness::Stale:
    case realtime::Freshness::Unknown: break;
    default: return false;
    }
    return !point.quality.raw || stableId(point.quality.raw->protocol);
}

bool abnormalQuality(const realtime::Quality &quality)
{
    return quality.validity != realtime::Validity::Good
        || quality.freshness != realtime::Freshness::Fresh
        || quality.test || quality.substituted;
}

} // namespace

bool connectionAlarm(const AlarmRule &rule)
{ return rule.kind==AlarmConditionKind::NodeConnectionLost || rule.kind==AlarmConditionKind::ChannelConnectionLost; }

AlarmConditionKind alarmRuleSourceKind(const AlarmRule &rule)
{
    return rule.kind == AlarmConditionKind::Compound && !rule.conditions.isEmpty()
        ? rule.conditions.first().kind : rule.kind;
}

QVector<AlarmInhibition> alarmRuleReferences(const AlarmRule &rule)
{
    auto result=rule.inputs;if(rule.inhibition)result.append(*rule.inhibition);return result;
}
bool ordinaryCompositeSource(const AlarmRule &rule)
{
    return !rule.calculation && !rule.inhibition && rule.kind!=AlarmConditionKind::CrossPoint && !connectionAlarm(rule)
        && rule.kind!=AlarmConditionKind::HeartbeatTimeout && rule.kind!=AlarmConditionKind::QualityAbnormal;
}
bool validateAlarmRule(const AlarmRule &rule)
{
    if(!rule.timingPolicy.isEmpty()){
        if(!observationMono(rule)||rule.calculation||rule.severity.isEmpty()||rule.activationDelayMillis>MaximumDelayMillis||rule.recoveryDelayMillis>MaximumDelayMillis)return false;
        auto legacy=rule;legacy.timingPolicy.clear();
        if(legacy.kind==AlarmConditionKind::CrossPoint)legacy.activationDelayMillis=legacy.recoveryDelayMillis=0;
        return validateAlarmRule(legacy);
    }
    if(rule.calculation){
        const auto &source=*rule.calculation;QSet<QString> dependencies;
        if(!rule.nodeId.isEmpty()||!rule.bindingId.isEmpty()||!rule.channelId.isEmpty()||rule.inhibition||!rule.inputs.isEmpty()||!rule.conditions.isEmpty()||rule.activationDelayMillis||rule.recoveryDelayMillis||rule.severity.isEmpty()
            ||(rule.kind!=AlarmConditionKind::BooleanEquals&&rule.kind!=AlarmConditionKind::AnalogHigh&&rule.kind!=AlarmConditionKind::AnalogLow&&rule.kind!=AlarmConditionKind::IntegerHigh&&rule.kind!=AlarmConditionKind::IntegerLow)
            ||!QRegularExpression(QStringLiteral("\\A[a-f0-9]{64}\\z")).match(source.definitionSha256).hasMatch()||source.dependencies.isEmpty()||source.dependencies.size()>64)return false;
        for(const auto &id:source.dependencies){if(!stableId(id)||id==rule.pointId||dependencies.contains(id))return false;dependencies.insert(id);}
    }
    if (rule.inhibition) {
        const auto &gate = *rule.inhibition;
        if (rule.severity.isEmpty() || !stableId(gate.ruleId) || gate.ruleId == rule.ruleId
            || !stableId(gate.pointId) || !stableId(gate.bindingId) || !stableId(gate.channelId)
            || rule.kind == AlarmConditionKind::HeartbeatTimeout || connectionAlarm(rule) || rule.kind == AlarmConditionKind::CrossPoint)
            return false;
    }
    if (rule.severity.isEmpty() ? !rule.guidance.isEmpty()
        : (rule.severity != u"information" && rule.severity != u"warning"
           && rule.severity != u"major" && rule.severity != u"critical")) return false;
    if (rule.guidance.size() > 1024) return false;
    for (const auto character : rule.guidance)
        if (character.unicode() < 32 && character != QChar('\n')
            && character != QChar('\r') && character != QChar('\t')) return false;

    if (!stableId(rule.projectId) || (!rule.calculation&&!stableId(rule.nodeId)) || !stableId(rule.ruleId)
        || !stableId(rule.ruleVersion) || !stableId(rule.configRevision)
        || !stableId(rule.pointId) || (!rule.calculation&&(!stableId(rule.bindingId)
        || !stableId(rule.channelId))) || !validDoublePoint(rule.doublePointValue)
        || !std::isfinite(rule.threshold) || !std::isfinite(rule.hysteresis)
        || rule.hysteresis < 0.0
        || rule.activationDelayMillis > MaximumDelayMillis
        || rule.recoveryDelayMillis > MaximumDelayMillis)
        return false;

    if (rule.kind == AlarmConditionKind::CrossPoint) {
        if (rule.inputs.size()<2 || rule.inputs.size()>8 || rule.severity.isEmpty() || rule.inhibition
            || !rule.conditions.isEmpty() || rule.threshold!=0 || rule.hysteresis!=0 || rule.activationDelayMillis || rule.recoveryDelayMillis
            || (rule.combination!=AlarmCombination::All && rule.combination!=AlarmCombination::Any)) return false;
        QSet<QString> rules,points;
        for (const auto &ref:rule.inputs) {
            if(!stableId(ref.ruleId)||ref.ruleId==rule.ruleId||!stableId(ref.pointId)||!stableId(ref.bindingId)||!stableId(ref.channelId)||rules.contains(ref.ruleId))return false;
            rules.insert(ref.ruleId);points.insert(ref.pointId);
        }
        const auto &first=rule.inputs.first();
        return points.size()>=2 && first.pointId==rule.pointId && first.bindingId==rule.bindingId && first.channelId==rule.channelId;
    }
    if (!rule.inputs.isEmpty()) return false;
    if (rule.kind == AlarmConditionKind::Compound) {
        if (rule.conditions.size() < 2 || rule.conditions.size() > 8 || rule.severity.isEmpty()
            || rule.threshold != 0 || rule.hysteresis != 0
            || (rule.combination != AlarmCombination::All && rule.combination != AlarmCombination::Any)) return false;
        const auto integer = [](AlarmConditionKind kind) { return kind == AlarmConditionKind::IntegerHigh || kind == AlarmConditionKind::IntegerLow; };
        const bool integerSource = integer(rule.conditions.first().kind);
        for (const auto &condition : rule.conditions) {
            if ((condition.kind != AlarmConditionKind::AnalogHigh && condition.kind != AlarmConditionKind::AnalogLow && !integer(condition.kind))
                || integer(condition.kind) != integerSource) return false;
            auto leaf = rule; leaf.conditions.clear(); leaf.combination = AlarmCombination::All;
            leaf.kind = condition.kind; leaf.threshold = condition.threshold; leaf.hysteresis = condition.hysteresis;
            if (!validateAlarmRule(leaf)) return false;
        }
        return true;
    }
    if (!rule.conditions.isEmpty() || rule.combination != AlarmCombination::All) return false;
    switch (rule.kind) {
    case AlarmConditionKind::CrossPoint:
    case AlarmConditionKind::Compound: return false; // Validated above.
    case AlarmConditionKind::ChannelConnectionLost:
    case AlarmConditionKind::NodeConnectionLost:
    case AlarmConditionKind::HeartbeatTimeout:
        return !rule.severity.isEmpty() && rule.activationDelayMillis >= 100
            && rule.recoveryDelayMillis == 0 && rule.threshold == 0.0 && rule.hysteresis == 0.0;
    case AlarmConditionKind::BooleanEquals:
    case AlarmConditionKind::QualityAbnormal:
        return rule.threshold == 0.0 && rule.hysteresis == 0.0;
    case AlarmConditionKind::DoublePointEquals:
        return rule.threshold == 0.0 && rule.hysteresis == 0.0
            && (rule.doublePointValue == realtime::DoublePointState::Off
                || rule.doublePointValue == realtime::DoublePointState::On);
    case AlarmConditionKind::AnalogHigh:
    case AlarmConditionKind::AnalogLow:
    case AlarmConditionKind::IntegerHigh:
    case AlarmConditionKind::IntegerLow:
        if (!std::isfinite(rule.threshold - rule.hysteresis)
            || !std::isfinite(rule.threshold + rule.hysteresis)) return false;
        // Nonzero hysteresis must change the float64 recovery boundary. If it
        // rounds back to the activation threshold, unchanged input could
        // alternate activation/recovery while contradicting the rule setting.
        return rule.hysteresis == 0.0
            || ((rule.kind == AlarmConditionKind::AnalogHigh || rule.kind == AlarmConditionKind::IntegerHigh)
                ? rule.threshold - rule.hysteresis != rule.threshold
                : rule.threshold + rule.hysteresis != rule.threshold);
    }
    return false;
}

AlarmCondition evaluateAlarmCondition(const AlarmRule &rule,
                                      const realtime::PointState &point,
                                      bool currentlyActive)
{
    if (!validateAlarmRule(rule) || (connectionAlarm(rule) || rule.kind == AlarmConditionKind::CrossPoint) || !validPoint(rule, point))
        return AlarmCondition::Invalid;
    if (rule.kind == AlarmConditionKind::Compound) {
        bool combined = rule.combination == AlarmCombination::All;
        for (const auto &condition : rule.conditions) {
            auto leaf = rule; leaf.conditions.clear(); leaf.combination = AlarmCombination::All;
            leaf.kind = condition.kind; leaf.threshold = condition.threshold; leaf.hysteresis = condition.hysteresis;
            const auto value = evaluateAlarmCondition(leaf, point, currentlyActive);
            if (value == AlarmCondition::Invalid || value == AlarmCondition::Indeterminate) return value;
            if (rule.combination == AlarmCombination::All) combined = combined && value == AlarmCondition::Abnormal;
            else combined = combined || value == AlarmCondition::Abnormal;
        }
        return combined ? AlarmCondition::Abnormal : AlarmCondition::Normal;
    }
    if (rule.kind == AlarmConditionKind::QualityAbnormal)
        return abnormalQuality(point.quality)
            ? AlarmCondition::Abnormal : AlarmCondition::Normal;

    // A mismatched, otherwise valid source type cannot be compared by silently
    // converting integer, counter, decimal, enumeration, or text semantics.
    if (((rule.kind == AlarmConditionKind::BooleanEquals || rule.kind == AlarmConditionKind::HeartbeatTimeout)
         && !std::holds_alternative<bool>(point.value))
        || (rule.kind == AlarmConditionKind::DoublePointEquals
            && !std::holds_alternative<realtime::DoublePointState>(point.value))
        || ((rule.kind == AlarmConditionKind::AnalogHigh
             || rule.kind == AlarmConditionKind::AnalogLow)
            && !std::holds_alternative<double>(point.value))
        || ((rule.kind == AlarmConditionKind::IntegerHigh || rule.kind == AlarmConditionKind::IntegerLow)
            && !std::holds_alternative<qint64>(point.value)))
        return AlarmCondition::Invalid;
    if (abnormalQuality(point.quality)) return AlarmCondition::Indeterminate;

    bool abnormal = false;
    switch (rule.kind) {
    case AlarmConditionKind::BooleanEquals:
        abnormal = std::get<bool>(point.value) == rule.booleanValue;
        break;
    case AlarmConditionKind::DoublePointEquals: {
        const auto value = std::get<realtime::DoublePointState>(point.value);
        if (value == realtime::DoublePointState::Intermediate
            || value == realtime::DoublePointState::Indeterminate)
            return AlarmCondition::Indeterminate;
        abnormal = value == rule.doublePointValue;
        break;
    }
    case AlarmConditionKind::AnalogHigh: {
        const double value = std::get<double>(point.value);
        // With zero hysteresis, equality remains active so an unchanged value
        // at the activation threshold cannot alternate activation/recovery.
        abnormal = !currentlyActive ? value >= rule.threshold
            : rule.hysteresis == 0.0 ? value >= rule.threshold
            : value > rule.threshold - rule.hysteresis;
        break;
    }
    case AlarmConditionKind::AnalogLow: {
        const double value = std::get<double>(point.value);
        abnormal = !currentlyActive ? value <= rule.threshold
            : rule.hysteresis == 0.0 ? value <= rule.threshold
            : value < rule.threshold + rule.hysteresis;
        break;
    }
    case AlarmConditionKind::IntegerHigh:
    case AlarmConditionKind::IntegerLow: {
        const bool high = rule.kind == AlarmConditionKind::IntegerHigh;
        const bool recovery = currentlyActive && rule.hysteresis != 0.0;
        const double boundary = recovery ? (high ? rule.threshold - rule.hysteresis
                                                : rule.threshold + rule.hysteresis) : rule.threshold;
        const int comparison = compareInteger(std::get<qint64>(point.value), boundary);
        abnormal = high ? (recovery ? comparison > 0 : comparison >= 0)
                        : (recovery ? comparison < 0 : comparison <= 0);
        break;
    }
    case AlarmConditionKind::CrossPoint:
    case AlarmConditionKind::ChannelConnectionLost:
    case AlarmConditionKind::NodeConnectionLost:
    case AlarmConditionKind::Compound: return AlarmCondition::Invalid;
    case AlarmConditionKind::HeartbeatTimeout: return AlarmCondition::Normal;
    case AlarmConditionKind::QualityAbnormal: break;
    }
    return abnormal ? AlarmCondition::Abnormal : AlarmCondition::Normal;
}

QByteArray alarmRuleFingerprint(const AlarmRule &rule)
{
    if (!validateAlarmRule(rule)) return {};
    if(observationMono(rule))return QCryptographicHash::hash(QByteArrayLiteral("PowerCommSCADA.ObservationMonoRule.v1\0")+encodeAlarmRule(rule),QCryptographicHash::Sha256).toHex();
    if(rule.calculation){QByteArray canonical;QDataStream stream(&canonical,QIODevice::WriteOnly);stream.setVersion(QDataStream::Qt_6_0);stream.setByteOrder(QDataStream::BigEndian);stream.setFloatingPointPrecision(QDataStream::DoublePrecision);auto dependencies=rule.calculation->dependencies;dependencies.sort(Qt::CaseSensitive);
        stream<<QByteArrayLiteral("PowerCommSCADA.CalculatedAlarmRule.v1")<<rule.projectId<<rule.ruleId<<rule.ruleVersion<<rule.configRevision<<rule.pointId<<quint8(rule.kind)<<quint8(rule.booleanValue)<<(rule.threshold==0.0?0.0:rule.threshold)<<(rule.hysteresis==0.0?0.0:rule.hysteresis)<<rule.severity<<(rule.guidance.isNull()?QStringLiteral(""):rule.guidance)<<rule.calculation->definitionSha256<<dependencies;
        return stream.status()==QDataStream::Ok?QCryptographicHash::hash(canonical,QCryptographicHash::Sha256).toHex():QByteArray{};}
    QByteArray canonical;
    QDataStream stream(&canonical, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setByteOrder(QDataStream::BigEndian);
    stream.setFloatingPointPrecision(QDataStream::DoublePrecision);
    stream << QByteArrayLiteral("PowerCommSCADA.AlarmRule.v1")
           << rule.projectId << rule.nodeId << rule.ruleId << rule.ruleVersion
           << rule.configRevision << rule.pointId << rule.bindingId
           << rule.channelId << quint8(rule.kind) << quint8(rule.booleanValue)
           << quint8(rule.doublePointValue)
           << (rule.threshold == 0.0 ? 0.0 : rule.threshold)
           << (rule.hysteresis == 0.0 ? 0.0 : rule.hysteresis)
           << rule.activationDelayMillis << rule.recoveryDelayMillis;
    if (!rule.severity.isEmpty())
        stream << QByteArrayLiteral("PowerCommSCADA.AlarmPresentation.v3") << rule.severity
               << ((rule.kind == AlarmConditionKind::CrossPoint || rule.inhibition || rule.kind == AlarmConditionKind::HeartbeatTimeout || rule.kind == AlarmConditionKind::Compound || connectionAlarm(rule)) && rule.guidance.isNull() ? QStringLiteral("") : rule.guidance);
    if (rule.kind == AlarmConditionKind::Compound) {
        stream << QByteArrayLiteral("PowerCommSCADA.AlarmCompound.v5") << quint8(rule.combination) << quint8(rule.conditions.size());
        for (const auto &condition : rule.conditions)
            stream << quint8(condition.kind) << (condition.threshold == 0.0 ? 0.0 : condition.threshold)
                   << (condition.hysteresis == 0.0 ? 0.0 : condition.hysteresis);
    }
    if (stream.status() != QDataStream::Ok) return {};
    if(rule.kind==AlarmConditionKind::CrossPoint){
        stream<<QByteArrayLiteral("PowerCommSCADA.AlarmCrossPoint.v8")<<quint8(rule.combination)<<quint8(rule.inputs.size());
        for(const auto &ref:rule.inputs)stream<<ref.ruleId<<ref.pointId<<ref.bindingId<<ref.channelId;
    }
    if (rule.inhibition)
        stream << QByteArrayLiteral("PowerCommSCADA.AlarmInhibition.v7") << rule.inhibition->ruleId
               << rule.inhibition->pointId << rule.inhibition->bindingId << rule.inhibition->channelId;
    if (stream.status() != QDataStream::Ok) return {};
    return QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex();
}

} // namespace powercommscada::alarm
