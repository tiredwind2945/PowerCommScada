#include "powercommscada/integration/forward/PointBatchApplier.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada::integration::forward_;

namespace {
QHash<QString, TrustedSnapshotBinding> ownership()
{
    return {{QStringLiteral("point-1"),
             {QStringLiteral("binding-1"), QStringLiteral("channel-1")}},
            {QStringLiteral("point-2"),
             {QStringLiteral("binding-2"), QStringLiteral("channel-1")}}};
}

bool open(ForwardSessionGuard *guard, quint64 epoch = 7)
{
    ForwardHello hello;
    hello.nodeId = QStringLiteral("node-1");
    hello.instanceId = QStringLiteral("instance-1");
    hello.machineIdentityId = QStringLiteral("machine-1");
    hello.mode = ForwardMode::Managed;
    hello.appliedConfigRevision = QStringLiteral("revision-1");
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
                       {{QStringLiteral("project-1"), QStringLiteral("revision-1")}},
                       epoch);
}

PointSnapshotImage image()
{
    PointSnapshotImage result;
    result.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                       QStringLiteral("stream-1")};
    result.snapshotId = QStringLiteral("snapshot-1");
    result.sessionEpoch = 7;
    result.nextSequence = 18;
    result.sourceGenerations.insert(QStringLiteral("binding-1"), 3);
    result.sourceGenerations.insert(QStringLiteral("binding-2"), 3);
    PointSnapshotValue first;
    first.pointId = QStringLiteral("point-1");
    first.bindingId = QStringLiteral("binding-1");
    first.channelId = QStringLiteral("channel-1");
    first.sourceGeneration = 3;
    first.value = DoublePointState::Intermediate;
    first.quality = {Validity::Suspect, Freshness::Fresh, false, false, std::nullopt};
    first.receivedTime = {100, 0};
    result.points.insert(first.pointId, first);
    PointSnapshotValue second = first;
    second.pointId = QStringLiteral("point-2");
    second.bindingId = QStringLiteral("binding-2");
    second.value = DoublePointState::Off;
    result.points.insert(second.pointId, second);
    return result;
}

QJsonObject update(QString pointId, QString bindingId, QString sequence,
                   QString validity = QStringLiteral("bad"))
{
    return {{QStringLiteral("pointId"), pointId},
            {QStringLiteral("bindingId"), bindingId},
            {QStringLiteral("channelId"), QStringLiteral("channel-1")},
            {QStringLiteral("sourceGeneration"), QStringLiteral("3")},
            {QStringLiteral("sequence"), sequence},
            {QStringLiteral("value"), QJsonObject{
                 {QStringLiteral("kind"), QStringLiteral("doublePoint")},
                 {QStringLiteral("value"), QStringLiteral("intermediate")}}},
            {QStringLiteral("quality"), QJsonObject{
                 {QStringLiteral("validity"), validity},
                 {QStringLiteral("freshness"), QStringLiteral("fresh")},
                 {QStringLiteral("test"), false},
                 {QStringLiteral("substituted"), false},
                 {QStringLiteral("raw"), QJsonValue::Null}}},
            {QStringLiteral("sourceTime"), QJsonValue::Null},
            {QStringLiteral("receivedTime"), QJsonObject{
                 {QStringLiteral("seconds"), QStringLiteral("101")},
                 {QStringLiteral("nanos"), 0}}}};
}

QByteArray batch(QJsonArray updates)
{
    return QJsonDocument(QJsonObject{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("PointUpdateBatch")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-1")},
        {QStringLiteral("streamId"), QStringLiteral("stream-1")},
        {QStringLiteral("updates"), updates},
    }).toJson(QJsonDocument::Compact);
}
}  // namespace

class TestForwardPointApply : public QObject
{
    Q_OBJECT
private slots:
    void appliesQualityChangeAndFiltersDuplicate();
    void counterSnapshotsAndUpdatesRequireTrustedTypeAndBcr();
    void marksGapAndOwnershipFailureForResync();
    void rejectsOldSessionBeforeChangingValues();
    void keepsGateBehindWhenPartitionRejectsWrite();
};

