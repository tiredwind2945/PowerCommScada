#include "iec61850_fixture_support.h"
#include <powercomm/iec104/iec104client.h>
#include <powercomm/iec104/iec104server.h>
#include <powercomm/iec61850/iec61850client.h>
#include <powercomm/iec61850/iec61850server.h>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <functional>

using namespace PowerComm::App;
using namespace Iec61850Fixture;
using PowerComm::Iec104::Iec104Client;
using PowerComm::Iec104::Iec104Server;
using PowerComm::Iec61850::Iec61850Client;
using PowerComm::Iec61850::Iec61850Server;

class Iec61850Acceptance final : public QObject {
    Q_OBJECT
    QProcess daemon;
    QNetworkAccessManager http;
    QByteArray token;
    QString dataDirectory;
    int apiPort = 0;
    int status = 0;
    bool lastMmsReadSucceeded = false;
    QByteArray scd;

    static quint16 port() {
        QTcpServer probe;
        return probe.listen(QHostAddress::LocalHost, 0) ? probe.serverPort() : 0;
    }
    static bool waitUntil(const std::function<bool()> &predicate, int timeout = 10000) {
        QElapsedTimer timer; timer.start();
        while (timer.elapsed() < timeout) {
            if (predicate()) return true;
            QTest::qWait(10);
        }
        return predicate();
    }
    QJsonObject request(const QString &path, const QByteArray &method = "GET", const QJsonObject &body = {}) {
        QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1").arg(apiPort) + path));
        req.setRawHeader("Authorization", "Bearer " + token);
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setTransferTimeout(10000);
        auto *reply = http.sendCustomRequest(req, method,
            method == "GET" ? QByteArray{} : QJsonDocument(body).toJson(QJsonDocument::Compact));
        QEventLoop loop;
        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        if (!reply->isFinished()) loop.exec();
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        if (status >= 400 || !status) qWarning().noquote() << path << status << QJsonDocument(result).toJson(QJsonDocument::Compact);
        return result;
    }
    bool startDaemon(const QString &directory) {
        dataDirectory = directory;
        apiPort = port();
        daemon.start(qEnvironmentVariable("FORWARDER_ACCEPTANCE_DAEMON", QStringLiteral(FORWARDER_EXECUTABLE)),
            {"--management-port", QString::number(apiPort), "--data-dir", directory, "--web-root",
             qEnvironmentVariable("FORWARDER_ACCEPTANCE_WEB", QStringLiteral(FORWARDER_WEB_ROOT))});
        if (!daemon.waitForStarted(5000)) return false;
        QByteArray output;
        const bool ready = waitUntil([&] {
            output += daemon.readAllStandardError();
            return output.contains("Management listening") || daemon.state() == QProcess::NotRunning;
        });
        if (!ready || daemon.state() == QProcess::NotRunning) { qWarning().noquote() << output; return false; }
        QFile file(directory + "/management.token");
        if (!file.open(QIODevice::ReadOnly)) return false;
        token = file.readAll().trimmed();
        return !token.isEmpty();
    }
    bool stopDaemon(bool crash = false) {
        if (daemon.state() == QProcess::NotRunning) return true;
        if (crash) daemon.kill(); else daemon.terminate();
        if (!daemon.waitForFinished(15000)) { daemon.kill(); daemon.waitForFinished(5000); return false; }
        return crash || daemon.exitCode() == 0;
    }
    bool operationSucceeded(const QJsonObject &operation) {
        const QString operationId = operation.value("operationId").toString();
        if (operationId.isEmpty()) return false;
        QString state;
        const bool terminal = waitUntil([&] {
            const auto result = request("/operations/" + operationId).value("data").toObject();
            state = result.value("state").toString();
            if (state == "failed") qWarning() << result;
            return state == "succeeded" || state == "failed";
        }, 20000);
        return terminal && state == "succeeded";
    }
    QString saveAndApply(const QJsonObject &project, const QJsonValue &expectedActive = QJsonValue(QJsonValue::Null)) {
        const auto current = request("/config").value("data").toObject();
        if (status != 200) return {};
        const auto saved = request("/config/draft", "PUT",
            {{"expectedRevision", current.value("draftRevision")}, {"project", project}}).value("data").toObject();
        if (status != 200) return {};
        const auto revision = saved.value("draftRevision");
        request("/config/validate", "POST", {{"revision", revision}});
        if (status != 200) return {};
        const auto operation = request("/config/apply", "POST",
            {{"revision", revision}, {"expectedActiveRevision", expectedActive}}).value("data").toObject();
        if (status != 202 || !operationSucceeded(operation)) return {};
        return revision.toString();
    }
    QJsonObject currentPoint(const QString &pointId) {
        const auto page = request("/points?q=" + pointId).value("data").toObject();
        for (const auto &item : page.value("items").toArray()) {
            const auto point = item.toObject();
            if (point.value("id") == pointId) return point.value("current").toObject();
        }
        return {};
    }
    static ProjectModel mappingProject(ChannelDefinition input, ChannelDefinition output, bool inputIs61850) {
        ProjectModel model;
        model.channels = {input, output};
        model.points = {
            {{"source-status"}, "source status", {}, PointKind::Status, ValueType::Boolean, {}},
            {{"target-status"}, "target status", {}, PointKind::Status, ValueType::Boolean, {}},
            {{"source-measurement"}, "source measurement", {}, PointKind::Measurement, ValueType::Real, {}},
            {{"target-measurement"}, "target measurement", {}, PointKind::Measurement, ValueType::Real, {}}};
        for (bool measurement : {false, true}) {
            const QString suffix = measurement ? "measurement" : "status";
            ProtocolAddress inputAddress = inputIs61850
                ? ProtocolAddress(address(measurement, Iec61850Access::Observe))
                : ProtocolAddress(Iec104Address{quint32(measurement ? 2 : 1), quint8(measurement ? 13 : 30)});
            ProtocolAddress outputAddress = inputIs61850
                ? ProtocolAddress(Iec104Address{quint32(measurement ? 102 : 101), quint8(measurement ? 13 : 1)})
                : ProtocolAddress(address(measurement, Iec61850Access::Publish));
            model.bindings.append(PointBinding{{"in-" + suffix}, {"source-" + suffix}, input.id,
                BindingMode::DataInput, inputAddress, true});
            model.bindings.append(PointBinding{{"out-" + suffix}, {"target-" + suffix}, output.id,
                BindingMode::DataOutput, outputAddress, true});
            model.mappings.append(MappingRule{{"map-" + suffix}, {"source-" + suffix}, {"target-" + suffix},
                MappingOperation::Direct, 1.0, 0.0, true, {"group"}});
        }
        model.mappingGroups = {{{"group"}, "IEC61850 acceptance", true}};
        ForwardRule rule{{"route"}, input.id, output.id, {"group"}, true};
        rule.sendPolicy.durable = true;
        rule.sendPolicy.mode = ForwardSendMode::EveryUpdate;
        model.forwardRules = {rule};
        return model;
    }
    QVariant readMms(Iec61850Client &client, const QString &reference) {
        lastMmsReadSucceeded = false;
        QSignalSpy values(&client, &Iec61850Client::valueRead);
        if (!client.readVariable(domain, reference) || !waitUntil([&] { return !values.isEmpty(); }, 5000)) return {};
        const auto result = values.takeFirst();
        const auto error = qvariant_cast<PowerComm::Error>(result.at(3));
        if (error) qWarning() << reference << error.message;
        lastMmsReadSucceeded = result.at(1).toString() == reference && !error;
        return result.at(2);
    }
    static PowerComm::Iec104::Timestamp cp56(const QDateTime &time) {
        PowerComm::Iec104::Timestamp result;
        result.kind = PowerComm::Iec104::TimestampKind::Cp56Time2a;
        result.date = time.date(); result.time = time.time(); return result;
    }

private slots:
    void initTestCase() {
        QLoggingCategory::setFilterRules("powercomm.comm.packet.*=false");
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("QT_LOGGING_RULES", "powercomm.comm.packet.*=false");
        daemon.setProcessEnvironment(environment);
        scd = content(qEnvironmentVariable("FORWARDER_ACCEPTANCE_SCD", QStringLiteral(FORWARDER_IEC61850_SCD)));
        QVERIFY(!scd.isEmpty());
    }
    void reportsToIec104AndRevisionLifecycle() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QHash<quint32, PowerComm::Iec104::PointSample> samples;
        QHash<quint32, quint8> wireQualities;
        QByteArray lastStatusFrame;
        Iec104Client observer;
        Iec61850Server source;
        const auto daemonGuard = qScopeGuard([this] {
            if (!stopDaemon()) qWarning() << "Forwarder shutdown failed during fixture cleanup";
        });
        source.setScdFile(qEnvironmentVariable("FORWARDER_ACCEPTANCE_SCD", QStringLiteral(FORWARDER_IEC61850_SCD)));
        source.setIedFilter({ied});
        const auto sourcePort = port();
        auto outputPort = port(); while (outputPort == sourcePort) outputPort = port();
        QVERIFY(sourcePort && outputPort);
        QVERIFY(source.startServer("127.0.0.1", sourcePort));
        QVERIFY(waitUntil([&] { return source.state() == Iec61850Server::Running; }));
        const auto time = QDateTime::fromString("2026-10-03T01:02:03.000Z", Qt::ISODateWithMs);
        QSignalSpy initialUpdates(&source, &Iec61850Server::dataUpdateFinished);
        PowerComm::Iec61850::Quality initialQuality;
        const auto initialTime = PowerComm::Iec61850::utcTimeFromDateTime(time);
        QVERIFY(source.requestDataUpdateAtAccessPoint(ied, accessPoint, domain + '/' + statusReference, false, initialQuality, initialTime));
        QVERIFY(source.requestDataUpdateAtAccessPoint(ied, accessPoint, domain + '/' + measurementReference, 0.0f, initialQuality, initialTime));
        QVERIFY(waitUntil([&] { return initialUpdates.size() == 2; }));
        QVERIFY(startDaemon(directory.path()));
        const auto inspected = request("/config/iec61850-resources/inspect", "POST",
            {{"fileName", "iec61850_minimal.scd"}, {"contentBase64", QString::fromLatin1(scd.toBase64())}}).value("data").toObject();
        QCOMPARE(status, 200);
        QCOMPARE(inspected.value("resource").toObject().value("id").toString(), id(scd));
        ChannelDefinition input;
        input.id = {"input61850"}; input.name = "MMS reports";
        input.protocol = ProtocolKind::Iec61850; input.role = ChannelRole::Client;
        Iec61850ClientConfig clientConfig;
        clientConfig.remoteAddress = "127.0.0.1"; clientConfig.port = sourcePort;
        clientConfig.expectedIed = ied; clientConfig.defaultAccessPoint = accessPoint;
        clientConfig.scdResourceId = id(scd); clientConfig.reconnectIntervalMs = 100;
        clientConfig.subscriptions = {{{"updates"}, domain, report}};
        input.config = clientConfig;
        ChannelDefinition output;
        output.id = {"output104"}; output.name = "IEC104 output";
        output.protocol = ProtocolKind::Iec104; output.role = ChannelRole::Server;
        Iec104ServerConfig serverConfig; serverConfig.listenAddress = "127.0.0.1"; serverConfig.port = outputPort;
        output.config = serverConfig;
        auto original = project(mappingProject(input, output, true), scd);
        const auto firstRevision = saveAndApply(original);
        QVERIFY(!firstRevision.isEmpty());

