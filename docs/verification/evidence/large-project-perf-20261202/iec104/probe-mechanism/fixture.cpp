#include "FormalMixed104Receiver.h"
#include <powercomm/iec104/iec104server.h>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSet>
#include <QTcpServer>
#include <QThread>
#include <array>
#include <memory>
#include <stdexcept>

using formal_restart_timing::record;
using Device = PowerComm::Iec104::Iec104Server;
constexpr int channels = 80, pointsPerChannel = 2500, singles = 1250, points = channels * pointsPerChannel;

static void require(bool ok, const QString &why) {
    if (!ok) throw std::runtime_error(why.toStdString());
}
template<typename Predicate> static bool until(Predicate ready, int ms) {
    QDeadlineTimer deadline(ms);
    do {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (ready()) return true;
        QThread::msleep(5);
    } while (!deadline.hasExpired());
    return false;
}

static void measure(const QStringList &args) {
    require(args.size() == 4, "usage: fixture FORWARD CLONED-DATA-DIR PORTS-JSON");
    require(!formal_restart_timing::path().isEmpty() && qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_RESTART_POINTS")==points,
            "run through run.py with the profiled Forward and a new timeline");
    QFile portFile(args[3]);
    require(portFile.open(QIODevice::ReadOnly), "missing ports");
    const QJsonObject endpoints=QJsonDocument::fromJson(portFile.readAll()).object();
    const auto inputs=endpoints.value("inputs").toArray();
    const auto outputPort=endpoints.value("output").toInt();
    require(inputs.size()==channels && outputPort>0 && outputPort<65536,"invalid 80-channel fixture");

    std::array<std::unique_ptr<Device>,channels> sources;
    std::array<int,channels> submitted{};
    int total=0, giFailures=0;
    QObject subscriptions;
    for(int channel=0;channel<channels;++channel) {
        auto &source=sources[channel];
        source=std::make_unique<Device>();
        QObject::connect(source.get(),&Device::interrogationEvent,&subscriptions,
            [&,channel](const PowerComm::Iec104::ServerInterrogationEvent &event) {
                using Stage=PowerComm::Iec104::InterrogationStage;
                if (event.stage==Stage::Submitted) {
                    if (event.pointCount!=pointsPerChannel || ++submitted[channel]!=1) ++giFailures;
                    total+=event.pointCount;
                    if(total==pointsPerChannel || total==points)
                        record("source_gi_submitted",{{"totalPoints",total},{"totalGis",total/pointsPerChannel}});
                } else if (event.stage==Stage::Aborted || event.stage==Stage::Rejected || event.stage==Stage::TimedOut) {
                    ++giFailures;
                }
            });
        const int port=inputs[channel].toInt();
        require(port>0 && port<65536,"invalid source port");
        for(int offset=0;offset<pointsPerChannel;++offset) {
            const int i=offset*channels+channel;
            const bool analog=offset>=singles;
            const int address=analog ? 0x4001+offset-singles : offset+1;
            source->setPointValue(address,analog?2:1,i%2==0,float(10+i%100));
        }
        source->start("127.0.0.1",port,1);
        require(until([&]{return source->isRunning();},5000),QString("failed to listen on source %1 port %2").arg(channel).arg(port));
    }
    QTcpServer outputCheck;
    require(outputCheck.listen(QHostAddress::LocalHost,quint16(outputPort)),"output port already in use");
    outputCheck.close();

    const auto directory=QDir(args[2]);
    QProcess process;
    process.setStandardErrorFile(directory.filePath("forward-stderr.log"));
    process.setStandardOutputFile(directory.filePath("forward-stdout.log"));
    auto stop=qScopeGuard([&] {
        if (process.state()!=QProcess::NotRunning) {
            process.terminate();
            if (!process.waitForFinished(30000)) {process.kill();process.waitForFinished(5000);}
        }
    });
    record("forward_restart_spawn",{{"round",1},{"batchOutput",qEnvironmentVariableIntValue("POWERCOMM_IEC104_BATCH_OUTPUT")},{"boundary","isolated_node"}});
    process.start(args[1],{"--managed-snapshot",directory.filePath("applied.json"),"--data-dir",directory.absolutePath(),
                          "--managed-node-id","formal-node-200000-gi","--managed-authority-id","formal-test"});
    require(process.waitForStarted(5000),"Forward failed to start");
    record("forward_restart_spawned");
    QFile timeline(QString::fromLocal8Bit(formal_restart_timing::path()));
    require(timeline.open(QIODevice::ReadOnly),"missing timeline");
    const bool diagnosis=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OUTPUT_DIAGNOSIS")==1;
    bool firstInput=false,allInput=false,allOutput=false,allOutcomes=false;
    QByteArray pending;
    const auto guard=[&] {
        require(process.state()==QProcess::Running,"Forward terminated before measurement completed");
        require(giFailures==0,"source interrogation incomplete or duplicated");
    };
    const auto readProgress=[&] {
        guard();
        pending+=timeline.readAll();
        while(true) {
            const auto newline=pending.indexOf('\n');
            if(newline<0)break;
            const auto object=QJsonDocument::fromJson(pending.first(newline)).object();
            pending.remove(0,newline+1);
            const auto event=object.value("event").toString();
            if(event=="input_observed") firstInput=true;
            if(event=="batch_outcomes_complete" && object.value("total").toInt()==points) allOutcomes=true;
            if(object.value("unique").toInt()==points) {
                allInput|=(event=="input_observed");
                allOutput|=(event=="output_modeled");
            }
        }
    };
    require(until([&]{readProgress();return firstInput;},180000),"first fresh source point missing");
    record("secondary_receiver_connect");
    FormalMixed104Receiver receiver(channels,singles,pointsPerChannel-singles);
    receiver.connectTo(quint16(outputPort));
    require(until([&]{guard();return receiver.isConnected();},15000),"receiver connection failed");
    record("secondary_receiver_connected");
    require(until([&]{
        readProgress();
        return allInput && total==points && (!diagnosis || allOutcomes);
    },720000),"input or diagnostic outcome coverage incomplete");
    record("receiver_input_coverage_ready",{{"outputAlreadyComplete",allOutput},{"sourcePoints",total}});
    QDeadlineTimer giDeadline(720000);
    do {
        require(receiver.beginGi(),"failed to request GI");
        require(until([&]{guard();return receiver.finished();},180000),"receiver timed out during GI");
        if(diagnosis) {
            record("failure_diagnosis_gi",{{"negative",receiver.negativeConfirmation()},{"unique",receiver.uniquePoints()},
                {"samples",qint64(receiver.samples())},{"strictGiComplete",receiver.passed()}});
            break;
        }
        if(receiver.passed())break;
        require(receiver.negativeConfirmation(),receiver.diagnostic());
        until([]{return false;},250);
    }while(!giDeadline.hasExpired());
    if(!diagnosis){
    require(receiver.passed() && receiver.uniquePoints()==points && receiver.samples()==points,receiver.diagnostic());
    require(until([&]{readProgress();return allOutput;},10000),"missing terminal local-model evidence");
    record("isolated_node_restart_verified",{{"samples",qint64(receiver.samples())},{"sourceGis",channels},{"sourcePoints",total},
            {"receiverErrors",qint64(receiver.failures())},{"batchOutput",qEnvironmentVariableIntValue("POWERCOMM_IEC104_BATCH_OUTPUT")}});
    }
    receiver.disconnect();
    process.terminate();
    require(process.waitForFinished(30000) && process.exitStatus()==QProcess::NormalExit && process.exitCode()==0,"Forward did not stop cleanly");
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {measure(app.arguments());}
    catch(const std::exception &error) {qCritical().noquote()<<error.what();return 1;}
    return 0;
}
