#include "powercommscada/equipment/EquipmentDirectory.h"

#include <QCryptographicHash>
#include <QDate>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <cstring>
#include <limits>

namespace powercommscada::equipment {
namespace {
bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

bool fields(const QJsonObject &object, const QStringList &required,
            const QStringList &optional, QString *error)
{
    for (const auto &key : required)
        if (!object.contains(key)) return fail(error, QStringLiteral("设备目录缺少字段：") + key);
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!required.contains(it.key()) && !optional.contains(it.key()))
            return fail(error, QStringLiteral("设备目录包含未知字段：") + it.key());
    return true;
}

bool stringField(const QJsonObject &object, const char *key, QString *value, QString *error)
{
    const auto item = object.value(QLatin1String(key));
    if (!item.isString()) return fail(error, QStringLiteral("设备目录字符串字段无效"));
    *value = item.toString();
    return true;
}

bool boolField(const QJsonObject &object, const char *key, bool *value, QString *error)
{
    const auto item = object.value(QLatin1String(key));
    if (!item.isBool()) return fail(error, QStringLiteral("设备目录布尔字段无效"));
    *value = item.toBool();
    return true;
}

bool integerField(const QJsonObject &object, const char *key, int minimum,
                  int maximum, int *value, QString *error)
{
    const auto item = object.value(QLatin1String(key));
    const double number = item.toDouble(std::numeric_limits<double>::quiet_NaN());
    if (!item.isDouble() || !std::isfinite(number) || std::floor(number) != number
        || number < minimum || number > maximum)
        return fail(error, QStringLiteral("设备目录整数约束字段无效"));
    *value = static_cast<int>(number);
    return true;
}

bool arrayField(const QJsonObject &object, const char *key, qsizetype limit,
                QJsonArray *array, QString *error)
{
    const auto item = object.value(QLatin1String(key));
    if (!item.isArray() || item.toArray().size() > limit)
        return fail(error, QStringLiteral("设备目录数组字段无效或超限"));
    *array = item.toArray();
    return true;
}

template<typename T, typename Name>
bool parseEnum(QStringView text, const QVector<T> &values, Name name, T *result)
{
    for (auto value : values) {
        if (text == name(value)) { *result = value; return true; }
    }
    return false;
}

bool textValid(QStringView text, qsizetype maximum, bool required = false,
               bool multiline = false)
{
    if (text.size() > maximum || (required && text.toString().trimmed().isEmpty())) return false;
    for (QChar c : text) {
        if (c.category() == QChar::Other_Control
            && !(multiline && (c == QLatin1Char('\n') || c == QLatin1Char('\t')))) return false;
        if (c.isHighSurrogate() || c.isLowSurrogate()) {
            // Valid surrogate pairs are checked below; reject unpaired UTF-16.
            continue;
        }
    }
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i].isHighSurrogate()) {
            if (++i >= text.size() || !text[i].isLowSurrogate()) return false;
        } else if (text[i].isLowSurrogate()) return false;
    }
    return true;
}

QString normalizedCode(const QString &text)
{
    return text.normalized(QString::NormalizationForm_C).trimmed().toCaseFolded();
}

bool insertCode(QSet<QString> &codes, const QString &prefix, const QString &text)
{
    const auto code = normalizedCode(text);
    if (code.isEmpty()) return true;
    const auto key = prefix + QChar(0x1f) + code;
    if (codes.contains(key)) return false;
    codes.insert(key);
    return true;
}

bool canonicalInt64(const QString &text)
{
    static const QRegularExpression pattern(QStringLiteral("\\A(0|-?[1-9][0-9]*)\\z"));
    bool ok = false;
    text.toLongLong(&ok);
    return ok && pattern.match(text).hasMatch();
}

bool canonicalDecimal(const QString &text, int precision)
{
    static const QRegularExpression pattern(QStringLiteral("\\A-?(0|[1-9][0-9]*)(\\.[0-9]+)?\\z"));
    if (precision < 0 || precision > 18 || text.size() > 64 || !pattern.match(text).hasMatch()) return false;
    const qsizetype dot = text.indexOf(QLatin1Char('.'));
    if (dot >= 0 && text.size() - dot - 1 > precision) return false;
    int digits = 0;
    bool nonzero = false;
    for (QChar c : text) if (c.isDigit()) { ++digits; nonzero = nonzero || c != QLatin1Char('0'); }
    return digits <= 38 && !(text.startsWith(QLatin1Char('-')) && !nonzero);
}

/// Compares exact decimal strings; no binary floating point or precision loss.
int compareNumber(QString left, QString right)
{
    const bool negativeLeft = left.startsWith(QLatin1Char('-'));
    const bool negativeRight = right.startsWith(QLatin1Char('-'));
    if (negativeLeft != negativeRight) return negativeLeft ? -1 : 1;
    if (negativeLeft) left.remove(0, 1);
    if (negativeRight) right.remove(0, 1);
    const auto parts = [](const QString &value) {
        const auto dot = value.indexOf(QLatin1Char('.'));
        return qMakePair(dot < 0 ? value : value.left(dot), dot < 0 ? QString{} : value.mid(dot + 1));
    };
    auto a = parts(left), b = parts(right);
    int result = a.first.size() < b.first.size() ? -1 : a.first.size() > b.first.size() ? 1 : 0;
    if (!result) result = QString::compare(a.first, b.first);
    if (!result) {
        const auto length = qMax(a.second.size(), b.second.size());
        result = QString::compare(a.second.leftJustified(length, QLatin1Char('0')),
                                  b.second.leftJustified(length, QLatin1Char('0')));
    }
    result = result < 0 ? -1 : result > 0 ? 1 : 0;
    return negativeLeft ? -result : result;
}

bool definitionValid(const AttributeDefinition &value)
{
    if (!isEquipmentIdentifier(value.attributeId) || !textValid(value.name, 128, true)
        || !textValid(value.unit, 64) || attributeTypeName(value.type).isEmpty()) return false;
    const bool numeric = value.type == AttributeType::Int64 || value.type == AttributeType::Decimal;
    if ((!numeric && (value.minimum || value.maximum))
        || (value.type != AttributeType::Decimal && value.precision)
        || (value.type != AttributeType::Text && value.maxLength)
        || (value.type != AttributeType::Enumeration && !value.enumOptions.isEmpty())) return false;
    if (value.precision && (*value.precision < 0 || *value.precision > 18)) return false;
    if (value.maxLength && (*value.maxLength < 1 || *value.maxLength > 4096)) return false;
    const auto numberValid = [&value](const QString &number) {
        return value.type == AttributeType::Int64 ? canonicalInt64(number)
            : canonicalDecimal(number, value.precision.value_or(0));
    };
    if ((value.minimum && !numberValid(*value.minimum)) || (value.maximum && !numberValid(*value.maximum))
        || (value.minimum && value.maximum && compareNumber(*value.minimum, *value.maximum) > 0)) return false;
    if (value.type == AttributeType::Enumeration && (value.enumOptions.isEmpty() || value.enumOptions.size() > 128)) return false;
    QSet<QString> enumKeys;
    for (const auto &option : value.enumOptions) {
        if (!isEquipmentIdentifier(option.key) || !textValid(option.label, 128, true)
            || enumKeys.contains(option.key)) return false;
        enumKeys.insert(option.key);
    }
    return true;
}

bool valueValid(const AttributeDefinition &definition, const QJsonValue &value)
{
    if (definition.type == AttributeType::Boolean) return value.isBool();
    if (!value.isString()) return false;
    const auto text = value.toString();
    switch (definition.type) {
    case AttributeType::Boolean: return false;
    case AttributeType::Int64:
        if (!canonicalInt64(text)) return false;
        break;
    case AttributeType::Decimal:
        if (!canonicalDecimal(text, definition.precision.value_or(0))) return false;
        break;
    case AttributeType::Text: return textValid(text, definition.maxLength.value_or(256), false, true);
    case AttributeType::Enumeration:
        for (const auto &option : definition.enumOptions) if (option.key == text) return true;
        return false;
    case AttributeType::Date: {
        const auto date = QDate::fromString(text, QStringLiteral("yyyy-MM-dd"));
        return date.isValid() && date.toString(QStringLiteral("yyyy-MM-dd")) == text;
    }
    case AttributeType::DateTime: {
        const auto date = QDateTime::fromString(text, Qt::ISODateWithMs);
        return date.isValid() && text.endsWith(QLatin1Char('Z'))
            && date.toUTC().toString(Qt::ISODateWithMs) == text;
    }
    }
    return (!definition.minimum || compareNumber(text, *definition.minimum) >= 0)
        && (!definition.maximum || compareNumber(text, *definition.maximum) <= 0);
}

