#include "simulatorconfig.h"

#include <powercomm/app/model/projectmodel.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <cmath>
#include <limits>

namespace PowerCommSimulator {
namespace {
bool keys(const QJsonObject &object, const QStringList &allowed)
{
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!allowed.contains(it.key())) return false;
    return true;
}
bool integer(const QJsonObject &object, const QString &key, int minimum, int maximum,
             int fallback, int *output)
{
    const auto value = object.value(key);
    if (value.isUndefined()) { *output = fallback; return fallback >= minimum; }
    if (!value.isDouble() || !std::isfinite(value.toDouble()) || value.toDouble() < minimum
        || value.toDouble() > maximum || std::floor(value.toDouble()) != value.toDouble()) return false;
    *output = int(value.toDouble());
    return true;
}
bool identifier(const QString &value)
{
    static const QRegularExpression expression(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.-]{0,95}$"));
    return expression.match(value).hasMatch();
}
bool text(const QString &value, int maximum)
{
    return !value.isEmpty() && value.size() <= maximum && !value.contains(QChar::Null)
        && !value.contains('\n') && !value.contains('\r');
}
bool readFile(const QString &path, qint64 maximum, QByteArray *bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > maximum) return false;
    *bytes = file.read(maximum + 1);
    return !bytes->isEmpty() && bytes->size() <= maximum;
}
bool safeModel(const QByteArray &bytes)
{
    QXmlStreamReader xml(bytes);
    int depth = 0, count = 0;
    bool scl = false;
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::DTD || token == QXmlStreamReader::EntityReference) return false;
        if (xml.isStartElement()) {
            if (++depth > 64 || ++count > 50000) return false;
            if (count == 1) scl = xml.name() == QLatin1String("SCL");
        }
        if (xml.isEndElement()) --depth;
    }
    return scl && !xml.hasError();
}
bool validForProtocol(const PointConfig &point, const DeviceConfig &device, const QVariant &value)
{
    if (device.protocol != QLatin1String("iec104")) return true;
    const double number = value.toDouble();
    if (point.typeId == 9) return number >= -1 && number <= 32767.0 / 32768.0;
    if (point.typeId == 11) return number >= -32768 && number <= 32767;
    return true;
}
}

bool convertValue(const QJsonValue &input, PointKind kind, QVariant *value)
{
    if (kind == PointKind::SinglePoint) {
        if (!input.isBool()) return false;
        *value = input.toBool(); return true;
    }
    if (!input.isDouble() || !std::isfinite(input.toDouble())) return false;
    const double number = input.toDouble();
    if (kind == PointKind::Real) {
        if (std::abs(number) > std::numeric_limits<float>::max()) return false;
        *value = float(number); return true;
    }
    const bool doublePoint = kind == PointKind::DoublePoint;
    if (std::floor(number) != number || number < (doublePoint ? 0 : -2147483648.0)
        || number > (doublePoint ? 3 : 2147483647.0)) return false;
    *value = int(number); return true;
}

