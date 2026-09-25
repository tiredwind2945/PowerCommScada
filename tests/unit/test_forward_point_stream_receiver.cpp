#include "powercommscada/integration/forward/PointStreamReceiver.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada::integration::forward_;

namespace {
QByteArray encode(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonObject envelope(QString type)
{
    return {{QStringLiteral("protocolVersion"), QStringLiteral("1")},
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("messageType"), type},
            {QStringLiteral("projectId"), QStringLiteral("project-1")},
            {QStringLiteral("nodeId"), QStringLiteral("node-1")},
            {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
            {QStringLiteral("configRevision"), QStringLiteral("revision-1")},
            {QStringLiteral("streamId"), QStringLiteral("stream-1")}};
}

QJsonObject point()
{
    return {{QStringLiteral("pointId"), QStringLiteral("point-1")},
            {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
            {QStringLiteral("channelId"), QStringLiteral("channel-1")},
            {QStringLiteral("sourceGeneration"), QStringLiteral("3")},
            {QStringLiteral("value"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("doublePoint")},
                                                    {QStringLiteral("value"), QStringLiteral("on")}}},
            {QStringLiteral("quality"), QJsonObject{{QStringLiteral("validity"), QStringLiteral("good")},
                                                      {QStringLiteral("freshness"), QStringLiteral("fresh")},
                                                      {QStringLiteral("test"), false},
                                                      {QStringLiteral("substituted"), false},
                                                      {QStringLiteral("raw"), QJsonValue::Null}}},
            {QStringLiteral("sourceTime"), QJsonValue::Null},
            {QStringLiteral("receivedTime"), QJsonObject{{QStringLiteral("seconds"), QStringLiteral("123")},
                                                           {QStringLiteral("nanos"), 5}}}};
}

bool open(ForwardSessionGuard *guard,
          QString actualRevision = QStringLiteral("revision-1"))
{
    ForwardHello hello;
    hello.nodeId = QStringLiteral("node-1");
    hello.instanceId = QStringLiteral("instance-1");
    hello.machineIdentityId = QStringLiteral("machine-1");
    hello.mode = ForwardMode::Managed;
    hello.appliedConfigRevision = actualRevision;
    hello.capabilities = {QStringLiteral("pointUpdateBatch"),
                          QStringLiteral("pointSnapshotCursor")};
    hello.maxBatchBytes = 4096;
    hello.supportedValueKinds = {QStringLiteral("doublePoint")};
    hello.sourceProtocols = {QStringLiteral("modbusTcp")};
    RegisteredForwardNode registration{
        QStringLiteral("node-1"), QStringLiteral("machine-1"), true, true,
        {QStringLiteral("project-1")}};
    return guard->open(hello, u"machine-1", registration,
                       {QStringLiteral("pointUpdateBatch")},
                       {QStringLiteral("doublePoint")},
                       {QStringLiteral("modbusTcp")},
                       {{QStringLiteral("project-1"), QStringLiteral("revision-1")}}, 7);
}

QByteArray chunk()
{
    auto object = envelope(QStringLiteral("PointSnapshotChunk"));
    object.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    object.insert(QStringLiteral("chunkIndex"), 0);
    object.insert(QStringLiteral("points"), QJsonArray{point()});
    return encode(object);
}

QByteArray digest(const QByteArray &payload)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const quint64 length = static_cast<quint64>(payload.size());
    char prefix[8];
    for (int i = 0; i < 8; ++i)
        prefix[i] = static_cast<char>((length >> (56 - i * 8)) & 0xff);
    hash.addData(QByteArrayView(prefix, 8));
    hash.addData(QByteArrayView(payload));
    return hash.result().toHex();
}

QByteArray begin()
{
    auto object = envelope(QStringLiteral("BeginPointSnapshot"));
    object.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    object.insert(QStringLiteral("pointCount"), 1);
    object.insert(QStringLiteral("chunkCount"), 1);
    object.insert(QStringLiteral("nextSequence"), QStringLiteral("42"));
    return encode(object);
}

QByteArray cursor()
{
    auto object = envelope(QStringLiteral("PointSnapshotCursor"));
    object.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    object.insert(QStringLiteral("nextSequence"), QStringLiteral("42"));
    object.insert(QStringLiteral("sourceGenerations"), QJsonArray{
        QJsonObject{{QStringLiteral("bindingId"), QStringLiteral("binding-1")},
                    {QStringLiteral("generation"), QStringLiteral("3")}}});
    return encode(object);
}

QByteArray end(const QByteArray &chunkPayload)
{
    auto object = envelope(QStringLiteral("EndPointSnapshot"));
    object.insert(QStringLiteral("snapshotId"), QStringLiteral("snapshot-1"));
    object.insert(QStringLiteral("pointCount"), 1);
    object.insert(QStringLiteral("chunkCount"), 1);
    object.insert(QStringLiteral("nextSequence"), QStringLiteral("42"));
    object.insert(QStringLiteral("chunksSha256"), QString::fromLatin1(digest(chunkPayload)));
    return encode(object);
}

QByteArray update(QString sequence)
{
    auto value = point();
    value.insert(QStringLiteral("sequence"), sequence);
    auto object = envelope(QStringLiteral("PointUpdateBatch"));
    object.remove(QStringLiteral("snapshotId"));
    object.insert(QStringLiteral("updates"), QJsonArray{value});
    return encode(object);
}
}  // namespace

