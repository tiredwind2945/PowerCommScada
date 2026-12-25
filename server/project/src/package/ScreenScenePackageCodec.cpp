#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"

#include "powercommscada/screens/StandardMeasurement.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QHash>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}
void clearNodeAssignments(QJsonObject *scene)
{
    auto elements = scene->value("elements").toArray();
    for (qsizetype index = 0; index < elements.size(); ++index) {
        auto element = elements.at(index).toObject();
        if (element.contains("binding")) {
            auto binding = element.value("binding").toObject();
            binding["nodeId"] = QStringLiteral("unassigned");
            element["binding"] = binding;
        }
        if (element.contains("statusBindings")) {
            auto statuses = element.value("statusBindings").toObject();
            for (auto it = statuses.begin(); it != statuses.end(); ++it) {
                auto binding = it.value().toObject();
                binding["nodeId"] = QStringLiteral("unassigned");
                it.value() = binding;
            }
            element["statusBindings"] = statuses;
        }
        elements[index] = element;
    }
    (*scene)["elements"] = elements;
}

QString componentLocalId(QStringView kind, const QJsonObject &scene,
                         const QString &templateId, const QString &masterId, const QString &localId)
{
    // Static templates keep their screen-local namespace. A master's members
    // share a project-wide identity across screens and versions in the clone.
    const auto identity = QJsonDocument(QJsonArray{kind.toString(), scene.value("projectId"),
        masterId.isEmpty() ? scene.value("screenId") : QJsonValue(QJsonValue::Null),
        masterId.isEmpty() ? templateId : masterId, localId}).toJson(QJsonDocument::Compact);
    return kind.toString() + QChar(u'-')
        + QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex().left(40));
}

void cloneComponentIdentities(QJsonObject *scene)
{
    if (!scene->contains("componentTemplates")) return;
    auto templates = scene->value("componentTemplates").toArray();
    QHash<QString, QString> masterByTemplate;
    for (qsizetype index = 0; index < templates.size(); ++index) {
        auto component = templates.at(index).toObject();
        const auto sourceId = component.value("id").toString();
        auto master = component.value("master").toObject();
        const auto masterId = master.value("id").toString();
        const auto rewrite = [&](QStringView kind, const QString &id) {
            return componentLocalId(kind, *scene, sourceId, masterId, id);
        };
        if (!masterId.isEmpty()) {
            masterByTemplate.insert(sourceId, masterId);
            master["id"] = rewrite(u"cm", masterId);
            component["master"] = master;
        }
        component["id"] = rewrite(u"ct", sourceId);
        auto resources = component.value("resources").toArray();
        for (qsizetype resourceIndex = 0; resourceIndex < resources.size(); ++resourceIndex) {
            auto resource = resources.at(resourceIndex).toObject();
            resource["id"] = rewrite(u"cr", resource.value("id").toString());
            resources[resourceIndex] = resource;
        }
        component["resources"] = resources;
        auto elements = component.value("elements").toArray();
        for (qsizetype elementIndex = 0; elementIndex < elements.size(); ++elementIndex) {
            auto element = elements.at(elementIndex).toObject();
            element["id"] = rewrite(u"ce", element.value("id").toString());
            if (element.contains("groupId"))
                element["groupId"] = rewrite(u"cg", element.value("groupId").toString());
            if (element.contains("resourceId"))
                element["resourceId"] = rewrite(u"cr", element.value("resourceId").toString());
            for (const auto &key : {QStringLiteral("startAnchor"), QStringLiteral("endAnchor")}) {
                if (!element.contains(key)) continue;
                auto anchor = element.value(key).toObject();
                anchor["elementId"] = rewrite(u"ce", anchor.value("elementId").toString());
                element[key] = anchor;
            }
            elements[elementIndex] = element;
        }
        component["elements"] = elements;
        templates[index] = component;
    }
    (*scene)["componentTemplates"] = templates;
    if (masterByTemplate.isEmpty()) return;
    auto instances = scene->value("elements").toArray();
    for (qsizetype index = 0; index < instances.size(); ++index) {
        auto element = instances.at(index).toObject();
        if (!element.contains("componentRef")) continue;
        auto ref = element.value("componentRef").toObject();
        const auto sourceId = ref.value("templateId").toString();
        const auto masterId = masterByTemplate.value(sourceId);
        ref["templateId"] = componentLocalId(u"ct", *scene, sourceId, masterId, sourceId);
        ref["memberId"] = componentLocalId(u"ce", *scene, sourceId, masterId, ref.value("memberId").toString());
        element["componentRef"] = ref;
        instances[index] = element;
    }
    (*scene)["elements"] = instances;
}
}
PackageParticipantDescriptor ScreenScenePackageCodec::descriptor()
{
    return {QStringLiteral("screens.scenes"), QStringLiteral("screens"), SchemaVersion,
        {QStringLiteral("project.revisions"), QStringLiteral("project.logicalPoints")},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup, PackageCoverage::SanitizedTemplate}};
}