bool decodeDefinition(const QJsonObject &object, AttributeDefinition *value, QString *error)
{
    if (!fields(object, {"attributeId", "name", "type", "unit", "required"},
                {"precision", "minimum", "maximum", "maxLength", "enumOptions"}, error)
        || !stringField(object, "attributeId", &value->attributeId, error)
        || !stringField(object, "name", &value->name, error)
        || !stringField(object, "unit", &value->unit, error)
        || !boolField(object, "required", &value->required, error)) return false;
    QString type;
    if (!stringField(object, "type", &type, error)
        || !parseEnum<AttributeType>(type, {AttributeType::Boolean, AttributeType::Int64, AttributeType::Decimal,
            AttributeType::Text, AttributeType::Enumeration, AttributeType::Date, AttributeType::DateTime},
            attributeTypeName, &value->type)) return fail(error, QStringLiteral("静态属性类型不支持"));
    for (const auto &key : {"minimum", "maximum"}) {
        if (!object.contains(QLatin1String(key))) continue;
        QString bound;
        if (!stringField(object, key, &bound, error)) return false;
        (key == QByteArrayLiteral("minimum") ? value->minimum : value->maximum) = bound;
    }
    if (object.contains(QStringLiteral("precision"))) {
        int precision;
        if (!integerField(object, "precision", 0, 18, &precision, error)) return false;
        value->precision = precision;
    }
    if (object.contains(QStringLiteral("maxLength"))) {
        int length;
        if (!integerField(object, "maxLength", 1, 4096, &length, error)) return false;
        value->maxLength = length;
    }
    if (object.contains(QStringLiteral("enumOptions"))) {
        QJsonArray options;
        if (!arrayField(object, "enumOptions", 128, &options, error)) return false;
        // Explicit enumOptions is only accepted for enum and must be nonempty.
        if (value->type != AttributeType::Enumeration || options.isEmpty())
            return fail(error, QStringLiteral("枚举字典只能用于枚举属性且不能为空"));
        for (const auto &item : options) {
            EnumOption option;
            if (!item.isObject() || !fields(item.toObject(), {"key", "label"}, {}, error)
                || !stringField(item.toObject(), "key", &option.key, error)
                || !stringField(item.toObject(), "label", &option.label, error)) return false;
            value->enumOptions.append(option);
        }
    }
    return true;
}
QJsonObject schemeJson(const WiringScheme &scheme)
{
    QJsonArray bays;
    for (const auto &bay : scheme.bays) {
        QJsonArray nodes, devices;
        for (const auto &node : bay.nodes)
            nodes.append(QJsonObject{{"role", node.role}, {"nodeId", node.nodeId}});
        for (const auto &device : bay.devices) {
            QJsonArray terminals;
            for (const auto &pin : device.terminals)
                terminals.append(QJsonObject{{"terminalId", pin.terminalId}, {"nodeId", pin.nodeId}});
            QJsonObject item{{"role", device.role}, {"equipmentId", device.equipmentId}, {"terminals", terminals}};
            if (device.slotRoles) {
                QJsonArray roles;
                for (const auto &slot : *device.slotRoles)
                    roles.append(QJsonObject{{"role", slot.role}, {"slotId", slot.slotId}});
                item.insert("slots", roles);
            }
            devices.append(item);
        }
        bays.append(QJsonObject{{"bayId", bay.bayId}, {"kind", bay.kind}, {"version", bay.version},
            {"name", bay.name}, {"section", bay.section}, {"spares", bay.spares},
            {"nodes", nodes}, {"devices", devices}});
    }
    return {{"schemaVersion", 1}, {"instanceId", scheme.instanceId}, {"stationId", scheme.stationId},
        {"templateId", scheme.templateId}, {"version", scheme.version}, {"name", scheme.name}, {"bays", bays}};
}

bool decodeSchemeDevice(const QJsonObject &item, SchemeDevice &device, QString *error)
{
    QJsonArray terminals;
    if (!fields(item, {"role", "equipmentId", "terminals"}, {"slots"}, error)
        || !stringField(item, "role", &device.role, error)
        || !stringField(item, "equipmentId", &device.equipmentId, error)
        || !arrayField(item, "terminals", 3, &terminals, error)) return false;
    for (const auto &value : terminals) {
        const auto record = value.toObject();
        SchemeTerminal pin;
        if (!fields(record, {"terminalId", "nodeId"}, {}, error)
            || !stringField(record, "terminalId", &pin.terminalId, error)
            || !stringField(record, "nodeId", &pin.nodeId, error)) return false;
        device.terminals.append(pin);
    }
    if (item.contains("slots")) {
        QJsonArray roles;
        if (!arrayField(item, "slots", 5, &roles, error)) return false;
        device.slotRoles.emplace();
        for (const auto &value : roles) {
            const auto record = value.toObject();
            SchemeSlot slot;
            if (!fields(record, {"role", "slotId"}, {}, error)
                || !stringField(record, "role", &slot.role, error)
                || !stringField(record, "slotId", &slot.slotId, error)) return false;
            device.slotRoles->append(slot);
        }
    }
    return true;
}

bool decodeScheme(const QJsonObject &object, WiringScheme &scheme, QString *error)
{
    int schemaVersion = 0;
    QJsonArray bays;
    if (!fields(object, {"schemaVersion", "instanceId", "stationId", "templateId", "version", "name", "bays"}, {}, error)
        || !integerField(object, "schemaVersion", 1, 1, &schemaVersion, error)
        || !stringField(object, "instanceId", &scheme.instanceId, error)
        || !stringField(object, "stationId", &scheme.stationId, error)
        || !stringField(object, "templateId", &scheme.templateId, error)
        || !integerField(object, "version", 1, 2, &scheme.version, error)
        || !stringField(object, "name", &scheme.name, error)
        || !arrayField(object, "bays", MaximumWiringBays, &bays, error)) return false;
    for (const auto &value : bays) {
        const auto item = value.toObject();
        WiringBay bay;
        QJsonArray nodes, devices;
        if (!fields(item, {"bayId", "kind", "version", "name", "section", "spares", "nodes", "devices"}, {}, error)
            || !stringField(item, "bayId", &bay.bayId, error)
            || !stringField(item, "kind", &bay.kind, error)
            || !integerField(item, "version", 1, 2, &bay.version, error)
            || !stringField(item, "name", &bay.name, error)
            || !integerField(item, "section", 0, 1, &bay.section, error)
            || !integerField(item, "spares", 0, 51, &bay.spares, error)
            || !arrayField(item, "nodes", 12, &nodes, error)
            || !arrayField(item, "devices", 12, &devices, error)) return false;
        for (const auto &entry : nodes) {
            const auto record = entry.toObject();
            SchemeNode node;
            if (!fields(record, {"role", "nodeId"}, {}, error)
                || !stringField(record, "role", &node.role, error)
                || !stringField(record, "nodeId", &node.nodeId, error)) return false;
            bay.nodes.append(node);
        }
        for (const auto &entry : devices) {
            SchemeDevice device;
            if (!decodeSchemeDevice(entry.toObject(), device, error)) return false;
            bay.devices.append(device);
        }
        scheme.bays.append(bay);
    }
    return true;
}

QJsonObject primaryWiringJson(const PrimaryWiring &wiring)
{
    QJsonArray nodes, devices;
    for (const auto &node : wiring.nodes)
        nodes.append(QJsonObject{{"nodeId", node.nodeId}, {"stationId", node.stationId},
            {"name", node.name}, {"kind", node.kind}, {"voltageV", node.voltageV}});
    for (const auto &device : wiring.devices) {
        QJsonArray terminals;
        for (const auto &pin : device.terminals)
            terminals.append(QJsonObject{{"terminalId", pin.terminalId}, {"number", pin.number},
                {"name", pin.name}, {"nodeId", pin.nodeId}});
        devices.append(QJsonObject{{"equipmentId", device.equipmentId}, {"kind", device.kind},
            {"terminals", terminals}});
    }
    QJsonObject result{{"schemaVersion", 1}, {"nodes", nodes}, {"devices", devices}};
    if (wiring.schemes) {
        QJsonArray schemes;
        for (const auto &scheme : *wiring.schemes) schemes.append(schemeJson(scheme));
        result.insert("schemes", schemes);
    }
    return result;
}

