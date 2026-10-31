#include "simulatorconfig.h"
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/app/validation/projectvalidator.h>
#include <powercomm/iec104/iec104client.h>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSaveFile>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <functional>

using namespace PowerCommSimulator;

class SimulatorTests final : public QObject {
    Q_OBJECT
    QProcess simulator, forward;
    QNetworkAccessManager http;
    std::unique_ptr<QTemporaryDir> directory;
    QByteArray token;
    int apiPort = 0, httpStatus = 0, revision = 1;
    QString configuration;

    static int port() {
        QTcpServer probe;
        return probe.listen(QHostAddress::LocalHost, 0) ? probe.serverPort() : 0;
    }
    static bool wait(const std::function<bool()> &condition, int milliseconds = 12000) {
        QElapsedTimer timer; timer.start();
        while (timer.elapsed() < milliseconds) {
            if (condition()) return true;
            QTest::qWait(20);
        }
        return condition();
    }
    static QJsonObject read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
    }
    static bool write(const QString &path, const QJsonObject &object) {
        QSaveFile file(path); const auto bytes = QJsonDocument(object).toJson();
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    }
    QJsonObject example() {
        auto object = read(QStringLiteral(SIMULATOR_EXAMPLE_DIR) + "/config.json");
        auto devices = object.value("devices").toArray();
        QSet<int> ports;
        for (int index = 0; index < devices.size(); ++index) {
            auto device = devices[index].toObject();
            int selected = port(); while (ports.contains(selected)) selected = port(); ports.insert(selected);
            device["port"] = selected; device["sendIntervalMs"] = 50;
            auto points = device.value("points").toArray();
            for (int pointIndex = 0; pointIndex < points.size(); ++pointIndex) {
                auto point = points[pointIndex].toObject(); point.remove("waveform"); point["intervalMs"] = 500; points[pointIndex] = point;
            }
            device["points"] = points; devices[index] = device;
        }
        object["devices"] = devices;
        return object;
    }
    QJsonObject runtimeStatus() const { return read(directory->filePath("status.json")); }
    bool startSimulator(const QJsonObject &object) {
        if (!write(configuration, object)) return false;
        simulator.start(QStringLiteral(SIMULATOR_EXECUTABLE), {"--config", configuration, "--state-dir", directory->path()});
        if (!simulator.waitForStarted(5000)) return false;
        const bool result = wait([&] { return runtimeStatus().value("ready").toBool() || simulator.state() == QProcess::NotRunning; });
        if (!result || !runtimeStatus().value("ready").toBool()) qWarning() << runtimeStatus() << simulator.readAllStandardError();
        return result && simulator.state() == QProcess::Running && runtimeStatus().value("ready").toBool();
    }
    bool scenario(const QString &name, const QJsonObject &overrides = {}, const QJsonArray &offline = {}, const QJsonArray &badQualityPoints = {}) {
        if (!write(directory->filePath("scenario.json"), {{"schemaVersion", 1}, {"revision", ++revision},
            {"scenario", name}, {"overrides", overrides}, {"offlineDevices", offline}, {"badQualityPoints", badQualityPoints}})) return false;
        return wait([&] { return runtimeStatus().value("scenarioRevision").toInt() == revision; });
    }
    QJsonObject request(const QString &path, const QByteArray &method = "GET", const QJsonObject &body = {}) {
        QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1").arg(apiPort) + path));
        req.setRawHeader("Authorization", "Bearer " + token); req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setTransferTimeout(5000);
        auto *reply = http.sendCustomRequest(req, method, method == "GET" ? QByteArray{} : QJsonDocument(body).toJson(QJsonDocument::Compact));
        QEventLoop loop; connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        if (!reply->isFinished()) loop.exec();
        httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto result = QJsonDocument::fromJson(reply->readAll()).object(); reply->deleteLater();
        if (httpStatus >= 400) qWarning() << path << httpStatus << result;
        return result.value("data").toObject();
    }
    QMap<QString, QJsonObject> currentPoints() {
        QMap<QString, QJsonObject> result;
        const auto points = request("/points?limit=100").value("items").toArray();
        for (const auto &value : points) {
            const auto point = value.toObject(); result.insert(point.value("id").toString(), point.value("current").toObject());
        }
        return result;
    }
    static void stopProcess(QProcess &process) {
        if (process.state() == QProcess::NotRunning) return;
        process.terminate();
        if (!process.waitForFinished(15000)) { process.kill(); process.waitForFinished(5000); }
    }
