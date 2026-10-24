#include "powercommscada/alarm/AlarmRuleRecord.h"

#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QMap>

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
    case AlarmConditionKind::ChannelConnectionLost: return QStringLiteral("channelConnectionLost");
    case AlarmConditionKind::CrossPoint: return QStringLiteral("crossPoint");
    case AlarmConditionKind::NodeConnectionLost: return QStringLiteral("nodeConnectionLost");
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
            AlarmConditionKind::AnalogHigh, AlarmConditionKind::AnalogLow, AlarmConditionKind::QualityAbnormal, AlarmConditionKind::IntegerHigh, AlarmConditionKind::IntegerLow, AlarmConditionKind::HeartbeatTimeout, AlarmConditionKind::Compound, AlarmConditionKind::NodeConnectionLost, AlarmConditionKind::CrossPoint, AlarmConditionKind::ChannelConnectionLost}) {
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

bool validateAlarmRuleDependencies(const QList<AlarmRuleRecord> &records)
{
    if (records.size() > MaximumRevisionAlarmRules) return false;
    QMap<QString, const AlarmRuleRecord *> catalog;
    for (const auto &record : records) {
        if (!validateAlarmRuleRecord(record) || catalog.contains(record.rule.ruleId)) return false;
        catalog.insert(record.rule.ruleId, &record);
    }
    for (const auto &record : records) {
        const auto &rule = record.rule;
        for(const auto &ref:alarmRuleReferences(rule)){
            const auto source=catalog.value(ref.ruleId,nullptr);
            if(source&&observationMono(rule)&&(!observationMono(source->rule)||source->rule.nodeId!=rule.nodeId))return false;
            if(!source||(record.enabled&&!source->enabled)||source->rule.inhibition||source->rule.timingPolicy!=rule.timingPolicy
                ||source->rule.projectId!=rule.projectId||source->rule.configRevision!=rule.configRevision
                ||(source->rule.nodeId!=rule.nodeId && (record.enabled||rule.nodeId!=u"unassigned"))
                ||source->rule.pointId!=ref.pointId||source->rule.bindingId!=ref.bindingId||source->rule.channelId!=ref.channelId
                ||source->rule.calculation||connectionAlarm(source->rule)||(source->rule.kind==AlarmConditionKind::HeartbeatTimeout&&!observationMono(rule))
                ||source->rule.kind==AlarmConditionKind::CrossPoint
                ||(rule.kind==AlarmConditionKind::CrossPoint&&!observationMono(rule)&&!ordinaryCompositeSource(source->rule)))return false;
        }
    }
    return true;
}

QByteArray encodeAlarmRule(const AlarmRule &rule)
{
    if (!validateAlarmRule(rule)
        || (rule.doublePointValue != realtime::DoublePointState::Off
            && rule.doublePointValue != realtime::DoublePointState::On)) return {};
    if(observationMono(rule)){
        auto legacy=rule;legacy.timingPolicy.clear();if(legacy.kind==AlarmConditionKind::CrossPoint)legacy.activationDelayMillis=legacy.recoveryDelayMillis=0;
        auto object=QJsonDocument::fromJson(encodeAlarmRule(legacy)).object();if(object.isEmpty())return {};
        object["conditionSchemaVersion"]=object.value("schemaVersion");object["schemaVersion"]=11;object["timingPolicy"]=rule.timingPolicy;
        object["activationDelayMillis"]=double(rule.activationDelayMillis);object["recoveryDelayMillis"]=double(rule.recoveryDelayMillis);
        return QJsonDocument(object).toJson(QJsonDocument::Compact);
    }
    QJsonObject object{{"schemaVersion", rule.kind==AlarmConditionKind::ChannelConnectionLost ? 9 : rule.kind==AlarmConditionKind::CrossPoint ? 8 : rule.inhibition ? 7 : rule.kind == AlarmConditionKind::NodeConnectionLost ? 6 : rule.kind == AlarmConditionKind::Compound ? 5 : rule.kind == AlarmConditionKind::HeartbeatTimeout ? 4 : !rule.severity.isEmpty() ? 3 : (rule.kind == AlarmConditionKind::IntegerHigh || rule.kind == AlarmConditionKind::IntegerLow) ? 2 : 1}, {"projectId", rule.projectId},
        {"nodeId", rule.nodeId}, {"ruleId", rule.ruleId}, {"ruleVersion", rule.ruleVersion},
        {"configRevision", rule.configRevision}, {"pointId", rule.pointId}, {"bindingId", rule.bindingId},
        {"channelId", rule.channelId}, {"kind", kindName(rule.kind)}, {"booleanValue", rule.booleanValue},
        {"doublePointValue", rule.doublePointValue == realtime::DoublePointState::Off ? "off" : "on"},
        {"threshold", rule.threshold == 0.0 ? 0.0 : rule.threshold},
        {"hysteresis", rule.hysteresis == 0.0 ? 0.0 : rule.hysteresis},
        {"activationDelayMillis", double(rule.activationDelayMillis)},
        {"recoveryDelayMillis", double(rule.recoveryDelayMillis)}};
    if(rule.calculation){object["schemaVersion"]=10;object.remove("nodeId");object.remove("bindingId");object.remove("channelId");object["sourceKind"]="calculated";object["definitionSha256"]=rule.calculation->definitionSha256;QJsonArray dependencies;for(const auto &id:rule.calculation->dependencies)dependencies.append(id);object["dependencies"]=dependencies;}
    if (!rule.severity.isEmpty()) { object["severity"] = rule.severity; object["guidance"] = rule.guidance; }
    if (rule.inhibition) object["inhibition"] = QJsonObject{{"ruleId", rule.inhibition->ruleId},
        {"pointId", rule.inhibition->pointId}, {"bindingId", rule.inhibition->bindingId}, {"channelId", rule.inhibition->channelId}};
    if(rule.kind==AlarmConditionKind::CrossPoint){
        object["combination"]=rule.combination==AlarmCombination::All?"all":"any";QJsonArray inputs;
        for(const auto &ref:rule.inputs)inputs.append(QJsonObject{{"ruleId",ref.ruleId},{"pointId",ref.pointId},{"bindingId",ref.bindingId},{"channelId",ref.channelId}});
        object["inputs"]=inputs;
    }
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
    if(object["schemaVersion"]==QJsonValue(11)){
        auto original=object;if(original["timingPolicy"]!=QJsonValue("observationMonoV1")||!original["conditionSchemaVersion"].isDouble())return fail(u"观测单调计时策略无效",error);
        const auto condition=original.take("conditionSchemaVersion");original.remove("timingPolicy");original["schemaVersion"]=condition;
        quint64 activation=0,recovery=0;if(!readDelay(original["activationDelayMillis"],&activation)||!readDelay(original["recoveryDelayMillis"],&recovery)||condition.toInt()<1||condition.toInt()>9||condition.toDouble()!=condition.toInt())return fail(u"观测单调条件版本无效",error);
        if(condition==QJsonValue(8)){original["activationDelayMillis"]=0;original["recoveryDelayMillis"]=0;}
        AlarmRule result;if(!decodeAlarmRule(QJsonDocument(original).toJson(QJsonDocument::Compact),&result,error))return false;
        result.timingPolicy="observationMonoV1";result.activationDelayMillis=activation;result.recoveryDelayMillis=recovery;if(!validateAlarmRule(result))return fail(u"观测单调规则无效",error);*rule=std::move(result);if(error)error->clear();return true;
    }
    QSet<QString> keys{"schemaVersion", "projectId", "nodeId", "ruleId", "ruleVersion",
        "configRevision", "pointId", "bindingId", "channelId", "kind", "booleanValue",
        "doublePointValue", "threshold", "hysteresis", "activationDelayMillis", "recoveryDelayMillis"};
    const bool calculated=object.value("schemaVersion").toDouble()==10;
    if(calculated){keys.remove("nodeId");keys.remove("bindingId");keys.remove("channelId");keys.insert("sourceKind");keys.insert("definitionSha256");keys.insert("dependencies");}
    const bool crossPoint=object.value("schemaVersion").toDouble()==8;
    const bool channelConnection = object.value("schemaVersion").toDouble() == 9;
    const bool connection = object.value("schemaVersion").toDouble() == 6;
    const bool inhibition = object.value("schemaVersion").toDouble() == 7;
    const bool compound = object.value("schemaVersion").toDouble() == 5
        || (inhibition && object["kind"].toString() == u"compound");
    const bool heartbeat = object.value("schemaVersion").toDouble() == 4;
    const bool presentation = object.value("schemaVersion").toDouble() == 3 || heartbeat || compound || connection || inhibition || crossPoint || channelConnection || calculated;
    if(crossPoint){keys.insert("combination");keys.insert("inputs");}
    if (inhibition) keys.insert("inhibition");
    if (compound) { keys.insert("combination"); keys.insert("conditions"); }
    if (presentation) { keys.insert("severity"); keys.insert("guidance"); }
    if (object.size() != keys.size()) return fail(u"告警规则字段不完整", error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.contains(it.key())) return fail(u"告警规则包含未知字段", error);
    AlarmRule result;
    if(calculated){AlarmRule::CalculationSource source;if(object["sourceKind"]!=QJsonValue("calculated")||!object["definitionSha256"].isString()||!object["dependencies"].isArray())return fail(u"计算告警来源无效",error);source.definitionSha256=object["definitionSha256"].toString();for(const auto &id:object["dependencies"].toArray()){if(!id.isString())return fail(u"计算告警依赖无效",error);source.dependencies.append(id.toString());}result.calculation=std::move(source);}
    if (inhibition) {
        const auto ref = object["inhibition"].toObject();
        const QSet<QString> fields{"ruleId", "pointId", "bindingId", "channelId"};
        if (!object["inhibition"].isObject() || ref.size() != fields.size()) return fail(u"抑制条件引用无效", error);
        for (const auto &field : fields) if (!ref[field].isString()) return fail(u"抑制条件引用字段无效", error);
        result.inhibition = AlarmInhibition{ref["ruleId"].toString(), ref["pointId"].toString(),
            ref["bindingId"].toString(), ref["channelId"].toString()};
    }
    if (!object.value("schemaVersion").isDouble() || (object.value("schemaVersion").toDouble() != 1 && object.value("schemaVersion").toDouble() != 2 && !presentation)
        || !object.value("booleanValue").isBool() || !object.value("threshold").isDouble()
        || !object.value("hysteresis").isDouble()
        || !parseKind(object.value("kind").toString(), &result.kind)
        || !readDelay(object.value("activationDelayMillis"), &result.activationDelayMillis)
        || !readDelay(object.value("recoveryDelayMillis"), &result.recoveryDelayMillis))
        return fail(u"告警规则版本、条件或参数无效", error);
    if(crossPoint!=(result.kind==AlarmConditionKind::CrossPoint))return fail(u"跨点组合须使用版本8",error);
    if(crossPoint){
        const auto combination=object["combination"].toString();
        if((combination!=u"all"&&combination!=u"any")||!object["inputs"].isArray()||object["inputs"].toArray().size()<2||object["inputs"].toArray().size()>8)return fail(u"跨点条件组合或数量无效",error);
        result.combination=combination==u"all"?AlarmCombination::All:AlarmCombination::Any;
        for(const auto &value:object["inputs"].toArray()){
            const auto ref=value.toObject();if(!value.isObject()||ref.size()!=4)return fail(u"跨点条件引用无效",error);
            for(const auto &key:{"ruleId","pointId","bindingId","channelId"})if(!ref[key].isString())return fail(u"跨点引用字段无效",error);
            result.inputs.append({ref["ruleId"].toString(),ref["pointId"].toString(),ref["bindingId"].toString(),ref["channelId"].toString()});
        }
    }
    if(channelConnection!=(result.kind==AlarmConditionKind::ChannelConnectionLost))return fail(u"通道连接规则须使用版本9",error);
    if (connection != (result.kind == AlarmConditionKind::NodeConnectionLost)) return fail(u"连接规则须使用版本6", error);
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
