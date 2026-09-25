#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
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
    void replacesStaleStreamOnlyFromNewSession();
    void restoresCheckpointOnlyAsStaleAndWaitsForFreshSnapshot();
    void checkpointCodecRoundTripsTypesAndRejectsCorruption();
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

void TestRealtimePartition::replacesStaleStreamOnlyFromNewSession()
{
    PointPartitionStore store;
    QVERIFY(store.installSnapshot(snapshot()));
    const auto oldView = store.readSnapshot();
    auto next = snapshot(QStringLiteral("snapshot-next"), 0);
    next.identity.instanceId = QStringLiteral("instance-2");
    next.identity.streamId = QStringLiteral("stream-2");
    next.sessionEpoch = 8;
    QVERIFY(!store.installSnapshot(next));
    QVERIFY(store.readSnapshot() == oldView);
    store.markStale();
    const auto stale = store.readSnapshot();
    QCOMPARE(stale->availability, PartitionAvailability::Stale);
    auto oldEpoch = next;
    oldEpoch.sessionEpoch = 7;
    QVERIFY(!store.installSnapshot(oldEpoch));
    auto reusedStreamId = next;
    reusedStreamId.identity.streamId = QStringLiteral("stream-1");
    QVERIFY(!store.installSnapshot(reusedStreamId));
    auto foreignProject = next;
    foreignProject.identity.projectId = QStringLiteral("project-2");
    QVERIFY(!store.installSnapshot(foreignProject));
    QVERIFY(store.readSnapshot() == stale);
    QVERIFY(store.installSnapshot(std::move(next)));
    const auto current = store.readSnapshot();
    QCOMPARE(current->availability, PartitionAvailability::Current);
    QCOMPARE(current->identity.instanceId, QStringLiteral("instance-2"));
    QCOMPARE(current->nextSequence, quint64{0});
    QCOMPARE(stale->identity.streamId, QStringLiteral("stream-1"));
}

void TestRealtimePartition::restoresCheckpointOnlyAsStaleAndWaitsForFreshSnapshot()
{
    PointPartitionStore restored;
    auto invalid = snapshot();
    invalid.points[QStringLiteral("point-1")].sourceGeneration = 4;
    QVERIFY(!restored.restoreStale(invalid));
    QVERIFY(!restored.readSnapshot());

    QVERIFY(restored.restoreStale(snapshot()));
    const auto stale = restored.readSnapshot();
    QVERIFY(stale);
    QCOMPARE(stale->availability, PartitionAvailability::Stale);
    QCOMPARE(stale->sessionEpoch, quint64{0});
    QCOMPARE(stale->points.value(QStringLiteral("point-1")).sourceTime->instant.nanos,
             quint32{4000000});
    QCOMPARE(stale->points.value(QStringLiteral("point-1")).quality.raw->bits,
             quint64{9});
    QVERIFY(!restored.restoreStale(snapshot()));
    QVERIFY(restored.readSnapshot() == stale);

    auto oldSessionBatch = batchFor(snapshot(), 42);
    QVERIFY(!restored.applyUpdates(std::move(oldSessionBatch)));
    QVERIFY(restored.readSnapshot() == stale);

    auto fresh = snapshot(QStringLiteral("snapshot-fresh"), 42);
    fresh.sessionEpoch = 1;
    fresh.points[QStringLiteral("point-1")].value = DoublePointState::Off;
    QVERIFY(restored.installSnapshot(std::move(fresh)));
    const auto current = restored.readSnapshot();
    QCOMPARE(current->availability, PartitionAvailability::Current);
    QCOMPARE(current->sessionEpoch, quint64{1});
    QCOMPARE(std::get<DoublePointState>(current->points.value(
                 QStringLiteral("point-1")).value), DoublePointState::Off);
    QCOMPARE(std::get<DoublePointState>(stale->points.value(
                 QStringLiteral("point-1")).value), DoublePointState::On);
}

