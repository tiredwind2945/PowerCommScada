#include "powercommscada/control/ControlConfiguration.h"
#include <QJsonDocument>
#include <QSet>
#include <limits>

namespace powercommscada::control {
namespace {
bool exact(const QJsonObject &value,std::initializer_list<const char*> names) {
    if(value.size()!=qsizetype(names.size()))return false;
    for(const auto name:names)if(!value.contains(name))return false;
    return true;
}
bool version(const QJsonValue &value,quint64 *out) {
    if(!value.isString())return false;
    bool ok=false;const auto text=value.toString();const auto parsed=text.toULongLong(&ok);
    if(!ok||QString::number(parsed)!=text||parsed==std::numeric_limits<quint64>::max())return false;
    *out=parsed;return true;
}
bool ids(const QJsonValue &value,QStringList *out) {
    if(!value.isArray()||value.toArray().size()>100)return false;
    for(const auto &item:value.toArray()){if(!item.isString()||!isControlIdentifier(item.toString()))return false;out->append(item.toString());}
    return true;
}
bool uniqueIds(const QStringList &values,bool scene=false) {
    QSet<QString> seen;
    for(const auto &id:values){if(!isControlIdentifier(id)||seen.contains(id)||(scene&&controlSceneCommandId(id,QString(32,'a'),0,2).isEmpty()))return false;seen.insert(id);}
    return true;
}
}
QVector<ControlTarget> controlDevicePreset(QStringView category,QStringView equipmentId,QStringView revisionId,QStringView idPrefix) {
    if(!isControlIdentifier(equipmentId)||!isControlIdentifier(revisionId)||!isControlIdentifier(idPrefix))return {};
    QVector<ControlTarget> targets;
    const auto add=[&](ControlAction action,const char *name){
        ControlTarget t;t.targetId=idPrefix.toString()+"-"+controlActionName(action);t.equipmentId=equipmentId.toString();t.configRevision=revisionId.toString();
        t.action=action;t.executionMode="protocol";t.operation=ControlOperation{QString::fromUtf8(name),{},{},{},0};
        if(action==ControlAction::Mode)t.parameterType=ControlParameterType::Enumeration;
        if(action==ControlAction::Setpoint){t.parameterType=ControlParameterType::Decimal;t.minimum="16";t.maximum="30";t.operation->unit="℃";t.operation->step="0.5";}
        targets.append(t);
    };
    if(category==u"lighting"){add(ControlAction::Close,"开灯");add(ControlAction::Open,"关灯");}
    else if(category==u"fan"||category==u"pump"||category==u"airConditioner"||category==u"generic"){
        add(ControlAction::Start,"启动");add(ControlAction::Stop,"停止");
        if(category==u"airConditioner"){add(ControlAction::Mode,"切换模式");add(ControlAction::Setpoint,"设定温度");}
        if(category==u"fan"||category==u"generic"){add(ControlAction::Raise,"升档");add(ControlAction::Lower,"降档");}
    }else return {};
    for(const auto &t:targets)if(!validateControlTarget(t))return {};
    return targets;
}
QJsonObject controlConfigurationPatchToJson(const ControlConfigurationPatch &p) {
    QJsonArray targets;for(const auto &target:p.upsertTargets)targets.append(controlTargetToJson(target));
    return {{"schemaVersion",2},{"projectId",p.projectId},{"revisionId",p.revisionId},{"operationId",p.operationId},
        {"expectedRowVersion",QString::number(p.expectedRowVersion)},{"expectedRevisionRowVersion",QString::number(p.expectedRevisionRowVersion)},
        {"upsertTargets",targets},{"removeTargetIds",QJsonArray::fromStringList(p.removeTargetIds)},
        {"upsertScenes",p.upsertScenes},{"removeSceneIds",QJsonArray::fromStringList(p.removeSceneIds)}};
}
bool validateControlConfigurationPatch(const ControlConfigurationPatch &p) {
    if(!isControlIdentifier(p.projectId)||!isControlIdentifier(p.revisionId)||!isControlIdentifier(p.operationId)
        ||!p.expectedRevisionRowVersion||p.expectedRowVersion==std::numeric_limits<quint64>::max()
        ||p.expectedRevisionRowVersion==std::numeric_limits<quint64>::max()
        ||p.upsertTargets.size()+p.removeTargetIds.size()>100||p.upsertScenes.size()+p.removeSceneIds.size()>100
        ||p.upsertTargets.size()+p.removeTargetIds.size()+p.upsertScenes.size()+p.removeSceneIds.size()==0)return false;
    QStringList targets=p.removeTargetIds,scenes=p.removeSceneIds;
    for(const auto &target:p.upsertTargets){if(!validateControlTarget(target)||target.configRevision!=p.revisionId)return false;targets.append(target.targetId);}
    for(const auto &scene:p.upsertScenes){if(!scene.isObject()||!scene.toObject()["sceneId"].isString()
        ||QJsonDocument(scene.toObject()).toJson(QJsonDocument::Compact).size()>MaximumControlCommandBytes)return false;
        scenes.append(scene.toObject()["sceneId"].toString());}
    return uniqueIds(targets)&&uniqueIds(scenes,true)
        &&QJsonDocument(controlConfigurationPatchToJson(p)).toJson(QJsonDocument::Compact).size()<=MaximumControlPatchBytes;
}
bool decodeControlConfigurationPatch(const QJsonObject &value,ControlConfigurationPatch *out) {
    if(!out||!exact(value,{"schemaVersion","projectId","revisionId","operationId","expectedRowVersion","expectedRevisionRowVersion","upsertTargets","removeTargetIds","upsertScenes","removeSceneIds"})
        ||value["schemaVersion"]!=2||!value["projectId"].isString()||!value["revisionId"].isString()||!value["operationId"].isString()
        ||!value["upsertTargets"].isArray()||value["upsertTargets"].toArray().size()>100||!value["upsertScenes"].isArray())return false;
    ControlConfigurationPatch p;p.projectId=value["projectId"].toString();p.revisionId=value["revisionId"].toString();p.operationId=value["operationId"].toString();
    if(!version(value["expectedRowVersion"],&p.expectedRowVersion)||!version(value["expectedRevisionRowVersion"],&p.expectedRevisionRowVersion)
        ||!ids(value["removeTargetIds"],&p.removeTargetIds)||!ids(value["removeSceneIds"],&p.removeSceneIds))return false;
    for(const auto &item:value["upsertTargets"].toArray()){ControlTarget target;if(!item.isObject()||!decodeControlTarget(item.toObject(),&target))return false;p.upsertTargets.append(target);}
    p.upsertScenes=value["upsertScenes"].toArray();if(!validateControlConfigurationPatch(p))return false;*out=std::move(p);return true;
}
QJsonObject controlConfigurationReceiptToJson(const ControlConfigurationReceipt &r) {
    return {{"schemaVersion",2},{"recordType","controlConfigurationReceipt"},{"projectId",r.projectId},{"revisionId",r.revisionId},{"operationId",r.operationId},
        {"rowVersion",QString::number(r.rowVersion)},{"revisionRowVersion",QString::number(r.revisionRowVersion)},
        {"targetCount",r.targetCount},{"sceneCount",r.sceneCount},{"equipmentCount",r.equipmentCount},
        {"changedTargetIds",QJsonArray::fromStringList(r.changedTargetIds)},{"changedSceneIds",QJsonArray::fromStringList(r.changedSceneIds)},
        {"configurationSha256",QString::fromLatin1(r.configurationSha256)}};
}
bool validateControlConfigurationReceipt(const ControlConfigurationReceipt &r) {
    return isControlIdentifier(r.projectId)&&isControlIdentifier(r.revisionId)&&isControlIdentifier(r.operationId)
        &&r.rowVersion&&r.revisionRowVersion&&r.targetCount>=0&&r.targetCount<=MaximumDeviceOperationTargets
        &&r.sceneCount>=0&&r.sceneCount<=MaximumDeviceOperationScenes&&r.equipmentCount>=0&&r.equipmentCount<=MaximumDeviceOperationEquipment
        &&r.changedTargetIds.size()<=100&&r.changedSceneIds.size()<=100&&uniqueIds(r.changedTargetIds)&&uniqueIds(r.changedSceneIds,true)
        &&r.configurationSha256.size()==64&&QByteArray::fromHex(r.configurationSha256).toHex()==r.configurationSha256;
}
bool decodeControlConfigurationReceipt(const QJsonObject &value,ControlConfigurationReceipt *out) {
    if(!out||!exact(value,{"schemaVersion","recordType","projectId","revisionId","operationId","rowVersion","revisionRowVersion","targetCount","sceneCount","equipmentCount","changedTargetIds","changedSceneIds","configurationSha256"})
        ||value["schemaVersion"]!=2||value["recordType"]!="controlConfigurationReceipt")return false;
    for(const auto name:{"projectId","revisionId","operationId","configurationSha256"})if(!value[name].isString())return false;
    for(const auto name:{"targetCount","sceneCount","equipmentCount"})if(!value[name].isDouble()||value[name].toDouble()!=value[name].toInt(-1))return false;
    ControlConfigurationReceipt r;r.projectId=value["projectId"].toString();r.revisionId=value["revisionId"].toString();r.operationId=value["operationId"].toString();
    r.targetCount=value["targetCount"].toInt();r.sceneCount=value["sceneCount"].toInt();r.equipmentCount=value["equipmentCount"].toInt();r.configurationSha256=value["configurationSha256"].toString().toLatin1();
    if(!version(value["rowVersion"],&r.rowVersion)||!version(value["revisionRowVersion"],&r.revisionRowVersion)
        ||!ids(value["changedTargetIds"],&r.changedTargetIds)||!ids(value["changedSceneIds"],&r.changedSceneIds)||!validateControlConfigurationReceipt(r))return false;
    *out=std::move(r);return true;
}
}
