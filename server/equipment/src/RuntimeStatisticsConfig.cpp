#include "powercommscada/equipment/RuntimeStatisticsConfig.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include <QJsonDocument>
#include <QSet>

namespace powercommscada::equipment {
namespace {
bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
bool keys(const QJsonObject &o, std::initializer_list<const char *> required,
          std::initializer_list<const char *> optional = {}) {
    QSet<QString> allowed;
    for (auto k : required) { if (!o.contains(QLatin1StringView(k))) return false; allowed.insert(QLatin1StringView(k)); }
    for (auto k : optional) allowed.insert(QLatin1StringView(k));
    for (auto i = o.begin(); i != o.end(); ++i) if (!allowed.contains(i.key())) return false;
    return true;
}
bool validValue(const QString &kind, const QJsonValue &v) {
    if (kind == u"singlePoint") return v.isBool();
    if (!v.isString()) return false;
    const auto s = v.toString();
    if (kind == u"doublePoint") return s == u"on" || s == u"off";
    if (kind == u"enumeration") return !s.isEmpty() && s.size() <= 128;
    bool ok = false;
    if (kind == u"int64") { const auto n = s.toLongLong(&ok); return ok && QString::number(n) == s; }
    if (kind == u"uint64") { const auto n = s.toULongLong(&ok); return ok && QString::number(n) == s; }
    return false;
}
bool signalValid(const RuntimeStatisticsSignal &s) {
    if (!isEquipmentIdentifier(s.slotId) || s.activeValues.isEmpty() || s.inactiveValues.isEmpty()
        || s.activeValues.size() > 32 || s.inactiveValues.size() > 32) return false;
    QSet<QByteArray> seen;
    for (const auto &values : {s.activeValues, s.inactiveValues}) for (const auto &v : values) {
        if (!validValue(s.valueKind, v)) return false;
        const auto key = QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact);
        if (seen.contains(key)) return false;
        seen.insert(key);
    }
    return true;
}
QJsonObject signalJson(const RuntimeStatisticsSignal &s) {
    return {{"slotId", s.slotId}, {"valueKind", s.valueKind}, {"activeValues", s.activeValues}, {"inactiveValues", s.inactiveValues}};
}
bool signalDecode(const QJsonValue &v, RuntimeStatisticsSignal *s) {
    if (!v.isObject()) return false;
    const auto o = v.toObject();
    if (!keys(o, {"slotId", "valueKind", "activeValues", "inactiveValues"})
        || !o["slotId"].isString() || !o["valueKind"].isString()
        || !o["activeValues"].isArray() || !o["inactiveValues"].isArray()) return false;
    *s = {o["slotId"].toString(), o["valueKind"].toString(), o["activeValues"].toArray(), o["inactiveValues"].toArray()};
    return signalValid(*s);
}
}
QJsonObject runtimeStatisticsToJson(const RuntimeStatisticsConfig &c) {
    QJsonObject o{{"schemaVersion", 1}, {"enabled", c.enabled}, {"running", signalJson(c.running)}};
    if (c.fault) o["fault"] = signalJson(*c.fault);
    return o;
}
bool decodeRuntimeStatistics(const QJsonObject &o, RuntimeStatisticsConfig *out, QString *error) {
    RuntimeStatisticsConfig c;
    if (!out || !keys(o, {"schemaVersion", "enabled", "running"}, {"fault"}) || o["schemaVersion"] != QJsonValue(1)
        || !o["enabled"].isBool() || !signalDecode(o["running"], &c.running))
        return fail(error, QStringLiteral("运行统计配置或状态映射无效"));
    c.enabled = o["enabled"].toBool();
    if (o.contains("fault")) {
        RuntimeStatisticsSignal s;
        if (!signalDecode(o["fault"], &s)) return fail(error, QStringLiteral("故障统计状态映射无效"));
        c.fault = std::move(s);
    }
    *out = std::move(c);
    return true;
}
bool validateRuntimeStatistics(const Equipment &e, QString *error) {
    if (!e.runtimeStatistics) return true;
    const auto &c = *e.runtimeStatistics;
    for (const auto *s : {&c.running, c.fault ? &*c.fault : nullptr}) {
        if (!s) continue;
        if (!signalValid(*s)) return fail(error, QStringLiteral("设备运行统计状态集合无效或重叠"));
        const PointSlot *slot = nullptr;
        for (const auto &p : e.pointSlots) if (p.slotId == s->slotId) slot = &p;
        const auto semantic = s->valueKind == u"singlePoint" ? PointSemantic::SinglePoint
            : s->valueKind == u"doublePoint" ? PointSemantic::DoublePoint
            : s->valueKind == u"enumeration" ? PointSemantic::Enumeration : PointSemantic::Analog;
        if (!slot || !slot->allowedPointTypes.contains(semantic))
            return fail(error, QStringLiteral("运行统计必须引用类型相容的现有状态槽"));
        bool bound = false;
        for (const auto &b : e.pointBindings) if (b.slotId == s->slotId) bound = true;
        if (c.enabled && !bound) return fail(error, QStringLiteral("启用运行统计必须绑定运行及已配置故障槽"));
    }
    return true;
}
std::optional<bool> runtimeStatisticsState(const RuntimeStatisticsSignal &s, const QJsonObject &value) {
    const auto key = s.valueKind == u"enumeration" ? "code" : "value";
    if (!keys(value, {"kind", key}) || value["kind"] != s.valueKind || !validValue(s.valueKind, value[key])) return std::nullopt;
    if (s.activeValues.contains(value[key])) return true;
    if (s.inactiveValues.contains(value[key])) return false;
    return std::nullopt;
}
} // namespace powercommscada::equipment
