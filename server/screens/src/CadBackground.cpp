#include <QHash>
#include "powercommscada/screens/ScreenScene.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <cmath>

namespace powercommscada::screens {
namespace {
bool fields(const QJsonObject &o,const QSet<QString> &names){if(o.size()!=names.size())return false;for(auto i=o.begin();i!=o.end();++i)if(!names.contains(i.key()))return false;return true;}
bool num(const QJsonValue &v,double bound=1e12){return v.isDouble()&&std::isfinite(v.toDouble())&&std::abs(v.toDouble())<=bound;}
bool text(const QJsonValue &v,int max){if(!v.isString()||v.toString().trimmed().isEmpty()||v.toString().size()>max)return false;for(const auto c:v.toString())if(c.unicode()<32&&c!=QChar('\n')&&c!=QChar('\r')&&c!=QChar('\t'))return false;return true;}
bool id(const QJsonValue &v){return v.isString()&&isScreenIdentifier(v.toString());}
bool fail(QString *e,QString message){if(e)*e=std::move(message);return false;}
}
bool validateCadBackground(const QJsonValue &value,QString *error) {
    const auto bad=[&]{return fail(error,QStringLiteral("CAD 底图来源、范围、几何、单位确认或变换无效"));};
    if(!value.isObject())return bad();const auto o=value.toObject();
    if(!fields(o,{"schemaVersion","sourceFileId","sourceSha256","sourceName","stationId","areaId","unitsConfirmed","transform","plan"})
        ||o["schemaVersion"]!=1||!id(o["sourceFileId"])||!text(o["sourceName"],256)||!id(o["stationId"])
        ||!o["areaId"].isString()||(!o["areaId"].toString().isEmpty()&&!id(o["areaId"]))||o["unitsConfirmed"]!=true
        ||!o["sourceSha256"].isString()||!QRegularExpression(QStringLiteral("^[a-f0-9]{64}$")).match(o["sourceSha256"].toString()).hasMatch()
        ||!o["transform"].isObject()||!o["plan"].isObject())return bad();
    const auto t=o["transform"].toObject();if(!fields(t,{"scale","offsetX","offsetY"})||!num(t["scale"])||t["scale"].toDouble()<=0||!num(t["offsetX"],1e15)||!num(t["offsetY"],1e15))return bad();
    const auto p=o["plan"].toObject();if(!fields(p,{"schemaVersion","units","layers","segments","polygons","texts","bounds","warnings"})
        ||p["schemaVersion"]!=1||!p["units"].isString()||!QSet<QString>{"relative","m","mm"}.contains(p["units"].toString()))return bad();
    for(const auto &key:{"layers","segments","polygons","texts","bounds","warnings"})if(!p[key].isArray())return bad();
    const auto bounds=p["bounds"].toArray();if(bounds.size()!=4)return bad();for(const auto &v:bounds)if(!num(v))return bad();
    if(bounds[0].toDouble()>bounds[2].toDouble()||bounds[1].toDouble()>bounds[3].toDouble())return bad();
    const auto layers=p["layers"].toArray();if(layers.size()>2048)return bad();QSet<QString> names;
    for(const auto &v:layers){if(!v.isObject())return bad();const auto l=v.toObject();const auto count=l["count"].toDouble(-1);
        if(!fields(l,{"name","count"})||!text(l["name"],128)||!l["count"].isDouble()||count<0||count>200000||count!=std::floor(count)||names.contains(l["name"].toString()))return bad();names.insert(l["name"].toString());}
    qsizetype points=0;
    const auto point=[&](const QJsonValue &v){if(!v.isArray())return false;const auto a=v.toArray();if(a.size()!=2||!num(a[0])||!num(a[1])||++points>100000)return false;
        return a[0].toDouble()>=bounds[0].toDouble()&&a[0].toDouble()<=bounds[2].toDouble()&&a[1].toDouble()>=bounds[1].toDouble()&&a[1].toDouble()<=bounds[3].toDouble();};
    const auto segments=p["segments"].toArray(),polygons=p["polygons"].toArray(),texts=p["texts"].toArray();
    if(segments.size()>8000||polygons.size()>1000||texts.size()>2000||(segments.isEmpty()&&polygons.isEmpty()))return bad();
    for(const auto &v:segments){const auto s=v.toObject();if(!v.isObject()||!fields(s,{"a","b","layer"})||!names.contains(s["layer"].toString())||!point(s["a"])||!point(s["b"]))return bad();}
    for(const auto &v:polygons){const auto s=v.toObject();if(!v.isObject()||!fields(s,{"points","layer"})||!names.contains(s["layer"].toString())||!s["points"].isArray())return bad();const auto a=s["points"].toArray();if(a.size()<3||a.size()>2048)return bad();for(const auto &p:a)if(!point(p))return bad();}
    for(const auto &v:texts){const auto s=v.toObject();if(!v.isObject()||!fields(s,{"x","y","text","layer"})||!names.contains(s["layer"].toString())||!text(s["text"],2048)||!point(QJsonArray{s["x"],s["y"]}))return bad();}
    const auto warnings=p["warnings"].toArray();if(warnings.size()>32)return bad();for(const auto &v:warnings)if(!v.isString()||v.toString().size()>4096)return bad();
    return true;
}
bool validateScreenEquipmentReferences(const QJsonObject &scene,const equipment::EquipmentDirectory &directory,QString *error) {
    if(scene["projectId"]!=directory.projectId)return fail(error,QStringLiteral("画面设备目录不属于当前工程"));
    const auto cad=scene["cadBackground"].toObject();
    if(!cad.isEmpty()){
        bool station=false,area=cad["areaId"].toString().isEmpty();for(const auto &s:directory.stations)station|=s.stationId==cad["stationId"].toString();
        for(const auto &a:directory.areas)area|=a.areaId==cad["areaId"].toString()&&a.stationId==cad["stationId"].toString();
        if(!station||!area)return fail(error,QStringLiteral("CAD 底图引用的站点或区域不存在"));
    }
    QHash<QString,QString> collectorGroups;
    for(const auto &v:scene["collector"].toObject()["devices"].toArray()){
        const auto d=v.toObject();for(const auto &e:scene["elements"].toArray())if(e.toObject()["id"]==d["anchorId"]&&e.toObject().contains("equipmentId"))collectorGroups.insert(d["groupId"].toString(),e.toObject()["equipmentId"].toString());
    }
    for(const auto &v:scene["elements"].toArray()){
        auto element=v.toObject();if(!element.contains("equipmentId")&&collectorGroups.contains(element["groupId"].toString()))element["equipmentId"]=collectorGroups.value(element["groupId"].toString());if(!element.contains("equipmentId"))continue;
        const equipment::Equipment *device=nullptr;for(const auto &d:directory.equipment)if(d.equipmentId==element["equipmentId"].toString()){device=&d;break;}
        if(!device)return fail(error,QStringLiteral("定位图元引用的设备不属于当前修订"));
        QSet<QString> points;for(const auto &b:device->pointBindings)points.insert(b.pointId);
        QJsonArray bindings;if(element.contains("binding"))bindings.append(element["binding"]);const auto statuses=element["statusBindings"].toObject();for(const auto &b:statuses)bindings.append(b);
        for(const auto &b:bindings)if(!points.contains(b.toObject()["pointId"].toString()))return fail(error,QStringLiteral("定位图元的点位不属于关联设备"));
    }
    return true;
}
}
