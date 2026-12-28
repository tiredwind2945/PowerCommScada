#include "powercommscada/equipment/EquipmentDirectory.h"
#include "AuxiliaryMonitoringProfiles.h"
#include "AuxiliarySpatialCatalog.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace powercommscada::equipment {
namespace {
bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
bool exact(const QJsonObject &o, const QStringList &required, const QStringList &optional = {}) {
    for (const auto &key : required) if (!o.contains(key)) return false;
    for (auto i = o.begin(); i != o.end(); ++i) if (!required.contains(i.key()) && !optional.contains(i.key())) return false;
    return true;
}
bool text(const QString &value, qsizetype maximum) {
    if (value.size() > maximum) return false;
    for (qsizetype i = 0; i < value.size(); ++i) {
        if (value[i].category() == QChar::Other_Control) return false;
        if (value[i].isHighSurrogate()) { if (++i >= value.size() || !value[i].isLowSurrogate()) return false; }
        else if (value[i].isLowSurrogate()) return false;
    }
    return value.isEmpty() || !value.trimmed().isEmpty();
}
const QHash<QString, QJsonObject> &profiles() {
    static const auto value = [] {
        QHash<QString, QJsonObject> result;
        for (const auto &p : QJsonDocument::fromJson(QByteArray(AuxiliaryMonitoringProfiles)).object()["profiles"].toArray()) {
            const auto o = p.toObject(); result.insert(o["id"].toString(), o);
        }
        return result;
    }();
    return value;
}

using SpatialKey = QPair<QString, QString>;
using SpatialCatalog = QHash<SpatialKey, QJsonObject>;

const SpatialCatalog &spatialCatalog()
{
    static const auto catalog = []() -> SpatialCatalog {
        const auto root = QJsonDocument::fromJson(QByteArray(AuxiliarySpatialCatalog)).object();
        if (root.value("schemaVersion") != 2) return {};
        SpatialCatalog result;
        for (const auto &entry : root.value("scenes").toArray()) {
            const auto scene = entry.toObject();
            const auto sceneId = scene.value("id").toString();
            for (const auto &value : scene.value("instances").toArray()) {
                const auto instance = value.toObject();
                const SpatialKey key{sceneId, instance.value("id").toString()};
                if (!isEquipmentIdentifier(key.first) || !isEquipmentIdentifier(key.second)
                    || result.contains(key) || !instance.value("categories").isArray()
                    || !instance.value("profiles").isArray()) return {};
                result.insert(key, instance);
            }
        }
        return result;
    }();
    return catalog;
}

bool validateSpatial(const Equipment &device, QSet<QString> &occupied, QString *error)
{
    const auto &spatial = *device.auxiliarySpatial;
    // Preserve valid pins to older assets. The renderer requires an exact
    // match against its installed version and digest before resolving a pin.
    static const QRegularExpression version(QStringLiteral(R"(\A[0-9]{1,6}(?:\.[0-9]{1,6}){2}\z)"));
    static const QRegularExpression digest(QStringLiteral(R"(\A[a-f0-9]{64}\z)"));
    const auto instance = spatialCatalog().value({spatial.sceneId, spatial.instanceId});
    if (spatial.stationId != device.stationId || instance.isEmpty()
        || !version.match(spatial.sceneVersion).hasMatch() || !digest.match(spatial.modelSha256).hasMatch())
        return fail(error, QStringLiteral("三维关联的站点、场景、实例或模型版本无效"));

    const bool compatible = device.auxiliaryMonitoring
        ? instance.value("profiles").toArray().contains(device.auxiliaryMonitoring->profileId)
        : instance.value("categories").toArray().contains(device.category);
    if (!compatible) return fail(error, QStringLiteral("设备类别或专用监视类型与三维实例不匹配"));

    // Neither a stale version nor a different model digest releases an instance.
    const auto key = spatial.stationId + u'/' + spatial.sceneId + u'/' + spatial.instanceId;
    if (occupied.contains(key)) return fail(error, QStringLiteral("同站三维实例已关联其他设备"));
    occupied.insert(key);
    return true;
}
}
QJsonObject auxiliaryMonitoringToJson(const AuxiliaryMonitoring &v) {
    QJsonArray related, roleValues;
    for (const auto &id : v.relatedEquipmentIds) related.append(id);
    for (const auto &s : v.signalBindings) {
        QJsonObject o{{"role", s.role}, {"slotId", s.slotId}};
        if (s.activeValue) o["activeValue"] = *s.activeValue;
        roleValues.append(o);
    }
    return {{"schemaVersion", 1}, {"profileId", v.profileId}, {"controllerEquipmentId", v.controllerEquipmentId},
        {"circuit", v.circuit}, {"zoneAreaId", v.zoneAreaId}, {"externalSystemId", v.externalSystemId},
        {"externalObjectId", v.externalObjectId}, {"relatedEquipmentIds", related}, {"signals", roleValues}};
}
bool decodeAuxiliaryMonitoring(const QJsonObject &o, AuxiliaryMonitoring *value, QString *error) {
    if (!value || !exact(o, {"schemaVersion", "profileId", "controllerEquipmentId", "circuit", "zoneAreaId",
            "externalSystemId", "externalObjectId", "relatedEquipmentIds", "signals"}) || o["schemaVersion"] != 1)
        return fail(error, QStringLiteral("专用监视字段或版本无效"));
    AuxiliaryMonitoring result;
    for (auto entry : {qMakePair("profileId", &result.profileId), qMakePair("controllerEquipmentId", &result.controllerEquipmentId),
            qMakePair("circuit", &result.circuit), qMakePair("zoneAreaId", &result.zoneAreaId),
            qMakePair("externalSystemId", &result.externalSystemId), qMakePair("externalObjectId", &result.externalObjectId)}) {
        if (!o[QLatin1String(entry.first)].isString()) return fail(error, QStringLiteral("专用监视字符串无效"));
        *entry.second = o[QLatin1String(entry.first)].toString();
    }
    if (!o["relatedEquipmentIds"].isArray() || o["relatedEquipmentIds"].toArray().size() > 16
        || !o["signals"].isArray() || o["signals"].toArray().size() > 32)
        return fail(error, QStringLiteral("专用监视关联或角色超限"));
    for (const auto &id : o["relatedEquipmentIds"].toArray()) {
        if (!id.isString()) return fail(error, QStringLiteral("专用监视关联身份无效"));
        result.relatedEquipmentIds.append(id.toString());
    }
    for (const auto &entry : o["signals"].toArray()) {
        const auto s = entry.toObject();
        if (!entry.isObject() || !exact(s, {"role", "slotId"}, {"activeValue"}) || !s["role"].isString()
            || !s["slotId"].isString() || (s.contains("activeValue") && !s["activeValue"].isBool()))
            return fail(error, QStringLiteral("专用监视角色字段无效"));
        AuxiliarySignal signal{s["role"].toString(), s["slotId"].toString(), std::nullopt};
        if (s.contains("activeValue")) signal.activeValue = s["activeValue"].toBool();
        result.signalBindings.append(signal);
    }
    *value = result;
    return true;
}
bool validateAuxiliaryMonitoring(const EquipmentDirectory &directory, QString *error) {
    QHash<QString, const Equipment *> equipment;
    QHash<QString, const Area *> areas;
    for (const auto &e : directory.equipment) equipment.insert(e.equipmentId, &e);
    for (const auto &a : directory.areas) areas.insert(a.areaId, &a);
    qsizetype relations = 0;
    QSet<QString> occupied;
    for (const auto &e : directory.equipment) {
        relations += e.attributeDefinitions.size() + e.attributeValues.size() + e.pointSlots.size() + e.pointBindings.size();
        if (e.auxiliarySpatial) {
            ++relations;
            if (!validateSpatial(e, occupied, error)) return false;
        }
        if (!e.auxiliaryMonitoring) continue;
        const auto &m = *e.auxiliaryMonitoring;
        const auto profile = profiles().value(m.profileId);
        const auto topology = profile["topology"].toString();
        const bool ready = e.configurationStatus == ConfigurationStatus::Ready;
        if (profile.isEmpty() || m.signalBindings.size() > 32 || m.relatedEquipmentIds.size() > 16
            || !text(m.circuit, 64) || !text(m.externalObjectId, 128)
            || (!m.externalSystemId.isEmpty() && !isEquipmentIdentifier(m.externalSystemId))
            || m.externalSystemId.isEmpty() != m.externalObjectId.isEmpty())
            return fail(error, QStringLiteral("专用监视类别、外部目录映射或预算无效"));
        relations += m.signalBindings.size() + m.relatedEquipmentIds.size() + !m.zoneAreaId.isEmpty() + !m.controllerEquipmentId.isEmpty();
        if (!m.zoneAreaId.isEmpty() && (!areas.contains(m.zoneAreaId) || areas.value(m.zoneAreaId)->stationId != e.stationId))
            return fail(error, QStringLiteral("防火区域/防区缺失或跨站"));
        if (topology != "fireDevice" && (!m.controllerEquipmentId.isEmpty() || !m.circuit.isEmpty()))
            return fail(error, QStringLiteral("仅消防末端可配置主机与回路"));
        if (!m.controllerEquipmentId.isEmpty()) {
            const auto controller = equipment.value(m.controllerEquipmentId, nullptr);
            if (!controller || controller->equipmentId == e.equipmentId || controller->stationId != e.stationId
                || !controller->auxiliaryMonitoring || controller->auxiliaryMonitoring->profileId != "fireController")
                return fail(error, QStringLiteral("消防主机引用缺失、类型不符或跨站"));
        }
        if (ready && ((topology == "fireDevice" && (m.controllerEquipmentId.isEmpty() || m.circuit.isEmpty() || m.zoneAreaId.isEmpty()))
                || (topology == "security" && m.zoneAreaId.isEmpty()) || m.signalBindings.isEmpty()))
            return fail(error, QStringLiteral("已组态专用监视缺少角色、防区或消防主机/回路"));
        QSet<QString> related;
        for (const auto &id : m.relatedEquipmentIds) {
            const auto target = equipment.value(id, nullptr);
            if (m.profileId == "camera" || m.profileId == "patrol" || id == e.equipmentId || related.contains(id)
                || !target || target->stationId != e.stationId || !target->auxiliaryMonitoring
                || (target->auxiliaryMonitoring->profileId != "camera" && target->auxiliaryMonitoring->profileId != "patrol"))
                return fail(error, QStringLiteral("视频/巡视关联无效、重复或跨站"));
            related.insert(id);
        }
        QHash<QString, QJsonObject> roles;
        for (const auto &r : profile["roles"].toArray()) roles.insert(r.toObject()["id"].toString(), r.toObject());
        QSet<QString> seen, roleSlots;
        for (const auto &signal : m.signalBindings) {
            const auto role = roles.value(signal.role);
            const PointSlot *slot = nullptr;
            for (const auto &s : e.pointSlots) if (s.slotId == signal.slotId) slot = &s;
            if (role.isEmpty() || seen.contains(signal.role) || roleSlots.contains(signal.slotId) || !slot
                || !role["units"].toArray().contains(slot->unit) || slot->allowedPointTypes.isEmpty())
                return fail(error, QStringLiteral("专用监视角色/槽重复、缺失或单位不符"));
            for (auto type : slot->allowedPointTypes)
                if (!role["types"].toArray().contains(pointSemanticName(type)))
                    return fail(error, QStringLiteral("专用监视角色点类型不符"));
            const bool bit = role["types"].toArray() == QJsonArray{"single_point"};
            if (bit != signal.activeValue.has_value()) return fail(error, QStringLiteral("单点角色须显式确认状态极性"));
            if (ready) {
                bool bound = false;
                for (const auto &b : e.pointBindings) bound |= b.slotId == signal.slotId;
                if (!bound) return fail(error, QStringLiteral("已组态专用监视角色未绑定逻辑点"));
            }
            seen.insert(signal.role); roleSlots.insert(signal.slotId);
        }
        if (ready) for (auto i = roles.begin(); i != roles.end(); ++i)
            if (i.value()["required"].toBool() && !seen.contains(i.key()))
                return fail(error, QStringLiteral("已组态专用监视缺少必需角色"));
    }
    return relations <= MaximumEquipmentDirectoryRelations || fail(error, QStringLiteral("设备关系与专用监视角色合计超限"));
}
}