bool decodePrimaryWiring(const QJsonObject &object, PrimaryWiring &wiring, QString *error)
{
    int version = 0;
    QJsonArray nodes, devices;
    if (!fields(object, {"schemaVersion", "nodes", "devices"}, {"schemes"}, error)
        || !integerField(object, "schemaVersion", 1, 1, &version, error)
        || !arrayField(object, "nodes", MaximumPrimaryNodes, &nodes, error)
        || !arrayField(object, "devices", MaximumPrimaryDevices, &devices, error)) return false;
    for (const auto &value : nodes) {
        const auto item = value.toObject();
        PrimaryNode node;
        if (!fields(item, {"nodeId", "stationId", "name", "kind", "voltageV"}, {}, error)
            || !stringField(item, "nodeId", &node.nodeId, error)
            || !stringField(item, "stationId", &node.stationId, error)
            || !stringField(item, "name", &node.name, error)
            || !stringField(item, "kind", &node.kind, error)
            || !integerField(item, "voltageV", 1, 2000000, &node.voltageV, error)) return false;
        wiring.nodes.append(node);
    }
    for (const auto &value : devices) {
        const auto item = value.toObject();
        PrimaryDevice device;
        QJsonArray terminals;
        if (!fields(item, {"equipmentId", "kind", "terminals"}, {}, error)
            || !stringField(item, "equipmentId", &device.equipmentId, error)
            || !stringField(item, "kind", &device.kind, error)
            || !arrayField(item, "terminals", 3, &terminals, error)) return false;
        for (const auto &terminal : terminals) {
            const auto record = terminal.toObject();
            PrimaryTerminal pin;
            if (!fields(record, {"terminalId", "number", "name", "nodeId"}, {}, error)
                || !stringField(record, "terminalId", &pin.terminalId, error)
                || !integerField(record, "number", 1, 3, &pin.number, error)
                || !stringField(record, "name", &pin.name, error)
                || !stringField(record, "nodeId", &pin.nodeId, error)) return false;
            device.terminals.append(pin);
        }
        wiring.devices.append(device);
    }
    if (object.contains("schemes")) {
        QJsonArray schemes;
        if (!arrayField(object, "schemes", MaximumWiringSchemes, &schemes, error)) return false;
        wiring.schemes.emplace();
        for (const auto &entry : schemes) {
            WiringScheme scheme;
            if (!decodeScheme(entry.toObject(), scheme, error)) return false;
            wiring.schemes->append(scheme);
        }
    }
    return true;
}

bool schemeDeviceValid(const SchemeDevice &device, const PrimaryDevice &primary,
                       const Equipment &owner, const QSet<QString> &ownedNodes, QString *error)
{
    QSet<QString> pins, targets;
    for (const auto &pin : primary.terminals) pins.insert(pin.terminalId);
    if (device.terminals.size() != pins.size())
        return fail(error, QStringLiteral("方案端子数量与一次设备不符"));
    // Compare terminal identity, not the live connection. The latter may have
    // been edited since the snapshot and is reconciled in the upgrade preview.
    for (const auto &pin : device.terminals) {
        if (!pins.remove(pin.terminalId) || !ownedNodes.contains(pin.nodeId) || targets.contains(pin.nodeId))
            return fail(error, QStringLiteral("方案端子缺失、重复，或目标不是方案内的不同节点"));
        targets.insert(pin.nodeId);
    }
    if (device.slotRoles) {
        static const QSet<QString> roles{"position", "current", "power", "reactive", "voltage"};
        QSet<QString> available, used;
        for (const auto &slot : owner.pointSlots) available.insert(slot.slotId);
        for (const auto &slot : *device.slotRoles) {
            if (!roles.contains(slot.role) || used.contains(slot.role) || !available.remove(slot.slotId))
                return fail(error, QStringLiteral("方案量测角色或设备槽无效、重复"));
            used.insert(slot.role);
        }
    }
    return true;
}

bool schemesValid(const PrimaryWiring &wiring, const QSet<QString> &stations,
                  const QVector<Equipment> &equipment, const QHash<QString, const PrimaryNode *> &nodes,
                  QString *error)
{
    if (!wiring.schemes) return true;
    if (wiring.schemes->size() > MaximumWiringSchemes)
        return fail(error, QStringLiteral("一次接线方案不能超过 64 个"));
    static const QSet<QString> templates{"single", "sectioned", "double", "innerBridge", "outerBridge"};
    static const QSet<QString> kinds{"bus", "incoming", "feeder", "tie", "bridge", "transformer", "pt", "earth"};
    QHash<QString, const Equipment *> owners;
    QHash<QString, const PrimaryDevice *> available;
    for (const auto &entry : equipment) owners.insert(entry.equipmentId, &entry);
    for (const auto &device : wiring.devices) available.insert(device.equipmentId, &device);
    QSet<QString> instances;
    for (const auto &scheme : *wiring.schemes) {
        if (!isEquipmentIdentifier(scheme.instanceId) || instances.contains(scheme.instanceId)
            || !stations.contains(scheme.stationId) || !templates.contains(scheme.templateId)
            || !textValid(scheme.name, 128, true) || scheme.bays.isEmpty() || scheme.bays.size() > MaximumWiringBays)
            return fail(error, QStringLiteral("一次接线方案标识、站点、模板、名称或间隔数量无效"));
        instances.insert(scheme.instanceId);
        QSet<QString> bayIds, ownedNodes;
        int version = 0;
        // Collect all nodes before resolving cross-bay references.
        for (const auto &bay : scheme.bays) {
            if (!isEquipmentIdentifier(bay.bayId) || bayIds.contains(bay.bayId)
                || !kinds.contains(bay.kind) || bay.version < 1 || bay.version > 2
                || !textValid(bay.name, 128, true) || bay.section < 0 || bay.section > 1
                || bay.spares < 0 || bay.spares > 51 || bay.nodes.size() > 12 || bay.devices.size() > 12)
                return fail(error, QStringLiteral("方案间隔标识、类型、名称、版本、分段或容量无效"));
            bayIds.insert(bay.bayId);
            version = qMax(version, bay.version);
            QSet<QString> roles;
            for (const auto &node : bay.nodes) {
                const auto *actual = nodes.value(node.nodeId);
                if (!isEquipmentIdentifier(node.role) || roles.contains(node.role) || ownedNodes.contains(node.nodeId)
                    || !actual || actual->stationId != scheme.stationId)
                    return fail(error, QStringLiteral("方案节点或角色无效、重复或跨站"));
                roles.insert(node.role);
                ownedNodes.insert(node.nodeId);
            }
        }
        if (scheme.version != version)
            return fail(error, QStringLiteral("方案版本必须与最高间隔版本一致"));
        for (const auto &bay : scheme.bays) {
            QSet<QString> roles;
            for (const auto &device : bay.devices) {
                const auto *primary = available.take(device.equipmentId);
                const auto *owner = owners.value(device.equipmentId);
                if (!isEquipmentIdentifier(device.role) || roles.contains(device.role)
                    || !primary || !owner || owner->stationId != scheme.stationId)
                    return fail(error, QStringLiteral("方案一次设备或角色无效、重复或跨站"));
                roles.insert(device.role);
                if (!schemeDeviceValid(device, *primary, *owner, ownedNodes, error)) return false;
            }
        }
    }
    return true;
}

