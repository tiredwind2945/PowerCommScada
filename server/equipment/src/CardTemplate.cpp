#include "powercommscada/equipment/CardTemplateCatalog.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "CardTemplateCatalog.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

namespace powercommscada::equipment {
namespace {
bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
bool exact(const QJsonObject &o, const QStringList &required, const QStringList &optional = {})
{
    for (const auto &key : required) if (!o.contains(key)) return false;
    for (auto i = o.begin(); i != o.end(); ++i)
        if (!required.contains(i.key()) && !optional.contains(i.key())) return false;
    return true;
}
const QHash<QString, QJsonObject> &definitions()
{
    static const auto result = [] {
        QHash<QString, QJsonObject> values;
        for (const auto &v : QJsonDocument::fromJson(QByteArray(CardTemplateCatalog)).object()["templates"].toArray()) {
            const auto o = v.toObject(); values.insert(o["category"].toString(), o);
        }
        return values;
    }();
    return result;
}
}

QJsonObject cardTemplateDefinition(const QString &category) { return definitions().value(category); }

QJsonObject cardTemplateToJson(const CardTemplateInstance &value)
{
    QJsonArray roles;
    for (const auto &r : value.roles) {
        QJsonObject role{{"roleId", r.roleId}, {"slotId", r.slotId}};
        if (r.activeValue) role["activeValue"] = *r.activeValue;
        roles.append(role);
    }
    return {{"schemaVersion", 1}, {"templateId", value.templateId}, {"version", value.version}, {"roles", roles}};
}

bool decodeCardTemplate(const QJsonObject &o, CardTemplateInstance *value, QString *error)
{
    if (!value || !exact(o, {"schemaVersion", "templateId", "version", "roles"})
        || o["schemaVersion"] != 1 || !o["templateId"].isString()
        || !o["version"].isDouble() || (o["version"] != 1 && o["version"] != 2)
        || !o["roles"].isArray() || o["roles"].toArray().size() > 32)
        return fail(error, QStringLiteral("设备模板版本或格式无效"));
    CardTemplateInstance result;
    result.templateId = o["templateId"].toString(); result.version = o["version"].toInt();
    for (const auto &v : o["roles"].toArray()) {
        if (!v.isObject()) return fail(error, QStringLiteral("设备模板角色格式无效"));
        const auto r = v.toObject();
        if (!exact(r, {"roleId", "slotId"}, {"activeValue"}) || !r["roleId"].isString()
            || !r["slotId"].isString() || (r.contains("activeValue") && !r["activeValue"].isBool()))
            return fail(error, QStringLiteral("设备模板角色或极性格式无效"));
        result.roles.append({r["roleId"].toString(), r["slotId"].toString(),
            r.contains("activeValue") ? std::optional<bool>(r["activeValue"].toBool()) : std::nullopt});
    }
    *value = std::move(result);
    return true;
}

bool validateCardTemplate(const Equipment &equipment, QString *error)
{
    const auto definition = definitions().value(equipment.category);
    if (!equipment.cardTemplate) {
        if (!definition.isEmpty() && definition["version"].toInt() >= 2)
            return fail(error, QStringLiteral("新版设备类别必须保存显式模板角色映射"));
        return true;
    }
    const auto &value = *equipment.cardTemplate;
    if (equipment.auxiliaryMonitoring || definition.isEmpty() || definition["id"] != value.templateId
        || definition["version"] != value.version || value.roles.size() > 32)
        return fail(error, QStringLiteral("设备模板与类别、版本或专用监视配置不一致"));
    QHash<QString, QJsonObject> roles;
    for (const auto &r : definition["roles"].toArray()) roles.insert(r.toObject()["id"].toString(), r.toObject());
    QHash<QString, const PointSlot *> slotIndex;
    for (const auto &s : equipment.pointSlots) slotIndex.insert(s.slotId, &s);
    QSet<QString> seenRoles, seenSlots, bound;
    for (const auto &b : equipment.pointBindings) bound.insert(b.slotId);
    for (const auto &r : value.roles) {
        const auto role = roles.value(r.roleId); const auto slot = slotIndex.value(r.slotId, nullptr);
        const auto type = role["type"] == "analog" ? PointSemantic::Analog : PointSemantic::SinglePoint;
        if (!isEquipmentIdentifier(r.roleId) || !isEquipmentIdentifier(r.slotId) || role.isEmpty() || !slot
            || seenRoles.contains(r.roleId) || seenSlots.contains(r.slotId)
            || slot->allowedPointTypes != QVector<PointSemantic>{type}
            || !role["units"].toArray().contains(slot->unit)
            || (type == PointSemantic::SinglePoint) != r.activeValue.has_value())
            return fail(error, QStringLiteral("设备模板角色重复、悬空、类型单位或极性不符"));
        seenRoles.insert(r.roleId); seenSlots.insert(r.slotId);
    }
    if (equipment.configurationStatus == ConfigurationStatus::Ready)
        for (const auto &r : value.roles)
            if (roles.value(r.roleId)["required"].toBool() && !bound.contains(r.slotId))
                return fail(error, QStringLiteral("已组态设备缺少模板必选角色绑定"));
    if (equipment.configurationStatus == ConfigurationStatus::Ready)
        for (auto i = roles.begin(); i != roles.end(); ++i)
            if (i.value()["required"].toBool() && !seenRoles.contains(i.key()))
                return fail(error, QStringLiteral("已组态设备缺少模板必选角色"));
    return true;
}
} // namespace powercommscada::equipment