private slots:
    void init() {
        directory = std::make_unique<QTemporaryDir>(); QVERIFY(directory->isValid());
        QVERIFY(QFile::copy(QStringLiteral(SIMULATOR_EXAMPLE_DIR) + "/auxiliary.scd", directory->filePath("auxiliary.scd")));
        configuration = directory->filePath("config.json"); revision = 1; token.clear();
    }
    void cleanup() {
        stopProcess(forward); stopProcess(simulator);
        directory.reset();
    }
    void configValidation_data() {
        QTest::addColumn<QString>("mutation");
        for (const auto &name : {"version", "duplicate-device", "duplicate-point", "duplicate-ioa", "wrong-kind", "fractional-port",
            "unknown-field", "ipv6", "waveform-kind", "waveform-range", "unknown-type", "bad-model", "point-capacity", "mms-q-mismatch"}) QTest::newRow(name) << QString(name);
    }
    void configValidation() {
        QFETCH(QString, mutation);
        auto object = example(); auto devices = object.value("devices").toArray(); auto device = devices[0].toObject();
        auto points = device.value("points").toArray(); auto point = points[0].toObject();
        if (mutation == "version") object["schemaVersion"] = 2;
        if (mutation == "duplicate-device") devices.append(devices[0]);
        if (mutation == "duplicate-point") points.append(points[0]);
        if (mutation == "duplicate-ioa") { auto second = points[1].toObject(); second["ioa"] = point["ioa"]; points[1] = second; }
        if (mutation == "wrong-kind") point["value"] = 1;
        if (mutation == "fractional-port") device["port"] = 1234.5;
        if (mutation == "unknown-field") point["approved"] = true;
        if (mutation == "ipv6") device["listenAddress"] = "::1";
        if (mutation == "waveform-kind") point["waveform"] = QJsonObject{{"type", "sine"}, {"periodMs", 2000}, {"amplitude", 1}};
        if (mutation == "waveform-range") point["waveform"] = QJsonObject{{"type", "toggle"}, {"periodMs", 0}};
        if (mutation == "unknown-type") point["typeId"] = 255;
        if (mutation == "point-capacity") { while (points.size() <= 2048) points.append(point); }
        if (mutation == "bad-model" || mutation == "mms-q-mismatch") {
            auto mms = devices[1].toObject();
            if (mutation == "bad-model") mms["model"] = "missing.scd";
            else { auto mmsPoints = mms["points"].toArray(); auto row = mmsPoints[0].toObject(); row["qualityReference"] = "LLN0$ST$Wrong$q"; mmsPoints[0] = row; mms["points"] = mmsPoints; }
            devices[1] = mms;
        }
        points[0] = point; device["points"] = points; devices[0] = device; object["devices"] = devices;
        QVERIFY(write(configuration, object)); SimulatorConfig config; QString error;
        QVERIFY2(!loadConfig(configuration, &config, &error), qPrintable(mutation)); QVERIFY(!error.isEmpty());
    }
    void largeDeviceBoundaries() {
        auto object=example();auto device=object.value("devices").toArray().first().toObject();
        const auto original=device.value("points").toArray().first().toObject();
        QJsonArray points;
        for(int i=1;i<=2049;++i){auto point=original;point["id"]=QStringLiteral("simulation.%1").arg(i);point["ioa"]=i;points.append(point);
            if(i==1252||i==2048||i==2049){device["points"]=points;object["devices"]=QJsonArray{device};QVERIFY(write(configuration,object));SimulatorConfig config;QString error;
                const bool valid=loadConfig(configuration,&config,&error);if(i<=2048){QVERIFY2(valid,qPrintable(error));QCOMPARE(config.devices.front().points.size(),i);}else{QVERIFY(!valid);QVERIFY(error.contains("capacity"));}}
        }
    }
    void scenariosAndWaveforms() {
        QVERIFY(write(configuration, example())); SimulatorConfig config; QString error;
        QVERIFY2(loadConfig(configuration, &config, &error), qPrintable(error));
        Scenario scenario;
        QVERIFY(parseScenario(R"({"schemaVersion":1,"revision":1,"scenario":"alarm","overrides":{"104.temperature":31.25}})", config, &scenario, &error));
        QCOMPARE(pointValue(config.devices[0].points[0], scenario, 0).toBool(), true);
        QCOMPARE(pointValue(config.devices[0].points[3], scenario, 0).toFloat(), 31.25f);
        const auto before = scenario.revision;
        QVERIFY(!parseScenario(R"({"schemaVersion":1,"revision":2,"scenario":"normal","overrides":{"104.smoke":1}})", config, &scenario, &error));
        QCOMPARE(scenario.revision, before);
        QVERIFY(!parseScenario(R"({"schemaVersion":1,"revision":2,"scenario":"offline","offlineDevices":["other"]})", config, &scenario, &error));
        QVERIFY(!parseScenario(R"({"schemaVersion":1,"revision":2.5,"scenario":"normal"})", config, &scenario, &error));
        QVERIFY(parseScenario(R"({"schemaVersion":1,"revision":2,"scenario":"normal","badQualityPoints":["104.smoke","mms.temperature"]})", config, &scenario, &error));
        QCOMPARE(scenario.badQualityPoints.size(), 2);
        QVERIFY(!parseScenario(R"({"schemaVersion":1,"revision":3,"scenario":"normal","badQualityPoints":["104.smoke","unknown"]})", config, &scenario, &error));
        QCOMPARE(scenario.revision, 2); QCOMPARE(scenario.badQualityPoints.size(), 2);
        QVERIFY(!parseScenario(R"({"schemaVersion":1,"revision":3,"scenario":"normal","badQualityPoints":["104.smoke","104.smoke"]})", config, &scenario, &error));
        PointConfig point; point.id = "wave"; point.kind = PointKind::Real; point.value = 10.0f;
        point.waveform = "sine"; point.periodMs = 4000; point.amplitude = 2;
        QCOMPARE(pointValue(point, Scenario{}, 1000).toFloat(), 12.0f);
        QCOMPARE(pointValue(point, Scenario{}, 3000).toFloat(), 8.0f);
        point.waveform = "toggle"; point.value = false;
        QVERIFY(!pointValue(point, Scenario{}, 0).toBool()); QVERIFY(pointValue(point, Scenario{}, 2000).toBool());
        QVERIFY(!pointValue(point, Scenario{}, 4000).toBool());
    }
    void rejectsUnsafeScl() {
        const auto model = directory->filePath("auxiliary.scd");
        QFile file(model); QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("<!DOCTYPE SCL [<!ENTITY x 'bad'>]><SCL>&x;</SCL>"); file.close();
        QVERIFY(write(configuration, example())); SimulatorConfig config; QString error;
        QVERIFY(!loadConfig(configuration, &config, &error));
    }
    void startupFailureAndLock() {
        auto config = example();
        QTcpServer occupied; QVERIFY(occupied.listen(QHostAddress::LocalHost, 0));
        auto devices = config["devices"].toArray(); auto device = devices[0].toObject(); device["port"] = occupied.serverPort(); devices[0] = device; config["devices"] = devices;
        QVERIFY(write(configuration, config));
        simulator.start(QStringLiteral(SIMULATOR_EXECUTABLE), {"--config", configuration, "--state-dir", directory->path()});
        QVERIFY(simulator.waitForFinished(15000)); QVERIFY(simulator.exitCode() != 0); QVERIFY(!runtimeStatus().value("ready").toBool());
        QVERIFY(startSimulator(example()));
        QProcess duplicate; duplicate.start(QStringLiteral(SIMULATOR_EXECUTABLE), {"--config", configuration, "--state-dir", directory->path()});
        QVERIFY(duplicate.waitForFinished(5000)); QCOMPARE(duplicate.exitCode(), 3);
    }
    void refusesWrongMmsReference() {
        auto object = example(); auto devices = object["devices"].toArray(); auto mms = devices[1].toObject();
        auto points = mms["points"].toArray(); auto point = points[0].toObject();
        point["reference"] = "LLN0$ST$Missing$stVal"; point["qualityReference"] = "LLN0$ST$Missing$q"; point["timeReference"] = "LLN0$ST$Missing$t";
        points[0] = point; mms["points"] = points; devices[1] = mms; object["devices"] = devices;
        QVERIFY(write(configuration, object));
        simulator.start(QStringLiteral(SIMULATOR_EXECUTABLE), {"--config", configuration, "--state-dir", directory->path()});
        QVERIFY(simulator.waitForFinished(15000)); QCOMPARE(simulator.exitCode(), 4); QVERIFY(!runtimeStatus().value("ready").toBool());
    }
    void counterWireSemanticsAndAcquisitionExport() {
        auto object = example(); auto device = object["devices"].toArray()[0].toObject();
        auto point = device["points"].toArray()[7].toObject(); point["id"] = "104.counter";
        point["typeId"] = 15; point["value"] = 2147483647;
        device["points"] = QJsonArray{point}; object["devices"] = QJsonArray{device};
        QVERIFY(startSimulator(object)); SimulatorConfig config; QString error;
        QVERIFY(loadConfig(configuration, &config, &error));
        QCOMPARE(config.devices.size(), 1);
        QCOMPARE(config.devices.front().points.size(), 1);
        const auto &counter = config.devices.front().points.front();
        QCOMPARE(counter.id, QString("104.counter"));
        QVERIFY(counter.kind == PointKind::Integer);
        QCOMPARE(counter.value.toLongLong(), qint64(2147483647));
        const auto project = acquisitionProject(config, &error);
        QVERIFY2(!project.isEmpty(), qPrintable(error));
        const auto decoded = PowerComm::App::ProjectModelJsonCodec::decode(QJsonDocument(project).toJson());
        QVERIFY(decoded);
        const auto &model = decoded.value();
        QCOMPARE(model.points.size(), 1);
        QCOMPARE(model.points.front().id.value, counter.id);
        QVERIFY(model.points.front().kind == PowerComm::App::PointKind::Measurement);
        QVERIFY(model.points.front().valueType == PowerComm::App::ValueType::Integer);
        QCOMPARE(model.bindings.size(), 1);
        const auto &binding = model.bindings.front();
        QCOMPARE(binding.id.value, QString("input.104.counter"));
        QCOMPARE(binding.pointId.value, counter.id);
        QCOMPARE(binding.channelId.value, config.devices.front().id);
        QVERIFY(binding.mode == PowerComm::App::BindingMode::DataInput);
        const auto *address = std::get_if<PowerComm::App::Iec104Address>(&binding.address);
        QVERIFY(address);
        QCOMPARE(address->ioa, quint32(8));
        QCOMPARE(address->typeId, quint8(15));
        const auto validation = PowerComm::App::ProjectValidator{}.validate(model);
        for (const auto &issue : validation.issues) qWarning() << issue.objectId << issue.fieldPath << issue.message;
        QVERIFY(validation.isValid());
        PowerComm::Iec104::Iec104Client observer;
        bool received = false;
        connect(&observer, &PowerComm::Iec104::Iec104Client::frameReceived, this, [&](const QByteArray &bytes) {
            // Independently check TI15 / IOA8 / signed 32-bit maximum in the real APDU.
            if (bytes.size() == 20 && quint8(bytes.at(6)) == 15 && quint8(bytes.at(12)) == 8
                && bytes.mid(13, 2) == QByteArray(2, '\0') && bytes.mid(15, 4) == QByteArray::fromHex("ffffff7f")) received = true;
        });
        observer.connectTo("127.0.0.1", quint16(device["port"].toInt()));
        QVERIFY(wait([&] { return received; }));
    }
    void rejectsUnsupportedCounterCp24Configuration() {
        auto object = example();
        auto device = object["devices"].toArray()[0].toObject();
        auto point = device["points"].toArray()[7].toObject();
        point["id"] = "104.counter"; point["typeId"] = 16; point["value"] = 2147483647;
        device["points"] = QJsonArray{point}; object["devices"] = QJsonArray{device};
        QVERIFY(write(configuration, object));
        SimulatorConfig config; QString error;
        QVERIFY(!loadConfig(configuration, &config, &error));
        QVERIFY2(error.contains("Unsupported typeId/kind"), qPrintable(error));
    }
    void realForwardAcquisitionAndRecovery() {
        QVERIFY(startSimulator(example())); SimulatorConfig config; QString error;
        QVERIFY2(loadConfig(configuration, &config, &error), qPrintable(error));
        const auto project = acquisitionProject(config);
        const auto decoded = PowerComm::App::ProjectModelJsonCodec::decode(QJsonDocument(project).toJson());
        QVERIFY(decoded);
        const auto validation = PowerComm::App::ProjectValidator{}.validate(decoded.value());
        for (const auto &issue : validation.issues) qWarning() << issue.objectId << issue.fieldPath << issue.message;
        QVERIFY(validation.isValid());
        apiPort = port(); const auto data = directory->filePath("forward");
        forward.start(QStringLiteral(FORWARDER_EXECUTABLE), {"--management-port", QString::number(apiPort), "--data-dir", data,
            "--web-root", QStringLiteral(FORWARDER_WEB_ROOT)});
        QVERIFY(forward.waitForStarted(5000));
        QVERIFY(wait([&] {
            QFile file(data + "/management.token"); if (!file.open(QIODevice::ReadOnly)) return false;
            token = file.readAll().trimmed(); return !token.isEmpty();
        }));
        QJsonObject current;
        QVERIFY(wait([&] { current = request("/config"); return httpStatus == 200; }));
        const auto saved = request("/config/draft", "PUT", {{"expectedRevision", current["draftRevision"]}, {"project", project}});
        QCOMPARE(httpStatus, 200); const auto draft = saved["draftRevision"];
        request("/config/validate", "POST", {{"revision", draft}}); QCOMPARE(httpStatus, 200);
        const auto operation = request("/config/apply", "POST", {{"revision", draft}, {"expectedActiveRevision", QJsonValue(QJsonValue::Null)}});
        QCOMPARE(httpStatus, 202);
        QVERIFY(wait([&] { return request("/operations/" + operation["operationId"].toString())["state"] == QJsonValue("succeeded"); }, 20000));
        const bool initialValues = wait([&] {
            const auto points = currentPoints();
            return points.size() == 14 && points.value("104.temperature")["value"] == QJsonValue(25.0)
                && points.value("mms.temperature")["value"] == QJsonValue(25.0)
                && points.value("104.switch")["value"] == QJsonValue("1")
                && points.value("104.switch")["valueType"] == QJsonValue("Integer")
                && points.value("104.scaled")["value"] == QJsonValue("1234")
                && points.value("104.scaled")["valueType"] == QJsonValue("Integer");
        });
        if (!initialValues) {
            qWarning() << "Receiver points" << request("/points?limit=100");
            qWarning() << "Receiver channels" << request("/channels");
            qWarning() << "Source status" << runtimeStatus();
        }
        QVERIFY(initialValues);
        auto points = currentPoints();
        QVERIFY(points.value("104.scaled")["sourceTime"].isNull());
        QVERIFY(!points.value("104.smoke")["sourceTime"].toString().isEmpty());
        QVERIFY(!points.value("mms.smoke")["sourceTime"].toString().isEmpty());
        QVERIFY(scenario("normal", {}, {}, {"104.smoke", "mms.temperature"}));
        QVERIFY(wait([&] { const auto p = currentPoints();
            return p.value("104.smoke")["quality"].toObject()["validity"] == QJsonValue("bad")
                && p.value("mms.temperature")["quality"].toObject()["validity"] == QJsonValue("bad")
                && p.value("104.temperature")["quality"].toObject()["validity"] == QJsonValue("good")
                && p.value("mms.smoke")["quality"].toObject()["validity"] == QJsonValue("good"); }));
        const auto channels = request("/channels")["items"].toArray();
        QCOMPARE(channels.size(), 2);
        for (const auto &channel : channels) QCOMPARE(channel.toObject()["state"].toString(), QString("running"));
        QVERIFY(scenario("normal"));
        QVERIFY(wait([&] { const auto p = currentPoints(); return p.value("104.smoke")["quality"].toObject()["validity"] == QJsonValue("good")
            && p.value("mms.temperature")["quality"].toObject()["validity"] == QJsonValue("good"); }));
        QVERIFY(scenario("alarm"));
        QVERIFY(wait([&] { const auto p = currentPoints(); return p.value("104.smoke")["value"].toBool()
            && p.value("mms.smoke")["value"].toBool() && p.value("104.temperature")["value"] == QJsonValue(38.0)
            && p.value("mms.temperature")["value"] == QJsonValue(38.0); }));
        QVERIFY(scenario("normal", {{"104.temperature", 28.5}, {"mms.temperature", 28.5}}));
        QVERIFY(wait([&] { const auto p = currentPoints(); return !p.value("104.smoke")["value"].toBool()
            && !p.value("mms.smoke")["value"].toBool() && p.value("104.temperature")["value"] == QJsonValue(28.5)
            && p.value("mms.temperature")["value"] == QJsonValue(28.5); }));
        QVERIFY(scenario("bad-quality"));
        QVERIFY(wait([&] { const auto p = currentPoints(); return p.value("104.smoke")["quality"].toObject()["validity"] == QJsonValue("bad")
            && p.value("mms.smoke")["quality"].toObject()["validity"] == QJsonValue("bad"); }));
        QVERIFY(scenario("offline", {}, {"auxmms"}));
        QVERIFY(wait([&] { const auto devices = runtimeStatus()["devices"].toArray();
            return runtimeStatus()["ready"].toBool() && devices[0].toObject()["online"].toBool() && !devices[1].toObject()["online"].toBool(); }));
        QVERIFY(wait([&] { return currentPoints().value("mms.smoke")["quality"].toObject()["oldData"].toBool(); }));
        QVERIFY(scenario("normal"));
        QVERIFY(wait([&] { const auto p = currentPoints(); return runtimeStatus()["ready"].toBool()
            && p.value("mms.smoke")["quality"].toObject()["validity"] == QJsonValue("good")
            && !p.value("mms.smoke")["quality"].toObject()["oldData"].toBool()
            && p.value("mms.temperature")["value"] == QJsonValue(25.0); }, 20000));
        const int acceptedRevision = revision;
        QVERIFY(write(directory->filePath("scenario.json"), {{"schemaVersion", 1}, {"revision", ++revision}, {"scenario", "normal"}, {"overrides", QJsonObject{{"mms.smoke", 123}}}}));
        QVERIFY(wait([&] { return !runtimeStatus()["lastScenarioError"].toString().isEmpty(); }));
        QCOMPARE(runtimeStatus()["scenarioRevision"].toInt(), acceptedRevision);
        QVERIFY(scenario("normal"));
        stopProcess(simulator); QCOMPARE(simulator.exitCode(), 0); QCOMPARE(runtimeStatus()["state"].toString(), "stopped");
        QVERIFY(startSimulator(read(configuration)));
        QVERIFY(wait([&] { const auto p = currentPoints(); return p.value("mms.smoke")["quality"].toObject()["validity"] == QJsonValue("good")
            && p.value("104.smoke")["quality"].toObject()["validity"] == QJsonValue("good"); }, 20000));
    }
};
QTEST_GUILESS_MAIN(SimulatorTests)
#include "simulatortests.moc"