        observer.setAsduAddr(1); observer.setAutoReconnect(true); observer.setReconnectIntervalMs(100);
        connect(&observer, &Iec104Client::pointSampleReceived, this, [&](const auto &sample) { samples.insert(sample.ioa, sample); });
        connect(&observer, &Iec104Client::frameReceived, this, [&](const QByteArray &frame) {
            // A single TI1 element has its SIQ immediately after the three-byte IOA.
            if (frame.size() != 16 || quint8(frame.at(0)) != 0x68
                || quint8(frame.at(6)) != 1 || quint8(frame.at(7)) != 1) return;
            const auto ioa = quint32(quint8(frame.at(12))) | (quint32(quint8(frame.at(13))) << 8)
                | (quint32(quint8(frame.at(14))) << 16);
            wireQualities.insert(ioa, quint8(frame.at(15)) & 0xf0);
            if (ioa == 101) lastStatusFrame = frame;
        });
        observer.connectTo("127.0.0.1", outputPort);
        QVERIFY(waitUntil([&] { return observer.isConnected(); }));
        PowerComm::Iec61850::Quality quality;
        QSignalSpy updates(&source, &Iec61850Server::dataUpdateFinished);
        const auto publish = [&](bool value, float real, const PowerComm::Iec61850::Quality &q, const QDateTime &timestamp) {
            updates.clear();
            const auto t = PowerComm::Iec61850::utcTimeFromDateTime(timestamp);
            const auto a = source.requestDataUpdateAtAccessPoint(ied, accessPoint, domain + '/' + statusReference, value, q, t);
            const auto b = source.requestDataUpdateAtAccessPoint(ied, accessPoint, domain + '/' + measurementReference, real, q, t);
            if (!a || !b || !waitUntil([&] { return updates.size() == 2; })) return false;
            return std::all_of(updates.begin(), updates.end(), [](const auto &result) {
                return qvariant_cast<Iec61850Server::DataUpdateResult>(result.at(1)) == Iec61850Server::DataUpdateResult::Updated;
            });
        };
        QVERIFY(publish(true, 12.25f, quality, time));
        QVERIFY(waitUntil([&] {
            const auto current = currentPoint("source-status");
            return current.value("value").toBool() && current.value("quality").toObject().value("validity") == "good"
                && current.value("sourceTime").toString() == time.toString(Qt::ISODateWithMs);
        }));
        QVERIFY(waitUntil([&] { return samples.contains(101) && samples.contains(102)
            && samples.value(101).singlePoint && samples.value(102).measurement == 12.25; }));
        QCOMPARE(samples.value(101).typeId, quint8(1));
        QCOMPARE(samples.value(101).quality, quint8(0));
        QCOMPARE(wireQualities.value(101), quint8(0));
        QCOMPARE(samples.value(101).timestamp.kind, PowerComm::Iec104::TimestampKind::None);
        quality.validity = PowerComm::Iec61850::QualityValidity::Invalid; quality.oldData = true;
        QVERIFY(publish(true, 12.25f, quality, time.addSecs(1)));
        const bool badObserved = waitUntil([&] { return samples.value(101).quality == quint8(0xc0)
            && wireQualities.value(101) == quint8(0xc0)
            && currentPoint("source-status").value("quality").toObject().value("validity") == "bad"; });
        if (!badObserved) qWarning() << "Bad quality observation:" << samples.value(101).quality
            << "wire:" << lastStatusFrame.toHex() << currentPoint("source-status");
        QVERIFY(badObserved);