bool primaryWiringValid(const PrimaryWiring &wiring, const QSet<QString> &stations,
                        const QVector<Equipment> &equipment, QString *error)
{
    if (wiring.nodes.size() > MaximumPrimaryNodes || wiring.devices.size() > MaximumPrimaryDevices)
        return fail(error, QStringLiteral("一次接线的设备或连接节点超过 512 个"));
    QHash<QString, const PrimaryNode *> nodes;
    for (const auto &node : wiring.nodes) {
        if (!isEquipmentIdentifier(node.nodeId) || nodes.contains(node.nodeId)
            || !stations.contains(node.stationId) || !textValid(node.name, 128, true)
            || (node.kind != u"junction" && node.kind != u"busbar")
            || node.voltageV < 1 || node.voltageV > 2000000)
            return fail(error, QStringLiteral("一次连接节点身份、站点、名称、类型或电压无效"));
        nodes.insert(node.nodeId, &node);
    }
    QHash<QString, QString> stationByDevice;
    for (const auto &device : equipment) stationByDevice.insert(device.equipmentId, device.stationId);
    for (const auto &device : wiring.devices) {
        // Taking a known owner also rejects a second instance of the same equipment.
        const auto station = stationByDevice.take(device.equipmentId);
        const auto count = primaryTerminalCount(device.kind);
        if (station.isEmpty() || !count || device.terminals.size() != count)
            return fail(error, QStringLiteral("一次设备引用不存在、重复，或类型与端子数量不符"));
        QSet<QString> ids, connections;
        QSet<int> numbers;
        int voltage = 0;
        for (const auto &pin : device.terminals) {
            if (!isEquipmentIdentifier(pin.terminalId) || ids.contains(pin.terminalId)
                || pin.number < 1 || pin.number > count || numbers.contains(pin.number)
                || !textValid(pin.name, 128, true))
                return fail(error, QStringLiteral("一次设备的端子身份、名称或端子号无效"));
            ids.insert(pin.terminalId);
            numbers.insert(pin.number);
            if (pin.nodeId.isEmpty()) continue;
            const auto *node = nodes.value(pin.nodeId, nullptr);
            if (!node || node->stationId != station || connections.contains(pin.nodeId))
                return fail(error, QStringLiteral("一次端子引用缺失、跨站或重复接入同一节点"));
            connections.insert(pin.nodeId);
            if (voltage && node->voltageV != voltage
                && device.kind != u"transformer" && device.kind != u"threeWindingTransformer")
                return fail(error, QStringLiteral("只有变压器绕组可跨电压等级接线"));
            voltage = node->voltageV;
        }
    }
    return schemesValid(wiring, stations, equipment, nodes, error);
}
}  // namespace

bool isEquipmentIdentifier(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));
    return pattern.match(value.toString()).hasMatch();
}

QString areaTypeName(AreaType value)
{
    switch (value) {
    case AreaType::General: return QStringLiteral("general");
    case AreaType::VoltageLevel: return QStringLiteral("voltageLevel");
    case AreaType::Bay: return QStringLiteral("bay");
    case AreaType::Building: return QStringLiteral("building");
    case AreaType::Floor: return QStringLiteral("floor");
    case AreaType::Room: return QStringLiteral("room");
    }
    return {};
}

QString attributeTypeName(AttributeType value)
{
    switch (value) {
    case AttributeType::Boolean: return QStringLiteral("bool");
    case AttributeType::Int64: return QStringLiteral("int64");
    case AttributeType::Decimal: return QStringLiteral("decimal");
    case AttributeType::Text: return QStringLiteral("text");
    case AttributeType::Enumeration: return QStringLiteral("enum");
    case AttributeType::Date: return QStringLiteral("date");
    case AttributeType::DateTime: return QStringLiteral("datetime");
    }
    return {};
}

QString pointSemanticName(PointSemantic value)
{
    switch (value) {
    case PointSemantic::SinglePoint: return QStringLiteral("single_point");
    case PointSemantic::DoublePoint: return QStringLiteral("double_point");
    case PointSemantic::Analog: return QStringLiteral("analog");
    case PointSemantic::Counter: return QStringLiteral("counter");
    case PointSemantic::Enumeration: return QStringLiteral("enumeration");
    case PointSemantic::Text: return QStringLiteral("text");
    }
    return {};
}

QString configurationStatusName(ConfigurationStatus value)
{
    switch (value) {
    case ConfigurationStatus::Pending: return QStringLiteral("pending");
    case ConfigurationStatus::Ready: return QStringLiteral("ready");
    }
    return {};
}

bool parsePointSemantic(QStringView text, PointSemantic *value)
{
    return value && parseEnum<PointSemantic>(text, {PointSemantic::SinglePoint, PointSemantic::DoublePoint,
        PointSemantic::Analog, PointSemantic::Counter, PointSemantic::Enumeration, PointSemantic::Text},
        pointSemanticName, value);
}

QJsonObject equipmentDirectoryToJson(const EquipmentDirectory &directory)
{
    QJsonArray stations, areas, instances;
    for (const auto &station : directory.stations)
        stations.append(QJsonObject{{"stationId", station.stationId}, {"name", station.name},
            {"code", station.code}, {"description", station.description}});
    for (const auto &area : directory.areas)
        areas.append(QJsonObject{{"areaId", area.areaId}, {"stationId", area.stationId},
            {"parentAreaId", area.parentAreaId}, {"type", areaTypeName(area.type)},
            {"name", area.name}, {"code", area.code}, {"description", area.description}, {"sortOrder", area.sortOrder}});
    for (const auto &instance : directory.equipment) {
        QJsonArray definitions, values, slotValues, bindings;
        for (const auto &definition : instance.attributeDefinitions) {
            QJsonObject object{{"attributeId", definition.attributeId}, {"name", definition.name},
                {"type", attributeTypeName(definition.type)}, {"unit", definition.unit}, {"required", definition.required}};
            if (definition.precision) object.insert("precision", *definition.precision);
            if (definition.minimum) object.insert("minimum", *definition.minimum);
            if (definition.maximum) object.insert("maximum", *definition.maximum);
            if (definition.maxLength) object.insert("maxLength", *definition.maxLength);
            if (!definition.enumOptions.isEmpty()) {
                QJsonArray options;
                for (const auto &option : definition.enumOptions) options.append(QJsonObject{{"key", option.key}, {"label", option.label}});
                object.insert("enumOptions", options);
            }
            definitions.append(object);
        }
        for (const auto &value : instance.attributeValues)
            values.append(QJsonObject{{"attributeId", value.attributeId}, {"value", value.value}});
        for (const auto &slot : instance.pointSlots) {
            QJsonArray types;
            for (const auto type : slot.allowedPointTypes) types.append(pointSemanticName(type));
            slotValues.append(QJsonObject{{"slotId", slot.slotId}, {"name", slot.name},
                {"allowedPointTypes", types}, {"unit", slot.unit}, {"required", slot.required}});
        }
        for (const auto &binding : instance.pointBindings) {
            QJsonObject item{{"bindingId", binding.bindingId}, {"slotId", binding.slotId}, {"pointId", binding.pointId}};
            if (!binding.reportedName.isEmpty()) item.insert("reportedName", binding.reportedName);
            bindings.append(item);
        }
        QJsonObject item{{"equipmentId", instance.equipmentId}, {"stationId", instance.stationId},
            {"areaId", instance.areaId}, {"name", instance.name}, {"category", instance.category},
            {"code", instance.code}, {"description", instance.description},
            {"configurationStatus", configurationStatusName(instance.configurationStatus)},
            {"attributeDefinitions", definitions}, {"attributeValues", values}, {"slots", slotValues}, {"pointBindings", bindings}};
        if (instance.auxiliaryMonitoring) item.insert("auxiliaryMonitoring", auxiliaryMonitoringToJson(*instance.auxiliaryMonitoring));
        if (instance.cardTemplate) item.insert("cardTemplate", cardTemplateToJson(*instance.cardTemplate));
        if (instance.projectTemplate) item.insert("projectTemplate", *instance.projectTemplate);
        if (instance.runtimeStatistics) item.insert("runtimeStatistics", runtimeStatisticsToJson(*instance.runtimeStatistics));
        if (instance.auxiliarySpatial) {
            const auto &spatial = *instance.auxiliarySpatial;
            item.insert("auxiliarySpatial", QJsonObject{{"schemaVersion", 1}, {"stationId", spatial.stationId},
                {"sceneId", spatial.sceneId}, {"sceneVersion", spatial.sceneVersion},
                {"modelSha256", spatial.modelSha256}, {"instanceId", spatial.instanceId}});
        }
        instances.append(item);
    }
    QJsonObject result{{"schemaVersion", 1}, {"projectId", directory.projectId},
        {"stations", stations}, {"areas", areas}, {"equipment", instances}};
    if (directory.auxiliaryModules) {
        QJsonArray modules;
        for (const auto &id : *directory.auxiliaryModules) modules.append(id);
        result.insert("auxiliaryPresentation", QJsonObject{{"schemaVersion", 1}, {"enabledModules", modules}});
    }
    if (directory.projectTemplates) result.insert("projectTemplates", *directory.projectTemplates);
    if (directory.primaryWiring) result.insert("primaryWiring", primaryWiringJson(*directory.primaryWiring));
    return result;
}

QByteArray encodeEquipmentDirectory(const EquipmentDirectory &directory)
{
    if (!validateEquipmentDirectory(directory)) return {};
    const auto payload = QJsonDocument(equipmentDirectoryToJson(directory)).toJson(QJsonDocument::Compact);
    return payload.size() <= MaximumEquipmentDirectoryBytes ? payload : QByteArray{};
}

