#include "iec104configuration.h"
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <QJsonDocument>
#include <QJsonArray>
#include <QHostAddress>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <cmath>

namespace PowerCommForwarder {
using namespace PowerComm::App;
QJsonObject iec104Configuration(const QJsonObject &input, QString *error) {
    const auto fail=[&](const QString &message){*error=message;return QJsonObject{};};
    const auto number=[&](const char *key,int maximum) {
        const auto v=input.value(key); const double n=v.toDouble(-1);
        return v.isDouble() && n>=1 && n<=maximum && std::floor(n)==n ? int(n) : -1;
    };
    if(input.contains("acquisitionOnly") && !input.value("acquisitionOnly").isBool()) return fail("acquisitionOnly 必须为布尔值");
    if(input.contains("udpForward") && !input.value("udpForward").isBool()) return fail("udpForward 必须为布尔值");
    const bool udpForward=input.value("udpForward").toBool(false);
    const bool acquisitionOnly=input.value("acquisitionOnly").toBool(false);
    if (udpForward && acquisitionOnly) return fail("UDP 转发与仅采集不能同时选择");
    const QString remote=input.value("remoteAddress").toString().trimmed();
    const QString listen=input.value("listenAddress").toString().trimmed();
    const QString udpRemote=input.value("udpRemoteAddress").toString().trimmed();
    if(remote.isEmpty() || remote.size()>253 || remote.contains(QRegularExpression("[\\s/\\\\]")) || (!acquisitionOnly && !udpForward && QHostAddress(listen).isNull()) || (udpForward && QHostAddress(udpRemote).isNull()))
        return fail("采集地址必须为 IP 或主机名，转发监听地址必须为 IP");
    const int sourcePort=number("remotePort",65535),targetPort=number("listenPort",65535);
    const int sourceCa=number("remoteCommonAddress",65534),targetCa=number("localCommonAddress",65534);
    const int udpPort=number("udpRemotePort",65535);
    const auto station=input.value("stationId");
    if(sourcePort<0 || sourceCa<0 || (!acquisitionOnly && !udpForward && (targetPort<0 || targetCa<0)) || (udpForward && (udpPort<0 || !station.isDouble() || station.toDouble()<0 || station.toDouble()>65535 || std::floor(station.toDouble())!=station.toDouble()))) return fail("端口须为 1–65535，公共地址须为 1–65534，巡视站号须为 0–65535 的整数");
    QString csv=input.value("pointsCsv").toString();
    if(csv.toUtf8().size()>1024*1024 || csv.isEmpty()) return fail("点表不能为空且不得超过 1 MiB");
    if(csv.startsWith(QChar(0xfeff))) csv.remove(0,1);
    QVector<QStringList> rows;QStringList row;QString field;bool quoted=false,closed=false;
    for(qsizetype i=0;i<csv.size();++i) {
        const QChar c=csv.at(i);
        if(quoted) {
            if(c=='"') {if(i+1<csv.size() && csv.at(i+1)=='"'){field+='"';++i;}else {quoted=false;closed=true;}}
            else field+=c;
        } else if(c=='"') {
            if(!field.isEmpty() || closed) return fail("CSV 引号格式错误");
            quoted=true;
        } else if(c==',' || c=='\n' || c=='\r') {
            row.append(field);field.clear();closed=false;
            if(c!=',') {if(c=='\r' && i+1<csv.size() && csv.at(i+1)=='\n') ++i;rows.append(row);row.clear();}
        } else {if(closed) return fail("CSV 结束引号后只能有逗号或换行");field+=c;}
        if(rows.size()>2001 || row.size()>5 || field.size()>1024) return fail("CSV 超过 2000 点、5 列或单字段 1024 字符限制");
    }
    if(quoted) return fail("CSV 引号未闭合");
    if(!field.isEmpty() || !row.isEmpty() || closed) {row.append(field);rows.append(row);}
    const QStringList header=acquisitionOnly ? QStringList{"id","name","type","inputIoa"} : udpForward ? QStringList{"id","name","type","inputIoa","monitorIndex"} : QStringList{"id","name","type","inputIoa","outputIoa"};
    if(rows.isEmpty() || rows.takeFirst()!=header)
        return fail(QStringLiteral("CSV 表头必须为 %1").arg(header.join(',')));
    if(rows.isEmpty() || rows.size()>2000) return fail("点表须包含 1–2000 个点");
    ProjectModel p;p.channelFailurePolicy=ChannelFailurePolicy::IsolateChannel;
    ChannelDefinition in;in.id={"input"};in.name="IEC104 采集";
    Iec104ClientConfig client;client.remoteAddress=remote;client.port=sourcePort;client.commonAddress=sourceCa;in.config=client;
    ChannelDefinition out;out.id={"output"};out.name="IEC104 转发";out.role=ChannelRole::Server;
    Iec104ServerConfig server;server.listenAddress=listen;server.port=targetPort;server.commonAddress=targetCa;out.config=server;
    if (udpForward) { UdpSenderConfig udp; udp.remoteAddress=udpRemote; udp.remotePort=udpPort; out.name="巡视 UDP 转发"; out.protocol=ProtocolKind::Udp; out.role=ChannelRole::Sender; out.config=udp; }
    p.channels={in};
    if(!acquisitionOnly) {p.channels.append(out);p.mappingGroups={{{"direct"},"直接转发",true}};
        p.forwardRules={{{"route"},{"input"},{"output"},{"direct"},true}};
        if (udpForward) p.forwardRules[0].sendPolicy.mode=ForwardSendMode::EveryUpdate;}
    QSet<QString> ids;QSet<quint32> inputs,outputs; QJsonArray patrolMappings;
    for(int index=0;index<rows.size();++index) {
        const auto &r=rows.at(index);
        const auto badRow=[&](const QString &message){return fail(QStringLiteral("CSV 第 %1 条数据：%2").arg(index+1).arg(message));};
        if(r.size()!=(acquisitionOnly?4:5)) return badRow(acquisitionOnly?"必须为 4 列":"必须为 5 列");
        if(!QRegularExpression("^[A-Za-z0-9_-]{1,64}$").match(r[0]).hasMatch() || ids.contains(r[0])) return badRow("ID 非法或重复");
        bool okIn=false,okOut=true;const auto ioaIn=r[3].toUInt(&okIn);const auto ioaOut=acquisitionOnly?quint32(0):r[4].toUInt(&okOut);
        if(!okIn || !ioaIn || ioaIn>16777215 || inputs.contains(ioaIn) || (!acquisitionOnly && (!okOut || (!udpForward && !ioaOut) || ioaOut>(udpForward?65535u:16777215u) || outputs.contains(ioaOut)))) return badRow("采集 IOA 或转发地址无效、重复");
        if(r[2]!="1" && r[2]!="13") return badRow("首版类型为 1（单点遥信）或 13（短浮点遥测）");
        if(r[1].isEmpty()) return badRow("名称不能为空");
        ids.insert(r[0]);inputs.insert(ioaIn);outputs.insert(ioaOut);
        const bool status=r[2]=="1";const quint8 type=status?1:13;
        PointDefinition point;point.id={r[0]};point.name=r[1];point.kind=status?PointKind::Status:PointKind::Measurement;point.valueType=status?ValueType::Boolean:ValueType::Real;p.points.append(point);
        p.bindings.append({{"in-"+r[0]},point.id,in.id,BindingMode::DataInput,Iec104Address{ioaIn,type},true});
        if(!acquisitionOnly) {
            p.bindings.append({{"out-"+r[0]},point.id,out.id,BindingMode::DataOutput,udpForward ? ProtocolAddress(UdpPointAddress{r[0]}) : ProtocolAddress(Iec104Address{ioaOut,type}),true});
            if (udpForward) patrolMappings.append(QJsonObject{{"bindingId","out-"+r[0]},{"monitorIndex",int(ioaOut)}});
        }
    }
    const auto encoded=ProjectModelJsonCodec::encode(p);
    if(!encoded) return fail(encoded.error().message);
    auto result=QJsonDocument::fromJson(encoded.value()).object();
    if (udpForward) {
        auto channels=result.value("channels").toArray(); auto output=channels.at(1).toObject(); auto udp=output.value("config").toObject();
        udp.insert("payloadProfileId","ev8000.point.v1"); output.insert("config",udp); channels[1]=output; result.insert("channels",channels);
        result.insert("ev8000Outputs", QJsonObject{{"schemaVersion",1},{"channels",QJsonArray{QJsonObject{{"channelId","output"},{"profile","ev8000.point.v1"},{"stationId",station.toInt()},{"timestampZone","Asia/Shanghai"},{"missingSourceTime","sendTime"},{"mappings",patrolMappings}}}}});
    }
    return result;
}
}
