#pragma once

#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QString>
#include <QVariant>
#include <QVector>
#include <optional>

namespace PowerCommSimulator {

enum class PointKind { SinglePoint, DoublePoint, Real, Integer };
struct PointConfig {
    QString id, name;
    PointKind kind = PointKind::SinglePoint;
    QVariant value;
    std::optional<QVariant> alarmValue;
    int intervalMs = 1000;
    int ioa = 0, typeId = 0;
    QString reference, qualityReference, timeReference;
    QString waveform;
    int periodMs = 60000;
    double amplitude = 0;
};
struct DeviceConfig {
    QString id, protocol, listenAddress;
    int port = 0, commonAddress = 1, maximumConnections = 4, sendIntervalMs = 100;
    QString modelPath, ied, accessPoint, domain, report;
    QByteArray modelBytes;
    QVector<PointConfig> points;
};
struct SimulatorConfig {
    QVector<DeviceConfig> devices;
    QByteArray sha256;
};
struct Scenario {
    int revision = 0;
    QString name = QStringLiteral("normal");
    QSet<QString> offlineDevices;
    QSet<QString> badQualityPoints;
    QMap<QString, QVariant> overrides;
};

bool loadConfig(const QString &path, SimulatorConfig *config, QString *error);
bool parseScenario(const QByteArray &bytes, const SimulatorConfig &config,
                   Scenario *scenario, QString *error);
bool convertValue(const QJsonValue &input, PointKind kind, QVariant *value);
QVariant pointValue(const PointConfig &point, const Scenario &scenario, qint64 elapsedMs);
bool deviceOffline(const DeviceConfig &device, const Scenario &scenario);
QJsonObject acquisitionProject(const SimulatorConfig &config, QString *error = nullptr);

} // namespace PowerCommSimulator