bool decodeEquipmentDirectory(QByteArrayView payload, EquipmentDirectory *directory, QString *error)
{
    if (!directory || payload.isEmpty() || payload.size() > MaximumEquipmentDirectoryBytes)
        return fail(error, QStringLiteral("设备目录为空或超过 2 MiB"));
    QJsonParseError parseError;
    const auto json = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !json.isObject())
        return fail(error, QStringLiteral("设备目录不是有效 JSON 对象"));
    const auto object = json.object();
    EquipmentDirectory result;
    QJsonArray stations, areas, instances;
    int schemaVersion = 0;
    if (!fields(object, {"schemaVersion", "projectId", "stations", "areas", "equipment"},
                {"auxiliaryPresentation", "projectTemplates", "primaryWiring"}, error)
        || !integerField(object, "schemaVersion", 1, 1, &schemaVersion, error)
        || !stringField(object, "projectId", &result.projectId, error)
        || !arrayField(object, "stations", MaximumEquipmentDirectoryNodes, &stations, error)
        || !arrayField(object, "areas", MaximumEquipmentDirectoryNodes, &areas, error)
        || !arrayField(object, "equipment", MaximumEquipmentDirectoryNodes, &instances, error)) return false;
    if (stations.size() + areas.size() + instances.size() > MaximumEquipmentDirectoryNodes)
        return fail(error, QStringLiteral("设备目录节点总数超限"));
    if (object.contains("auxiliaryPresentation")) {
        if (!object.value("auxiliaryPresentation").isObject())
            return fail(error, QStringLiteral("辅控模块配置格式无效"));
        const auto presentation = object.value("auxiliaryPresentation").toObject();
        QJsonArray modules;
        int version = 0;
        if (!fields(presentation, {"schemaVersion", "enabledModules"}, {}, error)
            || !integerField(presentation, "schemaVersion", 1, 1, &version, error)
            || !arrayField(presentation, "enabledModules", 8, &modules, error)) return false;
        result.auxiliaryModules = QStringList{};
        for (const auto &module : modules) {
            if (!module.isString()) return fail(error, QStringLiteral("辅控模块键必须是字符串"));
            result.auxiliaryModules->append(module.toString());
        }
    }
    if (object.contains("projectTemplates")) {
        if (!object["projectTemplates"].isObject()) return fail(error, QStringLiteral("工程模板库格式无效"));
        result.projectTemplates = object["projectTemplates"].toObject();
    }
    if (object.contains("primaryWiring")
        && !decodePrimaryWiring(object["primaryWiring"].toObject(), result.primaryWiring.emplace(), error))
        return false;
    for (const auto &item : stations) {
        Station value;
        if (!item.isObject()) return fail(error, QStringLiteral("站点类型无效"));
        const auto station = item.toObject();
        if (!fields(station, {"stationId", "name", "code", "description"}, {}, error)
            || !stringField(station, "stationId", &value.stationId, error)
            || !stringField(station, "name", &value.name, error)
            || !stringField(station, "code", &value.code, error)
            || !stringField(station, "description", &value.description, error)) return false;
        result.stations.append(value);
    }
    for (const auto &item : areas) {
        Area value;
        if (!item.isObject()) return fail(error, QStringLiteral("区域类型无效"));
        const auto area = item.toObject();
        QString type;
        if (!fields(area, {"areaId", "stationId", "parentAreaId", "type", "name", "code", "description", "sortOrder"}, {}, error)
            || !stringField(area, "areaId", &value.areaId, error)
            || !stringField(area, "stationId", &value.stationId, error)
            || !stringField(area, "parentAreaId", &value.parentAreaId, error)
            || !stringField(area, "name", &value.name, error)
            || !stringField(area, "code", &value.code, error)
            || !stringField(area, "description", &value.description, error)
            || !integerField(area, "sortOrder", -1000000, 1000000, &value.sortOrder, error)
            || !stringField(area, "type", &type, error)) return false;
        if (!parseEnum<AreaType>(type, {AreaType::General, AreaType::VoltageLevel, AreaType::Bay,
            AreaType::Building, AreaType::Floor, AreaType::Room}, areaTypeName, &value.type))
            return fail(error, QStringLiteral("区域类型不支持"));
        result.areas.append(value);
    }
    for (const auto &item : instances) {
        Equipment value;
        if (!item.isObject()) return fail(error, QStringLiteral("设备类型无效"));
        const auto instance = item.toObject();
        QString status;
        QJsonArray definitions, values, slotValues, bindings;
        if (!fields(instance, {"equipmentId", "stationId", "areaId", "name", "category", "code", "description",
                "configurationStatus", "attributeDefinitions", "attributeValues", "slots", "pointBindings"},
                {"auxiliaryMonitoring", "cardTemplate", "projectTemplate", "runtimeStatistics", "auxiliarySpatial"}, error)
            || !stringField(instance, "equipmentId", &value.equipmentId, error)
            || !stringField(instance, "stationId", &value.stationId, error)
            || !stringField(instance, "areaId", &value.areaId, error)
            || !stringField(instance, "name", &value.name, error)
            || !stringField(instance, "category", &value.category, error)
            || !stringField(instance, "code", &value.code, error)
            || !stringField(instance, "description", &value.description, error)
            || !stringField(instance, "configurationStatus", &status, error)
            || !arrayField(instance, "attributeDefinitions", MaximumEquipmentAttributes, &definitions, error)
            || !arrayField(instance, "attributeValues", MaximumEquipmentAttributes, &values, error)
            || !arrayField(instance, "slots", MaximumEquipmentSlots, &slotValues, error)
            || !arrayField(instance, "pointBindings", MaximumEquipmentSlots, &bindings, error)) return false;
        if (!parseEnum<ConfigurationStatus>(status, {ConfigurationStatus::Pending, ConfigurationStatus::Ready},
            configurationStatusName, &value.configurationStatus)) return fail(error, QStringLiteral("设备组态状态不支持"));
        for (const auto &item : definitions) {
            AttributeDefinition definition;
            if (!item.isObject() || !decodeDefinition(item.toObject(), &definition, error)) return false;
            value.attributeDefinitions.append(definition);
        }
        for (const auto &item : values) {
            AttributeValue entry;
            if (!item.isObject() || !fields(item.toObject(), {"attributeId", "value"}, {}, error)
                || !stringField(item.toObject(), "attributeId", &entry.attributeId, error)) return false;
            entry.value = item.toObject().value(QStringLiteral("value"));
            value.attributeValues.append(entry);
        }
        for (const auto &item : slotValues) {
            PointSlot slot;
            QJsonArray types;
            if (!item.isObject() || !fields(item.toObject(), {"slotId", "name", "allowedPointTypes", "unit", "required"}, {}, error)
                || !stringField(item.toObject(), "slotId", &slot.slotId, error)
                || !stringField(item.toObject(), "name", &slot.name, error)
                || !stringField(item.toObject(), "unit", &slot.unit, error)
                || !boolField(item.toObject(), "required", &slot.required, error)
                || !arrayField(item.toObject(), "allowedPointTypes", 6, &types, error)) return false;
            for (const auto &type : types) {
                PointSemantic semantic;
                if (!type.isString() || !parsePointSemantic(type.toString(), &semantic))
                    return fail(error, QStringLiteral("设备槽点类型不支持"));
                slot.allowedPointTypes.append(semantic);
            }
            value.pointSlots.append(slot);
        }
        for (const auto &item : bindings) {
            PointBinding binding;
            if (!item.isObject() || !fields(item.toObject(), {"bindingId", "slotId", "pointId"}, {"reportedName"}, error)
                || !stringField(item.toObject(), "bindingId", &binding.bindingId, error)
                || !stringField(item.toObject(), "slotId", &binding.slotId, error)
                || !stringField(item.toObject(), "pointId", &binding.pointId, error)) return false;
            if (const auto source = item.toObject(); source.contains("reportedName")) {
                if (!stringField(source, "reportedName", &binding.reportedName, error)) return false;
                if (!textValid(binding.reportedName, 128, true))
                    return fail(error, QStringLiteral("源上报名称无效"));
            }
            value.pointBindings.append(binding);
        }
        if (instance.contains("auxiliaryMonitoring")) {
            AuxiliaryMonitoring monitoring;
            if (!instance["auxiliaryMonitoring"].isObject()
                || !decodeAuxiliaryMonitoring(instance["auxiliaryMonitoring"].toObject(), &monitoring, error)) return false;
            value.auxiliaryMonitoring = monitoring;
        }
        if (instance.contains("cardTemplate")) {
            CardTemplateInstance card;
            if (!instance["cardTemplate"].isObject()
                || !decodeCardTemplate(instance["cardTemplate"].toObject(), &card, error)) return false;
            value.cardTemplate = card;
        }
        if (instance.contains("projectTemplate")) {
            if (!instance["projectTemplate"].isObject()) return fail(error, QStringLiteral("工程模板实例格式无效"));
            value.projectTemplate = instance["projectTemplate"].toObject();
        }
        if (instance.contains("runtimeStatistics")) {
            RuntimeStatisticsConfig statistics;
            if (!instance["runtimeStatistics"].isObject()
                || !decodeRuntimeStatistics(instance["runtimeStatistics"].toObject(), &statistics, error)) return false;
            value.runtimeStatistics = std::move(statistics);
        }
        if (instance.contains("auxiliarySpatial")) {
            const auto object = instance.value("auxiliarySpatial").toObject();
            AuxiliarySpatial spatial;
            if (!fields(object, {"schemaVersion", "stationId", "sceneId", "sceneVersion", "modelSha256", "instanceId"}, {}, error)
                || !integerField(object, "schemaVersion", 1, 1, &schemaVersion, error)
                || !stringField(object, "stationId", &spatial.stationId, error)
                || !stringField(object, "sceneId", &spatial.sceneId, error)
                || !stringField(object, "sceneVersion", &spatial.sceneVersion, error)
                || !stringField(object, "modelSha256", &spatial.modelSha256, error)
                || !stringField(object, "instanceId", &spatial.instanceId, error)) return false;
            value.auxiliarySpatial = std::move(spatial);
        }
        result.equipment.append(value);
    }
    if (!validateEquipmentDirectory(result, error)) return false;
    *directory = std::move(result);
    return true;
}

