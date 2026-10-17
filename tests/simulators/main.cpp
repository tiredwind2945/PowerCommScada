#include "simulatorconfig.h"
#include "simulatorruntime.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QLoggingCategory>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QTextStream>
#include <csignal>

namespace {
volatile std::sig_atomic_t stopRequested = 0;
void requestStop(int) { stopRequested = 1; }

// The simulator owns its diagnostics. No per-point console stream can grow without bound.
class RotatingLog {
public:
    explicit RotatingLog(QString path) : m_path(std::move(path)) {}
    void write(QtMsgType type, const QMessageLogContext &context, const QString &message) {
        QMutexLocker lock(&m_mutex);
        if (QFileInfo(m_path).size() >= 1024 * 1024) {
            QFile::remove(m_path + ".3");
            for (int index = 2; index >= 1; --index)
                if (QFile::exists(m_path + '.' + QString::number(index)))
                    QFile::rename(m_path + '.' + QString::number(index), m_path + '.' + QString::number(index + 1));
            QFile::rename(m_path, m_path + ".1");
        }
        QFile file(m_path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
            const QJsonObject row{{"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                {"level", int(type)}, {"category", QString::fromUtf8(context.category)}, {"message", message.left(2048)}};
            file.write(QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n');
        }
    }
private:
    QString m_path;
    QMutex m_mutex;
};
RotatingLog *activeLog = nullptr;
void messageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (activeLog) activeLog->write(type, context, message);
}
bool writeJson(const QString &path, const QJsonObject &value)
{
    QSaveFile file(path); const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Indented);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName("powercomm-device-simulator"); app.setApplicationVersion("1.0");
    QCommandLineParser parser;
    parser.setApplicationDescription("Development-only IEC104 / IEC61850 MMS source. Local completion does not prove remote receipt.");
    parser.addHelpOption(); parser.addVersionOption();
    parser.addOptions({
        {{"c", "config"}, "Versioned simulator JSON configuration", "path"},
        {"state-dir", "Private local state directory (scenario/status/rotating log)", "path", "runtime/device-simulator"},
        {"check-config", "Validate configuration and bounded SCL syntax without opening listeners"},
        {"export-forward", "Write a standalone Forward acquisition model without modifying a running project", "path"},
        {"run-for", "Exit gracefully after N seconds; 0 runs until stopped", "seconds", "0"}});
    parser.process(app);
    const auto report = [](const QString &message) { QTextStream(stderr) << message << Qt::endl; };
    if (!parser.isSet("config")) { report("--config is required"); return 2; }
    bool valid = false; const int seconds = parser.value("run-for").toInt(&valid);
    if (!valid || seconds < 0 || seconds > 604800) { report("--run-for must be 0..604800"); return 2; }
    PowerCommSimulator::SimulatorConfig config; QString error;
    if (!PowerCommSimulator::loadConfig(parser.value("config"), &config, &error)) { report(error); return 2; }
    if (parser.isSet("export-forward")) {
        const auto project = PowerCommSimulator::acquisitionProject(config, &error);
        if (project.isEmpty() || !writeJson(parser.value("export-forward"), project)) { report(error.isEmpty() ? "Cannot export Forward acquisition model" : error); return 2; }
        QTextStream(stdout) << "Exported standalone Forward acquisition model" << Qt::endl;
        return 0;
    }
    if (parser.isSet("check-config")) {
        QTextStream(stdout) << "Configuration v1 and SCL syntax valid; MMS references are verified when started" << Qt::endl;
        return 0;
    }
    const auto directory = QDir(parser.value("state-dir")).absolutePath();
    if (!QDir().mkpath(directory)) { report("Cannot create state directory"); return 2; }
    QLockFile lock(QDir(directory).filePath("simulator.lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) { report("Simulator state directory is already locked"); return 3; }
    RotatingLog log(QDir(directory).filePath("simulator.log"));
    activeLog = &log;
    const auto previousHandler = qInstallMessageHandler(messageHandler);
    QLoggingCategory::setFilterRules("powercomm.comm.packet.*=false\npowercomm.comm.performance.*=false");
    int result = 0;
    {
        PowerCommSimulator::SimulatorRuntime runtime(std::move(config), directory);
        QObject::connect(&runtime, &PowerCommSimulator::SimulatorRuntime::finished, &app, &QCoreApplication::exit, Qt::QueuedConnection);
        std::signal(SIGINT, requestStop); std::signal(SIGTERM, requestStop);
        QTimer shutdownSignals; shutdownSignals.setInterval(100);
        QObject::connect(&shutdownSignals, &QTimer::timeout, &runtime, [&] { if (stopRequested) runtime.stop(); });
        shutdownSignals.start();
        if (seconds) QTimer::singleShot(seconds * 1000, &runtime, &PowerCommSimulator::SimulatorRuntime::stop);
        QTimer::singleShot(0, &runtime, [&] {
            QString startError;
            if (!runtime.start(&startError) && !startError.isEmpty()) { report(startError); app.exit(2); }
        });
        result = app.exec();
    }
    qInstallMessageHandler(previousHandler); activeLog = nullptr;
    return result;
}
