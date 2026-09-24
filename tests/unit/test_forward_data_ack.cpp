#include "powercommscada/integration/forward/DataAck.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada::integration::forward_;

namespace {

QJsonObject ackObject()
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("DataAck")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-1")},
        {QStringLiteral("streamId"), QStringLiteral("event-stream-1")},
        {QStringLiteral("streamKind"), QStringLiteral("event")},
        {QStringLiteral("sessionEpoch"), QStringLiteral("7")},
        {QStringLiteral("nextSequence"), QStringLiteral("12")},
        {QStringLiteral("level"), QStringLiteral("received")},
        {QStringLiteral("checkpointId"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("committedConsumers"), QJsonArray{}},
    };
}

bool decode(const QJsonObject &object, DataAck *ack)
{
    return DataAckCodec::decode(
        QJsonDocument(object).toJson(QJsonDocument::Compact), ack);
}

ForwardWelcome welcome()
{
    return {QStringLiteral("node-1"), QStringLiteral("instance-1"), 7, 4096,
            {{QStringLiteral("project-1"), QStringLiteral("revision-1")}}};
}

SentStreamAckState state()
{
    SentStreamAckState result;
    result.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"),
                       QStringLiteral("revision-1"),
                       QStringLiteral("event-stream-1")};
    result.streamKind = AckStreamKind::Event;
    result.sessionEpoch = 7;
    result.nextSentSequence = 20;
    result.nextReceived = 10;
    result.nextPersisted = 10;
    result.nextTargetCommitted = 10;
    result.requiredConsumers = {QStringLiteral("alarm"),
                                QStringLiteral("history")};
    result.sentContiguous = true;
    return result;
}

}  // namespace

class TestForwardDataAck : public QObject
{
    Q_OBJECT

private slots:
    void decodesThreeLevelsAndRejectsInvalidShapes();
    void advancesOnlyClaimedWatermarks();
    void rejectsWrongContextAndUnsafeProgress();
};

void TestForwardDataAck::decodesThreeLevelsAndRejectsInvalidShapes()
{
    DataAck parsed;
    QVERIFY(decode(ackObject(), &parsed));
    QCOMPARE(parsed.level, DataAckLevel::Received);
    QCOMPARE(parsed.nextSequence, quint64{12});
    QVERIFY(!parsed.checkpointId);

    QJsonObject ack = ackObject();
    ack.insert(QStringLiteral("level"), QStringLiteral("locallyPersisted"));
    ack.insert(QStringLiteral("checkpointId"), QStringLiteral("txn-12"));
    QVERIFY(decode(ack, &parsed));
    QCOMPARE(parsed.level, DataAckLevel::LocallyPersisted);
    QCOMPARE(parsed.checkpointId.value(), QStringLiteral("txn-12"));

    ack.insert(QStringLiteral("level"), QStringLiteral("targetCommitted"));
    ack.insert(QStringLiteral("committedConsumers"),
               QJsonArray{QStringLiteral("alarm"), QStringLiteral("history")});
    QVERIFY(decode(ack, &parsed));
    QCOMPARE(parsed.committedConsumers.size(), 2);
    QByteArray encoded;
    QVERIFY(DataAckCodec::encode(parsed, &encoded));
    const QJsonObject roundTrip = QJsonDocument::fromJson(encoded).object();
    QCOMPARE(roundTrip.value(QStringLiteral("nextSequence")).toString(),
             QStringLiteral("12"));
    QCOMPARE(roundTrip.value(QStringLiteral("committedConsumers")).toArray(),
             QJsonArray({QStringLiteral("alarm"), QStringLiteral("history")}));
    DataAck decodedAgain;
    QVERIFY(DataAckCodec::decode(encoded, &decodedAgain));
    QCOMPARE(decodedAgain.committedConsumers, parsed.committedConsumers);

    QJsonObject bad = ackObject();
    bad.insert(QStringLiteral("checkpointId"), QStringLiteral("txn-12"));
    QVERIFY(!decode(bad, &parsed));
    bad = ackObject();
    bad.insert(QStringLiteral("level"), QStringLiteral("locallyPersisted"));
    QVERIFY(!decode(bad, &parsed));
    bad = ack;
    bad.insert(QStringLiteral("committedConsumers"), QJsonArray{});
    QVERIFY(!decode(bad, &parsed));
    bad = ack;
    bad.insert(QStringLiteral("committedConsumers"),
               QJsonArray{QStringLiteral("alarm"), QStringLiteral("alarm")});
    QVERIFY(!decode(bad, &parsed));
    bad = ackObject();
    bad.insert(QStringLiteral("nextSequence"), QStringLiteral("012"));
    QVERIFY(!decode(bad, &parsed));
    bad = ackObject();
    bad.insert(QStringLiteral("sessionEpoch"), QStringLiteral("0"));
    QVERIFY(!decode(bad, &parsed));
    bad = ackObject();
    bad.insert(QStringLiteral("approved"), true);
    QVERIFY(!decode(bad, &parsed));
    bad = ackObject();
    bad.insert(QStringLiteral("streamKind"), QStringLiteral("audit"));
    QVERIFY(!decode(bad, &parsed));
    QCOMPARE(parsed.level, DataAckLevel::TargetCommitted);
    auto invalid = parsed;
    invalid.checkpointId.reset();
    const QByteArray before = encoded;
    QVERIFY(!DataAckCodec::encode(invalid, &encoded));
    QCOMPARE(encoded, before);
    QVERIFY(!DataAckCodec::decode(
        QByteArray(DataAckCodec::MaximumPayloadBytes + 1, 'x'), &parsed));
}