bool validateEquipmentDirectory(const EquipmentDirectory &directory, QString *error)
{
    if (directory.auxiliaryModules) {
        const QSet<QString> allowed{"fire", "security", "monitoring", "environment", "lighting", "water", "power", "general"};
        QSet<QString> seen;
        for (const auto &id : *directory.auxiliaryModules) {
            if (!allowed.contains(id) || seen.contains(id))
                return fail(error, QStringLiteral("辅控模块键未知或重复"));
            seen.insert(id);
        }
    }
    if (!isEquipmentIdentifier(directory.projectId)
        || directory.stations.size() + directory.areas.size() + directory.equipment.size() > MaximumEquipmentDirectoryNodes)
        return fail(error, QStringLiteral("工程身份无效或设备目录节点超限"));
    QSet<QString> stationIds, stationCodes, areaCodes, equipmentIds, equipmentCodes, bindingIds;
    QHash<QString, const Area *> areas;
    qsizetype relations = 0;
    for (const auto &station : directory.stations) {
        if (!isEquipmentIdentifier(station.stationId) || stationIds.contains(station.stationId)
            || !textValid(station.name, 128, true) || !textValid(station.code, 128)
            || !textValid(station.description, 2048, false, true) || !insertCode(stationCodes, {}, station.code))
            return fail(error, QStringLiteral("站点身份、内容或编码唯一性无效"));
        stationIds.insert(station.stationId);
    }
    for (const auto &area : directory.areas) {
        if (!isEquipmentIdentifier(area.areaId) || areas.contains(area.areaId) || !stationIds.contains(area.stationId)
            || (!area.parentAreaId.isEmpty() && !isEquipmentIdentifier(area.parentAreaId))
            || !textValid(area.name, 128, true) || !textValid(area.code, 128)
            || !textValid(area.description, 2048, false, true) || areaTypeName(area.type).isEmpty()
            || area.sortOrder < -1000000 || area.sortOrder > 1000000
            || !insertCode(areaCodes, area.stationId + QChar(0x1f) + area.parentAreaId, area.code))
            return fail(error, QStringLiteral("区域身份、内容、站点或编码唯一性无效"));
        areas.insert(area.areaId, &area);
    }
    for (const auto &area : directory.areas) {
        const Area *current = &area;
        QSet<QString> visited;
        int depth = 0;
        while (current) {
            if (visited.contains(current->areaId) || ++depth > MaximumEquipmentAreaDepth)
                return fail(error, QStringLiteral("区域树包含环或深度超过 8"));
            visited.insert(current->areaId);
            if (current->parentAreaId.isEmpty()) break;
            const auto parent = areas.value(current->parentAreaId, nullptr);
            if (!parent || parent->stationId != area.stationId)
                return fail(error, QStringLiteral("区域父节点缺失或跨站点"));
            current = parent;
        }
    }
    for (const auto &instance : directory.equipment) {
        const auto area = areas.value(instance.areaId, nullptr);
        if (!isEquipmentIdentifier(instance.equipmentId) || equipmentIds.contains(instance.equipmentId)
            || !stationIds.contains(instance.stationId) || (!instance.areaId.isEmpty() && (!area || area->stationId != instance.stationId))
            || !textValid(instance.name, 128, true) || !isEquipmentIdentifier(instance.category)
            || !textValid(instance.code, 128) || !textValid(instance.description, 2048, false, true)
            || configurationStatusName(instance.configurationStatus).isEmpty()
            || !insertCode(equipmentCodes, instance.stationId, instance.code))
            return fail(error, QStringLiteral("设备身份、内容、位置或编码唯一性无效"));
        equipmentIds.insert(instance.equipmentId);
        relations += instance.attributeDefinitions.size() + instance.attributeValues.size()
            + instance.pointSlots.size() + instance.pointBindings.size();
        if (instance.attributeDefinitions.size() > MaximumEquipmentAttributes || instance.attributeValues.size() > MaximumEquipmentAttributes
            || instance.pointSlots.size() > MaximumEquipmentSlots || instance.pointBindings.size() > MaximumEquipmentSlots
            || relations > MaximumEquipmentDirectoryRelations)
            return fail(error, QStringLiteral("设备属性、槽或关系预算超限"));
        QHash<QString, const AttributeDefinition *> definitions;
        for (const auto &definition : instance.attributeDefinitions) {
            if (!definitionValid(definition) || definitions.contains(definition.attributeId))
                return fail(error, QStringLiteral("设备属性定义无效或重复"));
            definitions.insert(definition.attributeId, &definition);
        }
        QSet<QString> values;
        for (const auto &value : instance.attributeValues) {
            const auto definition = definitions.value(value.attributeId, nullptr);
            if (!definition || values.contains(value.attributeId) || !valueValid(*definition, value.value))
                return fail(error, QStringLiteral("设备属性值类型、范围或定义引用无效"));
            values.insert(value.attributeId);
        }
        QHash<QString, const PointSlot *> slotIndex;
        for (const auto &slot : instance.pointSlots) {
            if (!isEquipmentIdentifier(slot.slotId) || slotIndex.contains(slot.slotId) || !textValid(slot.name, 128, true)
                || !textValid(slot.unit, 64) || slot.allowedPointTypes.isEmpty() || slot.allowedPointTypes.size() > 6)
                return fail(error, QStringLiteral("设备点位槽定义无效或重复"));
            QSet<QString> types;
            for (const auto type : slot.allowedPointTypes) {
                const auto name = pointSemanticName(type);
                if (name.isEmpty() || types.contains(name)) return fail(error, QStringLiteral("设备槽点类型无效或重复"));
                types.insert(name);
            }
            slotIndex.insert(slot.slotId, &slot);
        }
        QSet<QString> boundSlots;
        for (const auto &binding : instance.pointBindings) {
            if (!isEquipmentIdentifier(binding.bindingId) || bindingIds.contains(binding.bindingId)
                || !slotIndex.contains(binding.slotId) || !isEquipmentIdentifier(binding.pointId) || boundSlots.contains(binding.slotId)
                || !textValid(binding.reportedName, 128))
                return fail(error, QStringLiteral("设备绑定身份、槽引用或单值约束无效"));
            bindingIds.insert(binding.bindingId);
            boundSlots.insert(binding.slotId);
        }
        if (!validateCardTemplate(instance, error)) return false;
        if (!validateRuntimeStatistics(instance, error)) return false;
        if (instance.configurationStatus == ConfigurationStatus::Ready) {
            for (const auto &definition : instance.attributeDefinitions)
                if (definition.required && !values.contains(definition.attributeId))
                    return fail(error, QStringLiteral("已组态设备缺少必填属性"));
            for (const auto &slot : instance.pointSlots)
                if (slot.required && !boundSlots.contains(slot.slotId))
                    return fail(error, QStringLiteral("已组态设备缺少必填点位槽"));
        }
    }
    if (directory.primaryWiring && !primaryWiringValid(*directory.primaryWiring, stationIds, directory.equipment, error))
        return false;
    if (!validateAuxiliaryMonitoring(directory, error) || !validateProjectTemplates(directory, error)) return false;
    // Serialize only after structural/count validation to keep allocation bounded.
    if (QJsonDocument(equipmentDirectoryToJson(directory)).toJson(QJsonDocument::Compact).size() > MaximumEquipmentDirectoryBytes)
        return fail(error, QStringLiteral("设备目录超过 2 MiB"));
    return true;
}

