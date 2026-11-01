#include "../../server/forward/runtime/ev8000pointendpoint.h"
#include <QUdpSocket>
#include <QtTest>

using namespace PowerComm::App;
using namespace PowerCommForwarder;

class Ev8000PointEndpointTests : public QObject {
    Q_OBJECT
private slots:
    void forwardsPointValuesAndSnapshots();
    void rejectsUnrepresentableValues();
    void rejectsAmbiguousMappings();
    void explicitSendTimeForMissingSource();
    void roundsFloat32ToSixDecimalPlaces();
};

static PointBinding binding(const QString &id)
{
    return {{id}, {id}, {"patrol"}, BindingMode::DataOutput, UdpPointAddress{id}, true};
}
static Ev8000PointEndpointConfig config(quint16 port)
{
    return {{"patrol"}, "127.0.0.1", 0, "127.0.0.1", port, QTimeZone::utc(),
            {{binding("status"), 5, 10, Ev8000PointKind::Status},
             {binding("analog"), 5, 11, Ev8000PointKind::Analog}}};
}
static EndpointRequest request(quint64 id, const PointBinding &b, Value value)
{
    PublishRequest p;
    p.bindingId = b.id;
    p.address = b.address;
    p.value = value;
    p.quality.validity = Validity::Good;
    Timestamp ts;
    ts.kind = TimestampKind::AbsoluteUtc;
    ts.absoluteUtc = QDateTime(QDate(2026, 10, 31), QTime(12, 30, 15), QTimeZone::utc());
    p.sourceTimestamp = ts;
    return {{id}, RequestKind::Publish, p};
}

void Ev8000PointEndpointTests::forwardsPointValuesAndSnapshots()
{
    QUdpSocket receiver;
    QVERIFY(receiver.bind(QHostAddress::LocalHost, quint16(0)));
    const auto settings=config(receiver.localPort());
    Ev8000PointEndpoint endpoint(settings);
    QVERIFY(endpoint.start());
    QVector<EffectCertainty> effects;
    QVector<CompletionEvidence> evidence;
    connect(&endpoint, &IProtocolEndpoint::requestFinished, this,
            [&](RequestId, const AppError &error, EffectCertainty e, CompletionEvidence ev) {
        QVERIFY(!error); effects.append(e); evidence.append(ev);
    });
    const auto timestamp = QDateTime(QDate(2026, 10, 31), QTime(12, 30, 15), QTimeZone::utc());
    const QVector<Ev8000PointValue> points = {
        {5, 10, Ev8000PointKind::Status, true, 0, timestamp},
        {5, 11, Ev8000PointKind::Analog, false, 42.125, timestamp},
        {5, 10, Ev8000PointKind::Status, true, 0, timestamp}};
    for (int i = 0; i < points.size(); ++i) {
        const auto b = binding(i == 1 ? "analog" : "status");
        const Value v = i == 1 ? Value(42.125) : Value(true);
        QVERIFY(endpoint.submit(request(i + 1, b, v)));
        QTRY_COMPARE(effects.size(), i + 1);
        QCOMPARE(effects.last(), EffectCertainty::MayHaveApplied);
        QCOMPARE(evidence.last(), CompletionEvidence::ProtocolSubmitted);
        QTRY_VERIFY(receiver.hasPendingDatagrams());
        QByteArray received(receiver.pendingDatagramSize(), Qt::Uninitialized);
        QCOMPARE(receiver.readDatagram(received.data(), received.size()), qint64(received.size()));
        QByteArray expected;
        QString error;
        QVERIFY(encodeEv8000PointValue(points[i], &expected, &error));
        QCOMPARE(received, expected);
    }
    QCOMPARE(settings.statistics->sentDatagrams,quint64(3));
    QCOMPARE(settings.statistics->rejectedRequests,quint64(0));
    QVERIFY(settings.statistics->lastSendTime.isValid());
    QVERIFY(endpoint.stop());
}