void TestForwardDataAck::advancesOnlyClaimedWatermarks()
{
    DataAck ack;
    QVERIFY(decode(ackObject(), &ack));
    auto decision = DataAckDecider::inspect(ack, welcome(), state());
    QCOMPARE(decision.outcome, DataAckOutcome::ReceivedClaim);
    QCOMPARE(decision.updatedState.nextReceived, quint64{12});
    QCOMPARE(decision.updatedState.nextPersisted, quint64{10});
    QCOMPARE(decision.updatedState.nextTargetCommitted, quint64{10});

    QJsonObject payload = ackObject();
    payload.insert(QStringLiteral("level"), QStringLiteral("locallyPersisted"));
    payload.insert(QStringLiteral("checkpointId"), QStringLiteral("txn-12"));
    QVERIFY(decode(payload, &ack));
    decision = DataAckDecider::inspect(ack, welcome(), decision.updatedState);
    QCOMPARE(decision.outcome, DataAckOutcome::PersistedClaim);
    QCOMPARE(decision.updatedState.nextPersisted, quint64{12});

    payload.insert(QStringLiteral("nextSequence"), QStringLiteral("14"));
    payload.insert(QStringLiteral("level"), QStringLiteral("targetCommitted"));
    payload.insert(QStringLiteral("checkpointId"), QStringLiteral("txn-14"));
    payload.insert(QStringLiteral("committedConsumers"),
                   QJsonArray{QStringLiteral("alarm"),
                              QStringLiteral("history")});
    QVERIFY(decode(payload, &ack));
    decision = DataAckDecider::inspect(ack, welcome(), decision.updatedState);
    QCOMPARE(decision.outcome, DataAckOutcome::TargetCommittedClaim);
    QCOMPARE(decision.updatedState.nextReceived, quint64{14});
    QCOMPARE(decision.updatedState.nextPersisted, quint64{14});
    QCOMPARE(decision.updatedState.nextTargetCommitted, quint64{14});
}

void TestForwardDataAck::rejectsWrongContextAndUnsafeProgress()
{
    DataAck ack;
    QVERIFY(decode(ackObject(), &ack));
    auto trusted = state();
    ack.nextSequence = 21;
    auto decision = DataAckDecider::inspect(ack, welcome(), trusted);
    QCOMPARE(decision.outcome, DataAckOutcome::AheadOfSent);
    QCOMPARE(decision.updatedState.nextReceived, quint64{10});

    ack.nextSequence = 10;
    QCOMPARE(DataAckDecider::inspect(ack, welcome(), trusted).outcome,
             DataAckOutcome::Stale);
    ack.nextSequence = 12;
    ack.sessionEpoch = 8;
    QCOMPARE(DataAckDecider::inspect(ack, welcome(), trusted).outcome,
             DataAckOutcome::Unauthorized);
    ack.sessionEpoch = 7;
    ack.identity.configRevision = QStringLiteral("revision-old");
    QCOMPARE(DataAckDecider::inspect(ack, welcome(), trusted).outcome,
             DataAckOutcome::Unauthorized);
    ack.identity.configRevision = QStringLiteral("revision-1");
    ack.streamKind = AckStreamKind::Point;
    QCOMPARE(DataAckDecider::inspect(ack, welcome(), trusted).outcome,
             DataAckOutcome::Unauthorized);

    QJsonObject target = ackObject();
    target.insert(QStringLiteral("level"), QStringLiteral("targetCommitted"));
    target.insert(QStringLiteral("checkpointId"), QStringLiteral("txn-12"));
    target.insert(QStringLiteral("committedConsumers"),
                  QJsonArray{QStringLiteral("alarm")});
    QVERIFY(decode(target, &ack));
    QCOMPARE(DataAckDecider::inspect(ack, welcome(), trusted).outcome,
             DataAckOutcome::MissingConsumers);
    trusted.sentContiguous = false;
    QCOMPARE(DataAckDecider::inspect(ack, welcome(), trusted).outcome,
             DataAckOutcome::InvalidState);
}

QTEST_GUILESS_MAIN(TestForwardDataAck)
#include "test_forward_data_ack.moc"