bool loadConfig(const QString &path, SimulatorConfig *output, QString *error)
{
    const auto fail = [&](const QString &message) { *error = message; return false; };
    QByteArray bytes;
    if (!readFile(path, 2 * 1024 * 1024, &bytes)) return fail("Configuration is missing, empty or exceeds 2 MiB");
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    const auto root = document.object();
    if (parseError.error != QJsonParseError::NoError || !document.isObject()
        || !keys(root, {"schemaVersion", "devices"}) || root.value("schemaVersion") != QJsonValue(1)
        || !root.value("devices").isArray()) return fail("Expected simulator configuration schemaVersion 1");
    const auto devices = root.value("devices").toArray();
    if (devices.isEmpty() || devices.size() > 32) return fail("Expected 1..32 devices");
    SimulatorConfig config;
    config.sha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    QSet<QString> deviceIds, pointIds, listeners, resources;
    int pointCount = 0;
    qint64 resourceBytes = 0;
    for (const auto &deviceValue : devices) {
        const auto object = deviceValue.toObject();
        DeviceConfig device;
        device.id = object.value("id").toString(); device.protocol = object.value("protocol").toString();
        const auto deviceFail = [&](const QString &message) { return fail("Device " + device.id + ": " + message); };
        if (!deviceValue.isObject() || !keys(object, {"id", "protocol", "listenAddress", "port", "commonAddress",
                "maximumConnections", "sendIntervalMs", "model", "ied", "accessPoint", "domain", "report", "points"})
            || !identifier(device.id) || deviceIds.contains(device.id)
            || (device.protocol != "iec104" && device.protocol != "iec61850")) return deviceFail("Invalid or duplicate identity/protocol/field");
        deviceIds.insert(device.id);
        device.listenAddress = object.value("listenAddress").toString();
        const QHostAddress address(device.listenAddress);
        // The current MMS backend uses IPv4 sockets. Explicit addresses avoid implicit DNS or interface changes.
        if (address.protocol() != QAbstractSocket::IPv4Protocol
            || !integer(object, "port", 1024, 65535, 0, &device.port)
            || !integer(object, "commonAddress", 1, 65534, 1, &device.commonAddress)
            || !integer(object, "maximumConnections", 1, 16, 4, &device.maximumConnections)
            || !integer(object, "sendIntervalMs", 20, 60000, 100, &device.sendIntervalMs)) return deviceFail("Invalid IPv4 listener, port or limits");
        const auto listener = address.toString() + ':' + QString::number(device.port);
        if (listeners.contains(listener) || listeners.contains("0.0.0.0:" + QString::number(device.port))) return deviceFail("Duplicate listener");
        if (address == QHostAddress::AnyIPv4) {
            for (const auto &previous : config.devices) if (previous.port == device.port) return deviceFail("Wildcard listener overlaps another device");
        }
        listeners.insert(listener);
        if (device.protocol == "iec61850") {
            device.ied = object.value("ied").toString(); device.accessPoint = object.value("accessPoint").toString();
            device.domain = object.value("domain").toString(); device.report = object.value("report").toString();
            if (!text(device.ied, 64) || !text(device.accessPoint, 64) || !text(device.domain, 64)
                || !text(device.report, 256) || !text(object.value("model").toString(), 1024)) return deviceFail("Missing MMS model, identity or report");
            device.modelPath = QFileInfo(QFileInfo(path).dir(), object.value("model").toString()).absoluteFilePath();
            if (!readFile(device.modelPath, 2 * 1024 * 1024, &device.modelBytes) || !safeModel(device.modelBytes)) return deviceFail("Missing, oversized or invalid SCL (DTD/entities forbidden)");
            const auto hash = QString::fromLatin1(QCryptographicHash::hash(device.modelBytes, QCryptographicHash::Sha256).toHex());
            if (!resources.contains(hash)) { resources.insert(hash); resourceBytes += device.modelBytes.size(); }
            if (resources.size() > 4 || resourceBytes > 4 * 1024 * 1024) return deviceFail("MMS resources exceed 4 files / 4 MiB");
        } else if (object.contains("model") || object.contains("ied") || object.contains("accessPoint")
            || object.contains("domain") || object.contains("report")) return deviceFail("MMS fields on IEC104 device");
        if (!object.value("points").isArray()) return deviceFail("Missing points");
        const auto points = object.value("points").toArray();
        if (points.isEmpty() || points.size() > 2048 || (pointCount += points.size()) > 4096) return deviceFail("Point capacity exceeded (2048/device, 4096/process)");
        QSet<QString> addresses;
        for (const auto &pointObject : points) {
            const auto row = pointObject.toObject(); PointConfig point;
            point.id = row.value("id").toString(); point.name = row.value("name").toString(point.id);
            const auto pointFail = [&](const QString &message) { return deviceFail("Point " + point.id + ": " + message); };
            if (!pointObject.isObject() || !keys(row, {"id", "name", "kind", "value", "alarmValue", "intervalMs",
                    "ioa", "typeId", "reference", "qualityReference", "timeReference", "waveform"})
                || !identifier(point.id) || pointIds.contains(point.id) || !text(point.name, 256)
                || (row.contains("name") && !row.value("name").isString())) return pointFail("Invalid or duplicate identity/field");
            pointIds.insert(point.id);
            const auto kind = row.value("kind").toString();
            if (kind == "singlePoint") point.kind = PointKind::SinglePoint;
            else if (kind == "doublePoint") point.kind = PointKind::DoublePoint;
            else if (kind == "real") point.kind = PointKind::Real;
            else if (kind == "integer") point.kind = PointKind::Integer;
            else return pointFail("Unknown kind");
            if (!convertValue(row.value("value"), point.kind, &point.value)
                || !integer(row, "intervalMs", 100, 86400000, 1000, &point.intervalMs)) return pointFail("Invalid value or interval");
            if (row.contains("alarmValue")) {
                QVariant value;
                if (!convertValue(row.value("alarmValue"), point.kind, &value)) return pointFail("Invalid alarmValue");
                point.alarmValue = value;
            }
            if (device.protocol == "iec104") {
                if (!integer(row, "ioa", 1, 16777215, 0, &point.ioa)
                    || !integer(row, "typeId", 1, 255, 0, &point.typeId)) return pointFail("Missing IOA/typeId");
                const bool matching = (point.kind == PointKind::SinglePoint && (point.typeId == 1 || point.typeId == 30))
                    || (point.kind == PointKind::DoublePoint && (point.typeId == 3 || point.typeId == 31))
                    || (point.kind == PointKind::Real && (point.typeId == 9 || point.typeId == 13 || point.typeId == 36))
                    || (point.kind == PointKind::Integer && (point.typeId == 11 || point.typeId == 15));
                if (!matching || row.contains("reference") || row.contains("qualityReference") || row.contains("timeReference")) return pointFail("Unsupported typeId/kind or MMS fields");
                const auto key = QString::number(point.ioa);
                if (addresses.contains(key)) return pointFail("Duplicate IOA");
                addresses.insert(key);
            } else {
                point.reference = row.value("reference").toString();
                point.qualityReference = row.value("qualityReference").toString();
                point.timeReference = row.value("timeReference").toString();
                if (!text(point.reference, 256) || !text(point.qualityReference, 256) || !text(point.timeReference, 256)
                    || point.reference.contains('/') || point.qualityReference.contains('/') || point.timeReference.contains('/')
                    || addresses.contains(point.reference) || row.contains("ioa") || row.contains("typeId")) return pointFail("Invalid or duplicate MMS reference");
                // Core updates q/t beside the configured data attribute. Reject mismatched export bindings.
                QString stem = point.reference.section('$', 0, 2);
                if (point.qualityReference != stem + "$q" || point.timeReference != stem + "$t"
                    || !(point.reference.contains("$ST$") || point.reference.contains("$MX$"))) return pointFail("MMS value/q/t must belong to one ST/MX data object");
                addresses.insert(point.reference);
            }
            if (!validForProtocol(point, device, point.value) || (point.alarmValue && !validForProtocol(point, device, *point.alarmValue))) return pointFail("Value outside protocol range");
            if (row.contains("waveform")) {
                const auto wave = row.value("waveform").toObject(); point.waveform = wave.value("type").toString();
                if (!row.value("waveform").isObject() || !keys(wave, {"type", "periodMs", "amplitude"})
                    || !integer(wave, "periodMs", 1000, 86400000, 0, &point.periodMs)) return pointFail("Invalid waveform");
                if (point.waveform == "sine" && point.kind == PointKind::Real) {
                    if (!wave.value("amplitude").isDouble()) return pointFail("Sine requires amplitude");
                    point.amplitude = wave.value("amplitude").toDouble();
                    if (!std::isfinite(point.amplitude) || point.amplitude < 0 || point.amplitude > 1e9
                        || !validForProtocol(point, device, point.value.toDouble() - point.amplitude)
                        || !validForProtocol(point, device, point.value.toDouble() + point.amplitude)) return pointFail("Invalid amplitude/range");
                } else if (!(point.waveform == "toggle" && point.kind == PointKind::SinglePoint && !wave.contains("amplitude"))) return pointFail("Sine is for real points; toggle is for single points");
            }
            device.points.append(point);
        }
        config.devices.append(device);
    }
    *output = std::move(config); return true;
}