void Ev8000PointEndpointTests::rejectsUnrepresentableValues()
{
    QUdpSocket receiver;
    QVERIFY(receiver.bind(QHostAddress::LocalHost, quint16(0)));
    const auto settings=config(receiver.localPort());
    Ev8000PointEndpoint endpoint(settings);
    QVERIFY(endpoint.start());
    auto r = request(1, binding("status"), true);
    auto &p = std::get<PublishRequest>(r.payload);
    p.sourceTimestamp.reset();
    QVERIFY(!endpoint.submit(r));
    r = request(2, binding("status"), true);
    std::get<PublishRequest>(r.payload).quality.oldData = true;
    QVERIFY(!endpoint.submit(r));
    r = request(3, binding("status"), true);
    std::get<PublishRequest>(r.payload).address = UdpPointAddress{"another"};
    QVERIFY(!endpoint.submit(r));
    r = request(4, binding("analog"), qint64(9007199254740993LL));
    QVERIFY(!endpoint.submit(r));
    QCOMPARE(settings.statistics->sentDatagrams,quint64(0));
    QCOMPARE(settings.statistics->rejectedRequests,quint64(4));
    QVERIFY(!settings.statistics->lastSendTime.isValid());
    QVERIFY(!receiver.waitForReadyRead(50));
    QVERIFY(endpoint.stop());
}

void Ev8000PointEndpointTests::roundsFloat32ToSixDecimalPlaces()
{
    QUdpSocket receiver;
    QVERIFY(receiver.bind(QHostAddress::LocalHost, quint16(0)));
    Ev8000PointEndpoint endpoint(config(receiver.localPort()));
    QVERIFY(endpoint.start());
    QVERIFY(endpoint.submit(request(1, binding("analog"), double(float(12.3f)))));
    QTRY_VERIFY(receiver.hasPendingDatagrams());
    QByteArray actual(receiver.pendingDatagramSize(), Qt::Uninitialized);
    receiver.readDatagram(actual.data(), actual.size());
    const auto timestamp = QDateTime(QDate(2026, 10, 31), QTime(12, 30, 15), QTimeZone::utc());
    QByteArray expected; QString error;
    QVERIFY(encodeEv8000PointValue({5, 11, Ev8000PointKind::Analog, false, 12.3, timestamp}, &expected, &error));
    QCOMPARE(actual, expected);
    QVERIFY(endpoint.stop());
}

void Ev8000PointEndpointTests::rejectsAmbiguousMappings()
{
    auto c = config(9300);
    c.mappings[1].monitor = c.mappings[0].monitor;
    Ev8000PointEndpoint endpoint(c);
    QVERIFY(!endpoint.start());
}

void Ev8000PointEndpointTests::explicitSendTimeForMissingSource()
{
    QUdpSocket receiver;
    QVERIFY(receiver.bind(QHostAddress::LocalHost, quint16(0)));
    auto c = config(receiver.localPort());
    c.missingSourceTime = Ev8000MissingSourceTimePolicy::EncodeSendTime;
    Ev8000PointEndpoint endpoint(c);
    QVERIFY(endpoint.start());
    int completed = 0;
    connect(&endpoint, &IProtocolEndpoint::requestFinished, this,
            [&](RequestId, const AppError &, EffectCertainty, CompletionEvidence) { ++completed; });
    auto r = request(1, binding("status"), true);
    std::get<PublishRequest>(r.payload).sourceTimestamp.reset();
    const auto before = QDateTime::currentDateTimeUtc();
    QVERIFY(endpoint.submit(r));
    const auto after = QDateTime::currentDateTimeUtc();
    QTRY_VERIFY(receiver.hasPendingDatagrams());
    QByteArray received(receiver.pendingDatagramSize(), Qt::Uninitialized);
    QCOMPARE(receiver.readDatagram(received.data(), received.size()), qint64(received.size()));
    const auto timeOffset = received.size() - 8;
    QVERIFY(timeOffset > 0);
    const auto byte = [&](int i) { return quint8(received.at(timeOffset + i)); };
    const int millis = byte(0) | (int(byte(1)) << 8);
    const QDateTime encoded(QDate(2000 + byte(6), byte(5), byte(4)),
        QTime(byte(3), byte(2), millis / 1000, millis % 1000), QTimeZone::utc());
    QVERIFY(encoded >= before && encoded <= after);
    QTRY_COMPARE(completed, 1);
    QVERIFY(endpoint.submit(request(2, binding("status"), true)));
    // A supplied invalid source time is never replaced by sending time.
    QTRY_COMPARE(completed, 2);
    r = request(3, binding("status"), true);
    std::get<PublishRequest>(r.payload).sourceTimestamp->quality.invalid = true;
    QVERIFY(!endpoint.submit(r));
    QVERIFY(endpoint.stop());
}

QTEST_MAIN(Ev8000PointEndpointTests)
#include "ev8000pointendpoint_tests.moc"
