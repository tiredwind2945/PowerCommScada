#include "powercommscada/integration/forward/EventBatch.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <limits>
#include <variant>

using namespace powercommscada::integration::forward_;

namespace {

QJsonObject sampleEvent()
{
    return {
        {QStringLiteral("eventId"), QStringLiteral("event-1")},
        {QStringLiteral("eventKind"), QStringLiteral("pointTransition")},
        {QStringLiteral("pointId"), QStringLiteral("point-1")},
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("channelId"), QStringLiteral("channel-1")},
        {QStringLiteral("sourceGeneration"), QStringLiteral("3")},
        {QStringLiteral("sequence"), QStringLiteral("18")},
        {QStringLiteral("sourceEventId"), QStringLiteral("设备事件 5")},
        {QStringLiteral("sourceSequence"), QStringLiteral("77")},
        {QStringLiteral("effectiveConfigRevision"), QStringLiteral("revision-old")},
        {QStringLiteral("origin"), QStringLiteral("replay")},
        {QStringLiteral("value"), QJsonObject{
            {QStringLiteral("kind"), QStringLiteral("doublePoint")},
            {QStringLiteral("value"), QStringLiteral("intermediate")}}},
        {QStringLiteral("quality"), QJsonObject{
            {QStringLiteral("validity"), QStringLiteral("suspect")},
            {QStringLiteral("freshness"), QStringLiteral("stale")},
            {QStringLiteral("test"), false},
            {QStringLiteral("substituted"), false},
            {QStringLiteral("raw"), QJsonObject{
                {QStringLiteral("protocol"), QStringLiteral("iec104")},
                {QStringLiteral("bits"), QStringLiteral("128")}}}}},
        {QStringLiteral("sourceTime"), QJsonObject{
            {QStringLiteral("seconds"), QStringLiteral("1700000000")},
            {QStringLiteral("nanos"), 123000000},
            {QStringLiteral("precision"), QStringLiteral("millisecond")},
            {QStringLiteral("trust"), QStringLiteral("untrusted")}}},
        {QStringLiteral("receivedTime"), QJsonObject{
            {QStringLiteral("seconds"), QStringLiteral("1700000000")},
            {QStringLiteral("nanos"), 140000000}}},
    };
}

QJsonObject sampleBatch(QJsonArray events = QJsonArray{sampleEvent()})
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("EventBatch")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-current")},
        {QStringLiteral("streamId"), QStringLiteral("event-stream-1")},
        {QStringLiteral("events"), events},
    };
}

QByteArray bytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool decodes(const QJsonObject &object)
{
    EventBatch batch;
    return EventBatchCodec::decode(bytes(object), &batch);
}

}  // namespace

class TestForwardEventBatch : public QObject
{
    Q_OBJECT

private slots:
    void preservesReplayIdentityAndDistinctSameMillisecondEvents();
    void preservesNullableDeviceFieldsAndTypedValues();
    void rejectsMalformedSourceAndSemanticFields();
    void rejectsDuplicateIdentityOrderAndLimits();
};

void TestForwardEventBatch::preservesReplayIdentityAndDistinctSameMillisecondEvents()
{
    QJsonObject second = sampleEvent();
    second.insert(QStringLiteral("eventId"), QStringLiteral("event-2"));
    second.insert(QStringLiteral("sequence"), QStringLiteral("19"));
    second.insert(QStringLiteral("sourceSequence"), QStringLiteral("78"));
    EventBatch parsed;
    QString error;
    QVERIFY2(EventBatchCodec::decode(
                 bytes(sampleBatch(QJsonArray{sampleEvent(), second})),
                 &parsed, &error), qPrintable(error));
    QCOMPARE(parsed.configRevision, QStringLiteral("revision-current"));
    QCOMPARE(parsed.events.size(), qsizetype{2});
    QCOMPARE(parsed.events[0].eventId, QStringLiteral("event-1"));
    QCOMPARE(parsed.events[1].eventId, QStringLiteral("event-2"));
    QCOMPARE(parsed.events[0].receivedTime.nanos,
             parsed.events[1].receivedTime.nanos);
    QCOMPARE(parsed.events[0].effectiveConfigRevision,
             QStringLiteral("revision-old"));
    QCOMPARE(parsed.events[0].origin, EventOrigin::Replay);
    QCOMPARE(parsed.events[0].kind, ForwardEventKind::PointTransition);
    QCOMPARE(parsed.events[0].sourceSequence.value(), quint64{77});
    QCOMPARE(parsed.events[0].sourceEventId.value(), QStringLiteral("设备事件 5"));
    QCOMPARE(parsed.events[0].quality.raw->bits, quint64{128});
    QCOMPARE(parsed.events[0].sourceTime->precision, TimePrecision::Millisecond);
    QVERIFY(!parsed.events[0].sourceTime->trusted);
    QCOMPARE(std::get<DoublePointState>(*parsed.events[0].value),
             DoublePointState::Intermediate);
}