QByteArray ScreenScenePackageCodec::encode(const screens::ScreenSceneRecord &record,
                                          PackageCoverage coverage)
{
    if (!screens::validateScreenSceneRecord(record)) return {};
    QJsonObject scene;
    if (!screens::decodeScreenScene(record.sceneJson, &scene)) return {};
    if (coverage == PackageCoverage::SanitizedTemplate) {
        clearNodeAssignments(&scene);
        scene.remove("cadBackground");
        auto elements = scene["elements"].toArray();
        for (qsizetype i = 0; i < elements.size(); ++i) {
            auto element = elements[i].toObject();
            if (!screens::standardMeasurementSlotId(element).isEmpty()) element.remove("bindingSlot");
            element.remove("equipmentId");
            element.remove("placementStatus");
            element.remove("modelRef");
            element.remove("primaryRef");
            elements[i] = element;
        }
        scene["elements"] = elements;
    }
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("screenScene")},
        {QStringLiteral("schemaVersion"), int(SchemaVersion)},
        {QStringLiteral("projectId"), record.projectId},
        {QStringLiteral("revisionId"), record.revisionId},
        {QStringLiteral("screenId"), record.screenId},
        {QStringLiteral("rowVersion"), QString::number(coverage == PackageCoverage::SanitizedTemplate ? 1 : record.rowVersion)},
        {QStringLiteral("scene"), scene},
    }).toJson(QJsonDocument::Compact);
}