        request("/channels/input61850/commands", "POST", {{"command", "read"}, {"bindingId", "in-status"}});
        QCOMPARE(status, 202);
        QVERIFY(waitUntil([&] {
            const auto current = currentPoint("source-status");
            return current.value("quality").toObject().value("validity") == "suspect" && current.value("sourceTime").isNull();
        }));

        auto forbidden = original;
        auto forbiddenBindings = forbidden.value("bindings").toArray();
        auto forbiddenBinding = forbiddenBindings.at(0).toObject();
        auto forbiddenAddress = forbiddenBinding.value("address").toObject();
        forbiddenAddress.insert("valueReference", "LLN0$CO$Mod$stVal");
        forbiddenBinding.insert("address", forbiddenAddress); forbiddenBindings.replace(0, forbiddenBinding);
        forbidden.insert("bindings", forbiddenBindings);
        const auto beforeForbidden = request("/config").value("data").toObject();
        const auto badDraft = request("/config/draft", "PUT", {{"expectedRevision", beforeForbidden.value("draftRevision")},
            {"project", forbidden}}).value("data").toObject();
        QCOMPARE(status, 200);
        request("/config/validate", "POST", {{"revision", badDraft.value("draftRevision")}});
        QCOMPARE(status, 422);
        QCOMPARE(request("/config/status").value("data").toObject().value("activeRevision").toString(), firstRevision);
        QVERIFY(observer.isConnected());