bool parseScenario(const QByteArray &bytes, const SimulatorConfig &config, Scenario *output, QString *error)
{
    const auto fail = [&](const QString &message) { *error = message; return false; };
    if (bytes.isEmpty() || bytes.size() > 256 * 1024) return fail("Scenario exceeds 256 KiB or is empty");
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError); const auto root = document.object();
    Scenario scenario;
    if (parseError.error != QJsonParseError::NoError || !document.isObject()
        || !keys(root, {"schemaVersion", "revision", "scenario", "offlineDevices", "badQualityPoints", "overrides"})
        || root.value("schemaVersion") != QJsonValue(1)
        || !integer(root, "revision", 1, 2147483647, 0, &scenario.revision)) return fail("Invalid scenario schema/version/revision");
    scenario.name = root.value("scenario").toString();
    if (!QStringList{"normal", "alarm", "bad-quality", "offline"}.contains(scenario.name)) return fail("Unknown scenario");
    QSet<QString> devices;
    QMap<QString, QPair<const PointConfig *, const DeviceConfig *>> points;
    for (const auto &device : config.devices) {
        devices.insert(device.id);
        for (const auto &point : device.points) points.insert(point.id, {&point, &device});
    }
    if (root.contains("offlineDevices")) {
        if (!root.value("offlineDevices").isArray() || root.value("offlineDevices").toArray().size() > 32) return fail("Invalid offlineDevices");
        for (const auto &value : root.value("offlineDevices").toArray()) {
            const auto id = value.toString();
            if (!devices.contains(id) || scenario.offlineDevices.contains(id)) return fail("Unknown or duplicate offline device");
            scenario.offlineDevices.insert(id);
        }
    }
    if (root.contains("badQualityPoints")) {
        if (!root.value("badQualityPoints").isArray() || root.value("badQualityPoints").toArray().size() > 4096) return fail("Invalid badQualityPoints");
        for (const auto &value : root.value("badQualityPoints").toArray()) {
            const auto id = value.toString();
            if (!value.isString() || !points.contains(id) || scenario.badQualityPoints.contains(id)) return fail("Unknown or duplicate bad-quality point");
            scenario.badQualityPoints.insert(id);
        }
    }
    if (root.contains("overrides") && !root.value("overrides").isObject()) return fail("Invalid overrides");
    const auto overrides = root.value("overrides").toObject();
    if (overrides.size() > 4096) return fail("Too many overrides");
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
        QVariant value;
        const auto point = points.constFind(it.key());
        if (point == points.cend() || !convertValue(it.value(), point->first->kind, &value)
            || !validForProtocol(*point->first, *point->second, value)) return fail("Unknown point or invalid override: " + it.key());
        scenario.overrides.insert(it.key(), value);
    }
    *output = std::move(scenario); return true;
}

