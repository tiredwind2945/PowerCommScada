#include "powercommscada/project/ScreenScenePackageCodec.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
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
                         const QString &templateId, const QString &localId)
{
    // Component identities are local configuration inside an existing scene,
    // not separate package entities. Include every namespace boundary in the
    // hash so equal resource/element/group IDs in different templates stay local.
    const auto identity = QJsonDocument(QJsonArray{kind.toString(), scene.value("projectId"),
        scene.value("screenId"), templateId, localId}).toJson(QJsonDocument::Compact);
    return kind.toString() + QChar(u'-')
        + QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex().left(40));
}

void cloneComponentIdentities(QJsonObject *scene)
{
    if (!scene->contains("componentTemplates")) return;
    auto templates = scene->value("componentTemplates").toArray();
    for (qsizetype index = 0; index < templates.size(); ++index) {
        auto component = templates.at(index).toObject();
        const auto sourceId = component.value("id").toString();
        component["id"] = componentLocalId(u"ct", *scene, sourceId, sourceId);
        auto resources = component.value("resources").toArray();
        for (qsizetype resourceIndex = 0; resourceIndex < resources.size(); ++resourceIndex) {
            auto resource = resources.at(resourceIndex).toObject();
            resource["id"] = componentLocalId(u"cr", *scene, sourceId, resource.value("id").toString());
            resources[resourceIndex] = resource;
        }
        component["resources"] = resources;
        auto elements = component.value("elements").toArray();
        for (qsizetype elementIndex = 0; elementIndex < elements.size(); ++elementIndex) {
            auto element = elements.at(elementIndex).toObject();
            element["id"] = componentLocalId(u"ce", *scene, sourceId, element.value("id").toString());
            if (element.contains("groupId"))
                element["groupId"] = componentLocalId(u"cg", *scene, sourceId, element.value("groupId").toString());
            if (element.contains("resourceId"))
                element["resourceId"] = componentLocalId(u"cr", *scene, sourceId, element.value("resourceId").toString());
            elements[elementIndex] = element;
        }
        component["elements"] = elements;
        templates[index] = component;
    }
    (*scene)["componentTemplates"] = templates;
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
        clearNodeAssignments(&scene);scene.remove("cadBackground");auto elements=scene["elements"].toArray();
        for(qsizetype i=0;i<elements.size();++i){auto element=elements[i].toObject();element.remove("equipmentId");element.remove("placementStatus");elements[i]=element;}scene["elements"]=elements;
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
            if(element.contains("equipmentId")){const auto target=rewrites.rewrite(u"equipment",element["equipmentId"].toString());if(target.isEmpty())return fail(u"克隆定位图元缺少设备 ID 重写",error);element["equipmentId"]=target;}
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
bool ScreenOperationPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,std::optional<screens::ScreenBatchOperation> *out,QString *error){
    if(!out||bytes.isEmpty()||bytes.size()>32768)return fail(u"画面操作记录超限",error);
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object(),r=o["result"].toObject();
    if(o.size()!=5||o["schemaVersion"]!=QJsonValue(1)||o["recordType"]!="screenOperation"||!screens::isScreenIdentifier(o["actorUserId"].toString())
       ||o["requestSha256"].toString().size()!=64||QByteArray::fromHex(o["requestSha256"].toString().toLatin1()).toHex()!=o["requestSha256"].toString().toLatin1()
       ||r.size()!=6||r["schemaVersion"]!=QJsonValue(1)||!screens::isScreenIdentifier(r["projectId"].toString())||!screens::isScreenIdentifier(r["revisionId"].toString())||!screens::isScreenIdentifier(r["operationId"].toString())
       ||!r["screens"].isArray()||r["screens"].toArray().isEmpty()||r["screens"].toArray().size()>16)return fail(u"画面操作记录格式无效",error);
    const auto versionValid=[](const QJsonValue &v){bool ok=false;const auto n=v.toString().toULongLong(&ok);return ok&&n&&v.toString()==QString::number(n);};
    if(!versionValid(r["revisionRowVersion"]))return fail(u"画面操作版本无效",error);QSet<QString> ids;
    for(const auto &v:r["screens"].toArray()){const auto e=v.toObject();const auto id=e["screenId"].toString();if(e.size()!=2||!screens::isScreenIdentifier(id)||ids.contains(id)||!versionValid(e["rowVersion"]))return fail(u"画面操作结果无效",error);ids.insert(id);}
    *out=mode==ProjectPackageImportMode::BackupRestore?std::optional<screens::ScreenBatchOperation>{{o["actorUserId"].toString(),o["requestSha256"].toString(),r}}:std::nullopt;return true;
}
}  // namespace powercommscada::project
