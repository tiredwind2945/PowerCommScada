#include <powercomm/iec104/iec104client.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QTextStream>
#include <QTimer>
#include <csignal>
#include <QHash>
#include <QSet>
#include <QJsonArray>
#include <array>
#include <cmath>
#include "measurement104.h"

namespace {
volatile std::sig_atomic_t stopping = 0;
void stop(int) { stopping = 1; }
QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
}

// Development observer only. Protocol, reconnect and GI use the external Framework.
// No control commands, configuration publication or product database access.
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName("powercomm-104-receiver");
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.setApplicationDescription("Local IEC104 receiving master; connects to a Forward listening endpoint.");
    parser.addOptions({{"verify-partition-history", "Verify the bounded 80-channel test address/value profile"},
        {"verify-single-source", "Verify one Boolean source with alternating IOA values", "points", "0"},
        {"verify-plant-c", "Verify 5000 Boolean and 5000 analog values at their IEC104 base addresses"},{"port", "Loopback server port", "port", "2405"},
        {"common-address", "ASDU common address", "address", "1"},
        {"points-per-channel", "Output points in each of the 80 channel blocks", "points", "1250"},
        {"state-dir", "Private directory for status and bounded received samples", "directory"},
        {"run-for", "Stop after this many seconds (0 means persistent)", "seconds", "0"}});
    parser.addOptions({{"journal", "New bounded receive evidence journal (Linux only)", "file"},
        {"gi-rounds", "Exact GI attempts per connection; disables automatic incomplete-GI retry", "rounds"},
        {"gi-budget-ms", "Hard per-attempt GI deadline", "milliseconds", "10000"},
        {"expected-points", "Exact unique IOA count required in every measured GI", "points"}});
    parser.addOption(QCommandLineOption("journal-zlib", "Use bounded lossless compressed evidence blocks"));
    parser.addOption(QCommandLineOption("gi-command-file", "Read a monotonic positive test command counter for extra measured GI", "file"));
    parser.addOption(QCommandLineOption("gi-command-only", "Issue measured GI only at the external round barrier"));
    parser.process(app);
    bool portOk = false, addressOk = false, durationOk = false, channelPointsOk = false, singleOk = false;
    const int port = parser.value("port").toInt(&portOk);
    const int address = parser.value("common-address").toInt(&addressOk);
    const int duration = parser.value("run-for").toInt(&durationOk);
    const int pointsPerChannel = parser.value("points-per-channel").toInt(&channelPointsOk);
    const int singlePoints = parser.value("verify-single-source").toInt(&singleOk);
    const bool plantC=parser.isSet("verify-plant-c");
    const int totalPoints = plantC?10000:singlePoints ? singlePoints : 80 * pointsPerChannel;
    if (!portOk || port < 1 || port > 65535 || !addressOk || address < 1 || address > 65534
        || !durationOk || duration < 0 || duration > 86400 || !channelPointsOk || !singleOk
        || singlePoints < 0 || singlePoints > 100000 || (singlePoints && parser.isSet("verify-partition-history"))
        || (plantC&&(singlePoints||parser.isSet("verify-partition-history")))
        || pointsPerChannel < 1 || pointsPerChannel > 100000 / 80 || totalPoints > 100000
        || parser.value("state-dir").isEmpty()) {
        QTextStream(stderr) << "Invalid port, common address, points-per-channel, duration or state directory\n";
        return 2;
    }
    bool roundsOk=false, budgetOk=false, expectedOk=false;
    const bool measuredGi=parser.isSet("gi-rounds");
    const int giRounds=parser.value("gi-rounds").toInt(&roundsOk);
    const int giBudget=parser.value("gi-budget-ms").toInt(&budgetOk);
    const int expectedPoints=parser.value("expected-points").toInt(&expectedOk);
    if ((measuredGi && (!roundsOk || giRounds<1 || giRounds>100 || !budgetOk || giBudget<1 || giBudget>180000
        || !expectedOk || expectedPoints<1 || expectedPoints>100000))
        || (!measuredGi && (parser.isSet("expected-points") || parser.isSet("gi-budget-ms")))
        || (parser.isSet("gi-command-only") && (!measuredGi || !parser.isSet("gi-command-file")))) return 2;
    Measurement104::Journal journal;
    if (!journal.open(parser.value("journal"), "receiver",parser.isSet("journal-zlib"))) return 3;
    QDir dir(parser.value("state-dir"));
    if (!dir.mkpath(".")) return 3;
    QLockFile lock(dir.filePath("receiver.lock"));
    if (!lock.tryLock()) return 3;
    QFile samples(dir.filePath("samples.jsonl"));
    if (!samples.open(QIODevice::WriteOnly | QIODevice::Append)) return 3;
    using PowerComm::Iec104::Iec104Client;
    Iec104Client client;
    client.setAsduAddr(quint16(address));
    client.setAutoReconnect(true);
    client.setReconnectIntervalMs(2000);
    quint64 received = 0, written = 0, dropped = 0, giComplete = 0, connections = 0;
    QByteArray pending;
    constexpr qsizetype queueLimit = 1024 * 1024;
    constexpr qint64 fileLimit = 4 * 1024 * 1024;
    const bool capacityProfile=parser.isSet("verify-partition-history") || singlePoints>0 || plantC;
    QHash<quint32,int> latestPhase;
    QSet<quint32> interrogationPoints;
    int lastInterrogationPoints = 0;
    quint64 invalidProfile=0;
    std::array<int,5> phases{};
    QJsonObject last;
    QString lastError;
    bool ioFailure = false;
    const QString startedAt = now();
    QJsonArray giAttempts;
    int giAttempt=0;
    quint64 giRequest=0;
    qint64 giStartedNs=0;
    bool giTimedOut=false;
    quint64 lastGiCommand=0;
    int giInvalid=0;
    QTimer giDeadline;
    giDeadline.setSingleShot(true);
    auto startGi = [&] {
        interrogationPoints.clear();
        giInvalid=0; ++giAttempt; giStartedNs=Measurement104::monotonicNs(); giTimedOut=false;
        giRequest=client.requestGeneralInterrogation();
        if (!giRequest) {
            giAttempts.append(QJsonObject{{"attempt",giAttempt},{"passed",false},{"reason","submission_rejected"}});
            return;
        }
        if (measuredGi) giDeadline.start(giBudget);
    };
    QObject::connect(&giDeadline, &QTimer::timeout, &app, [&] {
        giTimedOut=true;
        giAttempts.append(QJsonObject{{"attempt",giAttempt},{"passed",false},{"reason","deadline"},
            {"unique",interrogationPoints.size()}});
        // Do not issue another GI while the original request is unresolved.
    });
    QObject::connect(&client, &Iec104Client::pointSampleReceived, &app, [&](const auto &point) {
        ++received;
        if (measuredGi && point.causeOfTransmission==20 && giRequest) {
            if (point.ioa<1 || point.ioa>quint32(expectedPoints) || interrogationPoints.contains(point.ioa)
                || point.negative || point.test) ++giInvalid;
            interrogationPoints.insert(point.ioa);
        }
        if (journal.active() && !journal.append({{"kind","sample"},{"receivedNs",QString::number(Measurement104::monotonicNs())},
            {"connection",QString::number(connections)}, {"ioa",int(point.ioa)}, {"typeId",int(point.typeId)},
            {"cause",int(point.causeOfTransmission)}, {"value",QJsonValue::fromVariant(point.value)},
            {"quality",int(point.quality)}, {"qualityPresent",point.qualityPresent},
            {"test",point.test}, {"negative",point.negative},
            {"sourceTimeRaw",QString::fromLatin1(point.timestamp.raw.toHex())}})) ioFailure=true;
        if(capacityProfile) {
            if(point.causeOfTransmission==20)interrogationPoints.insert(point.ioa);
            int phase=4;
            const bool expectedIoa=plantC?((point.ioa>=1&&point.ioa<=5000)||(point.ioa>=16385&&point.ioa<=21384)):(point.ioa>=1&&point.ioa<=totalPoints);
            if(expectedIoa&&point.quality==0&&point.timestamp.kind==PowerComm::Iec104::TimestampKind::None) {
                if(plantC){if(point.ioa<=5000&&point.typeId==1)phase=point.value.toBool()==(point.ioa%2==0)?0:1;
                    else if(point.ioa>=16385&&point.typeId==13){const double expected=double(point.ioa-16384)/10.0;
                        phase=std::abs(point.value.toDouble()-expected)<0.001?0:1;}}
                else if(singlePoints>0){if(point.typeId==1)phase=point.value.toBool()==(point.ioa%2==0)?0:1;}
                else {const int channel=(point.ioa-1)/pointsPerChannel,offset=(point.ioa-1)%pointsPerChannel,index=offset*80+channel;
                    if(offset<pointsPerChannel-1&&point.typeId==1)phase=point.value.toBool()==(index%2!=0)?1:0;
                    else if(offset==pointsPerChannel-1&&point.typeId==13){const double delta=point.value.toDouble()-10-channel;if(delta>=0&&delta<=3&&delta==int(delta))phase=int(delta);}}
            }
            if(phase==4)++invalidProfile;
            if(expectedIoa) {
                auto it=latestPhase.find(point.ioa);if(it!=latestPhase.end())--phases[*it];
                latestPhase.insert(point.ioa,phase);++phases[phase];
            }
        }
        last = {{"receivedAt", now()}, {"commonAddress", point.commonAddress}, {"ioa", int(point.ioa)},
            {"typeId", point.typeId}, {"cause", point.causeOfTransmission}, {"test", point.test},
            {"negative", point.negative}, {"value", QJsonValue::fromVariant(point.value)},
            {"qualityPresent", point.qualityPresent}, {"quality", point.quality},
            {"sourceTime", QJsonObject{{"kind", int(point.timestamp.kind)},
                {"date", point.timestamp.date.toString(Qt::ISODate)},
                {"time", point.timestamp.time.toString(Qt::ISODateWithMs)},
                {"invalid", point.timestamp.invalid}, {"summerTime", point.timestamp.summerTime},
                {"raw", QString::fromLatin1(point.timestamp.raw.toHex())}}}};
        const auto row = QJsonDocument(last).toJson(QJsonDocument::Compact) + '\n';
        if (pending.size() + row.size() > queueLimit) ++dropped;
        else pending.append(row);
    });
    QObject::connect(&client, &Iec104Client::stateChanged, &app, [&](auto state) {
        if (state == Iec104Client::Connected) {
            ++connections; lastError.clear();
            latestPhase.clear(); phases.fill(0); interrogationPoints.clear(); lastInterrogationPoints=0;
            if (measuredGi) {
                if (connections==1) { giAttempt=0; if(!parser.isSet("gi-command-only"))startGi(); }
                else if (connections==2) giAttempts.append(QJsonObject{{"passed",false},{"reason","reconnected"}});
            } else client.sendGeneralInterrogation();
        }
    });
    QObject::connect(&client, &Iec104Client::generalInterrogationFinished, &app, [&](quint64 request, const PowerComm::Error &error) {
        if (measuredGi && request == giRequest) {
            giDeadline.stop();
            const double elapsedMs=double(Measurement104::monotonicNs()-giStartedNs)/1000000;
            if (!giTimedOut) giAttempts.append(QJsonObject{{"attempt",giAttempt},{"startedNs",QString::number(giStartedNs)},{"elapsedMs",elapsedMs},
                {"unique",interrogationPoints.size()}, {"invalid",giInvalid}, {"passed",!error && !giInvalid && elapsedMs<=giBudget && interrogationPoints.size()==expectedPoints}});
            giRequest=0;
            if (!parser.isSet("gi-command-only") && !error && !giTimedOut && client.isConnected() && giAttempt<giRounds) QTimer::singleShot(0,&app,startGi);
        }
        if(!error)++giComplete;
        lastInterrogationPoints=error?0:interrogationPoints.size();
        const auto connection=connections;
        if(!measuredGi&&capacityProfile&&lastInterrogationPoints<totalPoints)QTimer::singleShot(5000,&app,[&,connection]{
            if(client.isConnected()&&connections==connection){interrogationPoints.clear();client.sendGeneralInterrogation();}
        });
    });
    QObject::connect(&client, &Iec104Client::errorOccurred, &app, [&](const auto &error) { lastError = error.message.left(512); });
    auto pollGiCommand = [&] {
        if (measuredGi && parser.isSet("gi-command-file")) {
            QFile command(parser.value("gi-command-file"));
            if (command.open(QIODevice::ReadOnly)) {
                bool valid=false;const auto bytes=command.read(32);const auto counter=bytes.trimmed().toULongLong(&valid);
                if (!valid || bytes.size()>24 || counter<lastGiCommand) ioFailure=true;
                else if (counter>lastGiCommand) {
                    lastGiCommand=counter;
                    if (giRequest || !client.isConnected()) giAttempts.append(QJsonObject{{"passed",false},{"reason","extra_gi_busy_or_disconnected"}});
                    else startGi();
                }
            }
        }
    };
    QTimer commandTimer;
    commandTimer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&commandTimer,&QTimer::timeout,&app,pollGiCommand);
    if(parser.isSet("gi-command-file"))commandTimer.start(10);
    auto flush = [&] {
        if (!journal.flush()) ioFailure=true;
        if (!pending.isEmpty()) {
            if (samples.size() + pending.size() > fileLimit) {
                samples.close();
                const auto previous = dir.filePath("samples.previous.jsonl");
                if ((QFile::exists(previous) && !QFile::remove(previous))
                    || !QFile::rename(samples.fileName(), previous)
                    || !samples.open(QIODevice::WriteOnly | QIODevice::Truncate)) ioFailure = true;
            }
            if (!ioFailure && samples.write(pending) == pending.size() && samples.flush())
                written += quint64(pending.count('\n'));
            else ioFailure = true;
            pending.clear();
        }
        QJsonObject status{{"schemaVersion", 1}, {"pid", QString::number(app.applicationPid())},
            {"startedAt", startedAt}, {"updatedAt", now()}, {"host", "127.0.0.1"},
            {"port", port}, {"commonAddress", address}, {"connected", client.isConnected()},
            {"state", stopping ? "stopped" : ioFailure ? "io_error" : client.isConnected() ? "connected" : "waiting_for_server"},
            {"connections", QString::number(connections)}, {"samplesReceived", QString::number(received)},
            {"samplesWritten", QString::number(written)}, {"samplesDropped", QString::number(dropped)},
            {"generalInterrogationsCompleted", QString::number(giComplete)}, {"lastSample", last}, {"lastError", lastError}};
        if(measuredGi) status["giMeasurement"]=QJsonObject{{"requiredRounds",giRounds},{"budgetMs",giBudget},
            {"expectedPoints",expectedPoints},{"attempts",giAttempts},{"pending",giRequest!=0}, {"automaticRetry",false}};
        status["journalHealthy"]=journal.healthy();
        if(capacityProfile)status["capacityProfile"]=QJsonObject{{"pointsPerChannel",pointsPerChannel},
            {"totalPoints",totalPoints},{"unique",latestPhase.size()},
            {"lastGiUnique",lastInterrogationPoints},
            {"initial",phases[0]},{"changed",phases[1]},{"earlyAnalog",phases[2]},
            {"finalAnalog",phases[3]},{"invalidLatest",phases[4]},{"invalidReceived",QString::number(invalidProfile)}};
        QSaveFile file(dir.filePath("status.json"));
        const auto bytes = QJsonDocument(status).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) ioFailure = true;
        if (ioFailure) app.exit(3);
    };
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &app, [&] { flush(); if (stopping) app.quit(); });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [&] { stopping = 1; journal.append({{"kind","end"},{"success",!ioFailure}}); client.disconnect(); flush(); });
    std::signal(SIGTERM, stop); std::signal(SIGINT, stop);
    timer.start(250);
    if (duration) QTimer::singleShot(duration * 1000, &app, &QCoreApplication::quit);
    client.connectTo("127.0.0.1", port);
    return app.exec();
}