namespace {
QByteArray templateDigestEncoding(const QJsonValue &value)
{
    if(value.isObject()){QByteArray result="{";const auto object=value.toObject();for(auto i=object.begin();i!=object.end();++i)result+=templateDigestEncoding(i.key())+":"+templateDigestEncoding(i.value())+",";return result+"}";}
    if(value.isArray()){QByteArray result="[";for(const auto&item:value.toArray())result+=templateDigestEncoding(item)+",";return result+"]";}
    if(value.isString()){const auto bytes=value.toString().toUtf8();return "s"+QByteArray::number(bytes.size())+":"+bytes;}
    if(value.isDouble()){double number=value.toDouble();if(number==0)number=0;quint64 bits=0;static_assert(sizeof(number)==sizeof(bits));std::memcpy(&bits,&number,sizeof(bits));return "d"+QByteArray::number(bits,16).rightJustified(16,'0');}
    if(value.isBool())return value.toBool()?QByteArrayLiteral("true"):QByteArrayLiteral("false");
    return QByteArrayLiteral("null");
}
}
QString projectTemplateDefinitionDigest(const QJsonObject &definition)
{
    return QString::fromLatin1(QCryptographicHash::hash(templateDigestEncoding(definition),QCryptographicHash::Sha256).toHex());
}

bool validateProjectTemplates(const EquipmentDirectory &directory, QString *error)
{
    QHash<QString,QJsonObject> versions;
    if (directory.projectTemplates) {
        const auto library=*directory.projectTemplates;
        if (!fields(library,{"schemaVersion","versions"},{},error) || library["schemaVersion"]!=1
            || !library["versions"].isArray() || library["versions"].toArray().size()>128)
            return fail(error,QStringLiteral("工程模板库版本或预算无效"));
        for (const auto &entry:library["versions"].toArray()) {
            if (!entry.isObject()) return fail(error,QStringLiteral("工程模板版本格式无效"));
            const auto v=entry.toObject();
            if (!fields(v,{"templateId","versionId","disabled","definition"},{},error)
                || !v["templateId"].isString() || !isEquipmentIdentifier(v["templateId"].toString())
                || !v["versionId"].isString() || !v["disabled"].isBool() || !v["definition"].isObject())
                return fail(error,QStringLiteral("工程模板身份或字段无效"));
            const auto definition=v["definition"].toObject();
            const auto hash=projectTemplateDefinitionDigest(definition);
            const auto key=v["templateId"].toString()+u'/'+v["versionId"].toString();
            if (v["versionId"]!=hash || versions.contains(key)
                || !fields(definition,{"schemaVersion","name","category","attributeDefinitions","slots","roles","suggestions"},{"cardTemplate"},error)
                || definition["schemaVersion"]!=1 || !definition["name"].isString() || !textValid(definition["name"].toString(),128,true)
                || !definition["roles"].isArray() || definition["roles"].toArray().size()>128
                || !definition["suggestions"].isArray() || definition["suggestions"].toArray().size()>128)
                return fail(error,QStringLiteral("工程模板摘要、定义或角色预算无效"));
            // Reuse the authoritative typed attribute/slot and built-in validators.
            QJsonObject device{{"equipmentId","template-validation"},{"stationId","template-station"},{"areaId",""},
                {"name",definition["name"]},{"category",definition["category"]},{"code",""},{"description",""},
                {"configurationStatus","pending"},{"attributeDefinitions",definition["attributeDefinitions"]},
                {"attributeValues",QJsonArray{}},{"slots",definition["slots"]},{"pointBindings",QJsonArray{}}};
            if(definition.contains("cardTemplate")) device.insert("cardTemplate",definition["cardTemplate"]);
            const QJsonObject synthetic{{"schemaVersion",1},{"projectId","template-project"},
                {"stations",QJsonArray{QJsonObject{{"stationId","template-station"},{"name","template"},{"code",""},{"description",""}}}},
                {"areas",QJsonArray{}},{"equipment",QJsonArray{device}}};
            EquipmentDirectory checked;
            if(!decodeEquipmentDirectory(QJsonDocument(synthetic).toJson(QJsonDocument::Compact),&checked,error))return false;
            QHash<QString,PointSlot> templateSlotIndex;for(const auto&s:checked.equipment[0].pointSlots)templateSlotIndex.insert(s.slotId,s);
            QSet<QString> roleIds,roleSlots;
            for(const auto &entry:definition["roles"].toArray()) {
                if(!entry.isObject())return fail(error,QStringLiteral("模板角色格式无效"));
                const auto role=entry.toObject();const auto id=role["roleId"].toString(),slot=role["slotId"].toString();
                if(!fields(role,{"roleId","slotId"},{"activeValue"},error)||!isEquipmentIdentifier(id)||!templateSlotIndex.contains(slot)
                    ||roleIds.contains(id)||roleSlots.contains(slot)
                    ||(templateSlotIndex[slot].allowedPointTypes==QVector<PointSemantic>{PointSemantic::SinglePoint})!=role.contains("activeValue")
                    ||(role.contains("activeValue")&&!role["activeValue"].isBool()))return fail(error,QStringLiteral("模板角色、槽或显式极性无效"));
                roleIds.insert(id);roleSlots.insert(slot);
            }
            QSet<QString> suggested;
            for(const auto &entry:definition["suggestions"].toArray()) {
                if(!entry.isObject())return fail(error,QStringLiteral("模板建议格式无效"));
                const auto suggestion=entry.toObject();const auto id=suggestion["slotId"].toString();
                if(!fields(suggestion,{"slotId"},{"alarm","history"},error)||!templateSlotIndex.contains(id)||suggested.contains(id)
                    ||(!suggestion.contains("alarm")&&!suggestion.contains("history")))return fail(error,QStringLiteral("模板建议槽引用无效"));
                suggested.insert(id);
                if(suggestion.contains("alarm")) {
                    if(!suggestion["alarm"].isObject())return fail(error,QStringLiteral("模板告警建议无效"));
                    const auto a=suggestion["alarm"].toObject();
                    if(!fields(a,{"kind","severity","guidance","activationDelayMillis","recoveryDelayMillis"},{"threshold","hysteresis","booleanValue","doublePointValue"},error)
                        ||!QSet<QString>{"booleanEquals","doublePointEquals","analogHigh","analogLow","integerHigh","integerLow","qualityAbnormal"}.contains(a["kind"].toString())
                        ||!QSet<QString>{"information","warning","major","critical"}.contains(a["severity"].toString())
                        ||!a["guidance"].isString()||!textValid(a["guidance"].toString(),1024,false,true))return fail(error,QStringLiteral("模板普通告警建议字段无效"));
                    for(const auto&key:{"activationDelayMillis","recoveryDelayMillis"}) {int delay=0;if(!integerField(a,key,0,86400000,&delay,error))return false;}
                    const auto kind=a["kind"].toString();
                    if(kind==u"booleanEquals"&&(!a["booleanValue"].isBool()||templateSlotIndex[id].allowedPointTypes!=QVector<PointSemantic>{PointSemantic::SinglePoint}))return fail(error,QStringLiteral("模板布尔建议与槽类型无效"));
                    if(kind==u"doublePointEquals"&&(!QSet<QString>{"on","off"}.contains(a["doublePointValue"].toString())||templateSlotIndex[id].allowedPointTypes!=QVector<PointSemantic>{PointSemantic::DoublePoint}))return fail(error,QStringLiteral("模板双点建议与槽类型无效"));
                    if(kind.startsWith(u"analog")&&(!a["threshold"].isDouble()||!std::isfinite(a["threshold"].toDouble())||!a["hysteresis"].isDouble()||a["hysteresis"].toDouble()<0||templateSlotIndex[id].allowedPointTypes!=QVector<PointSemantic>{PointSemantic::Analog}))return fail(error,QStringLiteral("模板浮点建议无效"));
                    if(kind.startsWith(u"integer")&&(!a["threshold"].isDouble()||!std::isfinite(a["threshold"].toDouble())||!a["hysteresis"].isDouble()||!std::isfinite(a["hysteresis"].toDouble())||a["hysteresis"].toDouble()<0||templateSlotIndex[id].allowedPointTypes!=QVector<PointSemantic>{PointSemantic::Analog}))return fail(error,QStringLiteral("模板整数建议无效"));
                }
                if(suggestion.contains("history")) {
                    if(!suggestion["history"].isObject())return fail(error,QStringLiteral("模板历史建议无效"));
                    const auto h=suggestion["history"].toObject();
                    if(!fields(h,{"schemaVersion","onValueChange","onQualityChange","periodicMillis","maximumGapMillis","floatDeadband"},{"inputSource"},error)
                        ||h["schemaVersion"]!=1||!h["onValueChange"].isBool()||!h["onQualityChange"].isBool()
                        ||!h["floatDeadband"].isDouble()||!std::isfinite(h["floatDeadband"].toDouble())||h["floatDeadband"].toDouble()<0
                        ||(templateSlotIndex[id].allowedPointTypes!=QVector<PointSemantic>{PointSemantic::Analog}&&h["floatDeadband"]!=0)
                        ||(h.contains("inputSource")&&!QSet<QString>{"realtime","events"}.contains(h["inputSource"].toString()))
                        ||(templateSlotIndex[id].allowedPointTypes==QVector<PointSemantic>{PointSemantic::Counter}&&h["inputSource"]=="events"))return fail(error,QStringLiteral("模板历史建议字段无效"));
                    for(const auto&key:{"periodicMillis","maximumGapMillis"})if(!h[key].isNull()) {const auto n=h[key].toDouble(-1);if(!h[key].isDouble()||n<1||n>2592000000.0||std::floor(n)!=n)return fail(error,QStringLiteral("模板历史间隔无效"));}
                    if(!h["onValueChange"].toBool()&&!h["onQualityChange"].toBool()&&h["periodicMillis"].isNull()&&h["maximumGapMillis"].isNull())return fail(error,QStringLiteral("模板历史建议未启用记录条件"));
                }
            }
            versions.insert(key,v);
        }
    }
    for(const auto&device:directory.equipment)if(device.projectTemplate) {
        const auto pin=*device.projectTemplate;
        const auto key=pin["templateId"].toString()+u'/'+pin["versionId"].toString();
        if(!fields(pin,{"schemaVersion","templateId","versionId","slots","attributes"},{},error)||pin["schemaVersion"]!=1||!versions.contains(key)
            ||!pin["slots"].isArray()||pin["slots"].toArray().size()>128||!pin["attributes"].isArray()||pin["attributes"].toArray().size()>128)
            return fail(error,QStringLiteral("实例缺少固定模板闭包或映射格式无效"));
        const auto definition=versions[key]["definition"].toObject();
        for(const auto &pair:{qMakePair(QStringLiteral("slots"),QStringLiteral("slotId")),qMakePair(QStringLiteral("attributes"),QStringLiteral("attributeId"))}) {
            const auto source=definition[pair.first==u"slots"?"slots":"attributeDefinitions"].toArray();
            const auto maps=pin[pair.first].toArray();QSet<QString> definitions,targets;
            if(maps.size()!=source.size())return fail(error,QStringLiteral("实例模板定义映射不完整"));
            for(const auto&entry:maps) {
                const auto m=entry.toObject();const auto from=m["definitionId"].toString(),to=m[pair.second].toString();
                if(!entry.isObject()||!fields(m,{"definitionId",pair.second},{},error)||definitions.contains(from)||targets.contains(to)||!isEquipmentIdentifier(to))return fail(error,QStringLiteral("实例模板映射重复或无效"));
                QJsonObject original;for(const auto&v:source)if(v.toObject()[pair.second]==from)original=v.toObject();
                if(original.isEmpty())return fail(error,QStringLiteral("实例映射引用未知模板定义"));
                bool found=false;
                if(pair.first==u"slots") { for(const auto&s:device.pointSlots)if(s.slotId==to){QJsonArray types;for(const auto&t:s.allowedPointTypes)types.append(pointSemanticName(t));found=types==original["allowedPointTypes"].toArray()&&s.unit==original["unit"].toString()&&(!original["required"].toBool()||s.required);} }
                else { for(const auto&a:device.attributeDefinitions)if(a.attributeId==to)found=attributeTypeName(a.type)==original["type"].toString()&&a.unit==original["unit"].toString()&&(!original["required"].toBool()||a.required); }
                if(!found)return fail(error,QStringLiteral("实例模板槽或属性类型、单位、必填项不兼容"));
                definitions.insert(from);targets.insert(to);
            }
        }
    }
    return true;
}

