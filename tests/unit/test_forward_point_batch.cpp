#include "powercommscada/integration/forward/PointUpdateBatch.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <limits>
#include <variant>

using namespace powercommscada::integration::forward_;

namespace {

QJsonObject sampleUpdate()
{
    return {
        {QStringLiteral("pointId"), QStringLiteral("point-1")},
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("channelId"), QStringLiteral("channel-1")},
        {QStringLiteral("sourceGeneration"), QStringLiteral("3")},
        {QStringLiteral("sequence"), QStringLiteral("18")},
        {QStringLiteral("value"), QJsonObject{
            {QStringLiteral("kind"), QStringLiteral("doublePoint")},
            {QStringLiteral("value"), QStringLiteral("intermediate")}}},
        {QStringLiteral("quality"), QJsonObject{
            {QStringLiteral("validity"), QStringLiteral("suspect")},
            {QStringLiteral("freshness"), QStringLiteral("fresh")},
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

QJsonObject sampleBatch(QJsonArray updates = QJsonArray{sampleUpdate()})
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("PointUpdateBatch")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-1")},
        {QStringLiteral("streamId"), QStringLiteral("stream-1")},
        {QStringLiteral("updates"), updates},
    };
}

QByteArray bytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool decodes(const QJsonObject &object)
{
    PointUpdateBatch batch;
    return PointUpdateBatchCodec::decode(bytes(object), &batch);
}

}  // namespace

class TestForwardPointBatch : public QObject
{
    Q_OBJECT

private slots:
    void preservesTypedValuesQualityAndTime();
    void keepsQualityOnlyUpdatesAndEnumerationCodes();
    void rejectsPrecisionLossAndUnknownFields();
    void rejectsInvalidSequenceAndLimits();
};

void TestForwardPointBatch::preservesTypedValuesQualityAndTime()
{
    QJsonObject counter = sampleUpdate();
    counter.insert(QStringLiteral("sequence"), QStringLiteral("19"));
    counter.insert(QStringLiteral("value"), QJsonObject{
        {QStringLiteral("kind"), QStringLiteral("uint64")},
        {QStringLiteral("value"), QStringLiteral("18446744073709551615")}});
    counter.insert(QStringLiteral("sourceTime"), QJsonValue(QJsonValue::Null));
    QJsonObject counterQuality = counter.value(QStringLiteral("quality")).toObject();
    counterQuality.insert(QStringLiteral("freshness"), QStringLiteral("stale"));
    counterQuality.insert(QStringLiteral("raw"), QJsonValue(QJsonValue::Null));
    counter.insert(QStringLiteral("quality"), counterQuality);

    QJsonObject decimal = sampleUpdate();
    decimal.insert(QStringLiteral("sequence"), QStringLiteral("20"));
    decimal.insert(QStringLiteral("value"), QJsonObject{
        {QStringLiteral("kind"), QStringLiteral("decimal")},
        {QStringLiteral("coefficient"), QStringLiteral("-9223372036854775808")},
        {QStringLiteral("scale"), 6}});

    PointUpdateBatch parsed;
    QString error;
    QVERIFY2(PointUpdateBatchCodec::decode(
                 bytes(sampleBatch(QJsonArray{sampleUpdate(), counter, decimal})),
                 &parsed, &error), qPrintable(error));
    QCOMPARE(parsed.projectId, QStringLiteral("project-1"));
    QCOMPARE(parsed.streamId, QStringLiteral("stream-1"));
    QCOMPARE(parsed.updates.size(), qsizetype{3});
    QCOMPARE(std::get<DoublePointState>(parsed.updates[0].value),
             DoublePointState::Intermediate);
    QCOMPARE(parsed.updates[0].quality.validity, Validity::Suspect);
    QVERIFY(parsed.updates[0].quality.raw.has_value());
    QCOMPARE(parsed.updates[0].quality.raw->bits, quint64{128});
    QVERIFY(parsed.updates[0].sourceTime.has_value());
    QCOMPARE(parsed.updates[0].sourceTime->instant.nanos, quint32{123000000});
    QCOMPARE(parsed.updates[0].sourceTime->precision, TimePrecision::Millisecond);
    QVERIFY(!parsed.updates[0].sourceTime->trusted);
    QCOMPARE(std::get<quint64>(parsed.updates[1].value),
             std::numeric_limits<quint64>::max());
    QVERIFY(!parsed.updates[1].sourceTime.has_value());
    QVERIFY(!parsed.updates[1].quality.raw.has_value());
    QCOMPARE(parsed.updates[1].quality.freshness, Freshness::Stale);
    QCOMPARE(std::get<DecimalValue>(parsed.updates[2].value).coefficient,
             std::numeric_limits<qint64>::min());
    QCOMPARE(std::get<DecimalValue>(parsed.updates[2].value).scale, 6);
}

void TestForwardPointBatch::keepsQualityOnlyUpdatesAndEnumerationCodes()
{
    QJsonObject qualityOnly = sampleUpdate();
    qualityOnly.insert(QStringLiteral("sequence"), QStringLiteral("19"));
    QJsonObject changedQuality = qualityOnly.value(QStringLiteral("quality")).toObject();
    changedQuality.insert(QStringLiteral("validity"), QStringLiteral("bad"));
    qualityOnly.insert(QStringLiteral("quality"), changedQuality);

    QJsonObject enumeration = sampleUpdate();
    enumeration.insert(QStringLiteral("sequence"), QStringLiteral("20"));
    enumeration.insert(QStringLiteral("value"), QJsonObject{
        {QStringLiteral("kind"), QStringLiteral("enumeration")},
        {QStringLiteral("code"), QStringLiteral("运行-远方")}});

    PointUpdateBatch parsed;
    QVERIFY(PointUpdateBatchCodec::decode(
        bytes(sampleBatch(QJsonArray{sampleUpdate(), qualityOnly, enumeration})),
        &parsed));
    QCOMPARE(parsed.updates.size(), qsizetype{3});
    QCOMPARE(std::get<DoublePointState>(parsed.updates[0].value),
             std::get<DoublePointState>(parsed.updates[1].value));
    QCOMPARE(parsed.updates[0].quality.validity, Validity::Suspect);
    QCOMPARE(parsed.updates[1].quality.validity, Validity::Bad);
    QCOMPARE(std::get<EnumerationValue>(parsed.updates[2].value).code,
             QStringLiteral("运行-远方"));
}

void TestForwardPointBatch::rejectsPrecisionLossAndUnknownFields()
{
    QJsonObject update = sampleUpdate();
    update.insert(QStringLiteral("value"), QJsonObject{
        {QStringLiteral("kind"), QStringLiteral("uint64")},
        {QStringLiteral("value"), 9007199254740992.0}});
    QVERIFY(!decodes(sampleBatch(QJsonArray{update})));

    update = sampleUpdate();
    update.insert(QStringLiteral("sourceGeneration"),
                  QStringLiteral("18446744073709551616"));
    QVERIFY(!decodes(sampleBatch(QJsonArray{update})));

    update = sampleUpdate();
    QJsonObject timestamp = update.value(QStringLiteral("sourceTime")).toObject();
    timestamp.insert(QStringLiteral("nanos"), 1000000000);
    update.insert(QStringLiteral("sourceTime"), timestamp);
    QVERIFY(!decodes(sampleBatch(QJsonArray{update})));

    update = sampleUpdate();
    timestamp = update.value(QStringLiteral("sourceTime")).toObject();
    timestamp.insert(QStringLiteral("nanos"), 123000001);
    update.insert(QStringLiteral("sourceTime"), timestamp);
    QVERIFY(!decodes(sampleBatch(QJsonArray{update})));

    update = sampleUpdate();
    QJsonObject quality = update.value(QStringLiteral("quality")).toObject();
    quality.insert(QStringLiteral("validity"), QStringLiteral("excellent"));
    update.insert(QStringLiteral("quality"), quality);
    QVERIFY(!decodes(sampleBatch(QJsonArray{update})));

    QJsonObject batch = sampleBatch();
    batch.insert(QStringLiteral("approved"), true);
    QVERIFY(!decodes(batch));
    batch = sampleBatch();
    batch.insert(QStringLiteral("protocolVersion"), QStringLiteral("2"));
    QVERIFY(!decodes(batch));
}

void TestForwardPointBatch::rejectsInvalidSequenceAndLimits()
{
    QJsonObject repeated = sampleUpdate();
    QVERIFY(!decodes(sampleBatch(QJsonArray{sampleUpdate(), repeated})));
    repeated.insert(QStringLiteral("sequence"), QStringLiteral("17"));
    QVERIFY(!decodes(sampleBatch(QJsonArray{sampleUpdate(), repeated})));
    QVERIFY(!decodes(sampleBatch(QJsonArray{})));

    PointUpdateBatch unchanged;
    unchanged.streamId = QStringLiteral("previous");
    QString error;
    QVERIFY(!PointUpdateBatchCodec::decode(
        QByteArray(PointUpdateBatchCodec::MaximumPayloadBytes + 1, 'x'),
        &unchanged, &error));
    QCOMPARE(unchanged.streamId, QStringLiteral("previous"));
    QVERIFY(!error.isEmpty());
}

QTEST_MAIN(TestForwardPointBatch)
#include "test_forward_point_batch.moc"
