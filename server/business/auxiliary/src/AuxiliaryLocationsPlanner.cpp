#include "EngineeringPrivate.h"
#include "powercommscada/business/auxiliary/LocationDrawingNames.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QLineF>
#include <QMap>
#include <QRectF>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <algorithm>

namespace powercommscada::business::auxiliary {
using namespace project;
namespace {
QString normalized(QString text) {
    static const QRegularExpression whitespace("\\s+");
    return text.normalized(QString::NormalizationForm_KC).remove(whitespace).toUpper();
}
QString stable(const QString &station,const QString &file,int page) {
    return "location-"+QString::fromLatin1(engineeringDigest({{"station",station},{"file",file},{"page",page}}).left(40));
}
QString positionId(const QString &equipmentId,const QString &screenId) {
    return "position-"+QString::fromLatin1(engineeringDigest({{"equipment",equipmentId},{"screen",screenId}}).left(40));
}
QSet<QString> labels(const equipment::Equipment &device) {
    QSet<QString> result;
    const auto name=normalized(device.name),code=normalized(device.code);
    // A generic category/room name, or a bare number, is not an instance label.
    const QRegularExpression instance("[A-Z]+[-_]?[0-9]+|[#＃][0-9]+|[0-9]+号|[0-9]+$");
    if(instance.match(name).hasMatch())result.insert(name);
    if(instance.match(code).hasMatch()&&!QRegularExpression("^[0-9]+$").match(code).hasMatch())result.insert(code);
    auto matches=QRegularExpression("(?<![A-Z0-9])([A-Z]{1,8}[-_]?[0-9]{1,6})(?![A-Z0-9])").globalMatch(name);
    while(matches.hasNext())result.insert(matches.next().captured(1));
    return result;
}

QString roomKey(QString text) {
    static const QRegularExpression number(QStringLiteral("(?<![0-9])([0-9]{1,3})(?:#|号)"));
    static const QRegularExpression switchgear(QStringLiteral("([0-9]+KV)开关室"));
    return normalized(text).replace(number,"#\\1").replace(switchgear,QStringLiteral("\\1配电装置室"))
        .replace(QStringLiteral("消防设备房"),QStringLiteral("消防设备室"))
        .replace(QStringLiteral("电缆夹层"),QStringLiteral("电缆层"));
}

bool isRoomLabel(const QString &text) {
    static const QRegularExpression room(QStringLiteral("^(?:[#A-Z0-9\\p{Han}]{1,21}(?:室|间|房|油坑)|电缆层)$"));
    static const QRegularExpression note(QStringLiteral("安装|说明|图例|设备名称|桥架|敷设|请|根据|引至"));
    return room.match(text).hasMatch() && !note.match(text).hasMatch();
}

struct RoomAnchor { QString screen, label, floor; QPointF source; bool detail; };

int assignDrawingRooms(equipment::EquipmentDirectory &directory,const QMap<QString,RoomAnchor> &assignments,
                       const QHash<QString,QString> &drawingNames) {
    QHash<QString,equipment::Area> areas;
    for(const auto &area:directory.areas)areas.insert(area.areaId,area);
    auto addArea=[&](const QString &id,const QString &station,const QString &parent,const QString &name,equipment::AreaType type){
        equipment::Area area{id,station,parent,type,name,{},QStringLiteral("从 PDF 平面图识别"),int(directory.areas.size())};
        areas.insert(id,area);directory.areas.append(area);
    };
    int assigned=0;
    for(auto &device:directory.equipment){
        const auto room=assignments.constFind(device.equipmentId);
        if(room==assignments.cend()||!device.areaId.isEmpty())continue;
        const auto floorId="floor-"+QString::fromLatin1(engineeringDigest({{"screen",room->screen}}).left(40));
        const auto roomId="room-"+QString::fromLatin1(engineeringDigest({{"floor",floorId},{"name",roomKey(room->label)}}).left(40));
        const bool newFloor=!areas.contains(floorId),newRoom=!areas.contains(roomId);
        if((!newFloor&&(areas[floorId].stationId!=device.stationId||areas[floorId].type!=equipment::AreaType::Floor))
            ||(!newRoom&&(areas[roomId].stationId!=device.stationId||areas[roomId].parentAreaId!=floorId||areas[roomId].type!=equipment::AreaType::Room)))continue;
        if(directory.stations.size()+directory.equipment.size()+directory.areas.size()+newFloor+newRoom>equipment::MaximumEquipmentDirectoryNodes)continue;
        if(newFloor)addArea(floorId,device.stationId,{},drawingNames.value(room->screen),equipment::AreaType::Floor);
        if(newRoom)addArea(roomId,device.stationId,floorId,room->label,equipment::AreaType::Room);
        device.areaId=roomId;++assigned;
    }
    return assigned;
}

QSet<QString> roomHints(const QString &text, const QMap<QString,QList<RoomAnchor>> &rooms) {
    const auto key = roomKey(text);
    static const QRegularExpression prefixFloor(QStringLiteral("(?:层|楼|[1-9][0-9]?F|B[1-9][0-9]?)$"));
    static const QRegularExpression exterior(QStringLiteral("^(?:外|门外|上空|下方)"));
    QSet<QString> result;
    for (auto room = rooms.cbegin(); room != rooms.cend(); ++room) {
        for (qsizetype index = key.indexOf(room.key()); index >= 0; index = key.indexOf(room.key(), index + 1)) {
            const auto prefix = QStringView{key}.first(index);
            if (index && !QStringLiteral("_-/()：:、，,·").contains(prefix.back()) && !prefixFloor.matchView(prefix).hasMatch()) continue;
            if (exterior.matchView(QStringView{key}.sliced(index + room.key().size())).hasMatch()) continue;
            result.insert(room.key());
        }
    }
    return result;
}

struct RoomMatch { QList<RoomAnchor> anchors; bool ambiguous = false; };

RoomMatch matchRoom(const QStringList &names, const QMap<QString,QList<RoomAnchor>> &rooms) {
    QSet<QString> hints, floors;
    for (const auto &name : names) {
        hints.unite(roomHints(name,rooms));
        if (const auto floor = locationFloorHint(name); !floor.isEmpty()) floors.insert(floor);
    }
    if (hints.isEmpty()) return {};
    if (hints.size() != 1 || floors.size() > 1) return {{},true};
    auto candidates = rooms.value(*hints.cbegin());
    if (!floors.isEmpty()) {
        const auto floor = *floors.cbegin();
        candidates.removeIf([&](const auto &a){return a.floor != floor;});
    }
    if (candidates.size() > 1) {
        // A detail sheet can repeat a room already visible on its own overall plan.
        const auto overall = std::find_if(candidates.cbegin(), candidates.cend(), [](const auto &a){return !a.detail;});
        if (overall != candidates.cend() && !overall->floor.isEmpty() &&
            std::all_of(candidates.cbegin(), candidates.cend(), [&](const auto &a){return &a == &*overall || (a.detail && a.floor == overall->floor);}))
            return {{*overall},false};
    }
    return {candidates,candidates.size()>1};
}

QPointF projectPoint(const QJsonObject &transform, const QPointF &source) {
    const double scale = transform["scale"].toDouble();
    return {source.x()*scale+transform["offsetX"].toDouble(), transform["offsetY"].toDouble()-source.y()*scale};
}

QList<QPointF> roomPositions(const RoomAnchor &room, const QJsonObject &scene) {
    const auto background = scene["cadBackground"].toObject(), plan = background["plan"].toObject();
    const auto transform = background["transform"].toObject();
    const auto center = projectPoint(transform,room.source);
    const auto bounds = plan["bounds"].toArray();
    const QRectF outline(projectPoint(transform,{bounds[0].toDouble(),bounds[3].toDouble()}),
                         projectPoint(transform,{bounds[2].toDouble(),bounds[1].toDouble()}));
    const int radius = roomKey(room.label) == QStringLiteral("电缆层") ? 5 : 3;
    const double step = 27, extent = radius*step+11;
    const QRectF search(center-QPointF(extent,extent),center+QPointF(extent,extent));
    QList<QLineF> walls;
    for (const auto &value : plan["segments"].toArray()) {
        const auto wall = value.toObject();
        if (wall["layer"] != "pdf:wall") continue;
        const auto a = wall["a"].toArray(), b = wall["b"].toArray();
        const QLineF line(projectPoint(transform,{a[0].toDouble(),a[1].toDouble()}),
                          projectPoint(transform,{b[0].toDouble(),b[1].toDouble()}));
        if (QRectF(line.p1(),line.p2()).normalized().adjusted(-1,-1,1,1).intersects(search)) walls.append(line);
    }
    QList<QPointF> options;
    for (int ring=1; ring<=radius; ++ring) for (int row=-ring; row<=ring; ++row) for (int col=-ring; col<=ring; ++col) {
        if (qMax(qAbs(row),qAbs(col))!=ring) continue;
        const auto point = center+QPointF(col*step,row*step);
        if (!outline.adjusted(11,11,-11,-11).contains(point)) continue;
        const QLineF path(center,point);
        if (std::none_of(walls.cbegin(),walls.cend(),[&](const auto &wall){
            if (path.intersects(wall) == QLineF::BoundedIntersection) return true;
            const auto vector = wall.p2()-wall.p1();
            const double lengthSquared = QPointF::dotProduct(vector,vector);
            if (!lengthSquared) return false;
            const double t = qBound(0.,QPointF::dotProduct(point-wall.p1(),vector)/lengthSquared,1.);
            return QLineF(point,wall.p1()+t*vector).length()<11;
        })) options.append(point);
    }
    return options;
}
QJsonObject element(const QString &id,const QString &equipment,double x,double y,const QString &code) {
    return {{"id",id},{"kind","ellipse"},{"x",x-11},{"y",y-11},{"width",22},{"height",22},
        {"rotation",0},{"layer",1},{"templateVersion",1},{"stroke","#1768e8"},{"fill","#eaf3ff"},{"strokeWidth",2},
        {"text",code.left(24)},{"equipmentId",equipment},{"placementStatus","automatic"}};
}
}

EngineeringPlan planAuxiliaryLocations(const EngineeringSnapshot &snapshot,const QJsonArray &documents,const QString &stationId,const QJsonArray &selectedPages) {
    EngineeringPlan result;auto &out=result.projection;out.locationsOnly=true;QJsonArray issues,warnings,pages,matches;
    auto fail=[&](const QString &code,const QString &message){issues.append(QJsonObject{{"code",code},{"message",message},{"target","drawings"}});};
    QJsonObject input;QString error;
    if(!decodeEngineeringSetup(snapshot.setup.setupJson,&input,&error)||input["scheme"]!="auxiliary")fail("LOCATION_INPUT_INVALID",QStringLiteral("当前资料不是有效的辅控工程"));
    if(!equipment::decodeEquipmentDirectory(snapshot.directory.directoryJson,&out.directory,&error)
       ||std::none_of(out.directory.stations.cbegin(),out.directory.stations.cend(),[&](const auto &s){return s.stationId==stationId;}))
        fail("LOCATION_STATION_INVALID",QStringLiteral("所选站点不在当前设备目录中"));
    out.channels=snapshot.channels;out.points=snapshot.points;out.screens=snapshot.screens;out.generated=input["generated"].toObject();
    // Preserve the acquisition fingerprint: adding a drawing cannot validate a
    // changed point table or make a pending acquisition plan publishable.
    if(out.generated.isEmpty())out.generated={{"templateVersion",EngineeringTemplateVersion},{"channels",QJsonObject{}},{"points",QJsonObject{}},
        {"equipment",QJsonObject{}},{"screens",QJsonObject{}},{"origins",QJsonObject{}},{"screenKeys",QJsonObject{}},
        {"inputSha256",QString::fromLatin1(engineeringDigest(engineeringEditableSetup(input)))}};
    out.generated["revisionRowVersion"]=QString::number(snapshot.revision.rowVersion+1);
    const auto inputHash=engineeringDigest(engineeringEditableSetup(input));
    if(out.generated.value("locationInputSha256").toString().toLatin1()==inputHash){
        out.generated["inputSha256"]=QString::fromLatin1(inputHash);
        if(out.generated.contains("structureInputSha256"))out.generated["structureInputSha256"]=QString::fromLatin1(engineeringStructureDigest(input));
    }
    out.generated.remove("locationInputSha256");
    auto baseline=out.generated["screens"].toObject();
    QMap<QString,QJsonObject> files;for(const auto &v:input["drawings"].toArray())files[v.toObject()["fileId"].toString()]=v.toObject();
    QMap<QString,int> sceneIndices;QHash<QString,QString> existingNames;QSet<QString> placed,duplicatePlacements;QJsonArray before;
    for(int i=0;i<out.screens.size();++i){const auto &s=out.screens[i];sceneIndices[s.screenId]=i;const auto scene=QJsonDocument::fromJson(s.sceneJson).object();
        existingNames.insert(s.screenId,scene["name"].toString());
        before.append(QJsonObject{{"id",s.screenId},{"version",QString::number(s.rowVersion)},{"sha256",QString::fromLatin1(QCryptographicHash::hash(s.sceneJson,QCryptographicHash::Sha256).toHex())}});
        QSet<QString> onScene;
        for(const auto &v:scene["elements"].toArray())if(const auto id=v.toObject()["equipmentId"].toString();!id.isEmpty())onScene.insert(id);
        duplicatePlacements.unite(onScene & placed);placed.unite(onScene);}
    QSet<QString> requestedPages;
    for(const auto &value:selectedPages){const auto page=value.toObject();requestedPages.insert(stable(stationId,page["fileId"].toString(),page["page"].toInt()));}
    QList<LocationDrawingTitle> drawingTitles;
    for(const auto &value:documents) {
        const auto doc=value.toObject();
        const auto file=files.value(doc["fileId"].toString());
        if(file["format"]!="pdf"||file["sha256"]!=doc["sourceSha256"])continue;
        const auto docPages=doc["pages"].toArray();
        const auto outlineCount=std::count_if(docPages.cbegin(),docPages.cend(),[](const auto &p){
            return !p.toObject().value("sourceOutlinePlan").toObject().isEmpty();
        });
        const auto originalName=file["name"].toString();
        for(const auto &value:docPages) {
            const auto page=value.toObject();
            if(page["sourceOutlinePlan"].toObject().isEmpty())continue;
            const int number=page["number"].toInt();
            if(number<1||number>64)continue;
            const auto id=stable(stationId,file["fileId"].toString(),number);
            auto savedName=existingNames.value(id);
            auto formerName=page["title"].toString();
            if(formerName.isEmpty())formerName=originalName.chopped(4);
            if(doc["pageCount"].toInt()>1)formerName+=QStringLiteral(" · 第%1页").arg(number);
            if(savedName==formerName.left(128)&&baseline[id].toObject()["name"].toString()==savedName)savedName.clear();
            QStringList pageTitles{page["title"].toString()};
            for(const auto &value:page["detectedTitles"].toArray())pageTitles.append(value.toString());
            drawingTitles.append({id,stationId,outlineCount==1?originalName:QString{},pageTitles,savedName});
        }
    }
    const auto drawingNames=locationDrawingNames(drawingTitles);
    for(auto &title:drawingTitles)title.savedName.clear();
    const auto sourceDrawingNames=locationDrawingNames(drawingTitles);
    struct Anchor {QString screen,text;double x,y;};QMap<QString,QList<Anchor>> anchors;QSet<QString> seenPages;
    QMap<QString,QList<RoomAnchor>> roomAnchors;
    struct DrawingPlacement {QJsonObject scene;QJsonArray elements;QList<QPointF> occupied;QMap<QString,QList<QPointF>> roomOptions;};
    QMap<QString,DrawingPlacement> placement;
    for(const auto &dv:documents){const auto doc=dv.toObject(),file=files.value(doc["fileId"].toString());
        if(file.isEmpty()||file["format"]!="pdf"||file["sha256"]!=doc["sourceSha256"]){fail("LOCATION_SOURCE_INVALID",QStringLiteral("图纸摘要与已保存原件不一致"));continue;}
        for(const auto &pv:doc["pages"].toArray()){
            const auto page=pv.toObject();const auto plan=page["sourceOutlinePlan"].toObject();if(plan.isEmpty())continue;
            const int number=page["number"].toInt();const auto screenId=stable(stationId,file["fileId"].toString(),number);
            const bool selected=requestedPages.isEmpty()||requestedPages.contains(screenId);
            if(number<1||number>64||seenPages.contains(screenId)){if(selected)fail("LOCATION_PAGE_INVALID",QStringLiteral("图纸页码重复或越界"));continue;}
            const auto b=plan["bounds"].toArray();if(b.size()!=4||plan["units"]!="relative"){if(selected)fail("LOCATION_GEOMETRY_INVALID",QStringLiteral("图纸轮廓坐标无效"));continue;}
            const double w=b[2].toDouble()-b[0].toDouble(),h=b[3].toDouble()-b[1].toDouble();
            if(!std::isfinite(w)||!std::isfinite(h)||w<=0||h<=0){if(selected)fail("LOCATION_GEOMETRY_INVALID",QStringLiteral("图纸轮廓为空"));continue;}
            const auto sourceName=sourceDrawingNames.value(screenId);
            const auto floor=locationFloorHint(sourceName);
            const bool detail=sourceName.contains(QStringLiteral(" · SF6"));
            QList<QPair<QString,QPointF>> eligibleWords;
            for(const auto &wv:page["words"].toArray()){
                const auto word=wv.toObject();const auto box=word["bbox"].toArray();
                if(box.size()!=4||!word["anchorEligible"].toBool())continue;
                if(!std::all_of(box.cbegin(),box.cend(),[](const auto &v){return v.isDouble()&&std::isfinite(v.toDouble());}))continue;
                const QPointF point((box[0].toDouble()+box[2].toDouble())/2,-(box[1].toDouble()+box[3].toDouble())/2);
                if(point.x()<b[0].toDouble()||point.x()>b[2].toDouble()||point.y()<b[1].toDouble()||point.y()>b[3].toDouble())continue;
                const auto label=word["text"].toString();
                if(label.isEmpty()||label.size()>128)continue;
                if(selected)eligibleWords.append({label,point});
                const auto key=roomKey(label);
                if(!isRoomLabel(key))continue;
                auto &rooms=roomAnchors[key];
                if(std::none_of(rooms.cbegin(),rooms.cend(),[&](const auto &a){return a.screen==screenId && QLineF(a.source,point).length()<6;}))
                    rooms.append({screenId,label,floor,point,detail});
            }
            if(!selected)continue;
            seenPages.insert(screenId);
            const double scale=qMin(1304./w,804./h);const int height=qMax(400,int(std::ceil(h*scale))+96);
            QJsonObject transform{{"scale",scale},{"offsetX",(1400-w*scale)/2-b[0].toDouble()*scale},{"offsetY",48+b[3].toDouble()*scale}};
            QJsonObject bg{{"schemaVersion",1},{"sourceFileId",file["fileId"]},{"sourceSha256",file["sha256"]},{"sourceName",file["name"]},
                {"stationId",stationId},{"areaId",""},{"unitsConfirmed",true},{"transform",transform},{"plan",plan}};
            if(!screens::validateCadBackground(bg,&error)){fail("LOCATION_GEOMETRY_INVALID",error);continue;}
            QJsonObject scene{{"schemaVersion",1},{"projectId",snapshot.project.projectId},{"screenId",screenId},{"name",drawingNames.value(screenId)},
                {"width",1400},{"height",height},{"background","#f8fafc"},{"gridSize",10},{"elements",QJsonArray{}},{"resources",QJsonArray{}},{"cadBackground",bg}};
            const auto image=QByteArray::fromBase64(page["imageBase64"].toString().toLatin1());
            if(!image.isEmpty()){
                if(image.size()>750000||QCryptographicHash::hash(image,QCryptographicHash::Sha256).toHex()!=page["imageSha256"].toString().toLatin1()){
                    fail("LOCATION_PREVIEW_INVALID",QStringLiteral("原图对照摘要无法核验"));continue;}
                scene["resources"]=QJsonArray{QJsonObject{{"id",screenId+"-ref"},{"mediaType","image/jpeg"},{"sha256",page["imageSha256"]},{"dataBase64",page["imageBase64"]}}};
            }
            if(sceneIndices.contains(screenId)){
                scene=QJsonDocument::fromJson(out.screens[sceneIndices[screenId]].sceneJson).object();const auto old=scene["cadBackground"].toObject();
                if(old["sourceSha256"]!=bg["sourceSha256"]||old["sourceFileId"]!=bg["sourceFileId"]||old["stationId"]!=stationId
                    ||old!=baseline[screenId].toObject()["cadBackground"]){fail("LOCATION_BACKGROUND_CHANGED",QStringLiteral("原件或底图已变化，保留原位置；请先核对后再生成"));continue;}
                scene["name"]=drawingNames.value(screenId);
                transform=old["transform"].toObject();
            }else{sceneIndices[screenId]=out.screens.size();out.screens.append({snapshot.project.projectId,snapshot.revision.revisionId,screenId,1,{}});}
            auto &drawing=placement[screenId];
            drawing.scene=scene;drawing.elements=scene["elements"].toArray();
            for(const auto &v:drawing.elements){const auto marker=v.toObject();if(!marker["equipmentId"].toString().isEmpty())
                drawing.occupied.append({marker["x"].toDouble()+marker["width"].toDouble()/2,marker["y"].toDouble()+marker["height"].toDouble()/2});}
            pages.append(QJsonObject{{"fileId",file["fileId"]},{"page",number},{"screenId",screenId},{"name",scene["name"]},{"textMethod",page["textMethod"]}});
            if(page["textMethod"]=="unavailable")warnings.append(QJsonObject{{"code","LOCATION_OCR_UNAVAILABLE"},{"message",QStringLiteral("转曲文字未识别，当前环境未安装本地OCR；已提取建筑轮廓")},{"fileId",file["fileId"]}});
            for(const auto &[label,source]:eligibleWords){
                const auto point=projectPoint(transform,source);
                anchors[normalized(label)].append({screenId,label,point.x(),point.y()});
            }
        }
    }
    QMap<QString,QSet<QString>> owners;for(const auto &d:out.directory.equipment)if(d.stationId==stationId)for(const auto &label:labels(d))owners[label].insert(d.equipmentId);
    int matched=0,preserved=0,pending=0,positionsConfirmed=0;
    QMap<QString,RoomAnchor> roomAssignments;
    for(auto drawing=placement.begin();drawing!=placement.end();++drawing){
        for(qsizetype index=0;index<drawing->elements.size();++index){
            auto marker=drawing->elements[index].toObject();const auto device=marker["equipmentId"].toString();
            if(device.isEmpty()||duplicatePlacements.contains(device)||marker["kind"]!="ellipse"||marker["id"].toString()!=positionId(device,drawing.key()))continue;
            // Existing PDF matches already carry their source-bound marker ID.
            if(marker["placementStatus"]=="provisional"){
                marker["placementStatus"]="automatic";drawing->elements[index]=marker;++positionsConfirmed;
            }
            const auto sources=roomAnchors.value(roomKey(marker["text"].toString()));
            const auto matchesScreen=[&](const auto &room){return room.screen==drawing.key();};
            if(std::count_if(sources.cbegin(),sources.cend(),matchesScreen)==1)
                roomAssignments.insert(device,*std::find_if(sources.cbegin(),sources.cend(),matchesScreen));
        }
    }
    auto place=[&](QJsonObject &row,const QString &screen,const QPointF &point,const QString &text,const QString &method){
        const auto equipmentId=row["equipmentId"].toString();
        auto &drawing=placement[screen];
        drawing.elements.append(element(positionId(equipmentId,screen),equipmentId,point.x(),point.y(),text));
        drawing.occupied.append(point);
        row["status"]="matched";row["screenId"]=screen;row["label"]=text;row["matchMethod"]=method;++matched;
    };
    QHash<QString,QString> pointNames,areaNames;
    for(const auto &point:snapshot.points)pointNames.insert(point.pointId,point.name);
    for(const auto &area:out.directory.areas)if(area.stationId==stationId&&area.type==equipment::AreaType::Room)areaNames.insert(area.areaId,area.name);
    QList<QPair<const equipment::Equipment*,qsizetype>> roomReview;
    for(const auto &d:out.directory.equipment){if(d.stationId!=stationId)continue;
        QJsonObject row{{"equipmentId",d.equipmentId},{"name",d.name},{"pointCount",d.pointBindings.size()}};
        if(placed.contains(d.equipmentId)){row["status"]="preserved";++preserved;matches.append(row);continue;}
        QList<Anchor> candidates;bool ambiguous=false;
        for(const auto &label:labels(d)){if(anchors[label].isEmpty())continue;if(owners[label].size()!=1||anchors[label].size()!=1){ambiguous=true;continue;}
            const auto &a=anchors[label].first();if(std::none_of(candidates.cbegin(),candidates.cend(),[&](const auto &b){return a.screen==b.screen&&std::hypot(a.x-b.x,a.y-b.y)<1;}))candidates.append(a);}
        if(!ambiguous&&candidates.size()==1){const auto &a=candidates.first();place(row,a.screen,{a.x,a.y},a.text,"label");}
        else{row["status"]=(ambiguous||candidates.size()>1)?"ambiguous":"unmatched";++pending;roomReview.append({&d,matches.size()});}
        matches.append(row);
    }
    for(const auto &[device,index]:roomReview){
        if(roomAnchors.isEmpty())break;
        QStringList names;
        const auto assignedRoom=areaNames.value(device->areaId);
        if(!assignedRoom.isEmpty())names.append(assignedRoom);
        else {
            names.append(device->name);
            for(const auto &binding:device->pointBindings){
                if(pointNames.contains(binding.pointId))names.append(pointNames.value(binding.pointId));
                if(!binding.reportedName.isEmpty())names.append(binding.reportedName);
            }
            names.removeDuplicates();
        }
        const auto match=matchRoom(names,roomAnchors);
        auto row=matches[index].toObject();
        if(match.ambiguous){row["status"]="ambiguous";matches[index]=row;continue;}
        if(match.anchors.isEmpty())continue;
        const auto &room=match.anchors.first();
        auto drawing=placement.find(room.screen);
        if(drawing==placement.end()||drawing->elements.size()>=screens::MaximumScreenElements)continue;
        const auto key=roomKey(room.label);
        if(!drawing->roomOptions.contains(key))drawing->roomOptions.insert(key,roomPositions(room,drawing->scene));
        const auto &options=drawing->roomOptions[key];
        const auto available=std::find_if(options.cbegin(),options.cend(),[&](const auto &p){
            return std::none_of(drawing->occupied.cbegin(),drawing->occupied.cend(),[&](const auto &marker){return QLineF(p,marker).length()<25;});});
        if(available==options.cend())continue;
        place(row,room.screen,*available,room.label,"room");--pending;matches[index]=row;
        roomAssignments.insert(device->equipmentId,room);
    }
    const int roomsAssigned=assignDrawingRooms(out.directory,roomAssignments,drawingNames);
    out.locationRoomsChanged=roomsAssigned>0;
    QString roomDirectoryHash;
    if(out.locationRoomsChanged){
        const auto directory=equipment::encodeEquipmentDirectory(out.directory);
        if(directory.isEmpty())fail("LOCATION_ROOM_DIRECTORY_INVALID",QStringLiteral("图纸匹配的房间超出设备目录容量"));
        else roomDirectoryHash=QString::fromLatin1(QCryptographicHash::hash(directory,QCryptographicHash::Sha256).toHex());
    }
    for(auto it=placement.begin();it!=placement.end();++it){
        it->scene["elements"]=it->elements;
        out.screens[sceneIndices[it.key()]].sceneJson=QJsonDocument(it->scene).toJson(QJsonDocument::Compact);
    }
    qsizetype bytes=0;QJsonArray digests;
    for(const auto &s:out.screens){bytes+=s.sceneJson.size();auto scene=QJsonDocument::fromJson(s.sceneJson).object();
        if(!screens::validateScreenSceneRecord(s,&error)||!screens::validateScreenEquipmentReferences(scene,out.directory,&error))fail("LOCATION_SCENE_INVALID",error);
        if(seenPages.contains(s.screenId))baseline[s.screenId]=scene;
        digests.append(QString::fromLatin1(QCryptographicHash::hash(s.sceneJson,QCryptographicHash::Sha256).toHex()));}
    if(out.screens.size()>screens::MaximumRevisionScreens||bytes>screens::MaximumScreenListBytes)fail("LOCATION_BUDGET",QStringLiteral("平面图数量或总容量超过预算"));
    if(pages.isEmpty())fail("LOCATION_OUTLINE_MISSING",QStringLiteral("未找到可提取的建筑轮廓，原件保留；请提供包含建筑墙线的平面图"));
    if(!requestedPages.isEmpty()&&requestedPages!=seenPages)fail("LOCATION_SELECTION_CHANGED",QStringLiteral("所选平面已变化或不再包含有效轮廓，请重新预览"));
    // The preview is the exact proposed vector scene, without the larger source
    // image resource. Generation still rechecks the signed plan and snapshot.
    for(int i=0;i<pages.size();++i){auto page=pages[i].toObject();auto preview=QJsonDocument::fromJson(out.screens[sceneIndices[page["screenId"].toString()]].sceneJson).object();preview["resources"]=QJsonArray{};page["preview"]=preview;pages[i]=page;}
    out.generated["screens"]=baseline;
    result.sha256=engineeringDigest({{"version",1},{"stage","locations"},{"stationId",stationId},{"selectedPages",selectedPages},{"input",QString::fromLatin1(engineeringDigest(input))},
        {"revision",QString::number(snapshot.revision.rowVersion)},{"setup",QString::number(snapshot.setup.rowVersion)},{"directory",QString::fromLatin1(QCryptographicHash::hash(snapshot.directory.directoryJson,QCryptographicHash::Sha256).toHex())},{"roomDirectory",roomDirectoryHash},{"before",before},{"after",digests},{"matches",matches}});
    result.ready=issues.isEmpty();
    result.report={{"schemaVersion","1"},{"projectId",snapshot.project.projectId},{"revisionId",snapshot.revision.revisionId},
        {"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},{"setupRowVersion",QString::number(snapshot.setup.rowVersion)},
        {"planSha256",QString::fromLatin1(result.sha256)},{"ready",result.ready},{"issues",issues},{"issueCount",issues.size()},{"warnings",warnings},
        {"files",QJsonArray{}},{"candidates",QJsonArray{}},{"channels",QJsonArray{}},{"generationKind","auxiliary_locations"},
        {"locationAnalysis",QJsonObject{{"stationId",stationId},{"pages",pages},{"equipment",matches},{"matched",matched},{"preserved",preserved},{"pending",pending},{"roomsAssigned",roomsAssigned},{"positionsConfirmed",positionsConfirmed}}}};
    return result;
}
}
