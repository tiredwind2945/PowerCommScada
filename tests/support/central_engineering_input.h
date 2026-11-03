#pragma once
#include "powercommscada/project/EngineeringSetup.h"
#include <QCryptographicHash>

namespace powercommscada::test {
// Synthetic input retention fixture: 80 sources, two stations, 100,000 CSV
// records. Documentation addresses only; creating this never connects devices.
inline QJsonObject centralEngineeringInput(QStringView projectId, int rowsPerSource=1250) {
    auto input=project::emptyEngineeringSetup(projectId,u"central");QJsonArray sources;
    for(int device=0;device<80;++device){
        QByteArray csv="sourcePointId,name,type,ioa,typeId\n";
        for(int row=0;row<rowsPerSource;++row){const auto n=QByteArray::number(row);csv+="p"+n+",Signal "+n+",single_point,"+n+",1\n";}
        QJsonObject file{{"fileId",QString("file-%1").arg(device)},{"name",QString("device-%1.csv").arg(device)},
            {"format","csv"},{"contentBase64",QString::fromLatin1(csv.toBase64())},
            {"sha256",QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex())},
            {"sheetName",""},{"headerRow",1},{"mapping",QJsonObject{}},{"defaults",QJsonObject{}}};
        sources.append(QJsonObject{{"channelId",QString("channel-%1").arg(device)},{"name",QString("Device %1").arg(device)},
            {"vendor",""},{"protocolId","iec104"},{"nodeId","node-1"},{"remoteAddress",QString("192.0.2.%1").arg(device+1)},
            {"port",2404},{"commonAddress",1},{"stationTimeZone","Asia/Shanghai"},{"equipmentCode",QString("device-%1").arg(device)},
            {"equipmentName",QString("Device %1").arg(device)},{"category","general"},{"stationCode",device<40?"A":"B"},
            {"stationName",device<40?"Station A":"Station B"},{"files",QJsonArray{file}}});
    }
    input["sources"]=sources;return input;
}
}
