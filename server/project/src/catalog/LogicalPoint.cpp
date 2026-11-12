#include "powercommscada/project/LogicalPoint.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <cmath>

namespace powercommscada::project {

bool Iec104InputBinding::operator==(const Iec104InputBinding &other) const
{
    return bindingId == other.bindingId && channelId == other.channelId
        && ioa == other.ioa && typeId == other.typeId && enabled == other.enabled;
}

bool LogicalPoint::operator==(const LogicalPoint &other) const
{
    return projectId == other.projectId && revisionId == other.revisionId
        && pointId == other.pointId && type == other.type && name == other.name
        && unit == other.unit && iec104Inputs == other.iec104Inputs
        && historyPolicy == other.historyPolicy && stateSemantics == other.stateSemantics
        && rowVersion == other.rowVersion
        && createdAtUtc == other.createdAtUtc && updatedAtUtc == other.updatedAtUtc;
}

QString logicalPointTypeName(LogicalPointType type)
{
    switch (type) {
    case LogicalPointType::SinglePoint: return QStringLiteral("single_point");
    case LogicalPointType::DoublePoint: return QStringLiteral("double_point");
    case LogicalPointType::Analog: return QStringLiteral("analog");
    case LogicalPointType::Counter: return QStringLiteral("counter");
    case LogicalPointType::Enumeration: return QStringLiteral("enumeration");
    case LogicalPointType::Text: return QStringLiteral("text");
    }
    return {};
}

bool parseLogicalPointType(QStringView text, LogicalPointType *type)
{
    if (!type) return false;
    for (const auto candidate : {LogicalPointType::SinglePoint,
                                 LogicalPointType::DoublePoint,
                                 LogicalPointType::Analog,
                                 LogicalPointType::Counter,
                                 LogicalPointType::Enumeration,
                                 LogicalPointType::Text}) {
        if (text == logicalPointTypeName(candidate)) {
            *type = candidate;
            return true;
        }
    }
    return false;
}

QByteArray encodeIec104InputBindings(const QVector<Iec104InputBinding> &bindings)
{
    QJsonArray array;
    for (const auto &binding : bindings) {
        array.append(QJsonObject{
            {QStringLiteral("bindingId"), binding.bindingId},
            {QStringLiteral("channelId"), binding.channelId},
            {QStringLiteral("ioa"), static_cast<qint64>(binding.ioa)},
            {QStringLiteral("typeId"), static_cast<int>(binding.typeId)},
            {QStringLiteral("enabled"), binding.enabled},
        });
    }
    return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

bool decodeIec104InputBindings(QByteArrayView payload,
                               QVector<Iec104InputBinding> *bindings,
                               QString *error)
{
    if (!bindings || payload.isEmpty() || payload.size() > 16 * 1024) {
        if (error) *error = QStringLiteral("IEC 104 输入绑定为空或超限");
        return false;
    }
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray());
    if (!document.isArray() || document.array().size() > 16) {
        if (error) *error = QStringLiteral("IEC 104 输入绑定须为最多 16 项数组");
        return false;
    }
    static const QSet<QString> keys{
        QStringLiteral("bindingId"), QStringLiteral("channelId"),
        QStringLiteral("ioa"), QStringLiteral("typeId"),
        QStringLiteral("enabled")};
    QVector<Iec104InputBinding> result;
    for (const auto &item : document.array()) {
        if (!item.isObject()) {
            if (error) *error = QStringLiteral("IEC 104 输入绑定项类型无效");
            return false;
        }
        const QJsonObject object = item.toObject();
        if (object.size() != keys.size()
            || !object.value(QStringLiteral("bindingId")).isString()
            || !object.value(QStringLiteral("channelId")).isString()
            || !object.value(QStringLiteral("enabled")).isBool()) {
            if (error) *error = QStringLiteral("IEC 104 输入绑定字段无效");
            return false;
        }
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (!keys.contains(it.key())) {
                if (error) *error = QStringLiteral("IEC 104 输入绑定含未知字段");
                return false;
            }
        }
        const qint64 ioa = object.value(QStringLiteral("ioa")).toInteger(-1);
        const qint64 typeId = object.value(QStringLiteral("typeId")).toInteger(-1);
        if (ioa < 0 || ioa > 0xffffff || typeId < 1 || typeId > 255) {
            if (error) *error = QStringLiteral("IEC 104 输入地址或类型无效");
            return false;
        }
        result.append({object.value(QStringLiteral("bindingId")).toString(),
                       object.value(QStringLiteral("channelId")).toString(),
                       static_cast<quint32>(ioa), static_cast<quint8>(typeId),
                       object.value(QStringLiteral("enabled")).toBool()});
    }
    *bindings = std::move(result);
    return true;
}

