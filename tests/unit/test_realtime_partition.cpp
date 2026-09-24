#include "powercommscada/realtime/PointPartitionStore.h"

#include <QTest>

#include <limits>

using namespace powercommscada::realtime;

namespace {
PointPartitionSnapshot snapshot(QString snapshotId = QStringLiteral("snapshot-1"),
                                quint64 nextSequence = 42)
{
    PointPartitionSnapshot result;
    result.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                       QStringLiteral("stream-1")};
    result.snapshotId = std::move(snapshotId);
    result.nextSequence = nextSequence;
    result.sourceGenerations.insert(QStringLiteral("binding-1"), 3);
    PointState point;
    point.pointId = QStringLiteral("point-1");
    point.bindingId = QStringLiteral("binding-1");
    point.channelId = QStringLiteral("channel-1");
    point.sourceGeneration = 3;
    point.value = DoublePointState::On;
    point.quality = {Validity::Good, Freshness::Fresh, false, false,
                     RawQuality{QStringLiteral("IEC104"), 9}};
    point.sourceTime = SourceInstant{{123, 4000000}, TimePrecision::Millisecond, true};
    point.receivedTime = {124, 5000000};
    result.points.insert(point.pointId, std::move(point));
    return result;
}
}  // namespace

class TestRealtimePartition : public QObject
{
    Q_OBJECT
private slots:
    void replacesWholeSnapshotAndPreservesOldViews();
    void rejectsInvalidPointAndCursorWithoutChangingState();
};

void TestRealtimePartition::replacesWholeSnapshotAndPreservesOldViews()
{
    PointPartitionStore store;
    QVERIFY(!store.readSnapshot());
    QVERIFY(store.installSnapshot(snapshot()));
    const auto oldView = store.readSnapshot();
    QVERIFY(oldView);
    QCOMPARE(oldView->snapshotId, QStringLiteral("snapshot-1"));
    QCOMPARE(oldView->points.size(), 1);
    QCOMPARE(oldView->points.value(QStringLiteral("point-1")).sourceTime->instant.nanos,
             quint32{4000000});
    QCOMPARE(oldView->points.value(QStringLiteral("point-1")).quality.raw->bits,
             quint64{9});
    auto newer = snapshot(QStringLiteral("snapshot-2"), 43);
    newer.points[QStringLiteral("point-1")].value = DoublePointState::Off;
    QVERIFY(store.installSnapshot(std::move(newer)));
    const auto newView = store.readSnapshot();
    QVERIFY(newView);
    QVERIFY(newView != oldView);
    QCOMPARE(newView->snapshotId, QStringLiteral("snapshot-2"));
    QCOMPARE(std::get<DoublePointState>(newView->points.value(QStringLiteral("point-1")).value),
             DoublePointState::Off);
    QCOMPARE(std::get<DoublePointState>(oldView->points.value(QStringLiteral("point-1")).value),
             DoublePointState::On);
    store.markStale();
    QCOMPARE(store.readSnapshot()->availability, PartitionAvailability::Stale);
    QCOMPARE(newView->availability, PartitionAvailability::Current);
    store.clear();
    QVERIFY(!store.readSnapshot());
}

void TestRealtimePartition::rejectsInvalidPointAndCursorWithoutChangingState()
{
    PointPartitionStore store;
    QVERIFY(store.installSnapshot(snapshot()));
    const auto previous = store.readSnapshot();
    auto wrongSource = snapshot(QStringLiteral("snapshot-2"), 43);
    wrongSource.points[QStringLiteral("point-1")].sourceGeneration = 4;
    QVERIFY(!store.installSnapshot(std::move(wrongSource)));
    QVERIFY(store.readSnapshot() == previous);
    auto rollback = snapshot(QStringLiteral("snapshot-2"), 41);
    QVERIFY(!store.installSnapshot(std::move(rollback)));
    QVERIFY(store.readSnapshot() == previous);
    auto wrongStream = snapshot(QStringLiteral("snapshot-2"), 43);
    wrongStream.identity.streamId = QStringLiteral("other-stream");
    QVERIFY(!store.installSnapshot(std::move(wrongStream)));
    QVERIFY(store.readSnapshot() == previous);
    auto badNumber = snapshot(QStringLiteral("snapshot-2"), 43);
    badNumber.points[QStringLiteral("point-1")].value =
        std::numeric_limits<double>::infinity();
    QVERIFY(!store.installSnapshot(std::move(badNumber)));
    QVERIFY(store.readSnapshot() == previous);
    auto badTime = snapshot(QStringLiteral("snapshot-2"), 43);
    badTime.points[QStringLiteral("point-1")].receivedTime.nanos = 1000000000;
    QVERIFY(!store.installSnapshot(std::move(badTime)));
    QVERIFY(store.readSnapshot() == previous);
    auto falsePrecision = snapshot(QStringLiteral("snapshot-2"), 43);
    falsePrecision.points[QStringLiteral("point-1")].sourceTime->instant.nanos = 4000001;
    QVERIFY(!store.installSnapshot(std::move(falsePrecision)));
    QVERIFY(store.readSnapshot() == previous);
}

QTEST_MAIN(TestRealtimePartition)
#include "test_realtime_partition.moc"
