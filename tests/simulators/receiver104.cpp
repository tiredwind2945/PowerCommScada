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
    parser.addOptions({{"port", "Loopback server port", "port", "2405"},
        {"common-address", "ASDU common address", "address", "1"},
        {"state-dir", "Private directory for status and bounded received samples", "directory"},
        {"run-for", "Stop after this many seconds (0 means persistent)", "seconds", "0"}});
    parser.process(app);
    bool portOk = false, addressOk = false, durationOk = false;
    const int port = parser.value("port").toInt(&portOk);
    const int address = parser.value("common-address").toInt(&addressOk);
    const int duration = parser.value("run-for").toInt(&durationOk);
    if (!portOk || port < 1 || port > 65535 || !addressOk || address < 1 || address > 65534
        || !durationOk || duration < 0 || duration > 86400 || parser.value("state-dir").isEmpty()) {
        QTextStream(stderr) << "Invalid port, common address, duration or state directory\n";
        return 2;
    }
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
    QJsonObject last;
    QString lastError;
    bool ioFailure = false;
    const QString startedAt = now();
    QObject::connect(&client, &Iec104Client::pointSampleReceived, &app, [&](const auto &point) {
        ++received;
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
        if (state == Iec104Client::Connected) { ++connections; lastError.clear(); client.sendGeneralInterrogation(); }
    });
    QObject::connect(&client, &Iec104Client::generalInterrogationComplete, &app, [&] { ++giComplete; });
    QObject::connect(&client, &Iec104Client::errorOccurred, &app, [&](const auto &error) { lastError = error.message.left(512); });
    auto flush = [&] {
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
        const QJsonObject status{{"schemaVersion", 1}, {"pid", QString::number(app.applicationPid())},
            {"startedAt", startedAt}, {"updatedAt", now()}, {"host", "127.0.0.1"},
            {"port", port}, {"commonAddress", address}, {"connected", client.isConnected()},
            {"state", stopping ? "stopped" : ioFailure ? "io_error" : client.isConnected() ? "connected" : "waiting_for_server"},
            {"connections", QString::number(connections)}, {"samplesReceived", QString::number(received)},
            {"samplesWritten", QString::number(written)}, {"samplesDropped", QString::number(dropped)},
            {"generalInterrogationsCompleted", QString::number(giComplete)}, {"lastSample", last}, {"lastError", lastError}};
        QSaveFile file(dir.filePath("status.json"));
        const auto bytes = QJsonDocument(status).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) ioFailure = true;
        if (ioFailure) app.exit(3);
    };
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &app, [&] { flush(); if (stopping) app.quit(); });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [&] { stopping = 1; client.disconnect(); flush(); });
    std::signal(SIGTERM, stop); std::signal(SIGINT, stop);
    timer.start(250);
    if (duration) QTimer::singleShot(duration * 1000, &app, &QCoreApplication::quit);
    client.connectTo("127.0.0.1", port);
    return app.exec();
}