QByteArray encodeHistoryRecordPolicy(const history::HistoryRecordPolicy &policy)
{
    if (!history::validateHistoryRecordPolicy(policy)) return {};
    const auto interval = [](const std::optional<quint64> &value) -> QJsonValue {
        return value ? QJsonValue(static_cast<qint64>(*value)) : QJsonValue::Null;
    };
    return QJsonDocument(QJsonObject{
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("onValueChange"), policy.onValueChange},
        {QStringLiteral("onQualityChange"), policy.onQualityChange},
        {QStringLiteral("periodicMillis"), interval(policy.periodicMillis)},
        {QStringLiteral("maximumGapMillis"), interval(policy.maximumGapMillis)},
        {QStringLiteral("floatDeadband"), policy.floatDeadband},
        {QStringLiteral("inputSource"), policy.inputSource == history::HistoryInputSource::Events
            ? QStringLiteral("events") : QStringLiteral("realtime")},
    }).toJson(QJsonDocument::Compact);
}

bool decodeHistoryRecordPolicy(QByteArrayView payload,
                               history::HistoryRecordPolicy *policy,
                               QString *error)
{
    if (!policy || payload.isEmpty() || payload.size() > 1024) {
        if (error) *error = QStringLiteral("历史策略为空或超限");
        return false;
    }
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("schemaVersion"), QStringLiteral("onValueChange"),
        QStringLiteral("onQualityChange"), QStringLiteral("periodicMillis"),
        QStringLiteral("maximumGapMillis"), QStringLiteral("floatDeadband"),
        QStringLiteral("inputSource")};
    if (parseError.error != QJsonParseError::NoError || !document.isObject()
        || (object.size() != keys.size() && object.size() != keys.size() - 1)
        || object.value(QStringLiteral("schemaVersion")).toInteger(-1) != 1
        || !object.value(QStringLiteral("onValueChange")).isBool()
        || !object.value(QStringLiteral("onQualityChange")).isBool()
        || !object.value(QStringLiteral("floatDeadband")).isDouble()) {
        if (error) *error = QStringLiteral("历史策略字段或版本无效");
        return false;
    }
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key())) {
            if (error) *error = QStringLiteral("历史策略含未知字段");
            return false;
        }
    history::HistoryRecordPolicy result;
    const auto source = object.value(QStringLiteral("inputSource"));
    if (!source.isUndefined() && source != QStringLiteral("realtime")
        && source != QStringLiteral("events")) return false;
    result.inputSource = source == QStringLiteral("events")
        ? history::HistoryInputSource::Events : history::HistoryInputSource::Realtime;
    result.onValueChange = object.value(QStringLiteral("onValueChange")).toBool();
    result.onQualityChange = object.value(QStringLiteral("onQualityChange")).toBool();
    result.floatDeadband = object.value(QStringLiteral("floatDeadband")).toDouble();
    const auto decodeInterval = [&](QStringView key, std::optional<quint64> *target) {
        const auto value = object.value(key.toString());
        if (value.isNull()) return true;
        const qint64 integer = value.toInteger(-1);
        if (!value.isDouble() || integer < 1
            || integer > static_cast<qint64>(
                history::HistoryRecordSelector::MaximumIntervalMillis)) return false;
        *target = static_cast<quint64>(integer);
        return true;
    };
    if (!decodeInterval(u"periodicMillis", &result.periodicMillis)
        || !decodeInterval(u"maximumGapMillis", &result.maximumGapMillis)
        || !history::validateHistoryRecordPolicy(result)) {
        if (error) *error = QStringLiteral("历史策略取值无效");
        return false;
    }
    *policy = std::move(result);
    if (error) error->clear();
    return true;
}