void TestForwardEventBatch::preservesNullableDeviceFieldsAndTypedValues()
{
    QJsonObject event = sampleEvent();
    event.insert(QStringLiteral("eventKind"), QStringLiteral("deviceEvent"));
    event.insert(QStringLiteral("pointId"), QJsonValue(QJsonValue::Null));
    event.insert(QStringLiteral("bindingId"), QJsonValue(QJsonValue::Null));
    event.insert(QStringLiteral("sourceEventId"), QJsonValue(QJsonValue::Null));
    event.insert(QStringLiteral("sourceSequence"), QJsonValue(QJsonValue::Null));
    event.insert(QStringLiteral("sourceTime"), QJsonValue(QJsonValue::Null));
    event.insert(QStringLiteral("origin"), QStringLiteral("live"));
    event.insert(QStringLiteral("value"), QJsonObject{
        {QStringLiteral("kind"), QStringLiteral("uint64")},
        {QStringLiteral("value"), QStringLiteral("18446744073709551615")}});
    EventBatch parsed;
    QVERIFY(EventBatchCodec::decode(bytes(sampleBatch(QJsonArray{event})),
                                    &parsed));
    QVERIFY(!parsed.events[0].pointId);
    QVERIFY(!parsed.events[0].bindingId);
    QVERIFY(!parsed.events[0].sourceEventId);
    QVERIFY(!parsed.events[0].sourceSequence);
    QVERIFY(!parsed.events[0].sourceTime);
    QCOMPARE(parsed.events[0].origin, EventOrigin::Live);
    QCOMPARE(std::get<quint64>(*parsed.events[0].value),
             std::numeric_limits<quint64>::max());

    event.insert(QStringLiteral("eventKind"), QStringLiteral("communication"));
    event.insert(QStringLiteral("value"), QJsonValue(QJsonValue::Null));
    QVERIFY(decodes(sampleBatch(QJsonArray{event})));
}

void TestForwardEventBatch::rejectsMalformedSourceAndSemanticFields()
{
    QJsonObject event = sampleEvent();
    event.insert(QStringLiteral("pointId"), QJsonValue(QJsonValue::Null));
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
    event = sampleEvent();
    event.insert(QStringLiteral("value"), QJsonValue(QJsonValue::Null));
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
    event = sampleEvent();
    event.insert(QStringLiteral("sourceSequence"), QStringLiteral("-1"));
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
    event = sampleEvent();
    event.insert(QStringLiteral("sourceGeneration"),
                 QStringLiteral("18446744073709551616"));
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
    event = sampleEvent();
    event.insert(QStringLiteral("value"), QJsonObject{
        {QStringLiteral("kind"), QStringLiteral("uint64")},
        {QStringLiteral("value"), 9007199254740992.0}});
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
    event = sampleEvent();
    QJsonObject source = event.value(QStringLiteral("sourceTime")).toObject();
    source.insert(QStringLiteral("nanos"), 123000001);
    event.insert(QStringLiteral("sourceTime"), source);
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
    event = sampleEvent();
    event.insert(QStringLiteral("origin"), QStringLiteral("trustedLive"));
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
    event = sampleEvent();
    event.insert(QStringLiteral("approved"), true);
    QVERIFY(!decodes(sampleBatch(QJsonArray{event})));
}

void TestForwardEventBatch::rejectsDuplicateIdentityOrderAndLimits()
{
    QJsonObject duplicate = sampleEvent();
    duplicate.insert(QStringLiteral("sequence"), QStringLiteral("19"));
    QVERIFY(!decodes(sampleBatch(QJsonArray{sampleEvent(), duplicate})));
    duplicate.insert(QStringLiteral("eventId"), QStringLiteral("event-2"));
    duplicate.insert(QStringLiteral("sequence"), QStringLiteral("18"));
    QVERIFY(!decodes(sampleBatch(QJsonArray{sampleEvent(), duplicate})));
    QVERIFY(!decodes(sampleBatch(QJsonArray{})));
    QJsonObject wrong = sampleBatch();
    wrong.insert(QStringLiteral("protocolVersion"), QStringLiteral("2"));
    QVERIFY(!decodes(wrong));
    wrong = sampleBatch();
    wrong.insert(QStringLiteral("extra"), true);
    QVERIFY(!decodes(wrong));

    EventBatch unchanged;
    unchanged.streamId = QStringLiteral("previous");
    QString error;
    QVERIFY(!EventBatchCodec::decode(
        QByteArray(EventBatchCodec::MaximumPayloadBytes + 1, 'x'),
        &unchanged, &error));
    QCOMPARE(unchanged.streamId, QStringLiteral("previous"));
    QVERIFY(!error.isEmpty());
}

QTEST_GUILESS_MAIN(TestForwardEventBatch)
#include "test_forward_event_batch.moc"