bool ScreenScenePackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites, screens::ScreenSceneRecord *record, QString *error)
{
    if (!record || payload.isEmpty() || payload.size() > screens::MaximumScreenSceneBytes + 4096)
        return fail(u"画面包记录为空或超过大小限制", error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"画面包记录不是有效 JSON 对象", error);
    const auto object = document.object();
    const QSet<QString> keys{QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"), QStringLiteral("screenId"),
        QStringLiteral("rowVersion"), QStringLiteral("scene")};
    if (object.size() != keys.size() || object.value("recordType") != QStringLiteral("screenScene")
        || !object.value("schemaVersion").isDouble() || object.value("schemaVersion").toDouble() != SchemaVersion
        || !object.value("scene").isObject()) return fail(u"画面包类型、版本或字段无效", error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.contains(it.key())) return fail(u"画面包含未知字段", error);
    bool numeric = false;
    const auto version = object.value("rowVersion").toString().toULongLong(&numeric);
    if (!numeric || object.value("rowVersion").toString() != QString::number(version))
        return fail(u"画面包行版本无效", error);
    auto scene = object.value("scene").toObject();
    screens::ScreenSceneRecord result{object.value("projectId").toString(), object.value("revisionId").toString(),
        object.value("screenId").toString(), version, QJsonDocument(scene).toJson(QJsonDocument::Compact)};
    if (!screens::validateScreenSceneRecord(result, error)) return false;
    if (mode == ProjectPackageImportMode::Clone) {
        const auto projectId = rewrites.rewrite(u"project", result.projectId);
        const auto revisionId = rewrites.rewrite(u"projectRevision", result.revisionId);
        const auto screenId = rewrites.rewrite(u"screen", result.screenId);
        if (projectId.isEmpty() || revisionId.isEmpty() || screenId.isEmpty())
            return fail(u"克隆画面缺少工程、修订或画面 ID 重写", error);
        result.projectId = projectId;
        result.revisionId = revisionId;
        result.screenId = screenId;
        scene["projectId"] = projectId;
        scene["screenId"] = screenId;
        if(scene.contains("cadBackground")){
            auto cad=scene["cadBackground"].toObject();const auto station=rewrites.rewrite(u"station",cad["stationId"].toString());
            if(station.isEmpty())return fail(u"克隆底图缺少站点 ID 重写",error);cad["stationId"]=station;
            if(!cad["areaId"].toString().isEmpty()){const auto area=rewrites.rewrite(u"area",cad["areaId"].toString());if(area.isEmpty())return fail(u"克隆底图缺少区域 ID 重写",error);cad["areaId"]=area;}scene["cadBackground"]=cad;
        }
        auto resources = scene.value("resources").toArray();
        for (qsizetype index = 0; index < resources.size(); ++index) {
            auto resource = resources.at(index).toObject();
            const auto target = rewrites.rewrite(u"screenResource", resource.value("id").toString());
            if (target.isEmpty()) return fail(u"克隆画面资源缺少 ID 重写", error);
            resource["id"] = target;
            resources[index] = resource;
        }
        scene["resources"] = resources;
        auto elements = scene.value("elements").toArray();
        for (qsizetype index = 0; index < elements.size(); ++index) {
            auto element = elements.at(index).toObject();
            if (element.contains("equipmentId")) {
                const auto owner = element.value("equipmentId").toString();
                const auto target = rewrites.rewrite(u"equipment", owner);
                if (target.isEmpty()) return fail(u"克隆图元缺少设备 ID 重写", error);
                const auto measurementSlot = screens::standardMeasurementSlotId(element);
                if (!measurementSlot.isEmpty()) {
                    const auto local = EquipmentDirectoryPackageCodec::scopedLocalId(owner, measurementSlot);
                    const auto slot = rewrites.rewrite(u"equipmentSlot", local);
                    if (slot.isEmpty()) return fail(u"克隆标准成图缺少设备点位槽 ID 重写", error);
                    auto marker = element.value("bindingSlot").toObject();
                    marker["key"] = slot;
                    element["bindingSlot"] = marker;
                }
                element["equipmentId"] = target;
                auto model = element.value("modelRef").toObject();
                if (model.contains("slotId")) {
                    const auto local = EquipmentDirectoryPackageCodec::scopedLocalId(owner, model.value("slotId").toString());
                    const auto slot = rewrites.rewrite(u"equipmentSlot", local);
                    if (slot.isEmpty()) return fail(u"克隆图元缺少设备点位槽 ID 重写", error);
                    model["slotId"] = slot;
                    element["modelRef"] = model;
                }
            }
            if (element.contains("binding")) {
                auto binding = element.value("binding").toObject();
                const auto target = rewrites.rewrite(u"logicalPoint", binding.value("pointId").toString());
                if (target.isEmpty()) return fail(u"克隆画面绑定缺少逻辑点 ID 重写", error);
                binding["pointId"] = target;
                element["binding"] = binding;
            }
            if (element.contains("statusBindings")) {
                auto statuses = element.value("statusBindings").toObject();
                for (auto it = statuses.begin(); it != statuses.end(); ++it) {
                    auto binding = it.value().toObject();
                    const auto target = rewrites.rewrite(u"logicalPoint", binding.value("pointId").toString());
                    if (target.isEmpty()) return fail(u"克隆画面附加状态绑定缺少逻辑点 ID 重写", error);
                    binding["pointId"] = target;
                    it.value() = binding;
                }
                element["statusBindings"] = statuses;
            }
            for (const auto &entry : {std::pair{"linkScreenId", u"screen"}, std::pair{"resourceId", u"screenResource"}}) {
                if (!element.contains(entry.first)) continue;
                const auto target = rewrites.rewrite(entry.second, element.value(entry.first).toString());
                if (target.isEmpty()) return fail(u"克隆画面跳转或资源引用缺少 ID 重写", error);
                element[entry.first] = target;
            }
            elements[index] = element;
        }
        scene["elements"] = elements;
        cloneComponentIdentities(&scene);
    }
    if (mode != ProjectPackageImportMode::BackupRestore) {
        result.rowVersion = 1;
        clearNodeAssignments(&scene);
    }
    result.sceneJson = QJsonDocument(scene).toJson(QJsonDocument::Compact);
    if (!screens::validateScreenSceneRecord(result, error)) return false;
    *record = std::move(result);
    if (error) error->clear();
    return true;
}
PackageParticipantDescriptor ScreenOperationPackageCodec::descriptor() {
    PackageParticipantDescriptor d{QStringLiteral("screens.operations"),QStringLiteral("screens"),1,{QStringLiteral("project.revisions")},{PackageCoverage::FullBackup}}; d.introducedSourceSchemaVersion=48; return d;
}
QByteArray ScreenOperationPackageCodec::encode(const screens::ScreenBatchOperation &r) {
    const auto bytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"recordType","screenOperation"},{"actorUserId",r.actorUserId},{"requestSha256",r.requestSha256},{"result",r.result}}).toJson(QJsonDocument::Compact);
    std::optional<screens::ScreenBatchOperation> decoded;return decode(bytes,ProjectPackageImportMode::BackupRestore,&decoded)?bytes:QByteArray{};
}
namespace {
// A joint receipt stores its before-image only in the full backup. Creation,
// clone and import cannot reinstate an old operation as a reusable receipt.
constexpr qsizetype MaximumReceiptBytes = 32 * 1024;
constexpr qsizetype MaximumPreviousScreenBytes = 8 * 1024 * 1024;
constexpr qsizetype MaximumJointReceiptBytes = MaximumReceiptBytes
    + MaximumPreviousScreenBytes + equipment::MaximumEquipmentDirectoryBytes;

bool validBeforeImage(const QJsonObject &before, const QString &projectId, const QJsonArray &summaries,
                      bool created)
{
    const auto previous = before.value("screens").toArray();
    if (before.size() != 3 || before.value("schemaVersion") != QJsonValue(1)
        || previous.size() != summaries.size() || !before.value("directory").isObject()) return false;
    equipment::EquipmentDirectory directory;
    const auto directoryBytes = QJsonDocument(before.value("directory").toObject()).toJson(QJsonDocument::Compact);
    if (!equipment::decodeEquipmentDirectory(directoryBytes,&directory) || directory.projectId != projectId)
        return false;
    qsizetype total = 0;
    for (qsizetype i = 0; i < previous.size(); ++i) {
        if (created) {
            if (!previous.at(i).isNull()) return false;
            continue;
        }
        if (!previous.at(i).isObject()) return false;
        const auto bytes = QJsonDocument(previous.at(i).toObject()).toJson(QJsonDocument::Compact);
        total += bytes.size();
        QJsonObject scene;
        // A previous draft can be the exact model mismatch the operator fixed.
        if (total > MaximumPreviousScreenBytes || !screens::decodeScreenScene(bytes,&scene)
            || scene.value("projectId") != projectId
            || scene.value("screenId") != summaries.at(i).toObject().value("screenId")
            || !screens::validateScreenEquipmentReferences(scene,directory,nullptr,
                                                          screens::ScreenEquipmentCheck::DirectoryDraftEdit))
            return false;
    }
    return true;
}
}