        QVERIFY(stopDaemon(true));
        QVERIFY(startDaemon(directory.path()));
        QVERIFY(waitUntil([&] { return request("/system").value("data").toObject().value("runtimeState") == "running"; }, 15000));
        QCOMPARE(request("/config").value("data").toObject().value("activeRevision").toString(), firstRevision);
        quality = {};
        QVERIFY(publish(false, 31.5f, quality, time.addSecs(2)));
        QVERIFY(waitUntil([&] { return samples.contains(101) && !samples.value(101).singlePoint && samples.value(102).measurement == 31.5; }));
        auto revised = original;
        auto points = revised.value("points").toArray();
        auto firstPoint = points.at(0).toObject(); firstPoint.insert("name", "revised source status"); points.replace(0, firstPoint); revised.insert("points", points);
        const auto secondRevision = saveAndApply(revised, firstRevision);
        QVERIFY(!secondRevision.isEmpty() && secondRevision != firstRevision);
        const auto rollback = request("/config/rollback", "POST", {{"expectedActiveRevision", secondRevision}}).value("data").toObject();
        QCOMPARE(status, 202); QVERIFY(operationSucceeded(rollback));
        QCOMPARE(request("/config").value("data").toObject().value("activeRevision").toString(), firstRevision);
        QCOMPARE(request("/config").value("data").toObject().value("project").toObject().value("iec61850Resources"), original.value("iec61850Resources"));
        QVERIFY(publish(true, 44.75f, quality, time.addSecs(3)));
        QVERIFY(waitUntil([&] { return samples.value(101).singlePoint && samples.value(102).measurement == 44.75; }));
        observer.disconnect();
        QVERIFY(stopDaemon());
        QVERIFY(source.shutdownAndWait(5000));
        qInfo() << "IEC61850_ACCEPTANCE reports->IEC104: value, quality, source timestamp, explicit Read semantics, persisted resource restart and rollback";
    }
    void iec104ToServerMmsReadAndDurableRecovery() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Iec61850Client observer;
        Iec104Server source;
        const auto daemonGuard = qScopeGuard([this] {
            if (!stopDaemon()) qWarning() << "Forwarder shutdown failed during fixture cleanup";
        });
        const auto sourcePort = port();
        auto outputPort = port(); while (outputPort == sourcePort) outputPort = port();
        source.start("127.0.0.1", sourcePort, 1);
        QVERIFY(waitUntil([&] { return source.isRunning(); }));
        QVERIFY(startDaemon(directory.path()));
        ChannelDefinition input;
        input.id = {"input104"}; input.name = "IEC104 input";
        input.protocol = ProtocolKind::Iec104; input.role = ChannelRole::Client;
        Iec104ClientConfig clientConfig; clientConfig.remoteAddress = "127.0.0.1"; clientConfig.port = sourcePort;
        clientConfig.stationTimeZone = "UTC"; clientConfig.reconnectIntervalMs = 100; input.config = clientConfig;
        ChannelDefinition output;
        output.id = {"output61850"}; output.name = "MMS model output";
        output.protocol = ProtocolKind::Iec61850; output.role = ChannelRole::Server;
        Iec61850ServerConfig serverConfig; serverConfig.listenAddress = "127.0.0.1"; serverConfig.port = outputPort;
        serverConfig.scdResourceId = id(scd); serverConfig.iedFilter = {ied}; output.config = serverConfig;
        const auto configured = project(mappingProject(input, output, false), scd);
        const auto revision = saveAndApply(configured);
        QVERIFY(!revision.isEmpty());
        observer.setRequestTimeoutMs(5000); observer.connectTo("127.0.0.1", outputPort);
        QVERIFY(waitUntil([&] { return observer.isAssociated(); }));
        const auto time = QDateTime::fromString("2026-10-03T02:03:04.000Z", Qt::ISODateWithMs);
        QSignalSpy updates(&source, &Iec104Server::pointUpdateFinished);
        const auto publish = [&](bool value, float real, const QDateTime &timestamp) {
            updates.clear();
            PowerComm::Iec104::DataUpdate statusUpdate;
            statusUpdate.ioa = 1; statusUpdate.typeId = 30; statusUpdate.value = value;
            statusUpdate.quality = 0x40; statusUpdate.timestamp = cp56(timestamp);
            auto measurementUpdate = statusUpdate;
            measurementUpdate.ioa = 2; measurementUpdate.typeId = 13; measurementUpdate.value = real;
            return source.requestPointUpdate(statusUpdate) && source.requestPointUpdate(measurementUpdate)
                && waitUntil([&] { return updates.size() == 2; })
                && std::all_of(updates.begin(), updates.end(), [](const auto &result) { return !qvariant_cast<PowerComm::Error>(result.at(1)); });
        };
        QVERIFY(publish(true, 19.5f, time));
        QVERIFY(waitUntil([&] { return currentPoint("target-status").value("value").toBool(); }));
        QVERIFY(waitUntil([&] { return readMms(observer, statusReference).toBool() && lastMmsReadSucceeded; }));
        const auto readQ = readQuality(readMms(observer, statusQuality));
        QVERIFY(lastMmsReadSucceeded && readQ);
        QCOMPARE(readQ->validity, PowerComm::Iec61850::QualityValidity::Questionable);
        QVERIFY(readQ->oldData);
        QCOMPARE(readMms(observer, statusTime).toDateTime().toUTC(), time);
        QVERIFY(lastMmsReadSucceeded);
        QVERIFY(waitUntil([&] { return readMms(observer, measurementReference).toDouble() == 19.5 && lastMmsReadSucceeded; }));
        QVERIFY(waitUntil([&] { return request("/forward-queue").value("data").toObject().value("activeCount").toString() == "0"; }));

        request("/channels/output61850/commands", "POST", {{"command", "stop"}}); QCOMPARE(status, 202);
        QVERIFY(waitUntil([&] {
            const auto channels = request("/channels").value("data").toObject().value("items").toArray();
            for (const auto &item : channels) if (item.toObject().value("id") == "output61850") return item.toObject().value("state") == "stopped";
            return false;
        }));
        QVERIFY(publish(false, 27.25f, time.addSecs(5)));
        QVERIFY(waitUntil([&] { return request("/forward-queue").value("data").toObject().value("activeCount").toString().toULongLong() >= 2; }));
        observer.disconnect();
        QVERIFY(stopDaemon(true));
        QVERIFY(startDaemon(directory.path()));
        QVERIFY(waitUntil([&] { return request("/system").value("data").toObject().value("runtimeState") == "running"; }, 15000));
        observer.connectTo("127.0.0.1", outputPort);
        QVERIFY(waitUntil([&] { return observer.isAssociated(); }));
        QVERIFY(waitUntil([&] { return request("/forward-queue").value("data").toObject().value("activeCount").toString() == "0"; }));
        QCOMPARE(readMms(observer, statusReference).toBool(), false); QVERIFY(lastMmsReadSucceeded);
        QCOMPARE(readMms(observer, measurementReference).toDouble(), 27.25); QVERIFY(lastMmsReadSucceeded);
        const auto restoredQ = readQuality(readMms(observer, statusQuality));
        QVERIFY(lastMmsReadSucceeded && restoredQ && restoredQ->oldData);
        QCOMPARE(readMms(observer, statusTime).toDateTime().toUTC(), time.addSecs(5)); QVERIFY(lastMmsReadSucceeded);
        QCOMPARE(request("/config").value("data").toObject().value("activeRevision").toString(), revision);
        observer.disconnect(); source.stop(); QVERIFY(stopDaemon());
        qInfo() << "IEC61850_ACCEPTANCE IEC104->Server: real MMS read value/q/t, durable queued output crash replay; completion is LocalModelUpdated, not targetCommitted";
    }
    void cleanup() {
        qInfo().noquote() << "DAEMON DIAGNOSTICS" << daemon.readAllStandardError().right(3000);
        if (!stopDaemon()) QFAIL("Forwarder graceful shutdown failed");
    }
};
QTEST_GUILESS_MAIN(Iec61850Acceptance)
#include "iec61850_acceptance.moc"
