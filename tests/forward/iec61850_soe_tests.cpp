#include "iec61850_fixture_support.h"
#include "pointobservationprojector.h"
#include "soeeventcollector.h"
#include "runtime/forwardruntimehost.h"

#include <powercomm/app/protocol/iprotocolendpoint.h>
#include <powercomm/iec104/iec104client.h>
#include <powercomm/iec61850/iec61850server.h>
#include <QJsonArray>
#include <QLoggingCategory>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <limits>

using namespace PowerComm::App;
using namespace PowerCommForwarder;
using namespace Iec61850Fixture;
using PowerComm::Iec61850::Iec61850Server;
namespace Scada = PowerCommForwarder::Scada;

namespace {
quint16 availablePort()
{
    QTcpServer probe;
    return probe.listen(QHostAddress::LocalHost, 0) ? probe.serverPort() : 0;
}
bool openQueue(DurableEventQueue &queue, const QString &path)
{
    QSignalSpy ready(&queue, &DurableEventQueue::ready);
    if (!queue.open(path) || (ready.isEmpty() && !ready.wait(5000))) return false;
    return ready.first().at(0).toBool();
}
QJsonArray events(DurableEventQueue &queue)
{
    QSignalSpy ready(&queue, &DurableEventQueue::pageReady);
    queue.requestPage("test", 0, 100);
    if (ready.isEmpty() && !ready.wait(5000)) return {};
    return ready.first().at(1).toJsonObject().value("items").toArray();
}
QByteArray encodedQuality(quint16 bits)
{
    QByteArray result = QByteArray::fromHex("030000");
    for (int bit = 0; bit < 13; ++bit)
        if (bits & (1U << bit)) result[1 + bit / 8] = char(
            quint8(result.at(1 + bit / 8)) | (0x80U >> (bit % 8)));
    return result;
}
PointBinding inputBinding()
{
    return {{"in-status"}, {"source-status"}, {"input"}, BindingMode::DataInput,
            address(false, Iec61850Access::Observe), true};
}
PointStoreEvent observation()
{
    PointStoreEvent event;
    event.current.pointId = {"source-status"};
    event.current.value = true;
    event.current.quality.validity = Validity::Good;
    event.current.quality.protocolRawCode = encodedQuality(0);
    Timestamp time;
    time.absoluteUtc = QDateTime::fromString("2026-10-03T14:07:12.345Z", Qt::ISODateWithMs);
    time.precisionBits = 24;
    event.current.sourceTimestamp = time;
    event.current.receiveTimestamp = time;
    event.propagation = {{1}, 0, {"input"}, {"in-status"}, 8};
    return event;
}
ProjectModel model(quint16 sourcePort, quint16 outputPort, const QByteArray &scd)
{
    ProjectModel project;
    ChannelDefinition input;
    input.id = {"input"}; input.name = "MMS reports";
    input.protocol = ProtocolKind::Iec61850; input.role = ChannelRole::Client;
    Iec61850ClientConfig client;
    client.remoteAddress = "127.0.0.1"; client.port = sourcePort;
    client.expectedIed = ied; client.defaultAccessPoint = accessPoint;
    client.scdResourceId = id(scd); client.reconnectIntervalMs = 100;
    client.subscriptions = {{{"updates"}, domain, report}};
    input.config = client;
    ChannelDefinition output;
    output.id = {"output"}; output.name = "Timed IEC104";
    output.protocol = ProtocolKind::Iec104; output.role = ChannelRole::Server;
    Iec104ServerConfig server;
    server.listenAddress = "127.0.0.1"; server.port = outputPort;
    server.stationTimeZone = "Asia/Shanghai";
    output.config = server;
    project.channels = {input, output};
    project.points = {{{"source-status"}, "source status", {}, PointKind::Status, ValueType::Boolean, {}},
        {{"source-measurement"}, "source measurement", {}, PointKind::Measurement, ValueType::Real, {}},
        {{"target-status"}, "target status", {}, PointKind::Status, ValueType::Boolean, {}},
        {{"target-measurement"}, "target measurement", {}, PointKind::Measurement, ValueType::Real, {}}};
    project.bindings = {inputBinding(),
        {{"in-measurement"}, {"source-measurement"}, {"input"}, BindingMode::DataInput,
         address(true, Iec61850Access::Observe), true},
        {{"out-status"}, {"target-status"}, {"output"}, BindingMode::DataOutput, Iec104Address{101, 30}, true},
        {{"out-measurement"}, {"target-measurement"}, {"output"}, BindingMode::DataOutput, Iec104Address{102, 36}, true}};
    project.mappingGroups = {{{"group"}, "direct", true}};
    project.mappings = {{{"status-map"}, {"source-status"}, {"target-status"}, MappingOperation::Direct, 1, 0, true, {"group"}},
        {{"measurement-map"}, {"source-measurement"}, {"target-measurement"}, MappingOperation::Direct, 1, 0, true, {"group"}}};
    ForwardRule rule{{"rule"}, {"input"}, {"output"}, {"group"}, true};
    rule.sendPolicy.mode = ForwardSendMode::EveryUpdate;
    rule.sendPolicy.durable = true;
    project.forwardRules = {rule};
    return project;
}
}

