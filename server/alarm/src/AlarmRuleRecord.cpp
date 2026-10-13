#include "powercommscada/alarm/AlarmRuleRecord.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <cmath>

namespace powercommscada::alarm {
namespace {
bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}
QString kindName(AlarmConditionKind kind)
{
    switch (kind) {
    case AlarmConditionKind::BooleanEquals: return QStringLiteral("booleanEquals");
    case AlarmConditionKind::DoublePointEquals: return QStringLiteral("doublePointEquals");
    case AlarmConditionKind::AnalogHigh: return QStringLiteral("analogHigh");
    case AlarmConditionKind::AnalogLow: return QStringLiteral("analogLow");
    case AlarmConditionKind::QualityAbnormal: return QStringLiteral("qualityAbnormal");
    }
    return {};
}
bool parseKind(QStringView text, AlarmConditionKind *kind)
{
    for (auto candidate : {AlarmConditionKind::BooleanEquals, AlarmConditionKind::DoublePointEquals,
            AlarmConditionKind::AnalogHigh, AlarmConditionKind::AnalogLow, AlarmConditionKind::QualityAbnormal}) {
        if (text == kindName(candidate)) { *kind = candidate; return true; }
    }
    return false;
}
bool readDelay(const QJsonValue &value, quint64 *delay)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 0 || number > 86400000 || number != std::floor(number)) return false;
    *delay = quint64(number);
    return true;
}
}

bool validateAlarmRuleRecord(const AlarmRuleRecord &record)
{
    return record.rowVersion > 0 && validateAlarmRule(record.rule)
        && (record.rule.doublePointValue == realtime::DoublePointState::Off
            || record.rule.doublePointValue == realtime::DoublePointState::On)
        && (!record.enabled || record.rule.nodeId != QStringLiteral("unassigned"));
}

QByteArray encodeAlarmRule(const AlarmRule &rule)
{
    if (!validateAlarmRule(rule)
        || (rule.doublePointValue != realtime::DoublePointState::Off
            && rule.doublePointValue != realtime::DoublePointState::On)) return {};
    return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"projectId", rule.projectId},
        {"nodeId", rule.nodeId}, {"ruleId", rule.ruleId}, {"ruleVersion", rule.ruleVersion},
        {"configRevision", rule.configRevision}, {"pointId", rule.pointId}, {"bindingId", rule.bindingId},
        {"channelId", rule.channelId}, {"kind", kindName(rule.kind)}, {"booleanValue", rule.booleanValue},
        {"doublePointValue", rule.doublePointValue == realtime::DoublePointState::Off ? "off" : "on"},
        {"threshold", rule.threshold == 0.0 ? 0.0 : rule.threshold},
        {"hysteresis", rule.hysteresis == 0.0 ? 0.0 : rule.hysteresis},
        {"activationDelayMillis", double(rule.activationDelayMillis)},
        {"recoveryDelayMillis", double(rule.recoveryDelayMillis)}}).toJson(QJsonDocument::Compact);
}

bool decodeAlarmRule(QByteArrayView payload, AlarmRule *rule, QString *error)
{
    if (!rule || payload.isEmpty() || payload.size() > MaximumAlarmRuleBytes)
        return fail(u"告警规则为空或超过大小限制", error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"告警规则不是有效 JSON 对象", error);
    const auto object = document.object();
    const QSet<QString> keys{"schemaVersion", "projectId", "nodeId", "ruleId", "ruleVersion",
        "configRevision", "pointId", "bindingId", "channelId", "kind", "booleanValue",
        "doublePointValue", "threshold", "hysteresis", "activationDelayMillis", "recoveryDelayMillis"};
    if (object.size() != keys.size()) return fail(u"告警规则字段不完整", error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.contains(it.key())) return fail(u"告警规则包含未知字段", error);
    AlarmRule result;
    if (!object.value("schemaVersion").isDouble() || object.value("schemaVersion").toDouble() != 1
        || !object.value("booleanValue").isBool() || !object.value("threshold").isDouble()
        || !object.value("hysteresis").isDouble()
        || !parseKind(object.value("kind").toString(), &result.kind)
        || !readDelay(object.value("activationDelayMillis"), &result.activationDelayMillis)
        || !readDelay(object.value("recoveryDelayMillis"), &result.recoveryDelayMillis))
        return fail(u"告警规则版本、条件或参数无效", error);
    result.projectId = object.value("projectId").toString();
    result.nodeId = object.value("nodeId").toString();
    result.ruleId = object.value("ruleId").toString();
    result.ruleVersion = object.value("ruleVersion").toString();
    result.configRevision = object.value("configRevision").toString();
    result.pointId = object.value("pointId").toString();
    result.bindingId = object.value("bindingId").toString();
    result.channelId = object.value("channelId").toString();
    result.booleanValue = object.value("booleanValue").toBool();
    const auto doublePoint = object.value("doublePointValue").toString();
    if (doublePoint != u"off" && doublePoint != u"on") return fail(u"告警双点状态无效", error);
    result.doublePointValue = doublePoint == u"off" ? realtime::DoublePointState::Off : realtime::DoublePointState::On;
    result.threshold = object.value("threshold").toDouble();
    result.hysteresis = object.value("hysteresis").toDouble();
    if (!validateAlarmRule(result)) return fail(u"告警规则标识、条件或边界无效", error);
    *rule = std::move(result);
    if (error) error->clear();
    return true;
}
} // namespace powercommscada::alarm