QByteArray encodeSinglePointStateSemantics(const SinglePointStateSemantics &mapping)
{
    static const QRegularExpression controlCharacters(QStringLiteral("[\\x00-\\x1F\\x7F]"));
    if(!mapping.openValue.isEmpty() || !mapping.closedValue.isEmpty()) {
        if(mapping.origin!=u"manual" || mapping.openValue.trimmed().isEmpty() || mapping.closedValue.trimmed().isEmpty()
            || mapping.openValue!=mapping.openValue.trimmed() || mapping.closedValue!=mapping.closedValue.trimmed()
            || mapping.openValue==mapping.closedValue || mapping.openValue.size()>64 || mapping.closedValue.size()>64
            || mapping.openValue.contains(controlCharacters) || mapping.closedValue.contains(controlCharacters)) return {};
        return QJsonDocument(QJsonObject{{"schemaVersion",2},{"openValue",mapping.openValue},{"closedValue",mapping.closedValue},{"origin","manual"}}).toJson(QJsonDocument::Compact);
    }
    if (mapping.falseText.trimmed().isEmpty() || mapping.trueText.trimmed().isEmpty()
        || mapping.falseText.size() > 64 || mapping.trueText.size() > 64
        || (mapping.origin != u"manual" && mapping.origin != u"default")
        || mapping.ruleVersion.size() > 64 || mapping.category.size() > 64
        || mapping.falseText.contains(controlCharacters) || mapping.trueText.contains(controlCharacters)
        || mapping.ruleVersion.contains(controlCharacters) || mapping.category.contains(controlCharacters)
        || (mapping.origin == u"default" && (mapping.ruleVersion.trimmed().isEmpty()
            || mapping.category.trimmed().isEmpty()))) return {};
    const auto encoded = QJsonDocument(QJsonObject{{QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("falseText"), mapping.falseText},
        {QStringLiteral("trueText"), mapping.trueText}, {QStringLiteral("origin"), mapping.origin},
        {QStringLiteral("ruleVersion"), mapping.ruleVersion},
        {QStringLiteral("category"), mapping.category}}).toJson(QJsonDocument::Compact);
    return encoded.size() <= 1024 ? encoded : QByteArray{};
}

bool decodeSinglePointStateSemantics(QByteArrayView payload,
                                    SinglePointStateSemantics *mapping, QString *error)
{
    if (!mapping || payload.isEmpty() || payload.size() > 1024) {
        if (error) *error = QStringLiteral("状态含义为空或超限");
        return false;
    }
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    const auto object = document.object();
    if(parseError.error==QJsonParseError::NoError && document.isObject() && object.size()==4 && object.value("schemaVersion")==2
       && object.value("origin")=="manual" && object.value("openValue").isString() && object.value("closedValue").isString()) {
        SinglePointStateSemantics result;result.origin="manual";result.openValue=object.value("openValue").toString();result.closedValue=object.value("closedValue").toString();
        if(!encodeSinglePointStateSemantics(result).isEmpty()){*mapping=std::move(result);if(error)error->clear();return true;}
    }
    if (parseError.error != QJsonParseError::NoError || !document.isObject()
        || (object.size() != 3 && object.size() != 6) || object.value(QStringLiteral("schemaVersion")) != 1
        || !object.value(QStringLiteral("falseText")).isString()
        || !object.value(QStringLiteral("trueText")).isString()
        || (object.size() == 6 && (!object.value(QStringLiteral("origin")).isString()
            || !object.value(QStringLiteral("ruleVersion")).isString()
            || !object.value(QStringLiteral("category")).isString()))) {
        if (error) *error = QStringLiteral("状态含义字段或版本无效");
        return false;
    }
    SinglePointStateSemantics result{object.value(QStringLiteral("falseText")).toString(),
                                     object.value(QStringLiteral("trueText")).toString()};
    if (object.size() == 6) {
        result.origin = object.value(QStringLiteral("origin")).toString();
        result.ruleVersion = object.value(QStringLiteral("ruleVersion")).toString();
        result.category = object.value(QStringLiteral("category")).toString();
    }
    if (encodeSinglePointStateSemantics(result).isEmpty()) {
        if (error) *error = QStringLiteral("状态含义文字无效");
        return false;
    }
    *mapping = std::move(result);
    if (error) error->clear();
    return true;
}

