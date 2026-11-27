#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QDir>
using namespace powercommscada;using namespace powercommscada::project;
int main(int argc,char**argv){
 QCoreApplication app(argc,argv);auto args=app.arguments();if(args.size()!=3)return 2;
 QFile f(args[1]);if(!f.open(QIODevice::ReadOnly))return 3;auto raw=f.readAll();QDir out(args[2]);out.mkpath(".");
 for(const auto mode:{QString("default"),QString("manual-names"),QString("manual-units")})for(const auto scheme:{QString("auxiliary"),QString("central"),QString("forward")}){
 EngineeringSnapshot s;s.project.projectId="chaoyang-isolated";s.project.name=QStringLiteral("朝阳站隔离点表核验");s.revision.projectId=s.project.projectId;s.revision.revisionId="draft";s.revision.revisionNumber=1;
 auto input=emptyEngineeringSetup(s.project.projectId,scheme);
 QJsonObject file{{"fileId","file-1"},{"name",QFileInfo(f).fileName()},{"format","xlsx"},{"contentBase64",QString::fromLatin1(raw.toBase64())},{"sha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}},{"autoRecognize",true},{"ioaStart",1}};
 QJsonObject source{{"channelId","channel-1"},{"name","Isolated input"},{"vendor",""},{"protocolId","iec104"},{"nodeId","node-1"},{"remoteAddress","192.0.2.10"},{"port",2404},{"commonAddress",1},{"stationTimeZone","Asia/Shanghai"},{"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","chaoyang"},{"stationName",QStringLiteral("朝阳站")},{"files",QJsonArray{file}}};
 if(mode!="default") {auto status=file;status["sheetName"]=QStringLiteral("遥信");status["fileId"]="status-file";status["mapping"]=QJsonObject{{"name",1}};auto analog=file;analog["sheetName"]=QStringLiteral("遥测");analog["fileId"]="analog-file";analog["mapping"]=mode=="manual-units"?QJsonObject{{"name",1},{"unit",2}}:QJsonObject{{"name",1}};source["files"]=QJsonArray{status,analog};}
 input["sources"]=QJsonArray{source};s.setup={s.project.projectId,s.revision.revisionId,1,QJsonDocument(input).toJson(QJsonDocument::Compact)};
 auto plan=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);QJsonArray points;
 for(const auto &p:plan.projection.points){QJsonObject v{{"id",p.pointId},{"name",p.name},{"type",logicalPointTypeName(p.type)},{"unit",p.unit},{"inputs",QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array()}};if(p.stateSemantics)v["stateSemantics"]=QJsonDocument::fromJson(encodeSinglePointStateSemantics(*p.stateSemantics)).object();points.append(v);}
 QJsonObject result{{"ready",plan.ready},{"report",plan.report},{"points",points},{"directory",QJsonDocument::fromJson(equipment::encodeEquipmentDirectory(plan.projection.directory)).object()},{"generated",plan.projection.generated}};
 QFile output(out.filePath(mode+"-"+scheme+".json"));if(!output.open(QIODevice::WriteOnly))return 4;output.write(QJsonDocument(result).toJson());qInfo()<<mode<<scheme<<plan.ready<<points.size()<<"points"<<plan.projection.directory.equipment.size()<<"equipment";
 }
}