void TestForwardPointApply::counterSnapshotsAndUpdatesRequireTrustedTypeAndBcr()
{
    ForwardSessionGuard session;QVERIFY(open(&session));
    auto trusted=ownership();auto snapshot=image();
    for(const auto &id:{QString("point-1"),QString("point-2")}){
        trusted[id].sourceProtocol="iec104";trusted[id].valueKind="int64";trusted[id].typeId=id=="point-1"?15:37;
        snapshot.points[id].value=qint64(16777217);
        snapshot.points[id].quality={Validity::Good,Freshness::Fresh,false,false,RawQuality{"iec104-bcr",127}};
    }
    snapshot.points["point-2"].sourceTime=SourceInstant{{98,123000000},TimePrecision::Millisecond,true};
    powercommscada::realtime::PointPartitionStore partition;PointBatchSequenceGate gate;
    QVERIFY(PointSnapshotInstaller::install(snapshot,*session.welcome(),trusted,&partition,&gate));
    auto next=update("point-1","binding-1","18","good");
    next["value"]=QJsonObject{{"kind","int64"},{"value","2147483647"}};
    auto quality=next["quality"].toObject();quality["raw"]=QJsonObject{{"protocol","iec104-bcr"},{"bits","63"}};next["quality"]=quality;
    QCOMPARE(PointBatchApplier::apply(batch({next}),session,trusted,&partition,&gate),PointBatchApplyOutcome::Applied);
    QCOMPARE(std::get<qint64>(partition.readSnapshot()->points["point-1"].value),qint64(2147483647));
    for(int failure=0;failure<11;++failure){
        auto changed=snapshot;auto bindings=trusted;
        switch(failure){
        case 0:changed.points["point-1"].value=16777217.0;break;
        case 1:changed.points["point-1"].value=qint64(2147483648LL);break;
        case 2:changed.points["point-1"].quality.raw->protocol="iec104";break;
        case 3:changed.points["point-1"].quality.substituted=true;break;
        case 4:changed.points["point-1"].quality.raw->bits=256;break;
        case 5:changed.points["point-1"].quality.validity=Validity::Bad;break;
        case 6:bindings["point-1"].typeId=35;break;
        case 7:changed.points["point-1"].sourceTime=changed.points["point-2"].sourceTime;break;
        case 8:changed.points["point-2"].sourceTime.reset();break;
        case 9:changed.points["point-2"].sourceTime->precision=TimePrecision::Unknown;break;
        case 10:changed.points["point-2"].sourceTime->instant.nanos=123000001;break;
        }
        powercommscada::realtime::PointPartitionStore empty;PointBatchSequenceGate emptyGate;
        QVERIFY(!PointSnapshotInstaller::install(changed,*session.welcome(),bindings,&empty,&emptyGate));
        QVERIFY(!empty.readSnapshot());
    }
}

void TestForwardPointApply::appliesQualityChangeAndFiltersDuplicate()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session));
    powercommscada::realtime::PointPartitionStore partition;
    PointBatchSequenceGate gate;
    QVERIFY(PointSnapshotInstaller::install(image(), *session.welcome(), ownership(),
                                            &partition, &gate));
    const auto before = partition.readSnapshot();
    const QByteArray payload = batch({update(QStringLiteral("point-1"),
                                             QStringLiteral("binding-1"),
                                             QStringLiteral("18"))});
    powercommscada::realtime::PointPartitionBatch accepted;
    QCOMPARE(PointBatchApplier::apply(payload, session, ownership(),
                                     &partition, &gate, nullptr, &accepted),
             PointBatchApplyOutcome::Applied);
    QCOMPARE(accepted.identity.projectId, QStringLiteral("project-1"));
    QCOMPARE(accepted.sessionEpoch, quint64{7});
    QCOMPARE(accepted.updates.size(), qsizetype{1});
    QCOMPARE(accepted.updates.first().sequence, quint64{18});
    QCOMPARE(accepted.updates.first().point.quality.validity, Validity::Bad);
    const auto after = partition.readSnapshot();
    QVERIFY(after != before);
    QCOMPARE(after->nextSequence, quint64{19});
    QCOMPARE(gate.nextSequence(), quint64{19});
    QCOMPARE(after->points.value(QStringLiteral("point-1")).quality.validity,
             Validity::Bad);
    QCOMPARE(std::get<DoublePointState>(after->points.value(
                 QStringLiteral("point-1")).value), DoublePointState::Intermediate);
    QCOMPARE(before->points.value(QStringLiteral("point-1")).quality.validity,
             Validity::Suspect);
    QCOMPARE(PointBatchApplier::apply(payload, session, ownership(),
                                     &partition, &gate, nullptr, &accepted),
             PointBatchApplyOutcome::Duplicate);
    QVERIFY(accepted.updates.isEmpty());
    QVERIFY(partition.readSnapshot() == after);
    QCOMPARE(gate.nextSequence(), quint64{19});
}