class TestForwardPointStreamReceiver : public QObject
{
    Q_OBJECT
private slots:
    void receivesSnapshotAndIncrementWithoutHalfState();
    void rejectsForeignOwnershipAndStalesOnDisconnect();
    void retainsStaleViewAcrossReceiverLifetimes();
    void rejectsSnapshotFromDivergentNodeRevision();
};

void TestForwardPointStreamReceiver::rejectsSnapshotFromDivergentNodeRevision()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session, QStringLiteral("revision-old")));
    PointStreamReceiver receiver({{QStringLiteral("point-1"),
                                   {QStringLiteral("binding-1"), QStringLiteral("channel-1")}}});
    QCOMPARE(receiver.receive(begin(), session), PointStreamReceiver::Outcome::Rejected);
    QVERIFY(!receiver.readSnapshot()
            || receiver.readSnapshot()->availability
                   != powercommscada::realtime::PartitionAvailability::Current);
}

void TestForwardPointStreamReceiver::receivesSnapshotAndIncrementWithoutHalfState()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session));
    PointStreamReceiver receiver({{QStringLiteral("point-1"),
                                   {QStringLiteral("binding-1"), QStringLiteral("channel-1")}}});
    const QByteArray part = chunk();
    QCOMPARE(receiver.receive(begin(), session), PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(part, session), PointStreamReceiver::Outcome::AwaitingSnapshot);
    QVERIFY(!receiver.readSnapshot());
    QCOMPARE(receiver.receive(cursor(), session), PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(end(part), session), PointStreamReceiver::Outcome::SnapshotInstalled);
    const auto snapshot = receiver.readSnapshot();
    QVERIFY(snapshot);
    QCOMPARE(snapshot->nextSequence, quint64{42});
    QCOMPARE(receiver.receive(update(QStringLiteral("42")), session),
             PointStreamReceiver::Outcome::BatchApplied);
    QCOMPARE(receiver.readSnapshot()->nextSequence, quint64{43});
    QCOMPARE(receiver.receive(update(QStringLiteral("42")), session),
             PointStreamReceiver::Outcome::Duplicate);
    QCOMPARE(receiver.readSnapshot()->nextSequence, quint64{43});
    QCOMPARE(receiver.receive(update(QStringLiteral("45")), session),
             PointStreamReceiver::Outcome::ResyncRequired);
    QCOMPARE(receiver.readSnapshot()->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
}

void TestForwardPointStreamReceiver::rejectsForeignOwnershipAndStalesOnDisconnect()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session));
    PointStreamReceiver receiver({{QStringLiteral("point-1"),
                                   {QStringLiteral("binding-1"), QStringLiteral("channel-1")}}});
    const QByteArray part = chunk();
    QCOMPARE(receiver.receive(begin(), session), PointStreamReceiver::Outcome::AwaitingSnapshot);
    auto foreign = QJsonDocument::fromJson(part).object();
    auto points = foreign.value(QStringLiteral("points")).toArray();
    auto wrongPoint = points[0].toObject();
    wrongPoint.insert(QStringLiteral("bindingId"), QStringLiteral("foreign"));
    points[0] = wrongPoint;
    foreign.insert(QStringLiteral("points"), points);
    QCOMPARE(receiver.receive(encode(foreign), session), PointStreamReceiver::Outcome::Rejected);
    QVERIFY(!receiver.readSnapshot());
    QCOMPARE(receiver.receive(begin(), session), PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(part, session), PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(cursor(), session), PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(end(part), session), PointStreamReceiver::Outcome::SnapshotInstalled);
    receiver.disconnect();
    QCOMPARE(receiver.readSnapshot()->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
    QCOMPARE(receiver.receive(update(QStringLiteral("42")), session),
             PointStreamReceiver::Outcome::AwaitingSnapshot);
}

void TestForwardPointStreamReceiver::retainsStaleViewAcrossReceiverLifetimes()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session));
    auto partition = std::make_shared<powercommscada::realtime::PointPartitionStore>();
    const QHash<QString, TrustedSnapshotBinding> bindings{
        {QStringLiteral("point-1"),
         {QStringLiteral("binding-1"), QStringLiteral("channel-1")}}};
    {
        PointStreamReceiver first(bindings, partition);
        const QByteArray part = chunk();
        QCOMPARE(first.receive(begin(), session), PointStreamReceiver::Outcome::AwaitingSnapshot);
        QCOMPARE(first.receive(part, session), PointStreamReceiver::Outcome::AwaitingSnapshot);
        QCOMPARE(first.receive(cursor(), session), PointStreamReceiver::Outcome::AwaitingSnapshot);
        QCOMPARE(first.receive(end(part), session), PointStreamReceiver::Outcome::SnapshotInstalled);
        first.disconnect();
    }
    PointStreamReceiver reconnect(bindings, partition);
    const auto stale = reconnect.readSnapshot();
    QVERIFY(stale);
    QCOMPARE(stale->availability, powercommscada::realtime::PartitionAvailability::Stale);
    QCOMPARE(stale->points.value(QStringLiteral("point-1")).pointId,
             QStringLiteral("point-1"));
    QCOMPARE(reconnect.receive(update(QStringLiteral("42")), session),
             PointStreamReceiver::Outcome::AwaitingSnapshot);
    QVERIFY(reconnect.readSnapshot() == stale);
}

QTEST_MAIN(TestForwardPointStreamReceiver)
#include "test_forward_point_stream_receiver.moc"