class Iec61850SoeTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QLoggingCategory::setFilterRules("powercomm.comm.packet.*=false"); }
    void timedBindingsRequireCompatibleTypesAndExplicitZone();
    void projectionPreservesNativeQualityAndFraction();
    void projectionRejectsUntrustedContext();
    void timedOutputRejectsMissingTimeAndRetainsClockFlags();
    void realReportsPersistAndReplayTimed104();
};

void Iec61850SoeTests::timedBindingsRequireCompatibleTypesAndExplicitZone()
{
    auto configured = model(18021, 18022, QByteArray("fixture"));
    QVERIFY(ProjectValidator().validate(configured).isValid());
    auto encoded = ProjectModelJsonCodec::encode(configured);
    QVERIFY(encoded);
    auto decoded = ProjectModelJsonCodec::decode(encoded.value());
    QVERIFY(decoded);
    QCOMPARE(std::get<Iec104ServerConfig>(decoded.value().channels.at(1).config).stationTimeZone, "Asia/Shanghai");
    auto json = QJsonDocument::fromJson(encoded.value()).object();
    auto channels = json.value("channels").toArray();
    auto output = channels.at(1).toObject();
    auto config = output.value("config").toObject();
    config.remove("stationTimeZone"); output.insert("config", config); channels.replace(1, output);
    json.insert("channels", channels);
    decoded = ProjectModelJsonCodec::decode(QJsonDocument(json).toJson());
    QVERIFY(decoded);
    QCOMPARE(std::get<Iec104ServerConfig>(decoded.value().channels.at(1).config).stationTimeZone, "UTC");
    config.insert("stationTimeZone", 8); output.insert("config", config); channels.replace(1, output);
    json.insert("channels", channels);
    QVERIFY(!ProjectModelJsonCodec::decode(QJsonDocument(json).toJson()));
    auto &server = std::get<Iec104ServerConfig>(configured.channels[1].config);
    server.stationTimeZone = "No/Such_Zone";
    QVERIFY(!ProjectValidator().validate(configured).isValid());
    server.stationTimeZone = "UTC";
    std::get<Iec104Address>(configured.bindings[2].address).typeId = 36;
    QVERIFY(!ProjectValidator().validate(configured).isValid());
}