bool validateProjectTemplateTransition(const EquipmentDirectory &before,const EquipmentDirectory &after,QString *error)
{
    if(!validateProjectTemplates(after,error))return false;
    QHash<QString,QJsonObject> next;
    if(after.projectTemplates)for(const auto&v:(*after.projectTemplates)["versions"].toArray()) {const auto o=v.toObject();next.insert(o["templateId"].toString()+u'/'+o["versionId"].toString(),o);}
    if(before.projectTemplates)for(const auto&v:(*before.projectTemplates)["versions"].toArray()) {const auto o=v.toObject(),n=next.value(o["templateId"].toString()+u'/'+o["versionId"].toString());if(n.isEmpty()||n["definition"]!=o["definition"])return fail(error,QStringLiteral("已有工程模板版本不可删除或原位修改，请保存新版本或停用"));}
    for(const auto&device:after.equipment)if(device.projectTemplate){const auto pin=*device.projectTemplate;bool unchanged=false;for(const auto&old:before.equipment)if(old.equipmentId==device.equipmentId&&old.projectTemplate)unchanged=(*old.projectTemplate)["templateId"]==pin["templateId"]&&(*old.projectTemplate)["versionId"]==pin["versionId"];if(!unchanged&&next.value(pin["templateId"].toString()+u'/'+pin["versionId"].toString())["disabled"].toBool())return fail(error,QStringLiteral("已停用模板版本不能新采用或升级"));}
    return true;
}

bool validateEquipmentDirectoryRecord(const EquipmentDirectoryRecord &record, QString *error)
{
    EquipmentDirectory directory;
    if (!isEquipmentIdentifier(record.projectId) || !isEquipmentIdentifier(record.revisionId)
        || !decodeEquipmentDirectory(record.directoryJson, &directory, error) || directory.projectId != record.projectId)
        return fail(error, QStringLiteral("设备目录记录与工程/修订身份不一致"));
    const auto digest = QCryptographicHash::hash(record.directoryJson, QCryptographicHash::Sha256);
    if (!record.sha256.isEmpty() && record.sha256 != digest)
        return fail(error, QStringLiteral("设备目录内容摘要不一致"));
    return true;
}

bool validateEquipmentOperationRecord(const EquipmentOperationRecord &record, QString *error)
{
    if (!isEquipmentIdentifier(record.projectId) || !isEquipmentIdentifier(record.revisionId)
        || !isEquipmentIdentifier(record.operationId) || !isEquipmentIdentifier(record.actorUserId)
        || record.requestSha256.size() != 32 || record.contentSha256.size() != 32
        || record.directoryRowVersion == 0 || record.revisionRowVersion == 0
        || !record.createdAtUtc.isValid() || record.createdAtUtc.offsetFromUtc() != 0)
        return fail(error, QStringLiteral("设备操作回执无效"));
    return true;
}

QVector<EquipmentPointReference> equipmentPointReferences(const EquipmentDirectory &directory)
{
    QVector<EquipmentPointReference> result;
    if (!validateEquipmentDirectory(directory)) return result;
    for (const auto &instance : directory.equipment) {
        QHash<QString, const PointSlot *> slotIndex;
        for (const auto &slot : instance.pointSlots) slotIndex.insert(slot.slotId, &slot);
        for (const auto &binding : instance.pointBindings) {
            const auto slot = slotIndex.value(binding.slotId);
            result.append({instance.equipmentId, binding.slotId, binding.pointId, slot->allowedPointTypes, slot->unit});
        }
    }
    return result;
}

}  // namespace powercommscada::equipment
