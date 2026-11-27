#include "EngineeringPrivate.h"
#include "powercommscada/business/auxiliary/LocationDrawingNames.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <algorithm>

namespace powercommscada::business::auxiliary {
using namespace project;
namespace {
QString normalized(QString text) {return text.normalized(QString::NormalizationForm_KC).remove(QRegularExpression("\\s+")).toUpper();}
QString stable(const QString &station,const QString &file,int page) {
    return "location-"+QString::fromLatin1(engineeringDigest({{"station",station},{"file",file},{"page",page}}).left(40));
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
QJsonObject element(const QString &id,const QString &equipment,double x,double y,const QString &code) {
    return {{"id",id},{"kind","ellipse"},{"x",x-11},{"y",y-11},{"width",22},{"height",22},
        {"rotation",0},{"layer",1},{"templateVersion",1},{"stroke","#1768e8"},{"fill","#eaf3ff"},{"strokeWidth",2},
        {"text",code.left(24)},{"equipmentId",equipment},{"placementStatus","provisional"}};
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
    QMap<QString,int> sceneIndices;QHash<QString,QString> existingNames;QSet<QString> placed;QJsonArray before;
    for(int i=0;i<out.screens.size();++i){const auto &s=out.screens[i];sceneIndices[s.screenId]=i;const auto scene=QJsonDocument::fromJson(s.sceneJson).object();
        existingNames.insert(s.screenId,scene["name"].toString());
        before.append(QJsonObject{{"id",s.screenId},{"version",QString::number(s.rowVersion)},{"sha256",QString::fromLatin1(QCryptographicHash::hash(s.sceneJson,QCryptographicHash::Sha256).toHex())}});
        for(const auto &v:scene["elements"].toArray())if(!v.toObject()["equipmentId"].toString().isEmpty())placed.insert(v.toObject()["equipmentId"].toString());}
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
    struct Anchor {QString screen,text;double x,y;};QMap<QString,QList<Anchor>> anchors;QSet<QString> seenPages;
    for(const auto &dv:documents){const auto doc=dv.toObject(),file=files.value(doc["fileId"].toString());
        if(file.isEmpty()||file["format"]!="pdf"||file["sha256"]!=doc["sourceSha256"]){fail("LOCATION_SOURCE_INVALID",QStringLiteral("图纸摘要与已保存原件不一致"));continue;}
        for(const auto &pv:doc["pages"].toArray()){
            const auto page=pv.toObject();const auto plan=page["sourceOutlinePlan"].toObject();if(plan.isEmpty())continue;
            const int number=page["number"].toInt();const auto screenId=stable(stationId,file["fileId"].toString(),number);
            if(!requestedPages.isEmpty()&&!requestedPages.contains(screenId))continue;
            if(number<1||number>64||seenPages.contains(screenId)){fail("LOCATION_PAGE_INVALID",QStringLiteral("图纸页码重复或越界"));continue;}seenPages.insert(screenId);
            const auto b=plan["bounds"].toArray();if(b.size()!=4||plan["units"]!="relative"){fail("LOCATION_GEOMETRY_INVALID",QStringLiteral("图纸轮廓坐标无效"));continue;}
            const double w=b[2].toDouble()-b[0].toDouble(),h=b[3].toDouble()-b[1].toDouble();
            if(!std::isfinite(w)||!std::isfinite(h)||w<=0||h<=0){fail("LOCATION_GEOMETRY_INVALID",QStringLiteral("图纸轮廓为空"));continue;}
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
            out.screens[sceneIndices[screenId]].sceneJson=QJsonDocument(scene).toJson(QJsonDocument::Compact);
            pages.append(QJsonObject{{"fileId",file["fileId"]},{"page",number},{"screenId",screenId},{"name",scene["name"]},{"textMethod",page["textMethod"]}});
            if(page["textMethod"]=="unavailable")warnings.append(QJsonObject{{"code","LOCATION_OCR_UNAVAILABLE"},{"message",QStringLiteral("转曲文字未识别，当前环境未安装本地OCR；已提取建筑轮廓")},{"fileId",file["fileId"]}});
            for(const auto &wv:page["words"].toArray()){
                const auto word=wv.toObject();const auto box=word["bbox"].toArray();if(box.size()!=4||!word["anchorEligible"].toBool())continue;
                bool finite=true;for(const auto &v:box)finite&=v.isDouble()&&std::isfinite(v.toDouble());if(!finite)continue;
                const double x=(box[0].toDouble()+box[2].toDouble())/2,y=-(box[1].toDouble()+box[3].toDouble())/2;
                if(x<b[0].toDouble()||x>b[2].toDouble()||y<b[1].toDouble()||y>b[3].toDouble())continue;
                const auto label=normalized(word["text"].toString());if(label.isEmpty()||label.size()>128)continue;
                anchors[label].append({screenId,word["text"].toString(),x*transform["scale"].toDouble()+transform["offsetX"].toDouble(),transform["offsetY"].toDouble()-y*transform["scale"].toDouble()});
            }
        }
    }
    QMap<QString,QSet<QString>> owners;for(const auto &d:out.directory.equipment)if(d.stationId==stationId)for(const auto &label:labels(d))owners[label].insert(d.equipmentId);
    int matched=0,preserved=0,pending=0;
    for(const auto &d:out.directory.equipment){if(d.stationId!=stationId)continue;
        QJsonObject row{{"equipmentId",d.equipmentId},{"name",d.name},{"pointCount",d.pointBindings.size()}};
        if(placed.contains(d.equipmentId)){row["status"]="preserved";++preserved;matches.append(row);continue;}
        QList<Anchor> candidates;bool ambiguous=false;
        for(const auto &label:labels(d)){if(anchors[label].isEmpty())continue;if(owners[label].size()!=1||anchors[label].size()!=1){ambiguous=true;continue;}
            const auto &a=anchors[label].first();if(std::none_of(candidates.cbegin(),candidates.cend(),[&](const auto &b){return a.screen==b.screen&&std::hypot(a.x-b.x,a.y-b.y)<1;}))candidates.append(a);}
        if(!ambiguous&&candidates.size()==1){const auto &a=candidates.first();auto &record=out.screens[sceneIndices[a.screen]];auto scene=QJsonDocument::fromJson(record.sceneJson).object();auto elements=scene["elements"].toArray();
            elements.append(element("position-"+QString::fromLatin1(engineeringDigest({{"equipment",d.equipmentId},{"screen",a.screen}}).left(40)),d.equipmentId,a.x,a.y,a.text));
            scene["elements"]=elements;record.sceneJson=QJsonDocument(scene).toJson(QJsonDocument::Compact);row["status"]="matched";row["screenId"]=a.screen;row["label"]=a.text;++matched;
        }else{row["status"]=(ambiguous||candidates.size()>1)?"ambiguous":"unmatched";++pending;}
        matches.append(row);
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
        {"revision",QString::number(snapshot.revision.rowVersion)},{"setup",QString::number(snapshot.setup.rowVersion)},{"directory",QString::fromLatin1(QCryptographicHash::hash(snapshot.directory.directoryJson,QCryptographicHash::Sha256).toHex())},{"before",before},{"after",digests},{"matches",matches}});
    result.ready=issues.isEmpty();
    result.report={{"schemaVersion","1"},{"projectId",snapshot.project.projectId},{"revisionId",snapshot.revision.revisionId},
        {"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},{"setupRowVersion",QString::number(snapshot.setup.rowVersion)},
        {"planSha256",QString::fromLatin1(result.sha256)},{"ready",result.ready},{"issues",issues},{"issueCount",issues.size()},{"warnings",warnings},
        {"files",QJsonArray{}},{"candidates",QJsonArray{}},{"channels",QJsonArray{}},{"generationKind","auxiliary_locations"},
        {"locationAnalysis",QJsonObject{{"stationId",stationId},{"pages",pages},{"equipment",matches},{"matched",matched},{"preserved",preserved},{"pending",pending}}}};
    return result;
}
}
