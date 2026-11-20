#include "powercommscada/rules/Calculation.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace powercommscada::rules {
namespace {
using Type = CalculationValueType;
using Value = realtime::TypedValue;
struct Descriptor { Type type; QString unit; };
void require(bool ok, const char *code) { if (!ok) throw QString::fromLatin1(code); }
bool identifier(QStringView text) {
    static const QRegularExpression re(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return re.match(text.toString()).hasMatch();
}
QString typeName(Type type) {
    return type == Type::Boolean ? QStringLiteral("boolean")
        : type == Type::Int64 ? QStringLiteral("int64") : QStringLiteral("float64");
}
Type parseType(const QJsonValue &value) {
    if (value == QStringLiteral("boolean")) return Type::Boolean;
    if (value == QStringLiteral("int64")) return Type::Int64;
    require(value == QStringLiteral("float64"), "CALCULATION_TYPE_INVALID");
    return Type::Float64;
}
void fields(const QJsonObject &object, std::initializer_list<const char *> names) {
    require(object.size() == qsizetype(names.size()), "CALCULATION_FIELDS_INVALID");
    for (const char *name : names) require(object.contains(QLatin1StringView(name)), "CALCULATION_FIELDS_INVALID");
}
quint64 milliseconds(const QJsonValue &value, bool positive) {
    require(value.isDouble(), "CALCULATION_TIME_INVALID");
    const auto number = value.toDouble(-1);
    require(std::isfinite(number) && number >= (positive ? 1 : 0)
        && number <= 86400000 && std::floor(number) == number, "CALCULATION_TIME_INVALID");
    return quint64(number);
}
Value constant(const QJsonObject &node, Type *type) {
    fields(node, {"op", "valueType", "value"});
    *type = parseType(node.value("valueType"));
    const auto value = node.value("value");
    if (*type == Type::Boolean) {
        require(value.isBool(), "CALCULATION_CONSTANT_INVALID");
        return value.toBool();
    }
    if (*type == Type::Int64) {
        static const QRegularExpression re(QStringLiteral("\\A(0|-[1-9][0-9]*|[1-9][0-9]*)\\z"));
        bool ok = false;
        const auto integer = value.toString().toLongLong(&ok);
        require(value.isString() && re.match(value.toString()).hasMatch() && ok,
                "CALCULATION_CONSTANT_INVALID");
        return integer;
    }
    require(value.isDouble() && std::isfinite(value.toDouble()), "CALCULATION_CONSTANT_INVALID");
    return value.toDouble();
}
Descriptor infer(const QJsonObject &node, const QHash<QString, CalculationInput> &inputs,
                 QSet<QString> &used, qsizetype &count, qsizetype depth) {
    require(++count <= Calculations::MaximumExpressionNodes && depth <= Calculations::MaximumExpressionDepth,
            "CALCULATION_EXPRESSION_LIMIT");
    const auto op = node.value("op").toString();
    if (op == u"constant") { Type type; constant(node, &type); return {type, {}}; }
    if (op == u"ref") {
        fields(node, {"op", "pointId"});
        const auto id = node.value("pointId").toString();
        require(inputs.contains(id), "CALCULATION_DEPENDENCY_MISSING");
        used.insert(id);
        return {inputs.value(id).valueType, inputs.value(id).unit};
    }
    fields(node, {"op", "args"});
    require(node.value("args").isArray(), "CALCULATION_ARGS_INVALID");
    const auto args = node.value("args").toArray();
    const bool unary = op == u"not" || op == u"abs";
    const bool ternary = op == u"if" || op == u"clamp";
    require(args.size() == (unary ? 1 : ternary ? 3 : 2), "CALCULATION_ARITY_INVALID");
    QVector<Descriptor> descriptors;
    for (const auto &arg : args) {
        require(arg.isObject(), "CALCULATION_AST_INVALID");
        descriptors.append(infer(arg.toObject(), inputs, used, count, depth + 1));
    }
    const auto &a = descriptors[0];
    if (op == u"not" || op == u"and" || op == u"or") {
        for (const auto &d : descriptors) require(d.type == Type::Boolean && d.unit.isEmpty(), "CALCULATION_TYPE_MISMATCH");
        return {Type::Boolean, {}};
    }
    if (op == u"if") {
        require(a.type == Type::Boolean && descriptors[1].type == descriptors[2].type
            && descriptors[1].unit == descriptors[2].unit, "CALCULATION_TYPE_MISMATCH");
        return descriptors[1];
    }
    static const QSet<QString> comparisons{"equal", "notEqual", "less", "lessEqual", "greater", "greaterEqual"};
    static const QSet<QString> numeric{"add", "subtract", "multiply", "divide", "abs", "min", "max", "clamp"};
    require(comparisons.contains(op) || numeric.contains(op), "CALCULATION_OPERATOR_INVALID");
    for (const auto &d : descriptors) require(d.type == a.type, "CALCULATION_TYPE_MISMATCH");
    if (comparisons.contains(op)) {
        require(a.unit == descriptors[1].unit, "CALCULATION_UNIT_MISMATCH");
        require(a.type != Type::Boolean || op == u"equal" || op == u"notEqual", "CALCULATION_TYPE_MISMATCH");
        return {Type::Boolean, {}};
    }
    require(a.type != Type::Boolean, "CALCULATION_TYPE_MISMATCH");
    if (op == u"divide") {
        require(a.type == Type::Float64 && descriptors[1].unit.isEmpty(), "CALCULATION_TYPE_MISMATCH");
        return a;
    }
    if (op == u"multiply") {
        require(a.unit.isEmpty() || descriptors[1].unit.isEmpty(), "CALCULATION_UNIT_MISMATCH");
        return {a.type, a.unit.isEmpty() ? descriptors[1].unit : a.unit};
    }
    for (const auto &d : descriptors) require(d.unit == a.unit, "CALCULATION_UNIT_MISMATCH");
    return a;
}
QJsonObject definitionJson(const CalculationDefinition &d) {
    QJsonArray inputs;
    for (const auto &input : d.inputs) inputs.append(QJsonObject{
        {"pointId", input.pointId}, {"nodeId", input.nodeId}, {"valueType", typeName(input.valueType)},
        {"unit", input.unit}, {"maxAgeMillis", qint64(input.maxAgeMillis)}});
    return {{"pointId", d.pointId}, {"valueType", typeName(d.valueType)}, {"unit", d.unit},
            {"maxSkewMillis", qint64(d.maxSkewMillis)}, {"inputs", inputs}, {"expression", d.expression}};
}
QVector<QString> order(const CalculationConfiguration &config) {
    require(identifier(config.projectId) && identifier(config.revisionId)
        && config.definitions.size() <= Calculations::MaximumDefinitions, "CALCULATION_CONFIGURATION_INVALID");
    QHash<QString, const CalculationDefinition *> definitions;
    for (const auto &d : config.definitions) {
        require(identifier(d.pointId) && !definitions.contains(d.pointId) && d.unit.size() <= 32
            && d.maxSkewMillis <= 86400000 && !d.inputs.isEmpty()
            && d.inputs.size() <= Calculations::MaximumInputs, "CALCULATION_DEFINITION_INVALID");
        definitions.insert(d.pointId, &d);
        QHash<QString, CalculationInput> inputs;
        for (const auto &input : d.inputs) {
            require(identifier(input.pointId) && (input.nodeId.isEmpty() || identifier(input.nodeId))
                && input.maxAgeMillis >= 1 && input.maxAgeMillis <= 86400000 && input.unit.size() <= 32
                && !inputs.contains(input.pointId), "CALCULATION_INPUT_INVALID");
            inputs.insert(input.pointId, input);
        }
        QSet<QString> used;
        qsizetype count = 0;
        const auto output = infer(d.expression, inputs, used, count, 1);
        require(used.size() == inputs.size(), "CALCULATION_UNUSED_INPUT");
        require(output.type == d.valueType && output.unit == d.unit, "CALCULATION_OUTPUT_MISMATCH");
    }
    QHash<QString, int> marks;
    QHash<QString, int> heights;
    QVector<QString> result;
    std::function<int(const QString &)> visit = [&](const QString &id) -> int {
        require(marks.value(id) != 1, "CALCULATION_CYCLE");
        if (marks.value(id) == 2) return heights.value(id);
        marks[id] = 1;
        int height = 1;
        for (const auto &input : definitions[id]->inputs) {
            const auto child = definitions.value(input.pointId, nullptr);
            if (input.nodeId.isEmpty()) {
                require(child && child->valueType == input.valueType && child->unit == input.unit,
                        "CALCULATION_DEPENDENCY_MISSING");
                height = std::max(height, 1 + visit(input.pointId));
            } else require(!child, "CALCULATION_DUPLICATE_SOURCE");
        }
        require(height <= Calculations::MaximumDependencyDepth, "CALCULATION_DEPENDENCY_LIMIT");
        marks[id] = 2; heights[id] = height; result.append(id);
        return height;
    };
    for (const auto &d : config.definitions) visit(d.pointId);
    return result;
}
bool matches(Type type, const Value &value) {
    return type == Type::Boolean ? std::holds_alternative<bool>(value)
        : type == Type::Int64 ? std::holds_alternative<qint64>(value)
        : std::holds_alternative<double>(value) && std::isfinite(std::get<double>(value));
}
QStringList closure(const QHash<QString,const CalculationDefinition *> &definitions, const QString &pointId) {
    QSet<QString> seen;
    std::function<void(const QString &)> visit=[&](const QString &id){
        if(seen.contains(id))return;seen.insert(id);
        if(const auto d=definitions.value(id,nullptr))for(const auto &input:d->inputs)visit(input.pointId);
    };
    visit(pointId);auto result=seen.values();std::sort(result.begin(),result.end());return result;
}
template<class T> Value numeric(const QString &op, const QVector<Value> &args) {
    const T a = std::get<T>(args[0]);
    const T b = args.size() > 1 ? std::get<T>(args[1]) : T{};
    if (op == u"equal") return a == b;
    if (op == u"notEqual") return a != b;
    if (op == u"less") return a < b;
    if (op == u"lessEqual") return a <= b;
    if (op == u"greater") return a > b;
    if (op == u"greaterEqual") return a >= b;
    if (op == u"min") return std::min(a, b);
    if (op == u"max") return std::max(a, b);
    if (op == u"clamp") {
        const T upper = std::get<T>(args[2]);
        require(b <= upper, "CALCULATION_RANGE_INVALID");
        return std::clamp(a, b, upper);
    }
    T output{};
    if constexpr (std::is_same_v<T, qint64>) {
        // Sign/magnitude checks avoid signed overflow on all supported compilers.
        const auto maximum = std::numeric_limits<T>::max();
        const auto minimum = std::numeric_limits<T>::min();
        if (op == u"abs") { require(a != minimum, "CALCULATION_OVERFLOW"); return a < 0 ? -a : a; }
        if (op == u"add") {
            require(!((b > 0 && a > maximum - b) || (b < 0 && a < minimum - b)), "CALCULATION_OVERFLOW");
            output = a + b;
        } else if (op == u"subtract") {
            require(!((b < 0 && a > maximum + b) || (b > 0 && a < minimum + b)), "CALCULATION_OVERFLOW");
            output = a - b;
        } else if (op == u"multiply") {
            if (a > 0) require(b > 0 ? a <= maximum / b : b >= minimum / a, "CALCULATION_OVERFLOW");
            else if (a < 0) require(b > 0 ? a >= minimum / b : b == 0 || a >= maximum / b, "CALCULATION_OVERFLOW");
            output = a * b;
        } else require(false, "CALCULATION_OPERATOR_INVALID");
    } else {
        if (op == u"abs") output = std::abs(a);
        else if (op == u"add") output = a + b;
        else if (op == u"subtract") output = a - b;
        else if (op == u"multiply") output = a * b;
        else if (op == u"divide") { require(b != 0.0, "CALCULATION_DIVISION_BY_ZERO"); output = a / b; }
        else require(false, "CALCULATION_OPERATOR_INVALID");
        require(std::isfinite(output), "CALCULATION_OVERFLOW");
    }
    return output;
}
Value execute(const QJsonObject &node, const QHash<QString, Value> &inputs) {
    const auto op = node.value("op").toString();
    if (op == u"ref") return inputs.value(node.value("pointId").toString());
    if (op == u"constant") { Type type; return constant(node, &type); }
    QVector<Value> args;
    // Deliberately evaluate every branch: no hidden invalid dependency.
    for (const auto &arg : node.value("args").toArray()) args.append(execute(arg.toObject(), inputs));
    if (op == u"if") return std::get<bool>(args[0]) ? args[1] : args[2];
    if (std::holds_alternative<bool>(args[0])) {
        const bool a = std::get<bool>(args[0]);
        if (op == u"not") return !a;
        const bool b = std::get<bool>(args[1]);
        if (op == u"and") return a && b;
        if (op == u"or") return a || b;
        if (op == u"equal") return a == b;
        require(op == u"notEqual", "CALCULATION_OPERATOR_INVALID"); return a != b;
    }
    return std::holds_alternative<qint64>(args[0]) ? numeric<qint64>(op, args) : numeric<double>(op, args);
}
} // namespace

bool Calculations::validate(const CalculationConfiguration &config, QString *error) {
    try {
        order(config);
        QHash<QString,const CalculationDefinition *> nodes;for(const auto &definition:config.definitions)nodes.insert(definition.pointId,&definition);
        for(const auto &definition:config.definitions)require(closure(nodes,definition.pointId).size()<=MaximumTransitiveDependencies+1,"CALCULATION_DEPENDENCY_LIMIT");
        QJsonArray definitions;
        for (const auto &d : config.definitions) definitions.append(definitionJson(d));
        require(QJsonDocument(definitions).toJson(QJsonDocument::Compact).size() <= MaximumConfigurationBytes,
                "CALCULATION_CONFIGURATION_LIMIT");
        return true;
    } catch (const QString &failure) { if (error) *error = failure; return false; }
}
QByteArray Calculations::encode(const CalculationConfiguration &config) {
    if (!validate(config)) return {};
    QJsonArray definitions;
    for (const auto &d : config.definitions) definitions.append(definitionJson(d));
    return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"projectId", config.projectId},
        {"revisionId", config.revisionId}, {"definitions", definitions}}).toJson(QJsonDocument::Compact);
}
bool Calculations::decode(QByteArrayView bytes, CalculationConfiguration *output, QString *error) {
    try {
        require(output && !bytes.isEmpty() && bytes.size() <= MaximumConfigurationBytes, "CALCULATION_CONFIGURATION_LIMIT");
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(bytes.toByteArray(), &parse);
        require(parse.error == QJsonParseError::NoError && document.isObject(), "CALCULATION_JSON_INVALID");
        const auto root = document.object();
        fields(root, {"schemaVersion", "projectId", "revisionId", "definitions"});
        require(root.value("schemaVersion") == QJsonValue(1) && root.value("definitions").isArray(), "CALCULATION_VERSION_INVALID");
        CalculationConfiguration config{root.value("projectId").toString(), root.value("revisionId").toString(), {}};
        require(root.value("definitions").toArray().size() <= MaximumDefinitions, "CALCULATION_CONFIGURATION_LIMIT");
        for (const auto &item : root.value("definitions").toArray()) {
            require(item.isObject(), "CALCULATION_DEFINITION_INVALID");
            const auto object = item.toObject();
            fields(object, {"pointId", "valueType", "unit", "maxSkewMillis", "inputs", "expression"});
            require(object.value("unit").isString() && object.value("inputs").isArray()
                && object.value("expression").isObject(), "CALCULATION_DEFINITION_INVALID");
            CalculationDefinition d;
            d.pointId = object.value("pointId").toString(); d.valueType = parseType(object.value("valueType"));
            d.unit = object.value("unit").toString(); d.maxSkewMillis = milliseconds(object.value("maxSkewMillis"), false);
            d.expression = object.value("expression").toObject();
            require(object.value("inputs").toArray().size() <= MaximumInputs, "CALCULATION_INPUT_LIMIT");
            for (const auto &entry : object.value("inputs").toArray()) {
                require(entry.isObject(), "CALCULATION_INPUT_INVALID");
                const auto input = entry.toObject(); fields(input, {"pointId", "nodeId", "valueType", "unit", "maxAgeMillis"});
                require(input.value("nodeId").isString() && input.value("unit").isString(), "CALCULATION_INPUT_INVALID");
                d.inputs.append({input.value("pointId").toString(), input.value("nodeId").toString(),
                    parseType(input.value("valueType")), input.value("unit").toString(), milliseconds(input.value("maxAgeMillis"), true)});
            }
            config.definitions.append(std::move(d));
        }
        QString failure;
        require(validate(config, &failure), qPrintable(failure));
        *output = std::move(config); return true;
    } catch (const QString &failure) { if (error) *error = failure; return false; }
}
std::optional<CalculationPlan> Calculations::prepare(const CalculationConfiguration &config, QString *error) {
    if (!validate(config, error)) return std::nullopt;
    CalculationPlan plan; plan.revisionId = config.revisionId;
    QVector<realtime::PointDependencyConsumer> consumers;
    consumers.reserve(config.definitions.size());
    for (const auto &definition : config.definitions) {
        realtime::PointDependencyConsumer consumer;
        consumer.id = definition.pointId;
        for (const auto &input : definition.inputs) {
            if (input.nodeId.isEmpty()) consumer.dependencies.append(input.pointId);
            else consumer.sources.append({input.nodeId, input.pointId});
        }
        consumers.append(std::move(consumer));
    }
    const auto sourceIndex = realtime::PointDependencyIndex::build(config.projectId, config.revisionId,
        consumers, {MaximumDefinitions, MaximumDefinitions * MaximumInputs,
                    MaximumTransitiveDependencies, MaximumDefinitions * MaximumTransitiveDependencies,
                    MaximumDependencyDepth}, error);
    if (!sourceIndex) return std::nullopt;
    plan.sourceIndex = *sourceIndex;
    QHash<QString, const CalculationDefinition *> definitions;
    for (const auto &d : config.definitions) definitions.insert(d.pointId, &d);
    for (const auto &id : order(config)) {
        const auto &d = *definitions[id];
        plan.ordered.append(d);
        auto &ages = plan.maximumAges[id];
        const auto includeAge = [&](const QString &point, quint64 age) {
            const auto old = ages.constFind(point);
            if (old == ages.cend() || age < *old) ages.insert(point, age);
        };
        for (const auto &input : d.inputs) {
            if (!input.nodeId.isEmpty()) includeAge(input.pointId, input.maxAgeMillis);
            else {
                const auto inherited = plan.maximumAges.value(input.pointId);
                for (auto leaf = inherited.cbegin(); leaf != inherited.cend(); ++leaf)
                    includeAge(leaf.key(), qMin(*leaf, input.maxAgeMillis));
            }
        }
        plan.dependencies.insert(id, closure(definitions, id));
        plan.fingerprints.insert(id, QString::fromLatin1(QCryptographicHash::hash(
            QJsonDocument(definitionJson(d)).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex()));
    }
    return plan;
}
QStringList Calculations::dependencyClosure(const CalculationConfiguration &config, QStringView pointId) {
    if (!validate(config)) return {};
    QHash<QString, const CalculationDefinition *> definitions;
    for (const auto &d : config.definitions) definitions.insert(d.pointId, &d);
    if (!definitions.contains(pointId.toString())) return {};
    return closure(definitions, pointId.toString());
}
QHash<QString, CalculationResult> Calculations::evaluate(const CalculationConfiguration &config,
    const QHash<QString, CalculationObservation> &observations, qint64 now, realtime::UtcInstant at) {
    const auto plan = prepare(config);
    return plan ? evaluate(*plan, observations, now, at) : QHash<QString, CalculationResult>{};
}
QHash<QString, CalculationResult> Calculations::evaluate(const CalculationPlan &plan,
    const QHash<QString, CalculationObservation> &observations, qint64 now, realtime::UtcInstant at) {
    return evaluateIncremental(plan, observations, now, at, {}, {});
}
QHash<QString, CalculationResult> Calculations::evaluateIncremental(const CalculationPlan &plan,
    const QHash<QString, CalculationObservation> &observations, qint64 now, realtime::UtcInstant at,
    QHash<QString, CalculationResult> results,
    const QSet<realtime::PointDependencySource> &changedSources, QSet<QString> *evaluatedOutputs) {
    if (evaluatedOutputs) evaluatedOutputs->clear();
    if (now < 0 || at.nanos >= 1000000000) return results;
    auto selected = plan.affectedOutputs(changedSources);
    for (const auto &d : plan.ordered) {
        const auto &id = d.pointId;
        const auto previous = results.constFind(id);
        bool expired = false;
        if (previous != results.cend() && previous->succeeded()) {
            const auto limits = plan.maximumAges.constFind(id);
            for (auto leaf = limits->cbegin(); leaf != limits->cend(); ++leaf) {
                const auto sample = previous->evidence.constFind(leaf.key());
                if (sample == previous->evidence.cend() || sample->observedMonotonicMillis < 0
                    || sample->observedMonotonicMillis > now
                    || quint64(now - sample->observedMonotonicMillis) > *leaf) {
                    expired = true; break;
                }
            }
        }
        if (previous != results.cend() && !selected.contains(id) && !expired) continue;
        if (evaluatedOutputs) evaluatedOutputs->insert(id);
        CalculationResult result;
        result.pointId = id; result.calculatedAt = at;
        result.dependencies = plan.dependencies.value(id);
        result.definitionSha256 = plan.fingerprints.value(id);
        try {
            QHash<QString, Value> values;
            qint64 earliest = now, latest = -1;
            result.quality.validity = realtime::Validity::Good;
            result.quality.freshness = realtime::Freshness::Fresh;
            for (const auto &input : d.inputs) {
                if (input.nodeId.isEmpty()) {
                    const auto previous = results.value(input.pointId);
                    require(previous.succeeded(), "CALCULATION_DEPENDENCY_INVALID");
                    values.insert(input.pointId, *previous.value);
                    for (auto it = previous.evidence.cbegin(); it != previous.evidence.cend(); ++it) {
                        require(it->observedMonotonicMillis >= 0 && it->observedMonotonicMillis <= now
                            && quint64(now - it->observedMonotonicMillis) <= input.maxAgeMillis,
                            "CALCULATION_INPUT_EXPIRED");
                        result.evidence.insert(it.key(), it.value());
                    }
                } else {
                    require(observations.contains(input.pointId), "CALCULATION_INPUT_MISSING");
                    const auto sample = observations.value(input.pointId);
                    result.evidence.insert(input.pointId, sample);
                    require(sample.current && sample.nodeId == input.nodeId && sample.revisionId == plan.revisionId
                        && !sample.streamId.isEmpty() && sample.sourceGeneration > 0 && sample.sequence > 0,
                        "CALCULATION_INPUT_NOT_CURRENT");
                    require(matches(input.valueType, sample.value), "CALCULATION_INPUT_TYPE_INVALID");
                    require(sample.observedMonotonicMillis >= 0 && sample.observedMonotonicMillis <= now
                        && quint64(now - sample.observedMonotonicMillis) <= input.maxAgeMillis,
                        "CALCULATION_INPUT_EXPIRED");
                    values.insert(input.pointId, sample.value);
                }
            }
            for (auto it = result.evidence.cbegin(); it != result.evidence.cend(); ++it) {
                const auto &sample = it.value();
                earliest = std::min(earliest, sample.observedMonotonicMillis);
                latest = std::max(latest, sample.observedMonotonicMillis);
                result.quality.test |= sample.quality.test;
                result.quality.substituted |= sample.quality.substituted;
                require(sample.quality.validity == realtime::Validity::Good
                    && sample.quality.freshness == realtime::Freshness::Fresh, "CALCULATION_INPUT_QUALITY_INVALID");
            }
            require(latest >= 0 && quint64(latest - earliest) <= d.maxSkewMillis, "CALCULATION_INPUT_SKEW_EXCEEDED");
            result.value = execute(d.expression, values);
            require(matches(d.valueType, *result.value), "CALCULATION_OUTPUT_TYPE_INVALID");
        } catch (const QString &error) {
            result.value.reset(); result.errorCode = error;
            result.quality.validity = realtime::Validity::Bad;
            result.quality.freshness = realtime::Freshness::Unknown;
        }
        results.insert(id, std::move(result));
    }
    return results;
}
} // namespace powercommscada::rules
