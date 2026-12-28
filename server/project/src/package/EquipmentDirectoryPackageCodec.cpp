#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}
bool rewrite(const ReferenceRewriteMap &rewrites, QStringView type, QString *id, QString *error)
{
    const auto replacement = rewrites.rewrite(type, *id);
    if (!equipment::isEquipmentIdentifier(replacement))
        return fail(u"克隆设备目录缺少有效的稳定身份重写", error);
    *id = replacement;
    return true;
}
bool localRewrite(const ReferenceRewriteMap &rewrites, QStringView type,
                  QStringView ownerId, QString *id, QString *error)
{
    const auto replacement = rewrites.rewrite(type,
        EquipmentDirectoryPackageCodec::scopedLocalId(ownerId, *id));
    if (!equipment::isEquipmentIdentifier(replacement))
        return fail(u"克隆手工设备缺少实例内属性或槽的稳定身份重写", error);
    *id = replacement;
    return true;
}
}

PackageParticipantDescriptor EquipmentDirectoryPackageCodec::descriptor()
{
    return {QStringLiteral("equipment.directory"), QStringLiteral("equipment"), SchemaVersion,
        {QStringLiteral("project.revisions"), QStringLiteral("project.logicalPoints")},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup}};
}

QString EquipmentDirectoryPackageCodec::scopedLocalId(QStringView equipmentId, QStringView definitionId)
{
    // '/' is not valid in either identifier, so the scoped source key is unambiguous.
    return equipmentId.toString() + QLatin1Char('/') + definitionId;
}

QByteArray EquipmentDirectoryPackageCodec::encode(const equipment::EquipmentDirectoryRecord &record,
                                                  PackageCoverage coverage)
{
    // Equipment template sanitization needs an explicit sensitive-field policy.
    // This slice refuses that export instead of labelling field data sanitized.
    if (coverage == PackageCoverage::SanitizedTemplate
        || record.rowVersion == 0 || !equipment::validateEquipmentDirectoryRecord(record)) return {};
    equipment::EquipmentDirectory directory;
    if (!equipment::decodeEquipmentDirectory(record.directoryJson, &directory)) return {};
    const auto canonical = equipment::encodeEquipmentDirectory(directory);
    if (canonical.isEmpty()) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("equipmentDirectory")},
        {QStringLiteral("schemaVersion"), int(SchemaVersion)},
        {QStringLiteral("projectId"), record.projectId},
        {QStringLiteral("revisionId"), record.revisionId},
        {QStringLiteral("rowVersion"), QString::number(record.rowVersion)},
        {QStringLiteral("contentSha256"), QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex())},
        {QStringLiteral("directory"), equipment::equipmentDirectoryToJson(directory)},
    }).toJson(QJsonDocument::Compact);
}

