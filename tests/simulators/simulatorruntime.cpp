#include "simulatorruntime.h"

#include <powercomm/iec104/iec104server.h>
#include <powercomm/iec61850/iec61850server.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTextStream>

namespace PowerCommSimulator {
namespace {
QString utcNow() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
bool saveJson(const QString &path, const QJsonObject &object)
{
    QSaveFile file(path);
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
}

struct SimulatorRuntime::Device {
    DeviceConfig config;
    std::unique_ptr<PowerComm::Iec104::Iec104Server> iec104;
    std::unique_ptr<PowerComm::Iec61850::Iec61850Server> mms;
    bool online = false, starting = false, stopping = false, terminal = false;
    int initialized = 0, cursor = 0, validation = 0;
    quint64 pending = 0, submitted = 0, completed = 0, failed = 0, deferred = 0;
    int pendingPoint = -1;
    bool pendingInitial = false, validating = false;
    QVariant pendingValue;
    QString pendingSourceTime, pendingQuality;
    qint64 pendingAt = 0, nextSendAt = 0, lifecycleAt = 0;
    QVector<qint64> due;
    QVector<QJsonObject> latest;
    QString lastError;
    QSet<quint64> activeSessions;
};

SimulatorRuntime::SimulatorRuntime(SimulatorConfig config, QString directory, QObject *parent)
    : QObject(parent), m_config(std::move(config)), m_stateDirectory(std::move(directory))
{
    m_tick.setInterval(20);
    m_maintenance.setInterval(500);
    connect(&m_tick, &QTimer::timeout, this, &SimulatorRuntime::tick);
    connect(&m_maintenance, &QTimer::timeout, this, [this] { pollScenario(); writeStatus(); });
}
SimulatorRuntime::~SimulatorRuntime()
{
    m_tick.stop(); m_maintenance.stop();
    for (const auto &device : m_devices)
        if (device->mms && !device->terminal) device->mms->shutdownAndWait(5000);
}

bool SimulatorRuntime::start(QString *error)
{
    if (!m_models.isValid() || !QDir().mkpath(m_stateDirectory)) { *error = "Cannot create simulator state/model directory"; return false; }
    m_clock.start(); m_startedAt = utcNow();
    const auto scenarioPath = QDir(m_stateDirectory).filePath("scenario.json");
    if (!QFile::exists(scenarioPath) && !saveJson(scenarioPath, {{"schemaVersion", 1}, {"revision", 1}, {"scenario", "normal"}, {"overrides", QJsonObject{}}})) {
        *error = "Cannot create scenario.json"; return false;
    }
    pollScenario();
    if (!m_scenarioError.isEmpty()) { *error = m_scenarioError; return false; }
    for (const auto &config : m_config.devices) {
        auto instance = std::make_unique<Device>(); instance->config = config;
        instance->due.fill(0, config.points.size()); instance->latest.resize(config.points.size());
        auto *device = instance.get();
        m_devices.emplace_back(std::move(instance));
        if (config.protocol == "iec104") {
            device->iec104 = std::make_unique<PowerComm::Iec104::Iec104Server>();
            device->iec104->setServerOptions(config.maximumConnections, true);
            connect(device->iec104.get(), &PowerComm::Iec104::Iec104Server::stateChanged, this, [this, device](bool running) {
                device->online = running; device->starting = false;
                if (running) { device->initialized = 0; device->due.fill(0); }
                else device->stopping = false;
                if (m_stopping && !running) { device->terminal = true; settleStop(); }
            });
            connect(device->iec104.get(), &PowerComm::Iec104::Iec104Server::stopped, this, [this, device] {
                device->online = false; device->stopping = false;
                if (m_stopping) { device->terminal = true; settleStop(); }
            });
            connect(device->iec104.get(), &PowerComm::Iec104::Iec104Server::startFailed, this, [this, device](const PowerComm::Error &reason) {
                device->starting = false;
                fail(device->config.id + ": listen failed: " + reason.message, 3);
            });
            connect(device->iec104.get(), &PowerComm::Iec104::Iec104Server::pointUpdateFinished, this,
                [this, device](quint64 id, const PowerComm::Error &reason) { complete(*device, id, !reason, reason.message); });
            connect(device->iec104.get(), &PowerComm::Iec104::Iec104Server::sessionActiveChanged, this,
                [device](quint64 id, bool active) { if (active) device->activeSessions.insert(id); else device->activeSessions.remove(id); });
            connect(device->iec104.get(), &PowerComm::Iec104::Iec104Server::sessionClosed, this,
                [device](quint64 id) { device->activeSessions.remove(id); });
        } else {
            // Immutable private copy: later source edits cannot change a reconnect's model.
            const auto snapshot = m_models.filePath(config.id + ".scd");
            QFile file(snapshot);
            if (!file.open(QIODevice::WriteOnly) || file.write(config.modelBytes) != config.modelBytes.size()) { *error = "Cannot snapshot MMS model"; return false; }
            file.close();
            device->mms = std::make_unique<PowerComm::Iec61850::Iec61850Server>();
            device->mms->setScdFile(snapshot); device->mms->setIedFilter({config.ied});
            device->mms->setIedBindings({{config.listenAddress, config.ied, "A", config.accessPoint}});
            PowerComm::Iec61850::ServerServiceOptions options;
            options.fileServiceEnabled = false; options.dynamicDataSetServiceEnabled = false;
            options.logServiceEnabled = false; options.editSettingGroupEnabled = false;
            options.maxMmsConnections = config.maximumConnections;
            const auto configured = device->mms->setServiceOptions(options);
            if (!configured) { *error = "MMS backend rejected service limits"; return false; }
            device->mms->setBatchedMonitoringEnabled(true);
            connect(device->mms.get(), &PowerComm::Iec61850::Iec61850Server::stateChanged, this, [this, device](auto state) {
                using Server = PowerComm::Iec61850::Iec61850Server;
                device->online = state == Server::Running;
                device->starting = state == Server::Starting;
                device->stopping = state == Server::Stopping;
                if (state == Server::Running) { device->initialized = 0; device->validation = 0; device->due.fill(0); }
            });
            connect(device->mms.get(), &PowerComm::Iec61850::Iec61850Server::shutdownFinished, this, [this, device] {
                device->terminal = true; device->online = false; device->starting = false; device->stopping = false; settleStop();
            });
            connect(device->mms.get(), &PowerComm::Iec61850::Iec61850Server::errorOccurred, this, [this, device](const PowerComm::Error &reason) {
                fail(device->config.id + ": MMS error: " + reason.message, 4);
            });
            connect(device->mms.get(), &PowerComm::Iec61850::Iec61850Server::dataUpdateFinished, this,
                [this, device](quint64 id, auto result) {
                    const bool success = result == PowerComm::Iec61850::Iec61850Server::DataUpdateResult::Updated;
                    complete(*device, id, success, success ? QString{} : "MMS update rejected/cancelled/timed out");
                });
            connect(device->mms.get(), &PowerComm::Iec61850::Iec61850Server::dataReadFinished, this,
                [this, device](quint64 id, bool found, const QVariant &value) {
                    if (!device->validating || id != device->pending) return;
                    device->pending = 0; device->validating = false;
                    const auto &point = device->config.points.at(device->validation / 3);
                    bool valid = found;
                    if (device->validation % 3 == 0) {
                        const int type = value.metaType().id();
                        if (point.kind == PointKind::SinglePoint) valid = valid && type == QMetaType::Bool;
                        else if (point.kind == PointKind::Real) valid = valid && (type == QMetaType::Float || type == QMetaType::Double);
                        else valid = valid && (type == QMetaType::Int || type == QMetaType::UInt || type == QMetaType::LongLong || type == QMetaType::ULongLong);
                    }
                    if (!valid) { fail(device->config.id + ": missing or mismatched MMS value/q/t for " + point.id, 4); return; }
                    ++device->validation;
                    QTimer::singleShot(0, this, &SimulatorRuntime::tick);
                });
        }
    }
    m_tick.start(); m_maintenance.start();
    writeStatus(); tick(); return !m_stopping;
}

void SimulatorRuntime::startDevice(Device &device)
{
    device.starting = true; device.lifecycleAt = m_clock.elapsed();
    device.initialized = 0; device.validation = 0; device.lastError.clear();
    device.activeSessions.clear();
    device.latest.fill(QJsonObject{});
    if (device.iec104) device.iec104->start(device.config.listenAddress, device.config.port, quint16(device.config.commonAddress));
    else {
        const auto result = device.mms->startServer(device.config.listenAddress, device.config.port);
        if (!result) { device.starting = false; fail(device.config.id + ": MMS start rejected", 3); }
    }
}

void SimulatorRuntime::validateMms(Device &device)
{
    const auto &point = device.config.points.at(device.validation / 3);
    const QString reference = device.validation % 3 == 0 ? point.reference
        : device.validation % 3 == 1 ? point.qualityReference : point.timeReference;
    device.validating = true; device.pendingAt = m_clock.elapsed();
    device.pending = device.mms->requestDataRead(device.config.ied, device.config.accessPoint, device.config.domain + '/' + reference);
    if (!device.pending) { device.validating = false; fail(device.config.id + ": MMS model validation request rejected", 4); }
}

void SimulatorRuntime::submit(Device &device, int index, bool initial)
{
    const auto &point = device.config.points.at(index);
    const auto time = QDateTime::currentDateTimeUtc();
    device.pendingValue = pointValue(point, m_scenario, m_clock.elapsed());
    device.pendingSourceTime = time.toString(Qt::ISODateWithMs);
    device.pendingQuality = m_scenario.name == "bad-quality" || m_scenario.badQualityPoints.contains(point.id) ? "bad" : "good";
    device.pendingPoint = index; device.pendingInitial = initial;
    device.pendingAt = m_clock.elapsed();
    if (device.iec104) {
        PowerComm::Iec104::DataUpdate update;
        update.ioa = quint32(point.ioa); update.typeId = quint8(point.typeId); update.value = device.pendingValue;
        update.quality = device.pendingQuality == "bad" ? 0x80 : 0;
        update.spontaneous = !initial && !device.activeSessions.isEmpty();
        if (point.typeId == 30 || point.typeId == 31 || point.typeId == 36) {
            update.timestamp.kind = PowerComm::Iec104::TimestampKind::Cp56Time2a;
            update.timestamp.date = time.date(); update.timestamp.time = time.time();
        } else device.pendingSourceTime.clear(); // Untimed ASDUs cannot carry the local clock as a source time.
        device.pending = device.iec104->requestPointUpdate(update);
    } else {
        PowerComm::Iec61850::Quality quality;
        if (device.pendingQuality == "bad") quality.validity = PowerComm::Iec61850::QualityValidity::Invalid;
        device.pending = device.mms->requestDataUpdateAtAccessPoint(device.config.ied, device.config.accessPoint,
            device.config.domain + '/' + point.reference, device.pendingValue, quality, PowerComm::Iec61850::utcTimeFromDateTime(time));
    }
    if (!device.pending) { fail(device.config.id + ": point update was not accepted: " + point.id, 4); return; }
    ++device.submitted;
    device.nextSendAt = m_clock.elapsed() + (initial ? 0 : device.config.sendIntervalMs);
}

void SimulatorRuntime::complete(Device &device, quint64 id, bool success, const QString &error)
{
    if (!device.pending || device.validating || id != device.pending) return;
    device.pending = 0;
    if (success) {
        ++device.completed; device.lastError.clear();
        const auto &point = device.config.points.at(device.pendingPoint);
        device.latest[device.pendingPoint] = {{"id", point.id}, {"value", QJsonValue::fromVariant(device.pendingValue)},
            {"quality", device.pendingQuality}, {"sourceTime", device.pendingSourceTime.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(device.pendingSourceTime)},
            {"localCompletedAt", utcNow()}};
        device.due[device.pendingPoint] = m_clock.elapsed() + point.intervalMs;
        if (device.pendingInitial) ++device.initialized;
        if (device.pendingInitial) QTimer::singleShot(0, this, &SimulatorRuntime::tick);
    } else {
        ++device.failed; device.lastError = error.left(512);
        if (device.pendingInitial) { fail(device.config.id + ": initial update failed: " + error, 4); return; }
        // No retry FIFO: the next scheduled sample is explicit; failures remain counted.
        device.due[device.pendingPoint] = m_clock.elapsed() + qMax(1000, device.config.sendIntervalMs);
    }
}

void SimulatorRuntime::tick()
{
    const auto now = m_clock.elapsed();
    if (m_stopping) {
        for (const auto &device : m_devices) {
            if (device->terminal || device->stopping) continue;
            if (device->pending && now - device->pendingAt < 5500) continue;
            if (device->iec104 && !device->online && !device->starting) { device->terminal = true; continue; }
            device->stopping = true;
            if (device->iec104) device->iec104->stop();
            else device->mms->shutdown();
        }
        settleStop();
        if (!m_finished && now - m_stopAt > 10000) {
            m_exitCode = 6; m_lastError = "Simulator shutdown deadline exceeded"; m_finished = true;
            writeStatus(); emit finished(m_exitCode);
        }
        return;
    }
    for (const auto &instance : m_devices) {
        auto &device = *instance;
        if (device.pending) {
            ++device.deferred;
            if (now - device.pendingAt > 5500) { fail(device.config.id + ": protocol completion deadline exceeded", 5); return; }
            continue;
        }
        if (device.starting || device.stopping) {
            if (now - device.lifecycleAt > 15000) { fail(device.config.id + ": listener transition deadline exceeded", 5); return; }
            continue;
        }
        if (deviceOffline(device.config, m_scenario)) {
            if (device.online) {
                device.stopping = true; device.lifecycleAt = now;
                if (device.iec104) device.iec104->stop(); else device.mms->stopServer();
            }
            continue;
        }
        if (!device.online) { startDevice(device); if (m_stopping) return; continue; }
        if (device.mms && device.validation < device.config.points.size() * 3) { validateMms(device); continue; }
        if (device.initialized < device.config.points.size()) { submit(device, device.initialized, true); if (m_stopping) return; continue; }
        if (now < device.nextSendAt) continue;
        const int count = device.config.points.size();
        for (int visited = 0; visited < count; ++visited) {
            const int index = device.cursor++ % count;
            if (device.due.at(index) <= now) { submit(device, index, false); break; }
        }
        if (device.cursor >= count) device.cursor %= count;
        if (m_stopping) return;
    }
    bool ready = true;
    for (const auto &device : m_devices) {
        ready = ready && (deviceOffline(device->config, m_scenario)
            ? !device->online && !device->starting && !device->stopping
            : device->online && device->initialized == device->config.points.size());
    }
    if (!m_announced && ready) {
        m_announced = true;
        QTextStream(stdout) << "READY " << QDir(m_stateDirectory).filePath("status.json") << Qt::endl;
        writeStatus();
    }
}

void SimulatorRuntime::pollScenario()
{
    if (m_stopping) return;
    QFile file(QDir(m_stateDirectory).filePath("scenario.json"));
    QByteArray bytes;
    if (file.open(QIODevice::ReadOnly)) bytes = file.read(256 * 1024 + 1);
    const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    if (hash == m_scenarioHash) return;
    m_scenarioHash = hash;
    Scenario candidate; QString error;
    if (!parseScenario(bytes, m_config, &candidate, &error) || candidate.revision <= m_scenario.revision) {
        ++m_rejectedScenarios;
        m_scenarioError = error.isEmpty() ? "Scenario revision must increase" : error;
        qWarning().noquote() << m_scenarioError;
        return;
    }
    m_scenario = std::move(candidate); m_scenarioError.clear();
    for (const auto &device : m_devices) device->due.fill(0);
    qInfo().noquote() << "Applied scenario" << m_scenario.name << "revision" << m_scenario.revision;
}

QJsonObject SimulatorRuntime::status() const
{
    QJsonArray devices;
    bool ready = m_devices.size() == size_t(m_config.devices.size()), degraded = false;
    for (const auto &device : m_devices) {
        const bool offline = deviceOffline(device->config, m_scenario);
        const bool deviceReady = device->online && device->initialized == device->config.points.size();
        ready = ready && (offline ? !device->online && !device->starting && !device->stopping : deviceReady);
        degraded = degraded || !device->lastError.isEmpty();
        QJsonArray values;
        for (const auto &value : device->latest) if (!value.isEmpty()) values.append(value);
        devices.append(QJsonObject{{"id", device->config.id}, {"protocol", device->config.protocol},
            {"listenAddress", device->config.listenAddress}, {"port", device->config.port},
            {"online", device->online}, {"scenarioOffline", offline}, {"ready", deviceReady},
            {"connections", device->iec104 ? device->iec104->clientCount() : device->mms->clientCount()},
            {"pointCount", device->config.points.size()}, {"initialized", device->initialized},
            {"inFlight", device->pending != 0}, {"submitted", QString::number(device->submitted)},
            {"localCompleted", QString::number(device->completed)}, {"failed", QString::number(device->failed)},
            {"deferredTicks", QString::number(device->deferred)}, {"lastError", device->lastError}, {"points", values}});
    }
    QString state = ready ? (degraded ? "degraded" : "ready") : "starting";
    if (m_stopping) state = m_finished ? (m_exitCode ? "failed" : "stopped") : "stopping";
    QStringList badQualityPoints(m_scenario.badQualityPoints.begin(), m_scenario.badQualityPoints.end());
    badQualityPoints.sort();
    return {{"schemaVersion", 1}, {"pid", QString::number(QCoreApplication::applicationPid())},
        {"state", state}, {"ready", ready && !m_stopping}, {"scenario", m_scenario.name},
        {"scenarioRevision", m_scenario.revision}, {"badQualityPoints", QJsonArray::fromStringList(badQualityPoints)},
        {"rejectedScenarios", QString::number(m_rejectedScenarios)},
        {"lastScenarioError", m_scenarioError}, {"configSha256", QString::fromLatin1(m_config.sha256)},
        {"startedAt", m_startedAt}, {"updatedAt", utcNow()}, {"uptimeMs", QString::number(m_clock.isValid() ? m_clock.elapsed() : 0)},
        {"lastError", m_lastError}, {"devices", devices}};
}
void SimulatorRuntime::writeStatus()
{
    if (!saveJson(QDir(m_stateDirectory).filePath("status.json"), status()) && !m_stopping)
        fail("Cannot atomically persist simulator status", 5);
}
void SimulatorRuntime::fail(const QString &message, int exitCode)
{
    if (!m_lastError.isEmpty()) return;
    m_lastError = message.left(1024); m_exitCode = exitCode;
    qCritical().noquote() << m_lastError;
    stop();
}
void SimulatorRuntime::stop()
{
    if (m_stopping) return;
    m_stopping = true; m_stopAt = m_clock.elapsed(); m_maintenance.stop();
    writeStatus(); tick();
}
void SimulatorRuntime::settleStop()
{
    if (!m_stopping || m_finished) return;
    for (const auto &device : m_devices) if (!device->terminal) return;
    m_finished = true; m_tick.stop(); writeStatus(); emit finished(m_exitCode);
}
} // namespace PowerCommSimulator