void TestRealtimePartition::checkpointCodecRoundTripsTypesAndRejectsCorruption()
{
    auto source = snapshot();
    const QVector<TypedValue> values{
        true, qint64{std::numeric_limits<qint64>::min()},
        quint64{std::numeric_limits<quint64>::max()}, 12.5,
        DecimalValue{-12345, 3}, EnumerationValue{QStringLiteral("trip")},
        QStringLiteral("运行中")};
    for (qsizetype i = 0; i < values.size(); ++i) {
        auto point = source.points.value(QStringLiteral("point-1"));
        point.pointId = QStringLiteral("point-%1").arg(i + 2);
        point.value = values.at(i);
        if (i == 0) point.sourceTime.reset();
        source.points.insert(point.pointId, std::move(point));
    }
    QByteArray encoded;
    QVERIFY(PointPartitionCheckpointCodec::encode(source, &encoded));
    auto invalidQuality = source;
    invalidQuality.points[QStringLiteral("point-1")].quality.validity =
        static_cast<Validity>(99);
    QByteArray rejected;
    QVERIFY(!PointPartitionCheckpointCodec::encode(invalidQuality, &rejected));
    auto reordered = source;
    reordered.points.clear();
    for (auto it = source.points.cbegin(); it != source.points.cend(); ++it)
        reordered.points.insert(it.key(), it.value());
    QByteArray second;
    QVERIFY(PointPartitionCheckpointCodec::encode(reordered, &second));
    QCOMPARE(encoded, second);

    PointPartitionSnapshot decoded;
    QVERIFY(PointPartitionCheckpointCodec::decode(encoded, &decoded));
    QCOMPARE(decoded.points.size(), source.points.size());
    QCOMPARE(decoded.availability, PartitionAvailability::Stale);
    QCOMPARE(decoded.nextSequence, source.nextSequence);
    QCOMPARE(decoded.identity.configRevision, source.identity.configRevision);
    QCOMPARE(std::get<bool>(decoded.points.value(
                 QStringLiteral("point-2")).value), true);
    QCOMPARE(std::get<qint64>(decoded.points.value(
                 QStringLiteral("point-3")).value),
             std::numeric_limits<qint64>::min());
    QCOMPARE(std::get<quint64>(decoded.points.value(
                 QStringLiteral("point-4")).value),
             std::numeric_limits<quint64>::max());
    QCOMPARE(std::get<double>(decoded.points.value(
                 QStringLiteral("point-5")).value), 12.5);
    QCOMPARE(std::get<DecimalValue>(decoded.points.value(
                 QStringLiteral("point-6")).value).coefficient, qint64{-12345});
    QCOMPARE(std::get<EnumerationValue>(decoded.points.value(
                 QStringLiteral("point-7")).value).code, QStringLiteral("trip"));
    QCOMPARE(std::get<QString>(decoded.points.value(
                 QStringLiteral("point-8")).value), QStringLiteral("运行中"));
    QVERIFY(!decoded.points.value(QStringLiteral("point-2")).sourceTime);
    QCOMPARE(decoded.points.value(QStringLiteral("point-1")).sourceTime->instant.nanos,
             quint32{4000000});
    PointPartitionStore restored;
    QVERIFY(!restored.installSnapshot(decoded));
    QVERIFY(restored.restoreStale(decoded));
    QCOMPARE(restored.readSnapshot()->availability, PartitionAvailability::Stale);

    const auto preserved = decoded;
    auto changed = encoded;
    changed[changed.size() - 1] = char(changed.back() ^ 1);
    QVERIFY(!PointPartitionCheckpointCodec::decode(changed, &decoded));
    QCOMPARE(decoded.points.size(), preserved.points.size());
    changed = encoded;
    changed[0] = 'X';
    QVERIFY(!PointPartitionCheckpointCodec::decode(changed, &decoded));
    changed = encoded;
    changed.chop(1);
    QVERIFY(!PointPartitionCheckpointCodec::decode(changed, &decoded));
    changed = encoded;
    changed.append('x');
    QVERIFY(!PointPartitionCheckpointCodec::decode(changed, &decoded));
}

QTEST_MAIN(TestRealtimePartition)
#include "test_realtime_partition.moc"