void Iec61850SoeTests::projectionPreservesNativeQualityAndFraction()
{
    auto event = observation();
    event.current.eventKind = PointEventKind::SequenceOfEvents;
    event.current.quality.validity = Validity::Bad;
    event.current.quality.oldData = true;
    event.current.quality.test = true;
    event.current.quality.substituted = true;
    event.current.quality.protocolRawCode = encodedQuality(2 | 128 | 1024 | 2048);
    auto &time = *event.current.sourceTimestamp;
    time.quality.protocolRawCode = QByteArray::fromHex("650000005851ebe5");
    const auto native = PowerComm::Iec61850::decodeUtcTime(time.quality.protocolRawCode);
    QVERIFY(native);
    time.absoluteUtc = native->absoluteUtc;
    time.quality.clockFailure = true;
    time.quality.clockNotSynchronized = true;
    time.quality.accuracy = 5;
    QJsonObject projected;
    QString error;
    QVERIFY2(Scada::PointObservationProjector::projectSoe(event, inputBinding(),
        QStringLiteral("event-1"), QStringLiteral("revision-7"), 9, &projected, &error), qPrintable(error));
    QCOMPARE(projected.value("sourceGeneration").toString(), "8");
    QCOMPARE(projected.value("effectiveConfigRevision").toString(), "revision-7");
    QCOMPARE(projected.value("sourceEventId"), QJsonValue::Null);
    QCOMPARE(projected.value("sourceSequence"), QJsonValue::Null);
    const auto quality = projected.value("quality").toObject();
    QCOMPARE(quality.value("validity"), "bad");
    QCOMPARE(quality.value("freshness"), "stale");
    QCOMPARE(quality.value("test"), true);
    QCOMPARE(quality.value("substituted"), true);
    QCOMPARE(quality.value("raw").toObject(), (QJsonObject{{"protocol", "iec61850"}, {"bits", "3202"}}));
    const auto source = projected.value("sourceTime").toObject();
    QCOMPARE(source.value("seconds").toString(), QString::number(0x65000000));
    QCOMPARE(source.value("nanos").toInt(), 344999969);
    QCOMPARE(source.value("trust"), "untrusted");
    QCOMPARE(source.value("precision"), "unknown");

    event.current.eventKind = PointEventKind::CurrentValue;
    event.current.value = std::numeric_limits<qint64>::max();
    QVERIFY(Scada::PointObservationProjector::projectUpdate(event, inputBinding(), 10, &projected));
    QCOMPARE(projected.value("value").toObject().value("value").toString(), "9223372036854775807");
}

void Iec61850SoeTests::projectionRejectsUntrustedContext()
{
    const auto valid = observation();
    QJsonObject projected;
    QString error;
    auto invalid = valid;
    invalid.propagation.originGeneration = 0;
    QVERIFY(!Scada::PointObservationProjector::projectUpdate(invalid, inputBinding(), 1, &projected, &error));
    QCOMPARE(error, "SOURCE_BINDING_MISMATCH");
    invalid = valid; invalid.current.quality.protocolRawCode = QByteArray::fromHex("034000");
    QVERIFY(!Scada::PointObservationProjector::projectUpdate(invalid, inputBinding(), 1, &projected, &error));
    QCOMPARE(error, "IEC61850_QUALITY_RAW_MISMATCH");
    invalid = valid; invalid.current.quality.protocolRawCode = QByteArray::fromHex("030001");
    QVERIFY(!Scada::PointObservationProjector::projectUpdate(invalid, inputBinding(), 1, &projected, &error));
    QCOMPARE(error, "IEC61850_QUALITY_RAW_INVALID");
    invalid = valid; invalid.current.value = std::numeric_limits<double>::infinity();
    QVERIFY(!Scada::PointObservationProjector::projectUpdate(invalid, inputBinding(), 1, &projected, &error));
    invalid = valid; invalid.current.sourceTimestamp->quality.protocolRawCode = QByteArray::fromHex("650000005851eb80");
    QVERIFY(!Scada::PointObservationProjector::projectUpdate(invalid, inputBinding(), 1, &projected, &error));
    QCOMPARE(error, "IEC61850_TIME_RAW_MISMATCH");
    invalid = valid; invalid.current.quality.protocolRawCode.clear(); invalid.current.quality.validity = Validity::Suspect;
    QVERIFY(Scada::PointObservationProjector::projectUpdate(invalid, inputBinding(), 1, &projected));
    QCOMPARE(projected.value("quality").toObject().value("raw"), QJsonValue::Null);
}

