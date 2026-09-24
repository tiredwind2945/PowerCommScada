#include "powercommscada/project/LogicalPoint.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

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
    QSet<QString> bindingIds;
    QSet<QString> addresses;
    int analogClass = 0;
    for (const auto &binding : point.iec104Inputs) {
        const int typeId = binding.typeId;
        const bool single = typeId == 1 || typeId == 2 || typeId == 30;
        const bool doublePoint = typeId == 3 || typeId == 4 || typeId == 31;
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
            || (point.type == LogicalPointType::Analog
                && (currentAnalogClass == 0
                    || (analogClass != 0 && analogClass != currentAnalogClass)))
            || (point.type != LogicalPointType::SinglePoint
                && point.type != LogicalPointType::DoublePoint
                && point.type != LogicalPointType::Analog)) {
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