bool EquipmentDirectoryPackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites, equipment::EquipmentDirectoryRecord *record, QString *error)
{
    if (!record || payload.isEmpty() || payload.size() > equipment::MaximumEquipmentDirectoryBytes + 4096)
        return fail(u"设备目录包记录为空或超过大小限制", error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"设备目录包记录不是有效 JSON 对象", error);
    const auto object = document.object();
    const QSet<QString> fields{QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"), QStringLiteral("rowVersion"),
        QStringLiteral("contentSha256"), QStringLiteral("directory")};
    if (object.size() != fields.size() || object.value("recordType") != QStringLiteral("equipmentDirectory")
        || object.value("schemaVersion") != int(SchemaVersion) || !object.value("directory").isObject())
        return fail(u"设备目录包记录的类型、版本或字段无效", error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!fields.contains(it.key())) return fail(u"设备目录包记录含未知字段", error);
    bool numeric = false;
    const auto versionText = object.value("rowVersion").toString();
    const auto version = versionText.toULongLong(&numeric);
    const auto digestText = object.value("contentSha256").toString();
    const auto sourceDigest = QByteArray::fromHex(digestText.toLatin1());
    if (!numeric || version == 0 || versionText != QString::number(version) || sourceDigest.size() != 32
        || QString::fromLatin1(sourceDigest.toHex()) != digestText)
        return fail(u"设备目录包行版本或内容摘要无效", error);
    equipment::EquipmentDirectory directory;
    if (!equipment::decodeEquipmentDirectory(
            QJsonDocument(object.value("directory").toObject()).toJson(QJsonDocument::Compact),
            &directory, error)) return false;
    equipment::EquipmentDirectoryRecord result{object.value("projectId").toString(),
        object.value("revisionId").toString(), version, equipment::encodeEquipmentDirectory(directory), sourceDigest};
    if (!equipment::validateEquipmentDirectoryRecord(result, error)) return false;
    if (mode == ProjectPackageImportMode::Clone) {
        if (!rewrite(rewrites, u"project", &result.projectId, error)
            || !rewrite(rewrites, u"projectRevision", &result.revisionId, error)) return false;
        directory.projectId = result.projectId;
        if(directory.projectTemplates) {
            auto library=*directory.projectTemplates;QJsonArray versions;
            for(const auto&v:library["versions"].toArray()) {auto item=v.toObject();auto id=item["templateId"].toString();if(!rewrite(rewrites,u"equipmentTemplate",&id,error))return false;item["templateId"]=id;versions.append(item);}
            library["versions"]=versions;directory.projectTemplates=library;
        }
        for (auto &station : directory.stations)
            if (!rewrite(rewrites, u"station", &station.stationId, error)) return false;
        if (directory.primaryWiring) {
            // nodeId and terminalId are private to the cloned directory and
            // owner. The corresponding scene references keep these local IDs.
            for (auto &node : directory.primaryWiring->nodes)
                if (!rewrite(rewrites, u"station", &node.stationId, error)) return false;
            for (auto &device : directory.primaryWiring->devices)
                if (!rewrite(rewrites, u"equipment", &device.equipmentId, error)) return false;
            // Instance, bay, electrical node and terminal IDs remain local.
            // The slot map is scoped by the original equipment owner.
            if (directory.primaryWiring->schemes) {
                for (auto &scheme : *directory.primaryWiring->schemes) {
                    if (!rewrite(rewrites, u"station", &scheme.stationId, error)) return false;
                    for (auto &bay : scheme.bays) {
                        for (auto &device : bay.devices) {
                            const auto sourceOwner = device.equipmentId;
                            if (!rewrite(rewrites, u"equipment", &device.equipmentId, error)) return false;
                            if (!device.slotRoles) continue;
                            for (auto &slot : *device.slotRoles)
                                if (!localRewrite(rewrites, u"equipmentSlot", sourceOwner, &slot.slotId, error))
                                    return false;
                        }
                    }
                }
            }
        }
        for (auto &area : directory.areas) {
            if (!rewrite(rewrites, u"area", &area.areaId, error)
                || !rewrite(rewrites, u"station", &area.stationId, error)
                || (!area.parentAreaId.isEmpty() && !rewrite(rewrites, u"area", &area.parentAreaId, error))) return false;
        }
        for (auto &instance : directory.equipment) {
            const auto sourceOwner = instance.equipmentId;
            if (instance.runtimeStatistics) {
                if (!localRewrite(rewrites, u"equipmentSlot", sourceOwner, &instance.runtimeStatistics->running.slotId, error)
                    || (instance.runtimeStatistics->fault && !localRewrite(rewrites, u"equipmentSlot", sourceOwner, &instance.runtimeStatistics->fault->slotId, error))) return false;
            }
            if (!rewrite(rewrites, u"equipment", &instance.equipmentId, error)
                || !rewrite(rewrites, u"station", &instance.stationId, error)
                || (!instance.areaId.isEmpty() && !rewrite(rewrites, u"area", &instance.areaId, error))) return false;
            if (instance.auxiliarySpatial && !rewrite(rewrites, u"station", &instance.auxiliarySpatial->stationId, error))
                return false;
            if(instance.projectTemplate) {
                auto pin=*instance.projectTemplate;auto id=pin["templateId"].toString();if(!rewrite(rewrites,u"equipmentTemplate",&id,error))return false;pin["templateId"]=id;
                for(const auto&pair:{qMakePair(QStringLiteral("slots"),QStringLiteral("slotId")),qMakePair(QStringLiteral("attributes"),QStringLiteral("attributeId"))}) {QJsonArray mappings;for(const auto&v:pin[pair.first].toArray()){auto m=v.toObject();auto local=m[pair.second].toString();if(!localRewrite(rewrites,pair.first==u"slots"?u"equipmentSlot":u"equipmentAttribute",sourceOwner,&local,error))return false;m[pair.second]=local;mappings.append(m);}pin[pair.first]=mappings;}
                instance.projectTemplate=pin;
            }
            if (instance.cardTemplate)
                for (auto &role : instance.cardTemplate->roles)
                    if (!localRewrite(rewrites, u"equipmentSlot", sourceOwner, &role.slotId, error)) return false;
            if (instance.auxiliaryMonitoring) {
                auto &m = *instance.auxiliaryMonitoring;
                if ((!m.controllerEquipmentId.isEmpty() && !rewrite(rewrites, u"equipment", &m.controllerEquipmentId, error))
                    || (!m.zoneAreaId.isEmpty() && !rewrite(rewrites, u"area", &m.zoneAreaId, error))) return false;
                for (auto &id : m.relatedEquipmentIds) if (!rewrite(rewrites, u"equipment", &id, error)) return false;
                for (auto &signal : m.signalBindings)
                    if (!localRewrite(rewrites, u"equipmentSlot", sourceOwner, &signal.slotId, error)) return false;
                m.externalSystemId.clear(); m.externalObjectId.clear();
                instance.configurationStatus = equipment::ConfigurationStatus::Pending;
            }
            for (auto &definition : instance.attributeDefinitions)
                if (!localRewrite(rewrites, u"equipmentAttribute", sourceOwner, &definition.attributeId, error)) return false;
            for (auto &value : instance.attributeValues)
                if (!localRewrite(rewrites, u"equipmentAttribute", sourceOwner, &value.attributeId, error)) return false;
            for (auto &slot : instance.pointSlots)
                if (!localRewrite(rewrites, u"equipmentSlot", sourceOwner, &slot.slotId, error)) return false;
            for (auto &binding : instance.pointBindings) {
                if (!rewrite(rewrites, u"equipmentBinding", &binding.bindingId, error)
                    || !localRewrite(rewrites, u"equipmentSlot", sourceOwner, &binding.slotId, error)
                    || !rewrite(rewrites, u"logicalPoint", &binding.pointId, error)) return false;
            }
        }
    }
    // Import participates in the pending engineering revision; it cannot install
    // an active revision, resume a task, or create physical acquisition sources.
    if (mode != ProjectPackageImportMode::BackupRestore) result.rowVersion = 1;
    result.directoryJson = equipment::encodeEquipmentDirectory(directory);
    if (result.directoryJson.isEmpty()) return fail(u"重写后的设备目录无效", error);
    result.sha256 = QCryptographicHash::hash(result.directoryJson, QCryptographicHash::Sha256);
    if (!equipment::validateEquipmentDirectoryRecord(result, error)) return false;
    *record = std::move(result);
    if (error) error->clear();
    return true;
}
}  // namespace powercommscada::project
