#pragma once

#include "simulatorconfig.h"
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>
#include <vector>

namespace PowerCommSimulator {

class SimulatorRuntime final : public QObject {
    Q_OBJECT
public:
    SimulatorRuntime(SimulatorConfig config, QString stateDirectory, QObject *parent = nullptr);
    ~SimulatorRuntime() override;
    bool start(QString *error);
    void stop();
    QJsonObject status() const;
signals:
    void finished(int exitCode);
private:
    struct Device;
    void tick();
    void pollScenario();
    void writeStatus();
    void startDevice(Device &device);
    void submit(Device &device, int pointIndex, bool initial);
    void complete(Device &device, quint64 requestId, bool success, const QString &error);
    void validateMms(Device &device);
    void fail(const QString &message, int exitCode);
    void settleStop();
    SimulatorConfig m_config;
    QString m_stateDirectory;
    QTemporaryDir m_models;
    Scenario m_scenario;
    QByteArray m_scenarioHash;
    std::vector<std::unique_ptr<Device>> m_devices;
    QTimer m_tick, m_maintenance;
    QElapsedTimer m_clock;
    QString m_startedAt, m_lastError, m_scenarioError;
    quint64 m_rejectedScenarios = 0;
    bool m_stopping = false, m_finished = false, m_announced = false;
    int m_exitCode = 0;
    qint64 m_stopAt = 0;
};
} // namespace PowerCommSimulator
