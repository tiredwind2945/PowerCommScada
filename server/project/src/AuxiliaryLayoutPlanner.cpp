#include "powercommscada/project/EngineeringSetup.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace powercommscada::project {
bool completeAuxiliarySchematic(const EngineeringSnapshot &,const QJsonObject &,const QJsonArray &,EngineeringProjection *,QJsonArray *);
namespace {
QString stableId(const QString &seed,const QString &kind,const QStringList &keys) {
    return kind+"-"+QString::fromLatin1(engineeringDigest({{"seed",seed},{"kind",kind},{"keys",QJsonArray::fromStringList(keys)}}).left(40));
}
QString compact(QString text) {return text.remove(QRegularExpression("\\s+")).replace("KV","kV").replace("kv","kV");}
QString voltage(const QString &text) {return QRegularExpression("(\\d+)kV",QRegularExpression::CaseInsensitiveOption).match(text).captured(1);}
int floorNumber(const QString &text) {
    const auto match=QRegularExpression("([一二三四1-4])(?:层|楼)").match(text);
    return QString("一二三四").contains(match.captured(1))&&!match.captured(1).isEmpty()?QString("一二三四").indexOf(match.captured(1))+1:match.captured(1).toInt();
}
QJsonObject element(QString id,QString kind,double x,double y,double width,double height,QString text={}) {
    return {{"id",id},{"kind",kind},{"x",x},{"y",y},{"width",qMax(1.,width)},{"height",qMax(1.,height)},
        {"rotation",0},{"layer",1},{"templateVersion",1},{"stroke","#617487"},{"fill","none"},{"strokeWidth",0},{"text",text}};
}
struct Floor {QString id,name;QJsonObject scene;QJsonArray rooms;double stagingTop=0;int stagingCount=0;QMap<int,int> counts;};
}

