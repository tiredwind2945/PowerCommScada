#include "powercommscada/alarm/AlarmRuleRecord.h"

#include <QJsonDocument>
#include <QJsonArray>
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
    case AlarmConditionKind::Compound: return QStringLiteral("compound");
    case AlarmConditionKind::HeartbeatTimeout: return QStringLiteral("heartbeatTimeout");
    case AlarmConditionKind::BooleanEquals: return QStringLiteral("booleanEquals");
    case AlarmConditionKind::DoublePointEquals: return QStringLiteral("doublePointEquals");
    case AlarmConditionKind::AnalogHigh: return QStringLiteral("analogHigh");
    case AlarmConditionKind::AnalogLow: return QStringLiteral("analogLow");
    case AlarmConditionKind::IntegerHigh: return QStringLiteral("integerHigh");
    case AlarmConditionKind::IntegerLow: return QStringLiteral("integerLow");
    case AlarmConditionKind::QualityAbnormal: return QStringLiteral("qualityAbnormal");
    }
    return {};
}
bool parseKind(QStringView text, AlarmConditionKind *kind)
{
    for (auto candidate : {AlarmConditionKind::BooleanEquals, AlarmConditionKind::DoublePointEquals,
            AlarmConditionKind::AnalogHigh, AlarmConditionKind::AnalogLow, AlarmConditionKind::QualityAbnormal, AlarmConditionKind::IntegerHigh, AlarmConditionKind::IntegerLow, AlarmConditionKind::HeartbeatTimeout, AlarmConditionKind::Compound}) {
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
    QJsonObject object{{"schemaVersion", rule.kind == AlarmConditionKind::Compound ? 5 : rule.kind == AlarmConditionKind::HeartbeatTimeout ? 4 : !rule.severity.isEmpty() ? 3 : (rule.kind == AlarmConditionKind::IntegerHigh || rule.kind == AlarmConditionKind::IntegerLow) ? 2 : 1}, {"projectId", rule.projectId},
        {"nodeId", rule.nodeId}, {"ruleId", rule.ruleId}, {"ruleVersion", rule.ruleVersion},
        {"configRevision", rule.configRevision}, {"pointId", rule.pointId}, {"bindingId", rule.bindingId},
        {"channelId", rule.channelId}, {"kind", kindName(rule.kind)}, {"booleanValue", rule.booleanValue},
        {"doublePointValue", rule.doublePointValue == realtime::DoublePointState::Off ? "off" : "on"},
        {"threshold", rule.threshold == 0.0 ? 0.0 : rule.threshold},
        {"hysteresis", rule.hysteresis == 0.0 ? 0.0 : rule.hysteresis},
        {"activationDelayMillis", double(rule.activationDelayMillis)},
        {"recoveryDelayMillis", double(rule.recoveryDelayMillis)}};
    if (!rule.severity.isEmpty()) { object["severity"] = rule.severity; object["guidance"] = rule.guidance; }
    if (rule.kind == AlarmConditionKind::Compound) {
        object["combination"] = rule.combination == AlarmCombination::All ? "all" : "any";
        QJsonArray conditions;
        for (const auto &condition : rule.conditions) conditions.append(QJsonObject{
            {"kind", kindName(condition.kind)}, {"threshold", condition.threshold == 0.0 ? 0.0 : condition.threshold},
            {"hysteresis", condition.hysteresis == 0.0 ? 0.0 : condition.hysteresis}});
        object["conditions"] = conditions;
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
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
    QSet<QString> keys{"schemaVersion", "projectId", "nodeId", "ruleId", "ruleVersion",
        "configRevision", "pointId", "bindingId", "channelId", "kind", "booleanValue",
        "doublePointValue", "threshold", "hysteresis", "activationDelayMillis", "recoveryDelayMillis"};
    const bool compound = object.value("schemaVersion").toDouble() == 5;
    const bool heartbeat = object.value("schemaVersion").toDouble() == 4;
    const bool presentation = object.value("schemaVersion").toDouble() == 3 || heartbeat || compound;
    if (compound) { keys.insert("combination"); keys.insert("conditions"); }
    if (presentation) { keys.insert("severity"); keys.insert("guidance"); }
    if (object.size() != keys.size()) return fail(u"告警规则字段不完整", error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.contains(it.key())) return fail(u"告警规则包含未知字段", error);
    AlarmRule result;
    if (!object.value("schemaVersion").isDouble() || (object.value("schemaVersion").toDouble() != 1 && object.value("schemaVersion").toDouble() != 2 && !presentation)
        || !object.value("booleanValue").isBool() || !object.value("threshold").isDouble()
        || !object.value("hysteresis").isDouble()
        || !parseKind(object.value("kind").toString(), &result.kind)
        || !readDelay(object.value("activationDelayMillis"), &result.activationDelayMillis)
        || !readDelay(object.value("recoveryDelayMillis"), &result.recoveryDelayMillis))
        return fail(u"告警规则版本、条件或参数无效", error);
    if (compound != (result.kind == AlarmConditionKind::Compound)) return fail(u"复合条件须使用版本5", error);
    if (heartbeat != (result.kind == AlarmConditionKind::HeartbeatTimeout))
        return fail(u"心跳规则须使用版本4", error);
    const bool integerRule = result.kind == AlarmConditionKind::IntegerHigh || result.kind == AlarmConditionKind::IntegerLow;
    if (!presentation && object.value("schemaVersion").toDouble() != (integerRule ? 2 : 1))
        return fail(u"告警规则版本与数值类型不匹配", error);
    if (presentation) {
        if (!object.value("severity").isString() || object.value("severity").toString().isEmpty()
            || !object.value("guidance").isString()) return fail(u"告警等级或处置提示无效", error);
        result.severity = object.value("severity").toString(); result.guidance = object.value("guidance").toString();
    }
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
    if (compound) {
        const auto combination = object["combination"].toString();
        if ((combination != u"all" && combination != u"any") || !object["conditions"].isArray()
            || object["conditions"].toArray().size() < 2 || object["conditions"].toArray().size() > 8)
            return fail(u"复合条件组合或数量无效", error);
        result.combination = combination == u"all" ? AlarmCombination::All : AlarmCombination::Any;
        for (const auto &value : object["conditions"].toArray()) {
            const auto item = value.toObject(); AlarmNumericCondition condition;
            if (!value.isObject() || item.size() != 3 || !item["threshold"].isDouble() || !item["hysteresis"].isDouble()
                || !parseKind(item["kind"].toString(), &condition.kind)) return fail(u"复合子条件字段无效", error);
            condition.threshold = item["threshold"].toDouble(); condition.hysteresis = item["hysteresis"].toDouble();
            result.conditions.append(condition);
        }
    }
    if (!validateAlarmRule(result)) return fail(u"告警规则标识、条件或边界无效", error);
    *rule = std::move(result);
    if (error) error->clear();
    return true;
}
} // namespace powercommscada::alarm