void TestForwardPointApply::marksGapAndOwnershipFailureForResync()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session));
    powercommscada::realtime::PointPartitionStore partition;
    PointBatchSequenceGate gate;
    QVERIFY(PointSnapshotInstaller::install(image(), *session.welcome(), ownership(),
                                            &partition, &gate));
    const auto before = partition.readSnapshot();
    const QByteArray badSecond = batch({
        update(QStringLiteral("point-1"), QStringLiteral("binding-1"),
               QStringLiteral("18")),
        update(QStringLiteral("point-2"), QStringLiteral("other-binding"),
               QStringLiteral("19"))});
    QCOMPARE(PointBatchApplier::apply(badSecond, session, ownership(),
                                     &partition, &gate),
             PointBatchApplyOutcome::ResyncRequired);
    QCOMPARE(gate.nextSequence(), quint64{18});
    QCOMPARE(partition.readSnapshot()->points.value(
                 QStringLiteral("point-1")).quality.validity, Validity::Suspect);
    QCOMPARE(partition.readSnapshot()->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
    QCOMPARE(before->availability,
             powercommscada::realtime::PartitionAvailability::Current);

    partition.clear();
    gate.clear();
    QVERIFY(PointSnapshotInstaller::install(image(), *session.welcome(), ownership(),
                                            &partition, &gate));
    const QByteArray gap = batch({update(QStringLiteral("point-1"),
                                         QStringLiteral("binding-1"),
                                         QStringLiteral("19"))});
    QCOMPARE(PointBatchApplier::apply(gap, session, ownership(), &partition, &gate),
             PointBatchApplyOutcome::ResyncRequired);
    QVERIFY(gate.isAwaitingResync());
    QCOMPARE(partition.readSnapshot()->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
}

void TestForwardPointApply::rejectsOldSessionBeforeChangingValues()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session));
    powercommscada::realtime::PointPartitionStore partition;
    PointBatchSequenceGate gate;
    QVERIFY(PointSnapshotInstaller::install(image(), *session.welcome(), ownership(),
                                            &partition, &gate));
    QVERIFY(open(&session, 8));
    const QByteArray payload = batch({update(QStringLiteral("point-1"),
                                             QStringLiteral("binding-1"),
                                             QStringLiteral("18"))});
    QCOMPARE(PointBatchApplier::apply(payload, session, ownership(),
                                     &partition, &gate),
             PointBatchApplyOutcome::AwaitingSnapshot);
    QCOMPARE(gate.nextSequence(), quint64{18});
    QCOMPARE(partition.readSnapshot()->points.value(
                 QStringLiteral("point-1")).quality.validity, Validity::Suspect);
    QCOMPARE(partition.readSnapshot()->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
}

void TestForwardPointApply::keepsGateBehindWhenPartitionRejectsWrite()
{
    ForwardSessionGuard session;
    QVERIFY(open(&session));
    powercommscada::realtime::PointPartitionStore partition;
    PointBatchSequenceGate gate;
    QVERIFY(PointSnapshotInstaller::install(image(), *session.welcome(), ownership(),
                                            &partition, &gate));
    auto diverged = *partition.readSnapshot();
    diverged.snapshotId = QStringLiteral("snapshot-2");
    diverged.nextSequence = 19;
    QVERIFY(partition.installSnapshot(std::move(diverged)));
    const QByteArray payload = batch({update(QStringLiteral("point-1"),
                                             QStringLiteral("binding-1"),
                                             QStringLiteral("18"))});
    QCOMPARE(PointBatchApplier::apply(payload, session, ownership(),
                                     &partition, &gate),
             PointBatchApplyOutcome::ResyncRequired);
    QCOMPARE(gate.nextSequence(), quint64{18});
    QCOMPARE(partition.readSnapshot()->nextSequence, quint64{19});
    QCOMPARE(partition.readSnapshot()->availability,
             powercommscada::realtime::PartitionAvailability::Stale);
}

QTEST_MAIN(TestForwardPointApply)
#include "test_forward_point_apply.moc"
