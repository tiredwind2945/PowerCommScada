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
    result.sessionEpoch = 7;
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

PointPartitionBatch batchFor(const PointPartitionSnapshot &base,
                             quint64 sequence)
{
    PointPartitionBatch batch;
    batch.identity = base.identity;
    batch.sessionEpoch = base.sessionEpoch;
    batch.updates.push_back({sequence, base.points.value(QStringLiteral("point-1"))});
    return batch;
}
}  // namespace

class TestRealtimePartition : public QObject
{
    Q_OBJECT
private slots:
    void replacesWholeSnapshotAndPreservesOldViews();
    void rejectsInvalidPointAndCursorWithoutChangingState();
    void appliesWholeBatchIncludingQualityOnlyChange();
    void rejectsHalfBatchAndStalesPriorGeneration();
    void rejectsUpdatesAfterSequenceExhaustion();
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

void TestRealtimePartition::appliesWholeBatchIncludingQualityOnlyChange()
{
    PointPartitionStore store;
    const auto base = snapshot();
    QVERIFY(store.installSnapshot(base));
    const auto oldView = store.readSnapshot();
    auto batch = batchFor(base, 42);
    batch.updates[0].point.quality.validity = Validity::Bad;
    batch.updates[0].point.receivedTime.seconds = 125;
    QVERIFY(store.applyUpdates(std::move(batch)));
    const auto now = store.readSnapshot();
    QCOMPARE(now->nextSequence, quint64{43});
    QCOMPARE(now->points.value(QStringLiteral("point-1")).quality.validity,
             Validity::Bad);
    QCOMPARE(now->points.value(QStringLiteral("point-1")).receivedTime.seconds,
             qint64{125});
    QCOMPARE(oldView->points.value(QStringLiteral("point-1")).quality.validity,
             Validity::Good);
    QVERIFY(now != oldView);
}

void TestRealtimePartition::rejectsHalfBatchAndStalesPriorGeneration()
{
    PointPartitionStore store;
    auto base = snapshot();
    auto second = base.points.value(QStringLiteral("point-1"));
    second.pointId = QStringLiteral("point-2");
    base.points.insert(second.pointId, second);
    QVERIFY(store.installSnapshot(base));
    const auto oldView = store.readSnapshot();
    auto invalid = batchFor(base, 42);
    invalid.updates[0].point.sourceGeneration = 4;
    invalid.updates.push_back({43, second});
    QVERIFY(!store.applyUpdates(std::move(invalid)));
    QVERIFY(store.readSnapshot() == oldView);

    auto valid = batchFor(base, 42);
    valid.updates[0].point.sourceGeneration = 4;
    QVERIFY(store.applyUpdates(std::move(valid)));
    const auto now = store.readSnapshot();
    QCOMPARE(now->points.value(QStringLiteral("point-1")).sourceGeneration,
             quint64{4});
    QCOMPARE(now->points.value(QStringLiteral("point-2")).sourceGeneration,
             quint64{3});
    QCOMPARE(now->points.value(QStringLiteral("point-2")).quality.freshness,
             Freshness::Stale);
    QCOMPARE(now->sourceGenerations.value(QStringLiteral("binding-1")), quint64{4});
    store.markStale();
    auto afterStale = batchFor(base, 43);
    QVERIFY(!store.applyUpdates(std::move(afterStale)));
}

void TestRealtimePartition::rejectsUpdatesAfterSequenceExhaustion()
{
    PointPartitionStore store;
    const auto base = snapshot(QStringLiteral("snapshot-max"),
                               std::numeric_limits<quint64>::max());
    QVERIFY(store.installSnapshot(base));
    auto last = batchFor(base, std::numeric_limits<quint64>::max());
    QVERIFY(store.applyUpdates(std::move(last)));
    QVERIFY(store.readSnapshot()->sequenceExhausted);
    auto extra = batchFor(base, std::numeric_limits<quint64>::max());
    QVERIFY(!store.applyUpdates(std::move(extra)));
    QVERIFY(!store.installSnapshot(base));
}

QTEST_MAIN(TestRealtimePartition)
#include "test_realtime_partition.moc"
