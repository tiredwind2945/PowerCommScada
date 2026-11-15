// Isolated Framework runtime probe, not a replacement for full product acceptance.
#include <powercomm/app/powercommapp.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QSaveFile>
#include <QTimer>
#include <csignal>
#include "measurement104.h"
#include "profile104.h"

using namespace PowerComm::App;
namespace { volatile std::sig_atomic_t stopping = 0; void stop(int) { stopping = 1; } }

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOptions({{"channels", "Input listener count", "count", "80"},
        {"points", "Total point count, divisible by channels", "count", "60000"},
        {"port-base", "First loopback source port", "port", "30000"},
        {"output-port", "Loopback output listener", "port", "31000"},
        {"profile", "analog, analog-heavy or status-heavy", "name", "analog"},
        {"start-gate", "Source load gate used to distinguish setup publications", "file"},
        {"status", "New status JSON file", "file"}, {"journal", "Optional bounded journal", "file"}});
    parser.addOption(QCommandLineOption("journal-zlib", "Use bounded lossless compressed evidence blocks"));
    parser.process(app);
    auto number = [&](const char *key, int low, int high) {
        bool ok=false; const int value=parser.value(key).toInt(&ok);
        return ok && value>=low && value<=high ? value : -1;
    };
    const int channels=number("channels",1,80), points=number("points",1,100000);
    const int base=number("port-base",1024,65455), port=number("output-port",1024,65535);
    const QString profile=parser.value("profile");
    const QString statusPath=parser.value("status");
    if (!valid104Profile(profile) || channels<0 || points<channels || points%channels || base<0 || port<0
        || (port>=base && port<base+channels) || statusPath.isEmpty() || QFile::exists(statusPath)) return 2;
    Measurement104::Journal journal;
    if (!journal.open(parser.value("journal"), "gateway",parser.isSet("journal-zlib"))) return 2;
    ProjectModel model;
    ChannelDefinition output;
    output.id={"output"}; output.name="output"; output.role=ChannelRole::Server;
    Iec104ServerConfig outConfig;
    outConfig.listenAddress="127.0.0.1"; outConfig.port=quint16(port);
    outConfig.independentSessions=true; outConfig.maximumConnections=3;
    output.config=outConfig;
    model.channels.append(output);
    for (int c=0;c<channels;++c) {
        const QString id=QString("input-%1").arg(c), group=QString("group-%1").arg(c);
        ChannelDefinition input; input.id={id}; input.name=id;
        Iec104ClientConfig config; config.remoteAddress="127.0.0.1";
        config.port=quint16(base+c); config.stationTimeZone="UTC"; config.reconnectIntervalMs=100;
        input.config=config; model.channels.append(input);
        model.mappingGroups.append({{group},group,true});
        ForwardRule rule{{QString("forward-%1").arg(c)},{id},{"output"},{group},true};
        rule.sendPolicy.mode=ForwardSendMode::EveryUpdate;
        model.forwardRules.append(rule);
        for (int offset=0;offset<points/channels;++offset) {
            const int ioa=c*(points/channels)+offset+1;
            const QString source=QString("source-%1").arg(ioa), target=QString("target-%1").arg(ioa);
            const auto type=profile104Type(profile,quint64(offset)*channels+c,channels);
            const auto kind=type==1?PointKind::Status:PointKind::Measurement;
            const auto valueType=type==1?ValueType::Boolean:ValueType::Real;
            model.points.append({{source},source,{},kind,valueType,{}});
            model.points.append({{target},target,{},kind,valueType,{}});
            model.bindings.append({{source},{source},{id},BindingMode::DataInput,Iec104Address{quint32(offset+1),type},true});
            model.bindings.append({{target},{target},{"output"},BindingMode::DataOutput,Iec104Address{quint32(ioa),type},true});
            model.mappings.append({{QString("mapping-%1").arg(ioa)},{source},{target},MappingOperation::Direct,1,0,true,{group}});
        }
    }
    ProjectRuntime runtime;
    QSet<QString> initialized;
    quint64 errors=0, rejected=0;
    QString lastError;
    QObject::connect(&runtime,&ProjectRuntime::runtimeError,&app,[&](const AppError &error) { ++errors; lastError=error.message; });
    QObject::connect(&runtime,&ProjectRuntime::outputRequestRejected,&app,[&](const BindingId &,const AppError &error) { ++rejected; lastError=error.message; });
    QObject::connect(runtime.channelManager(),&ChannelManager::dataReceived,&app,[&](const EndpointDataEvent &event) {
        if (!journal.active()) return;
        const auto address=std::get_if<Iec104Address>(&event.address);
        const auto metadata=std::get_if<Iec104EventMetadata>(&event.protocolMetadata);
        if (address) journal.append({{"kind","input"},{"channel",event.channelId.value},
            {"ioa",int(address->ioa)}, {"generation",QString::number(event.generation)},
            {"cause",metadata?int(metadata->causeOfTransmission):-1},{"typeId",int(address->typeId)},
            {"value",std::visit([](const auto &v){return QJsonValue(v);},event.value)}});
    });
    QObject::connect(runtime.channelManager(),&ChannelManager::requestProgressed,&app,[&](const RequestProgress &event) {
        if (journal.active() && event.channelId.value=="output") journal.append({{"kind","output-progress"},
            {"requestId",QString::number(event.id.value)},{"binding",event.bindingId.value},
            {"load",QFile::exists(parser.value("start-gate"))},
            {"propagation",QString::number(event.propagation.propagationId.value)}, {"stage",int(event.stage)}});
    });
    QObject::connect(runtime.channelManager(),&ChannelManager::requestCompleted,&app,[&](const RequestOutcome &event) {
        if (event.channelId.value=="output" && event.disposition==RequestDisposition::Succeeded)
            initialized.insert(event.bindingId.value);
    });
    const auto loaded=runtime.load(model, {});
    if (!loaded) { qCritical().noquote()<<loaded.error().message; return 2; }
    const auto started=runtime.start();
    if (!started) { qCritical().noquote()<<started.error().message; return 2; }
    int result=0;
    auto save=[&] {
        const auto input=runtime.inputDeliveryStatistics();
        const auto outputStats=runtime.outputDeliveryStatistics();
        QJsonObject status{{"schemaVersion",1},{"scope","framework-runtime-probe"},{"systemAcceptance",false},
            {"state",int(runtime.state())},{"initializedOutputPoints",initialized.size()},
            {"ready",initialized.size()==points && runtime.state()==ProjectRuntimeState::Running},
            {"inputPending",double(input.pendingEvents)},{"inputHighWater",double(input.highWaterEvents)},
            {"inputOverflows",QString::number(input.overflows)},{"inputDiscarded",QString::number(input.discardedEvents)},
            {"inputBatch",QJsonObject{{"receiveCalls",QString::number(input.batchReceiveCalls)},
                {"largestReceiveBatch",double(input.largestReceiveBatch)},{"drainTurns",QString::number(input.drainTurns)},
                {"drainedSamples",QString::number(input.drainedSamples)},{"largestDrainTurn",double(input.largestDrainTurn)},
                {"maximumDrainNanoseconds",QString::number(input.maximumDrainNanoseconds)}}},
            {"outputPending",double(outputStats.pendingRequests)},{"outputRetrying",double(outputStats.retryingBindings)},
            {"errors",QString::number(errors)},{"outputRejected",QString::number(rejected)},
            {"outputBatch",QJsonObject::fromVariantMap(runtime.channelManager()->outputStatistics({"output"}))},
            {"lastError",lastError},{"journalHealthy",journal.healthy()}};
        QSaveFile file(statusPath);
        const auto data=QJsonDocument(status).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit() || !journal.flush()) {
            result=3; app.quit();
        }
    };
    QTimer timer;
    QObject::connect(&timer,&QTimer::timeout,&app,[&] { save(); if (stopping) app.quit(); });
    QObject::connect(&app,&QCoreApplication::aboutToQuit,&app,[&] {
        (void)runtime.stop(); journal.append({{"kind","end"},{"success",result==0}}); save();
    });
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
    timer.start(250);
    app.exec();
    return result;
}
