#include "EngineeringPrivate.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QPointF>
#include <QRectF>
#include <algorithm>
#include <cmath>

namespace powercommscada::business::auxiliary {
using namespace project;
namespace {
QString stable(const QString &seed,const QString &kind,const QStringList &keys) {
    return kind+"-"+QString::fromLatin1(engineeringDigest({{"seed",seed},{"kind",kind},{"keys",QJsonArray::fromStringList(keys)}}).left(40));
}
bool schematic(const QJsonObject &plan) {for(const auto &v:plan["layers"].toArray())if(v.toObject()["name"]=="pdf:schematic-v2")return true;return false;}
bool compactPlan(const QJsonObject &plan) {for(const auto &v:plan["layers"].toArray())if(v.toObject()["name"]=="pdf:compact-v1")return true;return false;}
QString compact(QString s){return s.remove(QRegularExpression("\\s+")).toLower();}
int floorNumber(const QString &s){const auto n=QRegularExpression("([一二三四1-4])(?:层|楼)").match(s).captured(1);return n.isEmpty()?0:QString("一二三四").contains(n)?QString("一二三四").indexOf(n)+1:n.toInt();}
struct Room {QString name;QRectF box;};
struct Floor {QString id;QJsonObject scene;QList<Room> rooms;QList<QPointF> occupied;QList<QRectF> labels;};
QJsonObject marker(QString id,QString kind,double x,double y,double w,double h,QString text) {
    return {{"id",id},{"kind",kind},{"x",x},{"y",y},{"width",w},{"height",h},{"rotation",0},{"layer",1},
        {"templateVersion",1},{"stroke","#617487"},{"fill","none"},{"strokeWidth",0},{"text",text}};
}
}

bool completeAuxiliarySchematic(const EngineeringSnapshot &snapshot,const QJsonObject &input,const QJsonArray &documents,
                                EngineeringProjection *projection,QJsonArray *issues) {
    const auto seed=input["auxiliaryDraft"].toObject()["identitySeed"].toString();
    auto id=[&](QString kind,QStringList keys){return stable(seed,kind,keys);};
    auto fail=[&](QString message){issues->append(QJsonObject{{"code","PDF_OUTLINE_INVALID"},{"message",message},{"target","drawings"}});return false;};
    const auto station=id("station",{"site"});
    const auto baseline=input["generated"].toObject()["screens"].toObject();
    QMap<QString,QJsonObject> originals;QMap<QString,QString> previousFloor;
    for(const auto &r:snapshot.screens){auto scene=QJsonDocument::fromJson(r.sceneJson).object();originals[r.screenId]=scene;
        for(const auto &v:scene["elements"].toArray()){const auto e=v.toObject();if(e.contains("equipmentId"))previousFloor[e["equipmentId"].toString()]=r.screenId;}}
    QList<Floor> floors;QSet<QString> placed;
    for(const auto &dv:documents){const auto doc=dv.toObject();QJsonObject file;
        for(const auto &v:input["drawings"].toArray())if(v.toObject()["fileId"]==doc["fileId"])file=v.toObject();
        if(file.isEmpty()||file["sha256"]!=doc["sourceSha256"])return fail(QStringLiteral("线框示意来源与原件摘要不一致"));
        for(const auto &pv:doc["pages"].toArray()){
            const auto page=pv.toObject(),plan=page["outlinePlan"].toObject();if(!schematic(plan))continue;
            if(plan["bounds"].toArray()!=QJsonArray{0,-560,960,0}||plan["units"]!="relative")return fail(QStringLiteral("线框示意坐标框无效"));
            const auto key=file["fileId"].toString()+":"+QString::number(page["number"].toInt()),screenId=id("screen",{key});
            auto record=std::find_if(projection->screens.begin(),projection->screens.end(),[&](const auto &r){return r.screenId==screenId;});
            if(record==projection->screens.end())return fail(QStringLiteral("线框示意没有对应的工程画面"));
            auto scene=QJsonDocument::fromJson(record->sceneJson).object();const auto old=originals.value(screenId),oldBg=old["cadBackground"].toObject();
            QJsonObject bg{{"schemaVersion",1},{"sourceFileId",file["fileId"]},{"sourceSha256",file["sha256"]},{"sourceName",file["name"]},
                {"stationId",station},{"areaId",id("area",{key})},{"unitsConfirmed",true},{"transform",QJsonObject{{"scale",1},{"offsetX",0},{"offsetY",0}}},{"plan",plan}};
            QString error;if(!screens::validateCadBackground(bg,&error))return fail(error);
            const bool keep=schematic(oldBg["plan"].toObject());
            if(!oldBg.isEmpty()&&(oldBg["sourceFileId"]!=file["fileId"]||oldBg["sourceSha256"]!=file["sha256"]))return fail(QStringLiteral("原图已变化，不能覆盖人工位置"));
            if(keep){
                scene=old;
                if(compactPlan(plan)&&!compactPlan(oldBg["plan"].toObject())){
                    if(baseline[screenId].toObject()["cadBackground"]!=oldBg)return fail(QStringLiteral("当前底图包含人工修改，请先核对后再规整线框"));
                    // Both diagrams share the same coordinate frame. Updating
                    // the derived walls must not move or recreate any marker.
                    scene["cadBackground"]=bg;
                }
            }
            else {
                if(!oldBg.isEmpty()&&baseline[screenId].toObject()["cadBackground"]!=oldBg)return fail(QStringLiteral("当前底图包含人工修改，请先核对后再升级线框"));
                QJsonArray elements;const auto oldBounds=oldBg["plan"].toObject()["bounds"].toArray();const auto t=oldBg["transform"].toObject();
                QMap<QString,QPointF> shifts;
                for(const auto &v:old["elements"].toArray()){
                    auto e=v.toObject();const auto equipment=e["equipmentId"].toString();
                    if(equipment.isEmpty()){
                        if(!oldBg.isEmpty()&&e["id"]!=id("element",{key,"staging"})&&e["id"]!=id("element",{key,"staging-label"}))return fail(QStringLiteral("当前画面有人工背景图元，不能自动删除"));
                        continue;
                    }
                    if(e["placementStatus"]=="provisional")continue;
                    if(oldBounds.size()!=4)return fail(QStringLiteral("原人工位置缺少可核验的底图坐标"));
                    if(!shifts.contains(equipment)){
                        const double s=t["scale"].toDouble(),w=oldBounds[2].toDouble()-oldBounds[0].toDouble(),h=oldBounds[3].toDouble()-oldBounds[1].toDouble();
                        if(s<=0||w<=0||h<=0)return fail(QStringLiteral("原人工位置坐标范围无效"));
                        const double cx=e["x"].toDouble()+e["width"].toDouble()/2,cy=e["y"].toDouble()+e["height"].toDouble()/2;
                        const double x=70+(((cx-t["offsetX"].toDouble())/s)-oldBounds[0].toDouble())/w*820;
                        const double y=488-(((t["offsetY"].toDouble()-cy)/s)-oldBounds[1].toDouble())/h*424;
                        if(x<0||x>960||y<0||y>560)return fail(QStringLiteral("人工位置在建筑范围外，请先核对后再升级线框"));
                        shifts[equipment]=QPointF(x-cx,y-cy);
                    }
                    e["x"]=e["x"].toDouble()+shifts[equipment].x();e["y"]=e["y"].toDouble()+shifts[equipment].y();elements.append(e);
                }
                scene["cadBackground"]=bg;scene["width"]=960;scene["height"]=560;scene["elements"]=elements;
            }
            Floor floor{screenId,scene,{},{},{}};
            if(page["outlineRooms"].toArray().size()>256)return fail(QStringLiteral("房间证据超出预算"));
            for(const auto &v:page["outlineRooms"].toArray()){
                const auto room=v.toObject();const auto b=room["bounds"].toArray();if(b.size()!=4||room["text"].toString().isEmpty())return fail(QStringLiteral("房间范围证据无效"));
                if(room["text"].toString().size()>128)return fail(QStringLiteral("房间名称超出预算"));
                for(const auto &n:b)if(!n.isDouble()||!std::isfinite(n.toDouble()))return fail(QStringLiteral("房间范围证据无效"));
                QRectF box(b[0].toDouble(),-b[3].toDouble(),b[2].toDouble()-b[0].toDouble(),b[3].toDouble()-b[1].toDouble());
                if(!box.isValid()||!QRectF(0,0,960,560).contains(box))return fail(QStringLiteral("房间范围超出示意图"));floor.rooms.append({compact(room["text"].toString()),box});
            }
            for(const auto &v:scene["cadBackground"].toObject()["plan"].toObject()["texts"].toArray()){
                const auto text=v.toObject();const auto lines=text["text"].toString().split('\n');int length=0;for(const auto &line:lines)length=qMax(length,int(line.size()));
                const double width=length*18.;floor.labels.append(QRectF(text["x"].toDouble()-width/2,-text["y"].toDouble()-18,width,lines.size()*22.+6));}
            for(const auto &v:scene["elements"].toArray()){const auto e=v.toObject();if(!e.contains("equipmentId"))continue;placed.insert(e["equipmentId"].toString());if(e["kind"]!="text")floor.occupied.append({e["x"].toDouble()+e["width"].toDouble()/2,e["y"].toDouble()+e["height"].toDouble()/2});}
            floors.append(floor);
        }
    }
    if(floors.isEmpty())return fail(QStringLiteral("没有可核验的房间线框"));
    auto devices=projection->directory.equipment;std::sort(devices.begin(),devices.end(),[](const auto &a,const auto &b){return a.equipmentId<b.equipmentId;});QMap<QString,int> codes;
    for(const auto &device:devices){
        const auto module=device.category;const auto number=++codes[module];if(device.stationId!=station||placed.contains(device.equipmentId))continue;
        int chosen=0,best=-1;const auto name=compact(device.name);
        for(int i=0;i<floors.size();++i){int score=previousFloor.value(device.equipmentId)==floors[i].id?10000:0;
            if(device.areaId==floors[i].scene["cadBackground"].toObject()["areaId"])score+=100;
            for(const auto &room:floors[i].rooms)if(name.contains(room.name))score=qMax(score,int(room.name.size())*5);
            const auto title=compact(floors[i].scene["name"].toString()),dv=QRegularExpression("(\\d+)kv").match(name).captured(1),fv=QRegularExpression("(\\d+)kv").match(title).captured(1);
            if(!dv.isEmpty()&&!fv.isEmpty())score+=dv==fv?40:-1000;const int df=floorNumber(name),ff=floorNumber(title);if(df&&ff)score+=df==ff?50:-1000;
            if(score>best){best=score;chosen=i;}}
        auto &floor=floors[chosen];QList<QRectF> preferred;for(const auto &r:floor.rooms)if(name.contains(r.name)&&r.box.width()>60&&r.box.height()>60)preferred.append(r.box.adjusted(20,20,-20,-20));
        auto choose=[&](bool restricted){QPointF result(480,280);double score=-1;
            for(int yi=0;yi<15;++yi)for(int xi=0;xi<30;++xi){QPointF p(94+xi*26.6,88+yi*26.4);
                if(restricted&&std::none_of(preferred.begin(),preferred.end(),[&](const auto &b){return b.contains(p);}))continue;
                if(std::any_of(floor.labels.begin(),floor.labels.end(),[&](const auto &b){return b.adjusted(-12,-12,12,12).contains(p);}))continue;
                double distance=1e6;for(const auto &q:floor.occupied){const auto delta=p-q;distance=qMin(distance,delta.x()*delta.x()+delta.y()*delta.y());}
                const double value=distance-.0001*((p.x()-480)*(p.x()-480)+(p.y()-280)*(p.y()-280));if(value>score){score=value;result=p;}
            }return qMakePair(result,score);};
        auto position=choose(!preferred.isEmpty());if(position.second<48*48)position=choose(false);
        if(position.second<0)return fail(QStringLiteral("当前画面没有可用的临时位置，请手动分配设备"));
        floor.occupied.append(position.first);
        const auto prefix=QMap<QString,QString>{{"fire","F"},{"security","A"},{"environment","E"},{"lighting","L"},{"water","W"},{"general","G"},{"power","P"},{"monitoring","M"}}.value(module,"D");
        const auto code=prefix+QString::number(number).rightJustified(2,'0'),group=id("placement",{device.equipmentId});
        auto anchor=marker(id("element",{device.equipmentId,"position"}),"ellipse",position.first.x()-11,position.first.y()-11,22,22,code);anchor["stroke"]="#1768e8";anchor["strokeWidth"]=2;anchor["fill"]="#eaf3ff";
        auto label=marker(id("element",{device.equipmentId,"position-label"}),"text",position.first.x()-26,position.first.y()+13,62,20,code);
        auto elements=floor.scene["elements"].toArray();for(auto e:{anchor,label}){e["groupId"]=group;e["equipmentId"]=device.equipmentId;e["placementStatus"]="provisional";elements.append(e);}floor.scene["elements"]=elements;
    }
    auto generated=projection->generated["screens"].toObject();
    for(const auto &floor:floors){QString error;auto record=std::find_if(projection->screens.begin(),projection->screens.end(),[&](const auto &r){return r.screenId==floor.id;});
        const auto bytes=QJsonDocument(floor.scene).toJson(QJsonDocument::Compact);auto candidate=*record;candidate.sceneJson=bytes;
        if(!screens::validateScreenSceneRecord(candidate,&error)||!screens::validateScreenEquipmentReferences(floor.scene,projection->directory,&error))return fail(error);
        record->sceneJson=bytes;generated[floor.id]=floor.scene;
    }
    projection->generated["screens"]=generated;return true;
}
}
