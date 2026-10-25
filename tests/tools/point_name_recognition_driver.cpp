#include "powercommscada/business/auxiliary/EngineeringPlanner.h"
#include "powercommscada/project/PointNameRecognition.h"
#include "powercommscada/project/EngineeringSetup.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
using powercommscada::business::auxiliary::planAuxiliaryStructure;
using namespace powercommscada::project;
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);QFile input,output;if(!input.open(stdin,QIODevice::ReadOnly)||!output.open(stdout,QIODevice::WriteOnly))return 2;
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--structure-xlsx"){
        QFile file(QString::fromLocal8Bit(argv[2]));if(!file.open(QIODevice::ReadOnly)||file.size()>2*1024*1024)return 2;const auto raw=file.readAll();
        auto setup=emptyEngineeringSetup(u"replay-project",u"auxiliary");
        const QJsonObject original{{"fileId","source-1"},{"name","points.xlsx"},{"format","xlsx"},{"contentBase64",QString::fromLatin1(raw.toBase64())},{"sha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())},{"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
        setup["sources"]=QJsonArray{QJsonObject{{"channelId","channel-1"},{"name","Replay"},{"vendor",""},{"protocolId","iec104"},{"nodeId",""},{"remoteAddress",""},{"port",2404},{"commonAddress",1},{"stationTimeZone",""},{"equipmentCode",""},{"equipmentName",""},{"category","general"},{"stationCode","site"},{"stationName","Replay"},{"files",QJsonArray{original}}}};
        setup["auxiliaryDraft"]=QJsonObject{{"schemaVersion",1},{"identitySeed","replay-seed"},{"stationName","Replay"},{"acquisitionMode","collect"},{"forwardingTargets",QJsonArray{}}};
        EngineeringSnapshot snapshot;snapshot.project.projectId="replay-project";snapshot.revision.projectId="replay-project";snapshot.revision.revisionId="replay-draft";snapshot.setup={"replay-project","replay-draft",1,QJsonDocument(setup).toJson(QJsonDocument::Compact)};
        const auto plan=planAuxiliaryStructure(snapshot,{});output.write(QJsonDocument(QJsonObject{{"report",plan.report},{"directory",powercommscada::equipment::equipmentDirectoryToJson(plan.projection.directory)}}).toJson(QJsonDocument::Compact));return plan.ready?0:1;
    }
    QByteArray bytes;for(;;){const auto chunk=input.read(65536);if(chunk.isEmpty())break;bytes+=chunk;if(bytes.size()>4*1024*1024)return 2;}
    const auto document=QJsonDocument::fromJson(bytes);if(!document.isArray()||document.array().size()>2000)return 2;
    QJsonArray results;
    for(const auto &value:document.array()) {
        const auto row=value.toObject();const auto result=recognizePointName(row["name"].toString(),row["sheet"].toString(),row["contextName"].toString());
        results.append(QJsonObject{{"recognition",result},{"structure",pointNameStructure(result,row["contextName"].toString())}});
    }
    output.write(QJsonDocument(results).toJson(QJsonDocument::Compact));return 0;
}
