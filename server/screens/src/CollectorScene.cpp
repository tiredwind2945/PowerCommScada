#include "powercommscada/screens/ScreenScene.h"
#include <QJsonArray>
#include <QHash>
#include <QSet>

namespace powercommscada::screens {
namespace {
bool fail(QString *error, const QString &message) { if(error)*error=message;return false; }
bool fields(const QJsonObject &o, const QStringList &keys) { if(o.size()!=keys.size())return false;for(const auto &k:keys)if(!o.contains(k))return false;return true; }
bool text(const QJsonValue &v,int max,bool empty=false){return v.isString()&&v.toString().size()<=max&&(empty||!v.toString().trimmed().isEmpty());}
QSet<QString> detailIds(const QJsonObject &scene){QSet<QString> ids;for(const auto &d:scene["collector"].toObject()["devices"].toArray())for(const auto &v:d.toObject()["detailElementIds"].toArray())ids.insert(v.toString());return ids;}
}
QJsonObject collectorRuntimeScene(const QJsonObject &scene, QStringView deviceKey) {
    auto result=scene;const auto hidden=detailIds(scene);QSet<QString> selected;
    for(const auto &v:scene["collector"].toObject()["devices"].toArray()){const auto d=v.toObject();if(d["key"].toString()==deviceKey)for(const auto &ref:d["detailElementIds"].toArray())selected.insert(ref.toString());}
    QJsonArray elements;for(const auto &v:scene["elements"].toArray())if(!hidden.contains(v.toObject()["id"].toString())||selected.contains(v.toObject()["id"].toString()))elements.append(v);
    result["elements"]=elements;return result;
}
QJsonObject resolveCollectorPointSemantics(const QJsonObject &scene, QStringView pointId, const QJsonObject &semantics) {
    if(!scene.contains("collector")) return scene;
    auto a=semantics.value("falseText").toString().trimmed(), b=semantics.value("trueText").toString().trimmed();
    QString first=QStringLiteral("0"),second=QStringLiteral("1");
    if(semantics.value("schemaVersion")==2) {
        first=semantics.value("openValue").toString();second=semantics.value("closedValue").toString();
        a=QStringLiteral("分");b=QStringLiteral("合");
    }
    const auto meaning=[](const QString &s)->QString {
        if(s==QStringLiteral("分") || s==QStringLiteral("分位") || s==QStringLiteral("分闸")) return QStringLiteral("open");
        if(s==QStringLiteral("合") || s==QStringLiteral("合位") || s==QStringLiteral("合闸")) return QStringLiteral("closed");
        return {};
    };
    const auto am=meaning(a),bm=meaning(b);
    QJsonArray mappings;
    if(semantics.value("origin")=="manual" && !am.isEmpty() && !bm.isEmpty() && am!=bm && !first.isEmpty() && !second.isEmpty() && first!=second) {
        mappings.append(QJsonObject{{"value",first},{"label",a},{"color",am=="open"?"#16803c":"#c62828"},{"meaning",am}});
        mappings.append(QJsonObject{{"value",second},{"label",b},{"color",bm=="open"?"#16803c":"#c62828"},{"meaning",bm}});
    }
    auto result=scene;QJsonArray elements;
    for(const auto &value:scene.value("elements").toArray()) {
        auto element=value.toObject(), binding=element.value("binding").toObject();
        if(binding.value("pointId").toString()==pointId && binding.value("property")=="state") {
            binding["states"]=mappings;element["binding"]=binding;
        }
        elements.append(element);
    }
    result["elements"]=elements;return result;
}
bool validateCollectorScene(const QJsonObject &scene, QString *error) {
    if(!scene.contains("collector"))return true;
    const auto c=scene["collector"].toObject();
    auto base=c;base.remove("generation");
    if(!fields(base,{"schemaVersion","stationName","source","devices","requiredElementIds"})||c["schemaVersion"]!=QJsonValue(1)||!text(c["stationName"],96)
       ||(c["source"]!="sample"&&c["source"]!="configured")||!c["devices"].isArray()||c["devices"].toArray().isEmpty()||c["devices"].toArray().size()>32
       ||!c["requiredElementIds"].isArray()||c["requiredElementIds"].toArray().size()>1280)return fail(error,QStringLiteral("集电线路元数据格式无效"));
    QHash<QString,QJsonObject> elements;for(const auto &v:scene["elements"].toArray())elements.insert(v.toObject()["id"].toString(),v.toObject());
    QSet<QString> keys,groups,anchors,details,required;
    for(const auto &v:c["devices"].toArray()){
        const auto d=v.toObject();const auto key=d["key"].toString(),group=d["groupId"].toString(),anchor=d["anchorId"].toString();
        if(!fields(d,{"key","code","line","branchBox","groupId","anchorId","detailElementIds"})||!isScreenIdentifier(key)||!isScreenIdentifier(group)||!isScreenIdentifier(anchor)
           ||!text(d["code"],32)||!text(d["line"],64)||!text(d["branchBox"],64,true)||!d["detailElementIds"].isArray()||d["detailElementIds"].toArray().size()>32
           ||keys.contains(key)||groups.contains(group)||anchors.contains(anchor)||!elements.contains(anchor)||elements[anchor]["groupId"]!=group)return fail(error,QStringLiteral("集电设备身份或图元关联无效"));
        keys.insert(key);groups.insert(group);anchors.insert(anchor);QJsonArray selected;
        for(const auto &ref:d["detailElementIds"].toArray()){
            const auto name=ref.toString();const auto e=elements.value(name);
            if(!ref.isString()||!isScreenIdentifier(name)||details.contains(name)||name==anchor||e.isEmpty()||e["groupId"]!=group||(e["kind"]!="text"&&e["kind"]!="value")||e.contains("linkScreenId"))return fail(error,QStringLiteral("设备详情图元引用无效"));
            details.insert(name);selected.append(e);
        }
        if(screenPointReferences(QJsonObject{{"elements",selected}}).size()>32)return fail(error,QStringLiteral("设备详情超过32点"));
    }
    if(c.contains("generation")){
        const auto g=c["generation"].toObject();QSet<QString> generated;
        if(!fields(g,{"schemaVersion","templateVersion","rows"})||g["schemaVersion"]!=QJsonValue(1)||g["templateVersion"]!=QJsonValue(1)||!g["rows"].isArray()||g["rows"].toArray().size()!=keys.size())return fail(error,QStringLiteral("生成来源格式无效"));
        const QStringList roles{"isolator","lv1","lv2","out1","out2","voltage","current","activePower","reactivePower"};
        for(const auto &v:g["rows"].toArray()) {const auto r=v.toObject();const auto key=r["key"].toString();
            if(!fields(r,{"key","variant","notApplicable"})||!keys.contains(key)||generated.contains(key)||(r["variant"]!="single"&&r["variant"]!="dual")||!r["notApplicable"].isArray()||r["notApplicable"].toArray().size()>9)return fail(error,QStringLiteral("生成设备或组件来源无效"));generated.insert(key);QSet<QString> skipped;
            for(const auto &role:r["notApplicable"].toArray()){if(!role.isString()||!roles.contains(role.toString())||skipped.contains(role.toString()))return fail(error,QStringLiteral("不适用槽记录无效"));skipped.insert(role.toString());}
        }
    }
    for(const auto &ref:c["requiredElementIds"].toArray()){
        const auto name=ref.toString();if(!ref.isString()||!isScreenIdentifier(name)||required.contains(name)||!elements.value(name).contains("bindingSlot"))return fail(error,QStringLiteral("必需点位槽引用无效"));required.insert(name);
    }
    if(screenPointReferences(collectorRuntimeScene(scene,{})).size()>256)return fail(error,QStringLiteral("集电总览超过256点"));
    return true;
}
bool validateCollectorPointType(const QJsonObject &scene,QStringView pointId,QStringView nodeId,QStringView type,QString *error) {
    if(!scene.contains("collector"))return true;
    for(const auto &v:scene["elements"].toArray()) {
        const auto element=v.toObject();QJsonArray bindings;if(element.contains("binding"))bindings.append(element["binding"]);
        const auto statuses=element["statusBindings"].toObject();for(auto it=statuses.begin();it!=statuses.end();++it)bindings.append(it.value());
        for(const auto &value:bindings){const auto b=value.toObject();if(b["pointId"].toString()!=pointId||b["nodeId"].toString()!=nodeId)continue;
            const bool state=b["property"]=="state";
            if((state&&type!=u"single_point"&&type!=u"double_point"&&type!=u"enumeration")||(!state&&type!=u"analog"&&type!=u"counter"))return fail(error,QStringLiteral("图元绑定与逻辑点类型不符"));
            if(state&&(type==u"single_point"||type==u"double_point")){
                QSet<QString> keys;
                for(const auto &mapping:b["states"].toArray()){
                    const auto m=mapping.toObject();auto key=m["value"].toString();if(type==u"single_point"){if(key=="0")key="false";if(key=="1")key="true";}
                    if(keys.contains(key))return fail(error,QStringLiteral("源值映射重复"));keys.insert(key);
                    if((m["meaning"]=="open"||m["meaning"]=="closed")&&!(type==u"single_point"?QStringList{"false","true"}:QStringList{"off","on"}).contains(key))return fail(error,QStringLiteral("分合映射与源类型不符"));
                }
            }
        }
    }
    return true;
}
bool collectorPublishReady(const QJsonObject &scene, QString *error) {
    if(!scene.contains("collector"))return true;
    if(!validateCollectorScene(scene,error))return false;
    const auto c=scene["collector"].toObject();if(c["source"]=="sample")return fail(error,QStringLiteral("隔离样板不能作为现场画面发布"));
    QHash<QString,QJsonObject> elements;for(const auto &v:scene["elements"].toArray())elements.insert(v.toObject()["id"].toString(),v.toObject());
    for(const auto &v:c["devices"].toArray())if(!elements.value(v.toObject()["anchorId"].toString()).contains("equipmentId"))return fail(error,QStringLiteral("集电设备尚未关联真实设备"));
    for(const auto &ref:c["requiredElementIds"].toArray()){
        const auto binding=elements.value(ref.toString())["binding"].toObject();if(binding.isEmpty())continue;
        if(binding["property"]=="state"){bool open=false,closed=false;for(const auto &v:binding["states"].toArray()){open|=v.toObject()["meaning"]=="open";closed|=v.toObject()["meaning"]=="closed";}if(!open||!closed)return fail(error,QStringLiteral("集电开关分合映射尚未确认"));}
    }
    return true;
}
}