bool validateLogicalPoint(const LogicalPoint &point, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(point.projectId).hasMatch()
        || !idPattern.match(point.revisionId).hasMatch()
        || !idPattern.match(point.pointId).hasMatch()
        || logicalPointTypeName(point.type).isEmpty()
        || point.name.trimmed().isEmpty() || point.name.size() > 200
        || point.unit.size() > 32 || point.rowVersion == 0
        || (point.createdAtUtc.isValid() != point.updatedAtUtc.isValid())
        || (point.createdAtUtc.isValid()
            && (point.createdAtUtc.timeSpec() != Qt::UTC
                || point.updatedAtUtc.timeSpec() != Qt::UTC
                || point.updatedAtUtc < point.createdAtUtc))) {
        if (error) *error = QStringLiteral("逻辑点身份、类型、名称、单位、版本或时间无效");
        return false;
    }
    if (point.iec104Inputs.size() > 16) {
        if (error) *error = QStringLiteral("IEC 104 输入绑定超过每点 16 项上限");
        return false;
    }
    if(point.stateSemantics) {
        const auto &mapping=*point.stateSemantics;const bool explicitValues=!mapping.openValue.isEmpty()||!mapping.closedValue.isEmpty();
        const bool supported = !explicitValues ? point.type==LogicalPointType::SinglePoint
            : point.type==LogicalPointType::Enumeration || (point.type==LogicalPointType::DoublePoint
                && ((mapping.openValue=="off"&&mapping.closedValue=="on")||(mapping.openValue=="on"&&mapping.closedValue=="off")));
        if(!supported || encodeSinglePointStateSemantics(mapping).isEmpty()) {
            if(error)*error=QStringLiteral("状态含义与点类型不符");return false;
        }
    }
    if (point.historyPolicy
        && (!history::validateHistoryRecordPolicy(*point.historyPolicy)
            || (point.type != LogicalPointType::Analog
                && point.historyPolicy->floatDeadband != 0.0)
            || (point.type == LogicalPointType::Counter
                && point.historyPolicy->inputSource != history::HistoryInputSource::Realtime))) {
        if (error) *error = QStringLiteral("逻辑点历史记录策略无效");
        return false;
    }
    QSet<QString> bindingIds;
    QSet<QString> addresses;
    int analogClass = 0;
    for (const auto &binding : point.iec104Inputs) {
        const int typeId = binding.typeId;
        const bool single = typeId == 1 || typeId == 2 || typeId == 30;
        const bool doublePoint = typeId == 3 || typeId == 4 || typeId == 31;
        const bool counter = typeId == 15 || typeId == 37;
        const bool analogInteger = typeId == 11 || typeId == 12 || typeId == 35;
        const bool analogReal = typeId == 9 || typeId == 10 || typeId == 13
            || typeId == 14 || typeId == 21 || typeId == 34 || typeId == 36;
        const int currentAnalogClass = analogInteger ? 1 : (analogReal ? 2 : 0);
        const QString address = binding.channelId + QLatin1Char('/')
            + QString::number(binding.ioa) + QLatin1Char('/')
            + QString::number(binding.typeId);
        if (!idPattern.match(binding.bindingId).hasMatch()
            || !idPattern.match(binding.channelId).hasMatch()
            || binding.ioa > 0xffffff
            || bindingIds.contains(binding.bindingId)
            || addresses.contains(address)
            || (point.type == LogicalPointType::SinglePoint && !single)
            || (point.type == LogicalPointType::DoublePoint && !doublePoint)
            || (point.type == LogicalPointType::Counter && !counter)
            || (point.type == LogicalPointType::Analog
                && (currentAnalogClass == 0
                    || (analogClass != 0 && analogClass != currentAnalogClass)))
            || (point.type != LogicalPointType::SinglePoint
                && point.type != LogicalPointType::DoublePoint
                && point.type != LogicalPointType::Analog
                && point.type != LogicalPointType::Counter)) {
            if (error) *error = QStringLiteral("IEC 104 输入绑定 ID、地址或点类型无效");
            return false;
        }
        bindingIds.insert(binding.bindingId);
        addresses.insert(address);
        if (currentAnalogClass != 0) analogClass = currentAnalogClass;
    }
    return true;
}

}  // namespace powercommscada::project
