// Development demo only: one to six IEC104 server endpoints on loopback.
// No device control endpoint, database access, or product runtime modifications.
#include <powercomm/iec104/iec104server.h>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTextStream>
#include <QTimer>
#include <cmath>
#include <map>
#include <memory>

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    if(argc!=3)return 2;
    QFile manifest(QString::fromLocal8Bit(argv[1]));
    if(!manifest.open(QIODevice::ReadOnly)||manifest.size()>1024*1024)return 2;
    const auto data=QJsonDocument::fromJson(manifest.readAll()).object();
    const auto channels=data.value("channels").toArray(),points=data.value("points").toArray();
    if(channels.isEmpty()||channels.size()>6||points.isEmpty()||points.size()>256)return 2;
    const int interval=data.value("updateIntervalMs").toInt(400);
    if(interval<100||interval>1000)return 2;
    const auto sourceOffsetValue=data.value("sourceTimeOffsetMillis");
    const int sourceOffset=sourceOffsetValue.toInt();
    if(!sourceOffsetValue.isUndefined()&&(!sourceOffsetValue.isDouble()
        ||sourceOffsetValue.toDouble()!=sourceOffset||sourceOffset<0||sourceOffset>10000))return 2;
    std::map<QString,std::unique_ptr<PowerComm::Iec104::Iec104Server>> servers;
    QHash<QString,int> ports;
    QSet<QString> offline;
    for(const auto &value:channels){
        const auto channel=value.toObject();const int port=channel.value("port").toInt();
        const QString id=channel.value("channelId").toString();
        if(port<1024||port>65535||id.isEmpty()||servers.count(id))return 2;
        auto server=std::make_unique<PowerComm::Iec104::Iec104Server>();
        QObject::connect(server.get(),&PowerComm::Iec104::Iec104Server::pointUpdateFinished,&app,[id](quint64,const PowerComm::Error &error){if(error)qWarning().noquote()<<id<<error.message;});
        QObject::connect(server.get(),&PowerComm::Iec104::Iec104Server::commandReceived,&app,[](quint8 type,quint32 ioa,const QString &,const QByteArray &){qWarning().noquote()<<"UNEXPECTED_CONTROL"<<type<<ioa;});
        ports[id]=port;
        server->start("127.0.0.1",quint16(port),1);servers.emplace(id,std::move(server));
    }
    for(const auto &value:points){const auto p=value.toObject();if(!servers.count(p.value("channelId").toString())||!p.value("value").isBool()&&!p.value("value").isDouble())return 2;}
    unsigned tick=0;bool announced=false;QString previousMode;
    QHash<QString,int> counts;
    for(const auto &value:points)++counts[value.toObject().value("channelId").toString()];
    QTimer timer;
    auto update=[&]{
        QFile scenario(QString::fromLocal8Bit(argv[2]));QJsonObject selected;
        if(scenario.open(QIODevice::ReadOnly)&&scenario.size()<65536)selected=QJsonDocument::fromJson(scenario.readAll()).object();
        const bool alarming=selected.value("mode")==QJsonValue("alarm");
        if(previousMode!=selected.value("mode").toString()){previousMode=selected.value("mode").toString();for(const auto &entry:servers)qInfo().noquote()<<previousMode<<entry.first<<"clients="<<entry.second->clientCount();}
        const auto overrides=selected.value("overrides").toObject();
        const auto qualities=selected.value("qualityOverrides").toObject();
        QSet<QString> requestedOffline;
        for(const auto &id:selected.value("offlineChannels").toArray())if(ports.contains(id.toString()))requestedOffline.insert(id.toString());
        for(const auto &entry:servers){
            if(requestedOffline.contains(entry.first)&&!offline.contains(entry.first))entry.second->stop();
            if(!requestedOffline.contains(entry.first)&&offline.contains(entry.first))entry.second->start("127.0.0.1",ports[entry.first],1);
        }
        offline=requestedOffline;
        const auto now=QDateTime::currentDateTimeUtc();
        const auto sourceNow=now.addMSecs(-sourceOffset);
        QHash<QString,int> ordinal;
        for(const auto &value:points){
            const auto p=value.toObject();const auto channel=p.value("channelId").toString();
            if(offline.contains(channel))continue;
            // Seed the interrogation snapshot once, then pace each source at
            // one ASDU per configured tick. Bursting a table can fill IEC104's
            // send window and indefinitely starve the final points.
            const int position=ordinal[channel]++;
            if(tick&&position!=int((tick-1)%unsigned(counts[channel])))continue;
            PowerComm::Iec104::DataUpdate u;u.spontaneous=tick!=0;
            u.ioa=p.value("ioa").toInt();u.typeId=p.value("typeId").toInt();
            const auto quality=qualities.value(p.value("sourcePointId").toString());
            if(quality.isDouble()&&quality.toDouble()==quality.toInt()&&quality.toInt()>=0&&quality.toInt()<=255)u.quality=quint8(quality.toInt());
            u.timestamp.kind=PowerComm::Iec104::TimestampKind::Cp56Time2a;
            u.timestamp.date=sourceNow.date();u.timestamp.time=sourceNow.time();
            auto current=p.value("value");
            if(u.typeId==36)current=current.toDouble()+p.value("amplitude").toDouble()*std::sin(double(tick)/20+u.ioa);
            // Selected alarms are deliberate simulator inputs, never fabricated Web state.
            if(alarming&&QStringList{"f3.alarm","s1.timeout","sf6.concentration","t2.temperature","l3.fault","level1.level"}.contains(p.value("sourcePointId").toString()))current=p.value("alarmValue");
            if(overrides.contains(p.value("sourcePointId").toString())){
                const auto candidate=overrides.value(p.value("sourcePointId").toString());
                if(u.typeId==30?candidate.isBool():candidate.isDouble())current=candidate;
            }
            u.value=u.typeId==30?QVariant(current.toBool()):QVariant(float(current.toDouble()));
            servers.at(p.value("channelId").toString())->requestPointUpdate(u);
        }
        ++tick;
        if(!announced){bool ready=true;for(const auto &entry:servers)ready=ready&&entry.second->isRunning();if(ready){QTextStream(stdout)<<"READY"<<Qt::endl;announced=true;}}
    };
    QObject::connect(&timer,&QTimer::timeout,&app,update);timer.start(interval);
    return app.exec();
}
