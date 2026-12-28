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
          QString actualRevision = QStringLiteral("revision-1"), bool compact = false,
          QSet<QString> optional = {})
{
    ForwardHello hello;
    hello.nodeId = QStringLiteral("node-1");
    hello.instanceId = QStringLiteral("instance-1");
    hello.machineIdentityId = QStringLiteral("machine-1");
    hello.mode = ForwardMode::Managed;
    hello.appliedConfigRevision = actualRevision;
    hello.capabilities = {QStringLiteral("pointUpdateBatch"),
                          QStringLiteral("pointSnapshotCursor")};
    if (compact) optional.insert(QStringLiteral("pointSnapshotCompactV2"));
    if (!optional.isEmpty()) {
        hello.capabilities.insert(QStringLiteral("capabilityNegotiationV1"));
        hello.capabilities.unite(optional);
    }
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
                       {{QStringLiteral("project-1"), QStringLiteral("revision-1")}}, 7,
                       optional);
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
QByteArray v2(QByteArray payload)
{
    auto object=QJsonDocument::fromJson(payload).object();object[QStringLiteral("schemaVersion")]=2;return encode(object);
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

const QSet<QString> recoveryCaps{
    "recoveryPointDisplayV1", "recoveryObservationTransportV2", "recoveryObservationsV1",
    "recoveryObservationBoundariesV1", "alarmRecoveryAnchorV1"};
const QHash<QString, TrustedSnapshotBinding> published{{"point-1", {"binding-1", "channel-1"}}};

QVector<QByteArray> earlySnapshot(bool compact = false)
{
    const auto frame = [compact](const QByteArray &payload) {
        auto object = QJsonDocument::fromJson(payload).object();
        object["snapshotId"] = "preview-snapshot";
        object["streamId"] = "preview-stream";
        if (compact) object["schemaVersion"] = 2;
        if (object["messageType"] == QJsonValue("BeginPointSnapshot"))
            object["recoveryDisplayOnly"] = true;
        if (compact && object.contains("sourceGenerations"))
            object["sourceGenerations"] = QJsonArray{};
        return encode(object);
    };
    const auto part = frame(chunk());
    return {frame(begin()), part, frame(cursor()), frame(end(part))};
}

QByteArray earlyUpdate()
{
    auto object = QJsonDocument::fromJson(update("42")).object();
    object["streamId"] = "preview-stream";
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
    void compactCursorRequiresNegotiationAndUsesVerifiedChunkGenerations();
    void compactSnapshotReceivesFiveThousandDistinctBindings();
    void recoveryDisplayRequiresExplicitScopeAndCompleteBindings();
    void recoveryDisplayTransfersAtomically();
    void recoveryDisplayRejectsMixedStreamsAndSourceChanges();
};

void TestForwardPointStreamReceiver::recoveryDisplayRequiresExplicitScopeAndCompleteBindings()
{
    using Outcome = PointStreamReceiver::Outcome;
    const auto start = earlySnapshot().first();
    PointSnapshotBoundary boundary;
    QVERIFY(!PointSnapshotTransferCodec::decodeBegin(start, &boundary));
    for (const auto *missing : {"recoveryPointDisplayV1", "recoveryObservationsV1",
                               "recoveryObservationBoundariesV1", "alarmRecoveryAnchorV1"}) {
        auto capabilities = recoveryCaps;
        capabilities.remove(missing);
        ForwardSessionGuard session;
        QVERIFY(open(&session, "revision-1", false, capabilities));
        QVERIFY(!session.welcome()->negotiatedCapabilities.contains("recoveryPointDisplayV1"));
        PointStreamReceiver receiver(published);
        QCOMPARE(receiver.receive(start, session), Outcome::Rejected);
    }
    auto capabilities = recoveryCaps;
    capabilities.insert("pointDisplaySubsetV1");
    capabilities.insert("pointDependencyIsolationV1");
    ForwardSessionGuard session;
    QVERIFY(open(&session, "revision-1", false, capabilities));
    PointSnapshotStaging staging;
    QVERIFY(!staging.begin(start, *session.welcome(), published));
    QVERIFY(!staging.begin(start, *session.welcome(), published, nullptr, PointSnapshotScope::AllowSubset));
    auto bindings = published;
    bindings.insert("point-2", {"binding-2", "channel-1"});
    PointStreamReceiver partial(bindings);
    QCOMPARE(partial.receive(start, session), Outcome::Rejected);
    PointStreamReceiver receiver(published);
    for (const auto &bad : QJsonArray{false, "true", 1, QJsonValue::Null}) {
        auto object = QJsonDocument::fromJson(start).object();
        object["recoveryDisplayOnly"] = bad;
        QCOMPARE(receiver.receive(encode(object), session), Outcome::Rejected);
    }
    auto zero = QJsonDocument::fromJson(start).object();
    zero["pointCount"] = 0;
    zero["chunkCount"] = 0;
    PointStreamReceiver empty({});
    QCOMPARE(empty.receive(encode(zero), session), Outcome::Rejected);
    QCOMPARE(receiver.receive(earlySnapshot(true).first(), session), Outcome::Rejected);
    auto coverage = QJsonDocument::fromJson(start).object();
    coverage["schemaVersion"] = 3;
    coverage["catalogSha256"] = QString(64, 'a');
    QVERIFY(!PointSnapshotTransferCodec::decodeBegin(encode(coverage), &boundary, nullptr,
        PointSnapshotScope::RecoveryDisplay));
    QVERIFY(!receiver.readView());
    QVERIFY(!receiver.readSnapshot());
}

void TestForwardPointStreamReceiver::recoveryDisplayTransfersAtomically()
{
    using Outcome = PointStreamReceiver::Outcome;
    for (const bool compact : {false, true}) {
        ForwardSessionGuard session;
        QVERIFY(open(&session, "revision-1", compact, recoveryCaps));
        PointStreamReceiver receiver(published);
        auto frames = earlySnapshot(compact);
        const auto finish = frames.takeLast();
        for (const auto &frame : frames) {
            QCOMPARE(receiver.receive(frame, session), Outcome::AwaitingSnapshot);
            QVERIFY(!receiver.readView());
        }
        QCOMPARE(receiver.receive(finish, session), Outcome::SnapshotInstalled);
        QVERIFY(receiver.displayOnly());
        QCOMPARE(receiver.receive(earlyUpdate(), session), Outcome::BatchApplied);
        QCOMPARE(receiver.receive(earlyUpdate(), session), Outcome::Duplicate);
        const auto part = chunk();
        for (const auto &frame : {begin(), part, cursor()}) {
            QCOMPARE(receiver.receive(frame, session), Outcome::AwaitingSnapshot);
            QVERIFY(receiver.displayOnly());
            QVERIFY(!receiver.readSnapshot());
            QCOMPARE(receiver.readView().identity().streamId, QString("preview-stream"));
            QCOMPARE(receiver.readView().nextSequence(), quint64(43));
        }
        QCOMPARE(receiver.receive(end(part), session), Outcome::SnapshotInstalled);
        QVERIFY(!receiver.displayOnly());
        QCOMPARE(receiver.readView().identity().streamId, QString("stream-1"));
        QCOMPARE(receiver.readSnapshot()->nextSequence, quint64(42));
        QCOMPARE(receiver.receive(update("42"), session), Outcome::BatchApplied);
        QCOMPARE(receiver.receive(earlyUpdate(), session), Outcome::Rejected);
        QCOMPARE(receiver.receive(frames.first(), session), Outcome::Rejected);
        QCOMPARE(receiver.readSnapshot()->nextSequence, quint64(43));
    }
}

void TestForwardPointStreamReceiver::recoveryDisplayRejectsMixedStreamsAndSourceChanges()
{
    using Outcome = PointStreamReceiver::Outcome;
    ForwardSessionGuard session;
    QVERIFY(open(&session, "revision-1", false, recoveryCaps));
    const auto frames = earlySnapshot();
    PointStreamReceiver receiver(published);
    for (const auto &frame : frames) QVERIFY(receiver.receive(frame, session) != Outcome::Rejected);
    QVERIFY(receiver.displayOnly());
    QCOMPARE(receiver.receive(frames.first(), session), Outcome::Rejected);
    QCOMPARE(receiver.receive(begin().replace("stream-1", "preview-stream"), session), Outcome::Rejected);
    QCOMPARE(receiver.receive(begin().replace("snapshot-1", "preview-snapshot"), session), Outcome::Rejected);
    QCOMPARE(receiver.receive(begin(), session), Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(earlyUpdate(), session), Outcome::Rejected);
    QCOMPARE(receiver.receive(begin(), session), Outcome::Rejected);
    const auto changed = chunk().replace("\"sourceGeneration\":\"3\"", "\"sourceGeneration\":\"4\"");
    QCOMPARE(receiver.receive(changed, session), Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(cursor().replace("\"generation\":\"3\"", "\"generation\":\"4\""), session),
        Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(end(changed), session), Outcome::Rejected);
    QVERIFY(!receiver.readSnapshot());
    receiver.disconnect();
    QCOMPARE(receiver.readView().availability(), powercommscada::realtime::PartitionAvailability::Stale);
}

void TestForwardPointStreamReceiver::compactSnapshotReceivesFiveThousandDistinctBindings()
{
    constexpr int count=5000, perChunk=8;
    QHash<QString, TrustedSnapshotBinding> bindings;
    for(int i=0;i<count;++i)bindings.insert(QStringLiteral("p-%1").arg(i),
        {QStringLiteral("b-%1").arg(i),QStringLiteral("channel-1")});
    ForwardSessionGuard session;QVERIFY(open(&session,QStringLiteral("revision-1"),true));
    PointStreamReceiver receiver(bindings);
    auto start=QJsonDocument::fromJson(begin()).object();
    start[QStringLiteral("pointCount")]=count;start[QStringLiteral("chunkCount")]=count/perChunk;
    PointSnapshotBoundary legacy;QVERIFY(!PointSnapshotTransferCodec::decodeBegin(encode(start),&legacy));
    start[QStringLiteral("schemaVersion")]=2;
    QCOMPARE(receiver.receive(encode(start),session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for(int c=0;c<count/perChunk;++c){
        auto data=QJsonDocument::fromJson(chunk()).object();QJsonArray entries;
        data[QStringLiteral("schemaVersion")]=2;data[QStringLiteral("chunkIndex")]=c;
        for(int j=0;j<perChunk;++j){const int i=c*perChunk+j;auto p=point();p[QStringLiteral("pointId")]=QStringLiteral("p-%1").arg(i);p[QStringLiteral("bindingId")]=QStringLiteral("b-%1").arg(i);entries.append(p);}
        data[QStringLiteral("points")]=entries;const auto bytes=encode(data);
        QVERIFY(bytes.size()<=4096);const quint64 length=bytes.size();char prefix[8];
        for(int i=0;i<8;++i)prefix[i]=char((length>>(56-8*i))&0xff);
        hash.addData(QByteArrayView(prefix,8));hash.addData(QByteArrayView(bytes));
        QCOMPARE(receiver.receive(bytes,session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    }
    auto compact=QJsonDocument::fromJson(cursor()).object();compact[QStringLiteral("schemaVersion")]=2;compact[QStringLiteral("sourceGenerations")]=QJsonArray{};
    QCOMPARE(receiver.receive(encode(compact),session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    auto finish=QJsonDocument::fromJson(end(QByteArray{})).object();finish[QStringLiteral("schemaVersion")]=2;finish[QStringLiteral("pointCount")]=count;finish[QStringLiteral("chunkCount")]=count/perChunk;
    finish[QStringLiteral("chunksSha256")]=QString::fromLatin1(hash.result().toHex());
    QCOMPARE(receiver.receive(encode(finish),session),PointStreamReceiver::Outcome::SnapshotInstalled);
    const auto result=receiver.readSnapshot();QVERIFY(result);QCOMPARE(result->points.size(),count);QCOMPARE(result->sourceGenerations.size(),count);
    QCOMPARE(result->sourceGenerations.value(QStringLiteral("b-4999")),quint64(3));
}

void TestForwardPointStreamReceiver::compactCursorRequiresNegotiationAndUsesVerifiedChunkGenerations()
{
    auto compact=QJsonDocument::fromJson(cursor()).object();
    compact[QStringLiteral("schemaVersion")]=2;
    compact[QStringLiteral("sourceGenerations")]=QJsonArray{};
    const QHash<QString, TrustedSnapshotBinding> bindings{{QStringLiteral("point-1"),
        {QStringLiteral("binding-1"), QStringLiteral("channel-1")}}};
    ForwardSessionGuard oldSession;QVERIFY(open(&oldSession));PointStreamReceiver oldReceiver(bindings);
    QCOMPARE(oldReceiver.receive(v2(begin()),oldSession),PointStreamReceiver::Outcome::Rejected);
    QCOMPARE(oldReceiver.receive(begin(),oldSession),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(oldReceiver.receive(chunk(),oldSession),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(oldReceiver.receive(encode(compact),oldSession),PointStreamReceiver::Outcome::Rejected);
    ForwardSessionGuard session;QVERIFY(open(&session,QStringLiteral("revision-1"),true));PointStreamReceiver receiver(bindings);
    PointStreamReceiver mixed(bindings);
    QCOMPARE(mixed.receive(v2(begin()),session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(mixed.receive(chunk(),session),PointStreamReceiver::Outcome::Rejected);
    QVERIFY(!mixed.readSnapshot());
    const QByteArray part=v2(chunk());
    QCOMPARE(receiver.receive(v2(begin()),session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(part,session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    auto bad=compact;bad[QStringLiteral("sourceGenerations")]=QJsonArray{QJsonObject{{"bindingId","binding-1"},{"generation","3"}}};
    PointSnapshotCursor decoded;QVERIFY(!PointSnapshotCursorCodec::decode(encode(bad),&decoded));
    QCOMPARE(receiver.receive(encode(compact),session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(v2(end(part)),session),PointStreamReceiver::Outcome::SnapshotInstalled);
    QCOMPARE(receiver.readSnapshot()->sourceGenerations.value(QStringLiteral("binding-1")),quint64(3));
    QCOMPARE(receiver.receive(update(QStringLiteral("42")),session),PointStreamReceiver::Outcome::BatchApplied);
    PointStreamReceiver corrupt(bindings);
    QCOMPARE(corrupt.receive(v2(begin()),session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(corrupt.receive(part,session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(corrupt.receive(encode(compact),session),PointStreamReceiver::Outcome::AwaitingSnapshot);
    auto invalidEnd=QJsonDocument::fromJson(v2(end(part))).object();invalidEnd[QStringLiteral("chunksSha256")]=QString(64,'0');
    QCOMPARE(corrupt.receive(encode(invalidEnd),session),PointStreamReceiver::Outcome::Rejected);
    QVERIFY(!corrupt.readSnapshot());
}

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