QVariant pointValue(const PointConfig &point, const Scenario &scenario, qint64 elapsedMs)
{
    if (scenario.overrides.contains(point.id)) return scenario.overrides.value(point.id);
    if (scenario.name == "alarm" && point.alarmValue) return *point.alarmValue;
    if (point.waveform == "sine") return float(point.value.toDouble() + point.amplitude
        * std::sin(double(elapsedMs % point.periodMs) * 6.283185307179586 / point.periodMs));
    if (point.waveform == "toggle") return bool(point.value.toBool() ^ ((elapsedMs / (point.periodMs / 2)) % 2 != 0));
    return point.value;
}
bool deviceOffline(const DeviceConfig &device, const Scenario &scenario)
{
    return scenario.offlineDevices.contains(device.id)
        || (scenario.name == "offline" && scenario.offlineDevices.isEmpty());
}

QJsonObject acquisitionProject(const SimulatorConfig &config, QString *error)
{
    using namespace PowerComm::App;
    ProjectModel project;
    QJsonArray resources;
    QSet<QString> resourceIds;
    for (const auto &device : config.devices) {
        ChannelDefinition channel; channel.id = {device.id}; channel.name = device.id;
        channel.role = ChannelRole::Client;
        if (device.protocol == "iec104") {
            channel.protocol = ProtocolKind::Iec104;
            Iec104ClientConfig client; client.remoteAddress = device.listenAddress; client.port = quint16(device.port);
            client.commonAddress = quint16(device.commonAddress); client.reconnectIntervalMs = 1000;
            client.stationTimeZone = QStringLiteral("UTC");
            channel.config = client;
        } else {
            channel.protocol = ProtocolKind::Iec61850;
            const auto hash = QString::fromLatin1(QCryptographicHash::hash(device.modelBytes, QCryptographicHash::Sha256).toHex());
            Iec61850ClientConfig client; client.remoteAddress = device.listenAddress; client.port = quint16(device.port);
            client.expectedIed = device.ied; client.defaultAccessPoint = device.accessPoint;
            client.scdResourceId = hash; client.reconnectIntervalMs = 1000;
            client.subscriptions = {{{device.id + ".report"}, device.domain, device.report}};
            channel.config = client;
            if (!resourceIds.contains(hash)) {
                resourceIds.insert(hash);
                resources.append(QJsonObject{{"id", hash}, {"sha256", hash}, {"fileName", QFileInfo(device.modelPath).fileName()},
                    {"contentBase64", QString::fromLatin1(device.modelBytes.toBase64())}});
            }
        }
        project.channels.append(channel);
        for (const auto &point : device.points) {
            if (device.protocol == "iec104" && !isIec104InputType(quint8(point.typeId))) {
                if (error) *error = "Current Framework/App cannot acquire point " + point.id + " (IEC104 typeId " + QString::number(point.typeId) + ')';
                return {};
            }
            const auto kind = point.kind;
            const bool status = kind == PointKind::SinglePoint || kind == PointKind::DoublePoint;
            const auto valueType = kind == PointKind::SinglePoint ? ValueType::Boolean : kind == PointKind::Real ? ValueType::Real : ValueType::Integer;
            project.points.append({{point.id}, point.name, {}, status ? PowerComm::App::PointKind::Status : PowerComm::App::PointKind::Measurement, valueType, {}});
            ProtocolAddress address;
            if (device.protocol == "iec104") address = Iec104Address{quint32(point.ioa), quint8(point.typeId)};
            else address = Iec61850Address{device.ied, device.accessPoint, device.domain, point.reference,
                point.qualityReference, point.timeReference, Iec61850Access::Observe};
            project.bindings.append({{"input." + point.id}, {point.id}, channel.id, BindingMode::DataInput, address, true});
        }
    }
    const auto encoded = ProjectModelJsonCodec::encode(project);
    if (!encoded) return {};
    auto object = QJsonDocument::fromJson(encoded.value()).object();
    if (!resources.isEmpty()) object.insert("iec61850Resources", resources);
    return object;
}
} // namespace PowerCommSimulator