bool ScreenOperationPackageCodec::decode(QByteArrayView bytes, ProjectPackageImportMode mode,
    std::optional<screens::ScreenBatchOperation> *out, QString *error)
{
    if (!out || bytes.isEmpty() || bytes.size() > MaximumJointReceiptBytes)
        return fail(u"画面操作记录超限",error);
    const auto o = QJsonDocument::fromJson(bytes.toByteArray()).object();
    const auto r = o.value("result").toObject();
    const auto sha = o.value("requestSha256").toString().toLatin1();
    const auto projectId = r.value("projectId").toString();
    const auto operationId = r.value("operationId").toString();
    const bool joint = r.contains("directoryRowVersion");
    const bool rollback = r.contains("rollbackOf");
    const bool before = r.contains("wiringBefore");
    const bool created = r.contains("createdScreens");
    const auto rows = r.value("screens").toArray();
    if (o.size()!=5 || o.value("schemaVersion")!=QJsonValue(1) || o.value("recordType")!="screenOperation"
        || !screens::isScreenIdentifier(o.value("actorUserId").toString())
        || sha.size()!=64 || QByteArray::fromHex(sha).toHex()!=sha
        || r.size()!=(joint ? 8 : 6) + int(created) || (joint ? rollback==before : rollback || before)
        || (created && (!joint || r.value("createdScreens") != QJsonValue(true)))
        || (!before && bytes.size()>MaximumReceiptBytes)
        || r.value("schemaVersion")!=QJsonValue(1) || !screens::isScreenIdentifier(projectId)
        || !screens::isScreenIdentifier(r.value("revisionId").toString()) || !screens::isScreenIdentifier(operationId)
        || rows.isEmpty() || rows.size()>16)
        return fail(u"画面操作记录格式无效",error);
    const auto versionValid = [](const QJsonValue &v) {
        bool ok = false;
        const auto n = v.toString().toULongLong(&ok);
        return ok && n && v.toString()==QString::number(n);
    };
    if (!versionValid(r.value("revisionRowVersion"))
        || (joint && (!versionValid(r.value("directoryRowVersion")) || r.value("directoryRowVersion")=="1"
            || r.value("revisionRowVersion").toString().toULongLong() < quint64(rows.size()) + 2)))
        return fail(u"画面操作版本无效",error);
    QSet<QString> ids;
    for (const auto &v : rows) {
        const auto e = v.toObject();
        const auto id = e.value("screenId").toString();
        const auto version = e.value("rowVersion");
        if (e.size()!=2 || !screens::isScreenIdentifier(id) || ids.contains(id)
            || (created ? version != (rollback ? "0" : "1")
                        : !versionValid(version) || (joint && version=="1")))
            return fail(u"画面操作结果无效",error);
        ids.insert(id);
    }
    if (rollback && (!screens::isScreenIdentifier(r.value("rollbackOf").toString()) || r.value("rollbackOf")==operationId))
        return fail(u"联合回滚的原操作号无效",error);
    if (before && !validBeforeImage(r.value("wiringBefore").toObject(),projectId,rows,created))
        return fail(u"联合保存的原画面或设备目录无效",error);
    *out = mode==ProjectPackageImportMode::BackupRestore
        ? std::optional<screens::ScreenBatchOperation>{{o.value("actorUserId").toString(),QString::fromLatin1(sha),r}}
        : std::nullopt;
    return true;
}
}  // namespace powercommscada::project