void Iec61850SoeTests::timedOutputRejectsMissingTimeAndRetainsClockFlags()
{
    ChannelDefinition channel;
    channel.id = {"output"}; channel.protocol = ProtocolKind::Iec104; channel.role = ChannelRole::Server;
    Iec104ServerConfig config; config.listenAddress = "127.0.0.1"; config.port = availablePort();
    QVERIFY(config.port != 0);
    channel.config = config;
    const Iec104Address address104{77, 36};
    const PointBinding binding{{"out"}, {"target"}, channel.id, BindingMode::DataOutput, address104, true};
    auto created = DefaultEndpointFactory().create(channel, {binding}, {});
    QVERIFY(created);
    auto endpoint = std::move(created).value();
    QVERIFY(endpoint->start());
    QTRY_COMPARE_WITH_TIMEOUT(endpoint->state(), ChannelState::Running, 3000);
    PowerComm::Iec104::Iec104Client observer;
    observer.setAsduAddr(1);
    QSignalSpy frames(&observer, &PowerComm::Iec104::Iec104Client::frameReceived);
    observer.connectTo("127.0.0.1", config.port);
    QTRY_VERIFY_WITH_TIMEOUT(observer.isConnected(), 3000);
    PublishRequest request{{"out"}, address104, 42.5, Quality{}};
    QVERIFY(!endpoint->submit({{1}, RequestKind::Publish, request}));
    Timestamp time = *observation().current.sourceTimestamp;
    time.quality.invalid = true;
    request.sourceTimestamp = time;
    QVERIFY(!endpoint->submit({{2}, RequestKind::Publish, request}));
    time.quality.invalid = false;
    time.quality.clockFailure = true;
    time.quality.clockNotSynchronized = true;
    request.sourceTimestamp = time;
    request.quality.validity = Validity::Bad;
    request.quality.oldData = true;
    request.quality.substituted = true;
    request.quality.blocked = true;
    request.quality.overflow = true;
    request.quality.test = true;
    QVERIFY(endpoint->submit({{3}, RequestKind::Publish, request}));
    const QByteArray golden = QByteArray::fromHex("2401830001004d000000002a42f13930870ec30a1a");
    const auto received = [&] {
        for (const auto &row : frames) if (row.at(0).toByteArray().mid(6) == golden) return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(received(), 3000);
    time.absoluteUtc = QDateTime::fromString("2100-01-01T00:00:00Z", Qt::ISODate);
    request.sourceTimestamp = time;
    QVERIFY(!endpoint->submit({{4}, RequestKind::Publish, request}));
    QVERIFY(endpoint->stop());
    QTRY_COMPARE_WITH_TIMEOUT(endpoint->state(), ChannelState::Stopped, 3000);
    observer.disconnect();
}

void Iec61850SoeTests::realReportsPersistAndReplayTimed104()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto scd = content(QStringLiteral(FORWARDER_IEC61850_SCD));
    QVERIFY(!scd.isEmpty());
    const auto sourcePort = availablePort();
    QVERIFY(sourcePort != 0);
    auto outputPort = availablePort();
    QVERIFY(outputPort != 0);
    while (outputPort == sourcePort) outputPort = availablePort();
    Iec61850Server source;
    source.setScdFile(QStringLiteral(FORWARDER_IEC61850_SCD));
    source.setIedFilter({ied});
    QVERIFY(source.startServer("127.0.0.1", sourcePort));
    QTRY_COMPARE_WITH_TIMEOUT(source.state(), Iec61850Server::Running, 5000);
    const QDateTime sourceTime = observation().current.sourceTimestamp->absoluteUtc;
    PowerComm::Iec61850::Quality quality;
    QSignalSpy published(&source, &Iec61850Server::dataUpdateFinished);
    const auto publish = [&](bool state, float measurement, const QDateTime &time) {
        const auto t = PowerComm::Iec61850::utcTimeFromDateTime(time);
        return source.requestDataUpdateAtAccessPoint(ied, accessPoint, domain + '/' + statusReference, state, quality, t)
            && source.requestDataUpdateAtAccessPoint(ied, accessPoint, domain + '/' + measurementReference, measurement, quality, t);
    };
    QVERIFY(publish(false, 0.0f, sourceTime));
    QTRY_COMPARE_WITH_TIMEOUT(published.size(), 2, 3000);

    const QString eventPath = directory.filePath("events.db");
    QJsonArray beforeRestart;
    {
        DurableEventQueue queue;
        QVERIFY(openQueue(queue, eventPath));
        auto forwardQueue = std::make_shared<DurableForwardQueue>();
        QString queueError;
        QVERIFY2(forwardQueue->open(directory.filePath("forward.db"), &queueError), qPrintable(queueError));
        ForwardRuntimeHost host;
        host.setForwardQueue(forwardQueue);
        const auto projectJson = QJsonDocument(project(model(sourcePort, outputPort, scd), scd)).toJson(QJsonDocument::Compact);
        const auto loaded = host.load(projectJson);
        QVERIFY2(loaded, qPrintable(loaded.error().message));
        Scada::SoeEventCollector collector;
        QVERIFY(collector.attach(&host.runtime(), &queue, "soe-project", "node-1", "revision-1"));
        QCOMPARE(collector.status().value("supportedBindings").toInt(), 2);
        QSignalSpy rejected(&collector, &Scada::SoeEventCollector::captureFailed);
        connect(&host.runtime(), &ProjectRuntime::runtimeError, this,
            [](const AppError &error) { qWarning() << error.message << error.context; });
        QVERIFY(host.start());
        QTRY_COMPARE_WITH_TIMEOUT(host.runtime().state(), ProjectRuntimeState::Running, 8000);
        QVERIFY(publish(true, 42.5f, sourceTime));
        QTRY_VERIFY_WITH_TIMEOUT(queue.status().value("count").toInt() >= 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(forwardQueue->status().value("count").toString().toInt() >= 2, 5000);
        QCOMPARE(rejected.size(), 0);
        const auto stored = host.runtime().pointStore()->value({"source-status"});
        QVERIFY(stored && stored->sourceTimestamp);
        QCOMPARE(stored->sourceTimestamp->absoluteUtc, sourceTime);

        PowerComm::Iec104::Iec104Client observer;
        observer.setAsduAddr(1);
        QSignalSpy frames(&observer, &PowerComm::Iec104::Iec104Client::frameReceived);
        QSignalSpy samples(&observer, &PowerComm::Iec104::Iec104Client::pointSampleReceived);
        observer.connectTo("127.0.0.1", outputPort);
        QTRY_VERIFY_WITH_TIMEOUT(observer.isConnected(), 5000);
        const QByteArray statusGolden = QByteArray::fromHex("1e01030001006500000139300716c30a1a");
        const QByteArray measurementGolden = QByteArray::fromHex("24010300010066000000002a420039300716c30a1a");
        const auto hasAsdu = [&](const QByteArray &expected) {
            for (const auto &row : frames) if (row.at(0).toByteArray().mid(6) == expected) return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasAsdu(statusGolden), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(hasAsdu(measurementGolden), 8000);
        QTRY_COMPARE_WITH_TIMEOUT(forwardQueue->status().value("count").toString().toInt(), 0, 5000);
        bool timedMeasurement = false;
        for (const auto &row : samples) {
            const auto sample = qvariant_cast<PowerComm::Iec104::PointSample>(row.at(0));
            if (sample.ioa == 102 && sample.measurement == 42.5) {
                QCOMPARE(sample.typeId, quint8(36));
                QCOMPARE(sample.timestamp.time, QTime(22, 7, 12, 345));
                timedMeasurement = true;
            }
        }
        QVERIFY(timedMeasurement);
        const int firstEventCount = queue.status().value("count").toInt();
        quality.validity = PowerComm::Iec61850::QualityValidity::Invalid;
        quality.oldData = true;
        // The values are unchanged; source q/t members themselves carry the transition.
        QVERIFY(publish(true, 42.5f, sourceTime.addSecs(1)));
        QTRY_VERIFY_WITH_TIMEOUT(queue.status().value("count").toInt() >= firstEventCount + 2, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(forwardQueue->status().value("count").toString().toInt(), 0, 5000);
        QCOMPARE(rejected.size(), 0);
        beforeRestart = events(queue);
        QVERIFY(beforeRestart.size() >= 2);
        const auto first = beforeRestart.first().toObject().value("event").toObject();
        QCOMPARE(first.value("quality").toObject().value("raw").toObject().value("protocol"), "iec61850");
        QCOMPARE(first.value("sourceTime").toObject().value("nanos").toInt(), 344999969);
        QCOMPARE(first.value("effectiveConfigRevision"), "revision-1");
        QCOMPARE(first.value("_sourceProtocol"), "iec61850");
        QCOMPARE(first.value("sourceEventId"), QJsonValue::Null);
        collector.detach();
        QVERIFY(host.stop());
        QTRY_COMPARE_WITH_TIMEOUT(host.runtime().state(), ProjectRuntimeState::Stopped, 5000);
        observer.disconnect();
    }
    DurableEventQueue reopened;
    QVERIFY(openQueue(reopened, eventPath));
    QCOMPARE(events(reopened), beforeRestart);
    source.stopServer();
    QVERIFY(source.shutdownAndWait(5000));
}

QTEST_GUILESS_MAIN(Iec61850SoeTests)
#include "iec61850_soe_tests.moc"