bool completeAuxiliaryLayout(const EngineeringSnapshot &snapshot,const QJsonObject &input,const QJsonArray &documents,
                            EngineeringProjection *projection,QJsonArray *issues) {
    for(const auto &d:documents)for(const auto &p:d.toObject()["pages"].toArray())for(const auto &l:p.toObject()["outlinePlan"].toObject()["layers"].toArray())
        if(l.toObject()["name"]=="pdf:schematic-v2")return completeAuxiliarySchematic(snapshot,input,documents,projection,issues);
    const auto seed=input["auxiliaryDraft"].toObject()["identitySeed"].toString();
    auto id=[&](const QString &kind,const QStringList &keys){return stableId(seed,kind,keys);};
    const auto stationId=id("station",{"site"});
    QMap<QString,QJsonObject> originals;
    for(const auto &record:snapshot.screens) originals[record.screenId]=QJsonDocument::fromJson(record.sceneJson).object();
    QSet<QString> alreadyPlaced;
    for(const auto &scene:originals)for(const auto &v:scene["elements"].toArray())if(!v.toObject()["equipmentId"].toString().isEmpty())alreadyPlaced.insert(v.toObject()["equipmentId"].toString());
    QList<Floor> floors;
    auto fail=[&](QString message){issues->append(QJsonObject{{"code","PDF_OUTLINE_INVALID"},{"message",message},{"target","drawings"}});return false;};
    for(const auto &docValue:documents) {
        const auto doc=docValue.toObject();const auto fileId=doc["fileId"].toString();QJsonObject file;
        for(const auto &v:input["drawings"].toArray())if(v.toObject()["fileId"]==fileId)file=v.toObject();
        for(const auto &pageValue:doc["pages"].toArray()) {
            const auto page=pageValue.toObject();if(!page.contains("outlinePlan"))continue;
            const auto key=fileId+":"+QString::number(page["number"].toInt()),screenId=id("screen",{key});
            auto record=std::find_if(projection->screens.begin(),projection->screens.end(),[&](const auto &r){return r.screenId==screenId;});
            if(record==projection->screens.end()||file.isEmpty()||doc["sourceSha256"]!=file["sha256"])return fail(QStringLiteral("轮廓来源与当前工程原件不一致"));
            auto scene=QJsonDocument::fromJson(record->sceneJson).object();
            const auto sourcePlan=page["outlinePlan"].toObject();const auto bounds=sourcePlan["bounds"].toArray();
            if(bounds.size()!=4||sourcePlan["units"]!="relative")return fail(QStringLiteral("PDF轮廓须使用有界相对坐标"));
            const double spanX=bounds[2].toDouble()-bounds[0].toDouble(),spanY=bounds[3].toDouble()-bounds[1].toDouble();
            if(!std::isfinite(spanX)||!std::isfinite(spanY)||spanX<=0||spanY<=0)return fail(QStringLiteral("PDF轮廓范围为空"));
            const double scale=qMin(1280./spanX,600./spanY),bodyHeight=spanY*scale;
            QJsonObject transform{{"scale",scale},{"offsetX",(1400.-spanX*scale)/2-bounds[0].toDouble()*scale},{"offsetY",48.+bounds[3].toDouble()*scale}};
            QJsonObject background{{"schemaVersion",1},{"sourceFileId",fileId},{"sourceSha256",file["sha256"]},{"sourceName",file["name"]},
                {"stationId",stationId},{"areaId",id("area",{key})},{"unitsConfirmed",true},{"transform",transform},{"plan",sourcePlan}};
            QString error;if(!screens::validateCadBackground(background,&error))return fail(error);
            const auto old=originals.value(screenId);bool keepBackground=false;
            if(old.contains("cadBackground")) {
                const auto previous=old["cadBackground"].toObject();
                if(previous["sourceFileId"]!=fileId||previous["sourceSha256"]!=file["sha256"])return fail(QStringLiteral("原图或人工底图已变化，请先核对后再生成布局"));
                scene=old;keepBackground=true;
            } else {
                for(const auto &v:old["elements"].toArray())if(!v.toObject().contains("equipmentId")&&!QSet<QString>{"image","text"}.contains(v.toObject()["kind"].toString()))
                    return fail(QStringLiteral("此画面有人工背景图元，不能自动替换"));
                scene["cadBackground"]=background;scene["width"]=1400;scene["height"]=qMax(560,int(std::ceil(bodyHeight))+280);
                // Keep the original raster resource for an explicit comparison,
                // while the normal canvas consists of vector geometry only.
                QJsonArray overlays;for(const auto &v:old["elements"].toArray())if(v.toObject().contains("equipmentId"))overlays.append(v);
                const double top=bodyHeight+108.;auto panel=element(id("element",{key,"staging"}),"roundRectangle",40,top-20,1320,135);panel["cornerRadius"]=2;panel["fill"]="#f8fafc";panel["stroke"]="#dce5ee";panel["strokeWidth"]=1;panel["layer"]=0;overlays.prepend(panel);
                overlays.prepend(element(id("element",{key,"staging-label"}),"text",48,top-51,700,24,QStringLiteral("临时布点区 · 待定位设备可拖动到实际位置")));
                scene["elements"]=overlays;if(!old.isEmpty())scene["name"]=old["name"];
            }
            const auto rooms=page["outlineRooms"].toArray();if(rooms.size()>256)return fail(QStringLiteral("房间证据超出预算"));
            for(const auto &v:rooms){const auto room=v.toObject();const auto b=room["bounds"].toArray();if(b.size()!=4||room["text"].toString().isEmpty()||room["text"].toString().size()>128)return fail(QStringLiteral("房间范围证据无效"));for(const auto &n:b)if(!n.isDouble()||!std::isfinite(n.toDouble()))return fail(QStringLiteral("房间范围不是有限坐标"));if(b[0].toDouble()>=b[2].toDouble()||b[1].toDouble()>=b[3].toDouble()||b[0].toDouble()<bounds[0].toDouble()-.1||b[1].toDouble()<bounds[1].toDouble()-.1||b[2].toDouble()>bounds[2].toDouble()+.1||b[3].toDouble()>bounds[3].toDouble()+.1)return fail(QStringLiteral("房间范围超出轮廓"));}
            floors.append({screenId,scene["name"].toString(),scene,keepBackground?QJsonArray{}:rooms,keepBackground?scene["height"].toDouble()-160:bodyHeight+108.});
        }
    }
    if(floors.isEmpty())return fail(QStringLiteral("没有提取到可核验的建筑轮廓，原图参考保留"));
    auto devices=projection->directory.equipment;
    std::sort(devices.begin(),devices.end(),[](const auto &a,const auto &b){return a.equipmentId<b.equipmentId;});
    QMap<QString,int> codes;
    for(const auto &device:devices) {
        if(device.stationId!=stationId||alreadyPlaced.contains(device.equipmentId))continue;
        const auto name=compact(device.name);const auto dv=voltage(name);const int df=floorNumber(name);int chosen=0,roomIndex=-1,best=-100000;
        for(int i=0;i<floors.size();++i) {
            const auto &floor=floors[i];const auto fv=voltage(floor.name);const int ff=floorNumber(floor.name);
            int score=0;if(df&&ff)score+=df==ff?50:-1000;if(!dv.isEmpty()&&!fv.isEmpty())score+=dv==fv?40:-1000;
            int r=-1,length=0;for(int j=0;j<floor.rooms.size();++j){const auto label=compact(floor.rooms[j].toObject()["text"].toString());if(label.size()>1&&name.contains(label)&&label.size()>length){r=j;length=label.size();}}
            score+=length*6;if(device.areaId==floor.scene["cadBackground"].toObject()["areaId"])score+=100;
            if(score>best){best=score;chosen=i;roomIndex=r;}
        }
        auto &floor=floors[chosen];double x=0,y=0;bool inRoom=false;
        if(roomIndex>=0) {
            const auto b=floor.rooms[roomIndex].toObject()["bounds"].toArray();const auto t=floor.scene["cadBackground"].toObject()["transform"].toObject();
            const double s=t["scale"].toDouble(),left=b[0].toDouble()*s+t["offsetX"].toDouble()+25,top=t["offsetY"].toDouble()-b[3].toDouble()*s+38;
            const double w=(b[2].toDouble()-b[0].toDouble())*s-50,h=(b[3].toDouble()-b[1].toDouble())*s-66;
            const int columns=qMax(1,int(w/58)),rows=qMax(0,int(h/44)),n=floor.counts[roomIndex]++;
            if(w>30&&n<columns*rows){x=left+(n%columns+.5)*w/columns-11;y=top+(n/columns+.5)*h/rows-11;inRoom=true;}
        }
        if(!inRoom){const int n=floor.stagingCount++;x=60+(n%21)*60;y=floor.stagingTop+(n/21)*48;floor.scene["height"]=qMax(floor.scene["height"].toInt(),int(y)+65);}
        const auto module=device.category;const QString prefix=QMap<QString,QString>{{"fire","F"},{"security","A"},{"environment","E"},{"lighting","L"},{"water","W"},{"general","G"},{"power","P"},{"monitoring","M"}}.value(module,"D");
        const auto code=prefix+QString::number(++codes[module]).rightJustified(2,'0'),group=id("placement",{device.equipmentId});
        auto marker=element(id("element",{device.equipmentId,"position"}),"ellipse",x,y,22,22,code);marker["stroke"]="#1768e8";marker["strokeWidth"]=2;marker["fill"]="#eaf3ff";
        auto label=element(id("element",{device.equipmentId,"position-label"}),"text",x-15,y+24,62,20,code);
        auto elements=floor.scene["elements"].toArray();for(auto e:{marker,label}){e["groupId"]=group;e["equipmentId"]=device.equipmentId;e["placementStatus"]="provisional";elements.append(e);}floor.scene["elements"]=elements;
    }
    auto baseline=projection->generated["screens"].toObject();
    for(auto &floor:floors) {
        QString error;screens::ScreenSceneRecord record{snapshot.project.projectId,snapshot.revision.revisionId,floor.id,1,QJsonDocument(floor.scene).toJson(QJsonDocument::Compact)};
        if(!screens::validateScreenSceneRecord(record,&error)||!screens::validateScreenEquipmentReferences(floor.scene,projection->directory,&error))return fail(error);
        auto old=std::find_if(projection->screens.begin(),projection->screens.end(),[&](const auto &r){return r.screenId==floor.id;});record.rowVersion=old->rowVersion;*old=record;baseline[floor.id]=floor.scene;
    }
    projection->generated["screens"]=baseline;return true;
}
}
