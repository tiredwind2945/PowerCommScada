#include "EngineeringPrivate.h"
#include "powercommscada/project/PointNameRecognition.h"
#include "powercommscada/project/EngineeringAutomaticPointTable.h"
#include "powercomm/pointtable/PointTableImport.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace powercommscada::business::auxiliary {
using namespace project;
namespace {
using Import=powercomm::pointtable::PointTableImport;
QString normalized(QString text){return text.remove(QRegularExpression("\\s+")).replace("KV","kV").replace("kv","kV").replace("：",":");}
QString identity(const QString &seed,const QString &kind,const QStringList &parts){QJsonArray keys;for(const auto &p:parts)keys.append(p);return kind+"-"+QString::fromLatin1(engineeringDigest({{"seed",seed},{"kind",kind},{"keys",keys}}).left(40));}
QJsonArray semantics(const QString &sheet,const QJsonObject &recognition){
 if(sheet.contains("遥信"))return {"single_point","double_point","enumeration"};
 const auto signal=recognition["signal"].toObject();const auto hint=signal["typeHint"].toString();
 if(signal["status"]=="matched"){
  if(hint=="analog")return {"analog"};
  if(hint=="counter")return {"counter","analog"};
  if(hint=="enumeration"||hint=="discrete")return {"enumeration","single_point","double_point","analog"};
 }
 return {"single_point","double_point","enumeration","analog","counter","text"};
}
QJsonObject sceneElement(QString id,QString kind,int x,int y,int w,int h,QString text={}){return {{"id",id},{"kind",kind},{"x",x},{"y",y},{"width",w},{"height",h},{"rotation",0},{"layer",1},{"templateVersion",1},{"stroke","#33465f"},{"fill","none"},{"strokeWidth",0},{"text",text}};}
}
EngineeringPlan planAuxiliaryStructure(const EngineeringSnapshot &snapshot,const QJsonArray &pdfDocuments,const QStringList &nodes,bool regenerateLayout){
 EngineeringPlan plan;QJsonObject input;QString validation;QJsonArray issues,warnings,records,files,publicationIssues,pageEvidence;int rowCount=0,outputCount=0,reservedCount=0,inputSlotCount=0,automaticRows=0,reviewRows=0,preservedRows=0;
 auto issue=[&](QString code,QString message,QString file={},int row=0){issues.append(QJsonObject{{"code",code},{"message",message},{"target","sources"},{"channelId",""},{"fileId",file},{"row",row},{"field",""},{"resolutionKey",""}});};
 auto pending=[&](QString code,QString message){publicationIssues.append(QJsonObject{{"code",code},{"message",message}});};
 if(!decodeEngineeringSetup(snapshot.setup.setupJson,&input,&validation)||!input.contains("auxiliaryDraft")||input.value("scheme")!="auxiliary")issue("AUXILIARY_INPUT_INVALID",QStringLiteral("辅控资料输入无法核验"));
 const auto options=input.value("auxiliaryDraft").toObject();const auto seed=options.value("identitySeed").toString(),projectId=snapshot.project.projectId,revisionId=snapshot.revision.revisionId;
 auto id=[&](QString kind,QStringList keys){return identity(seed,kind,keys);};
 const auto stationId=id("station",{"site"});QJsonArray stations{QJsonObject{{"stationId",stationId},{"name",options.value("stationName")},{"code","site"},{"description",QStringLiteral("由点表与PDF资料建立的待确认辅控工程")}}},areas,devices;
 QJsonObject groups;QMap<QString,QString> groupIds,groupLabels;QSet<QString> modules;
 // Slot identity, not the current naming rules, owns an already generated group.
 QMap<QString,QJsonObject> priorSlotOwners;
 const auto priorEquipment=input["generated"].toObject()["equipment"].toObject();
 for(auto it=priorEquipment.begin();it!=priorEquipment.end();++it)for(const auto &slot:it.value().toObject()["slots"].toArray())priorSlotOwners[slot.toObject()["slotId"].toString()]=it.value().toObject();
 for(const auto &sourceValue:input.value("sources").toArray()){
  const auto source=sourceValue.toObject();const auto channelId=source.value("channelId").toString();
  if(source.value("files").toArray().isEmpty())issue("POINT_TABLE_REQUIRED",QStringLiteral("来源缺少点表"));
  if(source.value("remoteAddress").toString().isEmpty())pending("SOURCE_ADDRESS_REQUIRED",source.value("name").toString()+QStringLiteral("：装置地址待补充"));
  if(source.value("nodeId").toString().isEmpty()&&nodes.size()!=1)pending("SOURCE_NODE_REQUIRED",source.value("name").toString()+QStringLiteral("：发布前确认采集节点"));
  else if(!source.value("nodeId").toString().isEmpty()&&!nodes.contains(source.value("nodeId").toString()))pending("SOURCE_NODE_UNVERIFIED",QStringLiteral("原指定节点不在当前部署目录"));
  pending("BINDINGS_REQUIRED",source.value("name").toString()+QStringLiteral("：协议地址、源类型、单位/缩放及实际点绑定待核对；RTU序号未用作IOA"));
  for(const auto &fileValue:source.value("files").toArray()){
   const auto file=fileValue.toObject();const auto fileId=file.value("fileId").toString();const auto raw=QByteArray::fromBase64(file.value("contentBase64").toString().toLatin1());QStringList sheets{file.value("sheetName").toString()};QJsonArray sheetNames;
   powercomm::pointtable::XlsxPointTable::Session xlsx(raw);
   if(file.value("format")=="xlsx"||file.value("format")=="xls"){
    const auto inspected=file.value("format")=="xls"?powercomm::pointtable::XlsPointTable::inspect(raw):xlsx.inspect();if(!inspected.valid){issue(inspected.code,inspected.message,fileId);continue;}sheetNames=inspected.sheets;if(sheets.first().isEmpty()){
     if(file.value("autoRecognize").toBool()){sheets=engineeringAutomaticSheets(sheetNames,{});}
     if(sheets.isEmpty()&&sheetNames.size()==1)sheets.append(sheetNames.first().toObject().value("name").toString());
     else if(sheets.size()==1&&sheets.first().isEmpty()&&sheetNames.size()==1)sheets[0]=sheetNames.first().toObject().value("name").toString();
     if(sheets.isEmpty()||(sheets.size()==1&&sheets.first().isEmpty())){files.append(QJsonObject{{"fileId",fileId},{"channelId",channelId},{"sheetName",""},{"rowCount",0},{"headers",QJsonArray{}},{"sheets",sheetNames},{"mapping",file.value("mapping")},{"sampleRows",QJsonArray{}}});issue("SHEET_REQUIRED",QStringLiteral("请选择工作表"),fileId);continue;}
    }
    if(file.value("autoRecognize").toBool())for(const auto &v:sheetNames){const auto name=v.toObject().value("name").toString().trimmed();if(name==QStringLiteral("遥控表")||name==QStringLiteral("遥控")||name==QStringLiteral("遥调表")||name==QStringLiteral("遥调"))warnings.append(QJsonObject{{"code","CONTROL_SHEET_SKIPPED"},{"message",QStringLiteral("%1 未自动生成控制点；控制配置需另行核对。").arg(name)}});else if(!sheets.contains(name)&&(name==QStringLiteral("电度表")||name==QStringLiteral("电度")||name==QStringLiteral("累计量表")||name==QStringLiteral("累计量")))warnings.append(QJsonObject{{"code","COUNTER_SHEET_SKIPPED"},{"message",QStringLiteral("%1 未自动生成；电度类型需明确核对。").arg(name)}});else if(file.value("sheetName").toString().isEmpty()&&!sheets.contains(name))warnings.append(QJsonObject{{"code","SHEET_SKIPPED"},{"message",QStringLiteral("工作表 %1 未自动导入，请核对是否需要单独处理。").arg(name)}});}
   }
   for(const auto &sheet:sheets){
    int headerRow=file.value("headerRow").toInt();const bool automatic=file.value("autoRecognize").toBool();
    if(automatic&&file.value("sheetName").toString().isEmpty()&&(file.value("format")=="xlsx"||file.value("format")=="xls")&&engineeringAutomaticSheetType(sheet)){
     const auto header=engineeringAutomaticHeader(raw,file.value("format").toString(),sheet,&xlsx);
     if(!header.row){issue(header.code,header.message,fileId);continue;}
     headerRow=header.row;
    }
    QStringList headers;QJsonArray samples;int nameColumn=-1,numberColumn=-1,contextColumn=-1,ordinalColumn=-1;bool seenHeader=false;int count=0;
    auto consume=[&](const Import::Record &record){
     if(record.row<headerRow)return true;
     if(!seenHeader){seenHeader=true;headers=record.cells;
      const auto mapping=file.value("mapping").toObject();if(mapping.contains("name"))nameColumn=mapping.value("name").toInt();
      else {
       const QSet<QString> strong{"name","pointname","点名","测点名称","点名称","信号名称"};
       const QSet<QString> weak{"名称","描述","信号描述","遥信名称","遥测名称","遥信名","遥测名","遥信量名称","遥测量名称","遥信描述","遥测描述","测点描述","点位名称","点位描述"};
       QList<int> preferred,fallback;for(int i=0;i<headers.size();++i){const auto label=normalized(headers[i]).toLower();if(strong.contains(label))preferred.append(i);else if(weak.contains(label))fallback.append(i);}
       const auto matches=preferred.isEmpty()?fallback:preferred;
       if(matches.size()>1){issue("NAME_COLUMN_AMBIGUOUS",QStringLiteral("点名列不唯一"),fileId,record.row);return false;}
       if(matches.size()==1)nameColumn=matches.first();
      }
      if(automatic)for(int i=0;i<headers.size();++i)if(headers[i].trimmed()==QStringLiteral("序号")){if(ordinalColumn>=0){issue("HEADER_AMBIGUOUS",QStringLiteral("序号列不唯一，请明确核对点表"),fileId,record.row);return false;}ordinalColumn=i;}
      for(int i=0;i<headers.size();++i)if(QSet<QString>{"间隔","回路","间隔名称","回路名称"}.contains(headers[i].trimmed()))contextColumn=i;
      for(int i=0;i<headers.size();++i)if(QRegularExpression("RTU|序号|编号|源点编码",QRegularExpression::CaseInsensitiveOption).match(headers[i]).hasMatch()){numberColumn=i;break;}
      if(nameColumn<0||nameColumn>=headers.size()){issue("NAME_COLUMN_REQUIRED",QStringLiteral("无法识别点名列"),fileId,record.row);return false;}return true;}
     if(record.cells.join("").trimmed().isEmpty()&&record.errors.isEmpty())return true;
     if(file.contains("dataEndRow")&&record.row>file.value("dataEndRow").toInt())return true;
     if(automatic&&ordinalColumn>=0){const auto ordinal=record.cells.value(ordinalColumn).trimmed();if(record.errors.isEmpty()&&(ordinal==QStringLiteral("编制")||ordinal==QStringLiteral("审核")))return true;bool ok=false;const auto n=ordinal.toUInt(&ok);if(!ok||!n||n>1000000||!QRegularExpression("^[0-9]+$").match(ordinal).hasMatch()){issue("AUTO_ORDINAL_INVALID",QStringLiteral("数据行的序号不明确，请核对点表范围"),fileId,record.row);return true;}}
     if(++rowCount>MaximumEngineeringRows){issue("ROW_LIMIT",QStringLiteral("点表总行数超过%1").arg(MaximumEngineeringRows),fileId,record.row);return false;}++count;
     if(!record.errors.isEmpty()){issue("ROW_INVALID",QStringLiteral("点表含无法读取的单元格"),fileId,record.row);return true;}
     if(samples.size()<5)samples.append(QJsonObject{{"row",record.row},{"cells",QJsonArray::fromStringList(record.cells)}});
     const auto name=record.cells.value(nameColumn).trimmed();if(name.isEmpty()){issue("POINT_NAME_REQUIRED",QStringLiteral("点名为空"),fileId,record.row);return true;}
     const auto recordId=id("record",{channelId,fileId,sheet,QString::number(record.row)});
     const auto contextName=record.cells.value(contextColumn).trimmed();
     const auto recognition=recognizePointName(name,sheet,contextName);auto structure=pointNameStructure(recognition,contextName);
     if(recognition["status"]=="invalid"){issue("POINT_NAME_INVALID",QStringLiteral("点名或间隔超过识别长度限制"),fileId,record.row);return true;}
     const bool output=recognition["direction"]=="output",reserved=recognition["status"]=="reserved";
     structure["application"]=output?"output_preserved":reserved?"reserved":structure["automatic"].toBool()?"generated":"separate";
     QJsonObject row{{"recordId",recordId},{"channelId",channelId},{"fileId",fileId},{"sourceSha256",file.value("sha256")},{"sheet",sheet},{"row",record.row},{"sourceNumber",record.cells.value(numberColumn)},{"name",name},{"contextName",contextName},{"cells",QJsonArray::fromStringList(record.cells)},{"recognition",recognition},{"structure",structure},{"disposition",output?"output_preserved":reserved?"reserved":"input_slot"}};
     if(output){++outputCount;records.append(row);return true;}if(reserved){++reservedCount;records.append(row);return true;}
     const auto slotId=id("slot",{recordId});const auto previousOwner=priorSlotOwners.value(slotId);
     auto group=structure["groupName"].toString(),module=structure["module"].toString();
     // Unresolved names never merge by an incidental common prefix.
     const auto groupKey=channelId+":"+(structure["automatic"].toBool()?structure["deviceId"].toString()+":"+group:recordId);
     const auto equipmentId=previousOwner.isEmpty()?groupIds.value(groupKey,id("equipment",{recordId})):previousOwner["equipmentId"].toString();
     if(!previousOwner.isEmpty()){group=previousOwner["name"].toString();module=previousOwner["category"].toString();structure["application"]="preserved";structure["groupName"]=group;structure["module"]=module;structure["ruleId"]="structure.preserved";++preservedRows;}
     else if(structure["automatic"].toBool())++automaticRows;
     if(recognition["status"]=="ambiguous"||recognition["status"]=="unmatched"||(recognition["status"]=="partial"&&!structure["automatic"].toBool()))++reviewRows;
     row["structure"]=structure;groupIds.insert(groupKey,equipmentId);groupLabels[equipmentId]=group;
     auto device=groups.value(equipmentId).toObject();if(device.isEmpty())device={{"equipmentId",equipmentId},{"stationId",stationId},{"areaId",""},{"name",group.left(128)},{"category",module},{"code",equipmentId},{"description",QStringLiteral("点名自动识别分组，源名称与匹配依据见工程分析。通信、点绑定与精确位置待核对。")},{"configurationStatus","pending"},{"attributeDefinitions",QJsonArray{}},{"attributeValues",QJsonArray{}},{"slots",QJsonArray{}},{"pointBindings",QJsonArray{}}};
     auto pointSlots=device.value("slots").toArray();if(pointSlots.size()>=128){issue("DEVICE_SLOT_LIMIT",QStringLiteral("设备槽超过128，需要拆分分组"),fileId,record.row);return false;}
     QString unit;if(name.endsWith("_ppm",Qt::CaseInsensitive))unit="ppm";
     pointSlots.append(QJsonObject{{"slotId",slotId},{"name",name.left(128)},{"allowedPointTypes",semantics(sheet,recognition)},{"unit",unit},{"required",true}});device["slots"]=pointSlots;groups[equipmentId]=device;modules.insert(module);++inputSlotCount;
     row["equipmentId"]=equipmentId;row["slotId"]=slotId;row["module"]=module;row["groupingRule"]=structure["ruleId"];records.append(row);return true;
    };
    const auto error=file.value("format")=="xls"?powercomm::pointtable::XlsPointTable::readRecords(raw,sheet,headerRow,consume):file.value("format")=="xlsx"?xlsx.readRecords(sheet,headerRow,consume):file.value("format")=="txt"?Import::readTextRecords(raw,headerRow,consume):Import::readRecords(raw,file.value("format")=="tsv"?QChar('\t'):QChar(','),consume);
    if(!error.code.isEmpty())issue(error.code,error.message,fileId,error.row);
    if(!seenHeader&&error.code.isEmpty())issue("HEADER_MISSING",QStringLiteral("未找到指定表头行"),fileId);
    QJsonArray headerEvidence;for(int i=0;i<headers.size();++i)headerEvidence.append(QJsonObject{{"index",i},{"name",headers[i]}});
    files.append(QJsonObject{{"fileId",fileId},{"channelId",channelId},{"sheetName",sheet},{"rowCount",count},{"headers",headerEvidence},{"sheets",sheetNames},{"mapping",nameColumn>=0?QJsonObject{{"name",nameColumn}}:QJsonObject{}},{"sampleRows",samples}});
   }
  }
 }
 if(reviewRows)warnings.append(QJsonObject{{"code","POINT_NAMES_REVIEW"},{"message",QStringLiteral("%1条点名部分识别或存在歧义，已保留原始点槽，可在检查结果中集中核对").arg(reviewRows)}});
 if(input.value("sources").toArray().isEmpty())issue("SOURCE_REQUIRED",QStringLiteral("至少提供一个采集来源及点表"));
 if(options.value("acquisitionMode")=="collect_and_forward")pending("FORWARDING_MAPPING_REQUIRED",QStringLiteral("上送约定已保留为草稿，发布前须核对实际选点、协议地址与质量/时标兼容性"));
 QJsonObject scenes,baselineDevices;QJsonArray drawingRows,locations;QMap<QString,QJsonArray> labelAnchors;int placed=0;
 for(const auto &documentValue:pdfDocuments){
  const auto document=documentValue.toObject();const auto fileId=document.value("fileId").toString();
  drawingRows.append(QJsonObject{{"fileId",fileId},{"pageCount",document.value("pageCount")},{"pageEvidence",document.value("pageEvidence")}});
  if(document.value("pages").toArray().isEmpty())warnings.append(QJsonObject{{"code","PDF_NO_PLAN_PAGE"},{"message",QStringLiteral("PDF未找到可唯一识别的平面页，原件已保留")},{"fileId",fileId}});
  for(const auto &pageValue:document.value("pages").toArray()){
   const auto page=pageValue.toObject();const int number=page.value("number").toInt(),width=page.value("width").toInt(),height=page.value("height").toInt();
   const auto image=QByteArray::fromBase64(page.value("imageBase64").toString().toLatin1());
   if(number<1||number>64||width<1||width>1600||height<1||height>1200||image.isEmpty()||image.size()>750000||QCryptographicHash::hash(image,QCryptographicHash::Sha256).toHex()!=page.value("imageSha256").toString().toLatin1()){issue("PDF_EVIDENCE_INVALID",QStringLiteral("PDF派生页无法核验"),fileId);continue;}
   const auto pageKey=fileId+":"+QString::number(number),areaId=id("area",{pageKey});QString title=page.value("title").toString();if(title.isEmpty()||title.endsWith("工程图纸"))title=page.value("detectedTitles").toArray().isEmpty()?QString{}:page.value("detectedTitles").toArray().first().toString();if(QRegularExpression("^(详见|参见|见图)").match(title).hasMatch())title.clear();if(title.isEmpty())title=QStringLiteral("PDF第%1页").arg(number);
   areas.append(QJsonObject{{"areaId",areaId},{"stationId",stationId},{"parentAreaId",""},{"type","floor"},{"code",areaId},{"name",title.left(128)},{"description",QStringLiteral("PDF第%1页自动筛选参考平面；不代表已确认现场位置").arg(number)},{"sortOrder",areas.size()}});
   QSet<QString> seenRooms;for(const auto &roomValue:page.value("rooms").toArray()){
    const auto room=roomValue.toObject();const auto text=room.value("text").toString();if(text.isEmpty()||seenRooms.contains(text))continue;seenRooms.insert(text);
    const auto roomId=id("area",{pageKey,text});areas.append(QJsonObject{{"areaId",roomId},{"stationId",stationId},{"parentAreaId",areaId},{"type","room"},{"code",roomId},{"name",text},{"description",QStringLiteral("PDF第%1页房间文字锚点；同名多房间未视为唯一设备定位").arg(number)},{"sortOrder",areas.size()}});
   }
   const auto screenId=id("screen",{pageKey}),resourceId=id("resource",{pageKey});auto imageElement=sceneElement(id("element",{pageKey,"image"}),"image",0,0,width,height);imageElement["resourceId"]=resourceId;imageElement["layer"]=0;
   QJsonArray elements{imageElement,sceneElement(id("element",{pageKey,"title"}),"text",10,height+6,width-20,24,QStringLiteral("PDF第%1页 · 原图参考 · 设备未匹配处保留待定位").arg(number))};
   QJsonObject scene{{"schemaVersion",1},{"projectId",projectId},{"screenId",screenId},{"name",title.left(128)},{"width",width},{"height",height+40},{"background","#ffffff"},{"gridSize",10},{"elements",elements},{"resources",QJsonArray{QJsonObject{{"id",resourceId},{"mediaType","image/jpeg"},{"sha256",page.value("imageSha256")},{"dataBase64",page.value("imageBase64")}}}}};
   scenes[screenId]=scene;
   const double pageWidth=page.value("widthPt").toDouble(),pageHeight=page.value("heightPt").toDouble();
   if(pageWidth>0&&pageHeight>0)for(const auto &wordValue:page.value("words").toArray()){
    const auto word=wordValue.toObject();const auto box=word.value("bbox").toArray();const auto label=normalized(word.value("text").toString());
    if(box.size()!=4||label.isEmpty()||label.size()>256||!word.value("anchorEligible").toBool(true))continue;
    const double x0=box[0].toDouble(-1),y0=box[1].toDouble(-1),x1=box[2].toDouble(-1),y1=box[3].toDouble(-1);
    if(x0<0||y0<0||x1<x0||y1<y0||x1>pageWidth||y1>pageHeight)continue;
    labelAnchors[label].append(QJsonObject{{"screenId",screenId},{"areaId",areaId},{"fileId",fileId},{"page",number},{"text",word.value("text")},{"bboxPt",box},{"x",(x0+x1)*width/(2*pageWidth)},{"y",(y0+y1)*height/(2*pageHeight)}});
   }
   pageEvidence.append(QJsonObject{{"fileId",fileId},{"page",number},{"title",title},{"screenId",screenId},{"areaId",areaId},{"roomCount",seenRooms.size()},{"selectionScore",page.value("score")}});
  }
 }
 // A unique label is a provisional text anchor, never a guessed symbol center.
 QMap<QString,int> labelCounts;for(const auto &label:groupLabels)++labelCounts[normalized(label)];
 for(auto it=groups.begin();it!=groups.end();++it){
  auto device=it.value().toObject();const auto label=normalized(groupLabels.value(it.key()));const auto anchors=labelAnchors.value(label);
  const bool instanceLabel=QRegularExpression("[0-9]+(?:号|#)|[0-9]+$|[一二三四五六七八九十]+号").match(label).hasMatch();
  if(instanceLabel&&labelCounts.value(label)==1&&anchors.size()==1){
   auto anchor=anchors.first().toObject();const auto screenId=anchor.value("screenId").toString();auto scene=scenes.value(screenId).toObject();
   const int w=qMin(180,scene.value("width").toInt()),x=qBound(0,anchor.value("x").toInt(),scene.value("width").toInt()-w),y=qBound(0,anchor.value("y").toInt(),scene.value("height").toInt()-40);
   auto elements=scene.value("elements").toArray();auto marker=sceneElement(id("element",{it.key(),screenId,"marker"}),"roundRectangle",x,y,w,30);marker["cornerRadius"]=10;marker["equipmentId"]=it.key();marker["fill"]="#ffffff";marker["strokeWidth"]=1;marker["placementStatus"]="provisional";
   auto caption=sceneElement(id("element",{it.key(),screenId,"caption"}),"text",x+4,y+2,w-8,26,device.value("name").toString());caption["equipmentId"]=it.key();caption["placementStatus"]="provisional";elements.append(marker);elements.append(caption);scene["elements"]=elements;scenes[screenId]=scene;
   device["areaId"]=anchor.value("areaId");device["description"]=device.value("description").toString()+QStringLiteral(" PDF唯一同名文字锚点自动定位，尚待现场复核。");anchor["equipmentId"]=it.key();locations.append(anchor);++placed;
  }else{
   QStringList matchingRooms;for(const auto &areaValue:areas){const auto area=areaValue.toObject();if(area.value("type")=="room"&&label.contains(normalized(area.value("name").toString())))matchingRooms.append(area.value("areaId").toString());}
   if(matchingRooms.size()==1){device["areaId"]=matchingRooms.first();device["description"]=device.value("description").toString()+QStringLiteral(" 名称与PDF房间文字唯一对应，仅分配区域，精确位置待匹配。");}
  }
  devices.append(device);device["areaId"]="";baselineDevices[it.key()]=device;
 }
 QStringList enabled=modules.values();enabled.sort();QJsonObject directory{{"schemaVersion",1},{"projectId",projectId},{"stations",stations},{"areas",areas},{"equipment",devices},{"auxiliaryPresentation",QJsonObject{{"schemaVersion",1},{"enabledModules",QJsonArray::fromStringList(enabled)}}}};
 const auto directoryBytes=QJsonDocument(directory).toJson(QJsonDocument::Compact);if(!equipment::decodeEquipmentDirectory(directoryBytes,&plan.projection.directory))issue("DIRECTORY_INVALID",QStringLiteral("设备目录或槽位超出模型约束"));
 const auto previous=input.value("generated").toObject();const auto inputHash=engineeringDigest(engineeringEditableSetup(input));
 const bool repeat=!previous.isEmpty(),runtime=options.contains("runtime");
 if(regenerateLayout&&!repeat)issue("LAYOUT_STRUCTURE_REQUIRED",QStringLiteral("请先建立设备结构草稿，再生成轮廓布局"));
 if(regenerateLayout&&!previous["structureInputSha256"].toString().isEmpty()&&previous["structureInputSha256"].toString().toLatin1()!=engineeringStructureDigest(input))issue("STRUCTURE_SOURCE_CHANGED",QStringLiteral("原始结构资料已变化，请先核对身份及人工修改"));
 if(repeat){
  if(!runtime&&previous.value("inputSha256").toString().toLatin1()!=inputHash)issue("STRUCTURE_REIMPORT_REVIEW_REQUIRED",QStringLiteral("结构草稿已生成；输入已变化，需要先核对身份与人工差异，不能覆盖原目录"));
  equipment::EquipmentDirectory existing;if(!equipment::decodeEquipmentDirectory(snapshot.directory.directoryJson,&existing))issue("DIRECTORY_INVALID",QStringLiteral("已保存目录无法核验"));else plan.projection.directory=existing;
  plan.projection.channels=snapshot.channels;plan.projection.points=snapshot.points;plan.projection.screens=snapshot.screens;plan.projection.generated=previous;plan.projection.generated["revisionRowVersion"]=QString::number(snapshot.revision.rowVersion+1);
 }else{
  if(snapshot.directory.rowVersion||!snapshot.channels.isEmpty()||!snapshot.points.isEmpty()||!snapshot.screens.isEmpty())issue("STRUCTURE_NONEMPTY_DRAFT",QStringLiteral("结构首次生成只用于空草稿，不能覆盖已有人工工程"));
  for(auto it=scenes.begin();it!=scenes.end();++it)plan.projection.screens.append({projectId,revisionId,it.key(),1,QJsonDocument(it.value().toObject()).toJson(QJsonDocument::Compact)});
  plan.projection.generated={{"templateVersion",EngineeringTemplateVersion},{"channels",QJsonObject{}},{"points",QJsonObject{}},{"equipment",baselineDevices},{"screens",scenes},{"origins",QJsonObject{}},{"screenKeys",QJsonObject{}},{"inputSha256",QString::fromLatin1(inputHash)},{"revisionRowVersion",QString::number(snapshot.revision.rowVersion+1)}};
  plan.projection.generated["structureInputSha256"]=QString::fromLatin1(engineeringStructureDigest(input));
 }
 bool hasOutline=false;for(const auto &document:pdfDocuments)for(const auto &page:document.toObject()["pages"].toArray())hasOutline|=page.toObject().contains("outlinePlan");
 if(regenerateLayout||(!repeat&&hasOutline))completeAuxiliaryLayout(snapshot,input,pdfDocuments,&plan.projection,&issues);
 if(runtime){if(!regenerateLayout)completeAuxiliaryRuntime(snapshot,input,records,nodes,&plan.projection,&issues);publicationIssues={};
  warnings.append(QJsonObject{{"code","POSITION_PENDING"},{"message",QStringLiteral("临时位置标记为待定位；可在设备位置配置中拖动调整，保存草稿后发布")}});}
 QJsonArray sceneDigests;qsizetype sceneBytes=0;for(const auto &scene:plan.projection.screens){sceneBytes+=scene.sceneJson.size();sceneDigests.append(QJsonObject{{"screenId",scene.screenId},{"sha256",QString::fromLatin1(QCryptographicHash::hash(scene.sceneJson,QCryptographicHash::Sha256).toHex())}});}if(sceneBytes>screens::MaximumScreenListBytes)issue("SCREEN_LIMIT",QStringLiteral("图纸派生场景超过16MiB"));
 if(!runtime)pending("POSITION_REVIEW",QStringLiteral("未找到唯一设备标签的设备保留待定位，房间名称不代替设备坐标"));
 plan.sha256=engineeringDigest({{"stateDefaultsRuleVersion",2},{"recognitionRuleVersion",pointNameRuleVersion()},{"inputHash",QString::fromLatin1(inputHash)},{"revisionVersion",QString::number(snapshot.revision.rowVersion)},{"setupVersion",QString::number(snapshot.setup.rowVersion)},{"projectVersion",QString::number(snapshot.project.rowVersion)},{"directory",QString::fromLatin1(snapshot.directory.sha256.toHex())},{"nodes",QJsonArray::fromStringList(nodes)},{"pages",pageEvidence},{"layoutStage",regenerateLayout},{"sceneDigests",sceneDigests}});
 plan.ready=issues.isEmpty();
 const auto issueCount=issues.size();while(issues.size()>1000)issues.removeLast();
 plan.report={{"schemaVersion","1"},{"projectId",projectId},{"revisionId",revisionId},{"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},{"setupRowVersion",QString::number(snapshot.setup.rowVersion)},{"planSha256",QString::fromLatin1(plan.sha256)},{"templateVersion",EngineeringTemplateVersion},{"ready",plan.ready},{"issueCount",issues.size()},{"issuesTruncated",false},{"issues",issues},{"warnings",warnings},{"files",files},{"candidates",QJsonArray{}},{"channels",QJsonArray{}},{"channelCount",0},{"pointCount",0},{"equipmentCount",devices.size()},{"screenCount",plan.projection.screens.size()},{"drawingCount",input.value("drawings").toArray().size()},{"activeRevisionChanged",false},{"siteConnected",false},{"generationKind","auxiliary_structure"},{"publicationIssues",publicationIssues},{"auxiliaryAnalysis",QJsonObject{{"recognitionRuleVersion",pointNameRuleVersion()},{"automaticallyGroupedRows",automaticRows},{"reviewRows",reviewRows},{"preservedRows",preservedRows},{"sourceRows",rowCount},{"inputSlots",inputSlotCount},{"outputRows",outputCount},{"reservedRows",reservedCount},{"equipmentCount",devices.size()},{"placedEquipment",placed},{"equipmentLocations",locations},{"enabledModules",QJsonArray::fromStringList(enabled)},{"records",records},{"selectedPages",pageEvidence},{"drawings",drawingRows}}}};
 // Expose the same checked point definitions and recognition rules as the
 // common planner. The HTTP preview still compares these with current points.
 if(plan.ready){QJsonArray candidates;for(const auto &point:plan.projection.points){
  const auto recommendation=engineeringStateDefaultCandidate(point,input);if(recommendation.isNull())continue;
  candidates.append(QJsonObject{{"pointId",point.pointId},{"plannedPoint",QJsonObject{{"name",point.name},{"type",logicalPointTypeName(point.type)},{"iec104Inputs",QJsonDocument::fromJson(encodeIec104InputBindings(point.iec104Inputs)).array()}}},{"stateDefaultCandidate",recommendation}});
 }plan.report["candidates"]=candidates;}
 if(runtime){plan.report["generationKind"]="auxiliary_runtime";plan.report["runtimePurpose"]=options.value("runtime").toObject().value("purpose");plan.report["channelCount"]=plan.projection.channels.size();plan.report["pointCount"]=plan.projection.points.size();}
 if(regenerateLayout)plan.report["generationKind"]="auxiliary_layout";
 plan.report["issueCount"]=issueCount;plan.report["issuesTruncated"]=issueCount>issues.size();
 return plan;
}
}
