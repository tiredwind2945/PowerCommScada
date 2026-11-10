#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
#include "powercommscada/realtime/PointPartitionStore.h"

#include <QTest>

#include <limits>
#include <atomic>
#include <thread>
#include <vector>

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
    void pageViewsReadOnlyRequestedPoints();
    void supportsLargePartitionAndPartialLastPage();
    void sparseBatchesCopyOnlyTouchedPages();
    void crossPageFailureAndSourceGenerationAreAtomic();
    void retainedVersionsHaveCapacityAndCanAlwaysBecomeStale();
    void retainedPagesHaveCapacityAndAreReleased();
    void concurrentReadersObserveWholeBatches();
    void replacesWholeSnapshotAndPreservesOldViews();
    void rejectsInvalidPointAndCursorWithoutChangingState();
    void appliesWholeBatchIncludingQualityOnlyChange();
    void rejectsHalfBatchAndStalesPriorGeneration();
    void rejectsUpdatesAfterSequenceExhaustion();
    void replacesStaleStreamOnlyFromNewSession();
    void restoresCheckpointOnlyAsStaleAndWaitsForFreshSnapshot();
    void checkpointCodecRoundTripsTypesAndRejectsCorruption();
    void updatesRemainIsolatedAcrossStoresAndRetainedViews();
    void rejectsInvalidBatchPayloadAtomically_data();
    void rejectsInvalidBatchPayloadAtomically();
    void rejectsChangedPointOwnershipAtomically_data();
    void rejectsChangedPointOwnershipAtomically();
};

namespace {
QString denseId(int i) { return QStringLiteral("point-%1").arg(i, 4, 10, QChar('0')); }
PointPartitionSnapshot denseSnapshot(int count) {
    auto result = snapshot(); const auto prototype = result.points.constBegin().value(); result.points.clear();
    for (int i = 0; i < count; ++i) { auto p = prototype; p.pointId = denseId(i); p.value = qint64(i); result.points.insert(p.pointId, p); }
    return result;
}
PointPartitionUpdate denseUpdate(const PointPartitionSnapshot &base, int i, quint64 sequence, qint64 value) {
    auto p = base.points.value(denseId(i)); p.value = value; return {sequence, p};
}
}
void TestRealtimePartition::supportsLargePartitionAndPartialLastPage() {
    PointPartitionStore store;
    auto base = denseSnapshot(100000);
    base.sourceGenerations.clear();
    for (auto it=base.points.begin(); it!=base.points.end(); ++it) {
        it->bindingId=QStringLiteral("binding-")+it.key();
        base.sourceGenerations.insert(it->bindingId, it->sourceGeneration);
    }
    QByteArray checkpoint;QString error;
    QVERIFY2(PointPartitionCheckpointCodec::encode(base,&checkpoint,&error),qPrintable(error));
    PointPartitionSnapshot recovered;QVERIFY2(PointPartitionCheckpointCodec::decode(checkpoint,&recovered,&error),qPrintable(error));
    QCOMPARE(recovered.points.size(),100000);QCOMPARE(recovered.sourceGenerations.size(),100000);
    QCOMPARE(recovered.availability,PartitionAvailability::Stale);
    PointPartitionStore restored;QVERIFY2(restored.restoreStale(std::move(recovered),&error),qPrintable(error));
    QCOMPARE(restored.readView().pointCount(),100000);
    QVERIFY(store.installSnapshot(base));
    const auto before = store.readView();
    QCOMPARE(before.pointCount(), 100000);
    QCOMPARE(std::get<qint64>(before.point(denseId(99999))->value), qint64(99999));
    PointPartitionBatch update{base.identity, base.sessionEpoch, {
        denseUpdate(base, 0, 42, 200000), denseUpdate(base, 99999, 43, 299999)}};
    QVERIFY(store.applyUpdates(update));
    QCOMPARE(std::get<qint64>(store.readView().point(denseId(99999))->value), qint64(299999));
    QCOMPARE(std::get<qint64>(before.point(denseId(99999))->value), qint64(99999));
    QCOMPARE(store.metrics().lastCopiedPages, quint64(2));
    auto tooLarge = denseSnapshot(100001);
    QVERIFY(!store.installSnapshot(std::move(tooLarge)));
}
void TestRealtimePartition::pageViewsReadOnlyRequestedPoints() {
    PointPartitionStore store;
    QVERIFY(!store.readView());
    QVERIFY(store.installSnapshot(denseSnapshot(130)));
    const auto view = store.readView();
    auto legacy = std::make_shared<PointPartitionSnapshot>(denseSnapshot(2));
    const PointPartitionView frozenLegacy(legacy);
    legacy->nextSequence = 999;
    legacy->points[denseId(0)].value = qint64(999);
    QCOMPARE(frozenLegacy.nextSequence(), quint64(42));
    QCOMPARE(std::get<qint64>(frozenLegacy.point(denseId(0))->value), qint64(0));
    QCOMPARE(view.pointCount(), 130);
    QCOMPARE(view.identity().projectId, QStringLiteral("project-1"));
    QCOMPARE(view.nextSequence(), quint64(42));
    QVector<PointState> points;
    QVERIFY(view.readPoints({denseId(0), denseId(64), denseId(129)}, &points));
    QCOMPARE(points.size(), 3);
    QCOMPARE(std::get<qint64>(points[1].value), qint64(64));
    QVERIFY(!view.readPoints({denseId(0), QStringLiteral("missing")}, &points));
    QCOMPARE(points.size(), 3); // No partial output.
    QVERIFY(!view.readPoints(QVector<QString>(PointPartitionStore::MaximumPoints+1, denseId(0)), &points));
    QVERIFY(!view.point(QStringLiteral("missing")));
    QCOMPARE(store.metrics().materializations, quint64(0));
    const auto materialized = store.readSnapshot();
    QVERIFY(store.readSnapshot() == materialized);
    QCOMPARE(store.metrics().materializations, quint64(1));
    QCOMPARE(materialized->points.size(), view.pointCount());
    QCOMPARE(std::get<qint64>(materialized->points.value(denseId(129)).value), std::get<qint64>(view.point(denseId(129))->value));
}
void TestRealtimePartition::sparseBatchesCopyOnlyTouchedPages() {
    PointPartitionStore store; const auto base = denseSnapshot(4096);
    QVERIFY(store.installSnapshot(base)); const auto old = store.readView();
    const auto pages = store.metrics().residentPages; QCOMPARE(pages, quint64(64));
    PointPartitionBatch batch{base.identity, base.sessionEpoch, {
        denseUpdate(base, 0, 42, 10000), denseUpdate(base, 63, 43, 10063)}};
    QVERIFY(store.applyUpdates(batch));
    QCOMPARE(store.metrics().lastCopiedPages, quint64(1));
    QCOMPARE(store.metrics().residentPages, pages + 1);
    batch.updates = {denseUpdate(base, 64, 44, 10064), denseUpdate(base, 128, 45, 10128)};
    QVERIFY(store.applyUpdates(batch));
    QCOMPARE(store.metrics().lastCopiedPages, quint64(2));
    QCOMPARE(store.metrics().residentPages, pages + 3);
    QCOMPARE(std::get<qint64>(old.point(denseId(0))->value), qint64(0));
    QCOMPARE(std::get<qint64>(store.readView().point(denseId(0))->value), qint64(10000));
    QCOMPARE(store.metrics().materializations, quint64(0));
}
void TestRealtimePartition::crossPageFailureAndSourceGenerationAreAtomic() {
    auto base = denseSnapshot(130);
    base.points[denseId(129)].bindingId = QStringLiteral("binding-2");
    base.sourceGenerations.insert(QStringLiteral("binding-2"), 3);
    PointPartitionStore store; QVERIFY(store.installSnapshot(base)); const auto old = store.readView();
    PointPartitionBatch batch{base.identity, base.sessionEpoch, {
        denseUpdate(base, 0, 42, 10000), denseUpdate(base, 128, 43, 10128)}};
    batch.updates[0].point.sourceGeneration = 4;
    // The second point is still from the previous generation: reject all pages.
    QVERIFY(!store.applyUpdates(batch));
    QCOMPARE(store.readView().nextSequence(), quint64(42));
    QCOMPARE(store.metrics().residentPages, quint64(3));
    QCOMPARE(store.readView().sourceGenerations().value(QStringLiteral("binding-1")), quint64(3));
    batch.updates.resize(1); QVERIFY(store.applyUpdates(batch));
    const auto current = store.readView();
    QCOMPARE(current.point(denseId(128))->quality.freshness, Freshness::Stale);
    QCOMPARE(current.point(denseId(129))->quality.freshness, Freshness::Fresh);
    QCOMPARE(old.point(denseId(128))->quality.freshness, Freshness::Fresh);
    QCOMPARE(current.sourceGenerations().value(QStringLiteral("binding-1")), quint64(4));
    QCOMPARE(store.metrics().lastCopiedPages, quint64(3));
}
void TestRealtimePartition::retainedVersionsHaveCapacityAndCanAlwaysBecomeStale() {
    PointPartitionStore store; auto base = denseSnapshot(1); QVERIFY(store.installSnapshot(base));
    std::vector<PointPartitionView> held; held.push_back(store.readView());
    for (int i = 1; i < PointPartitionStore::MaximumResidentRoots; ++i) {
        QVERIFY(store.applyUpdates({base.identity, base.sessionEpoch, {denseUpdate(base, 0, 41 + i, i)}}));
        held.push_back(store.readView());
    }
    const auto next = store.readView().nextSequence();
    QVERIFY(!store.applyUpdates({base.identity, base.sessionEpoch, {denseUpdate(base, 0, next, 9999)}}));
    QCOMPARE(store.readView().nextSequence(), next);
    QCOMPARE(store.metrics().capacityRejections, quint64(1));
    store.markStale(); QCOMPARE(store.readView().availability(), PartitionAvailability::Stale);
    QCOMPARE(held.back().availability(), PartitionAvailability::Current);
    held.clear(); QCOMPARE(store.metrics().residentRoots, quint64(1));
    store.clear(); QCOMPARE(store.metrics().residentPages, quint64(0));
    QVERIFY(store.installSnapshot(base));
}
void TestRealtimePartition::retainedPagesHaveCapacityAndAreReleased() {
    PointPartitionStore store; auto base = denseSnapshot(4096); QVERIFY(store.installSnapshot(base));
    std::vector<PointPartitionView> held; quint64 sequence = 42;
    for (int i = 0; i < 252; ++i) {
        held.push_back(store.readView()); PointPartitionBatch batch{base.identity, base.sessionEpoch, {}};
        for (int j = 0; j < 1024; ++j) batch.updates.push_back(denseUpdate(base, j, sequence++, i));
        QVERIFY(store.applyUpdates(std::move(batch)));
    }
    QCOMPARE(store.metrics().residentPages, quint64(PointPartitionStore::MaximumResidentPages));
    QVERIFY(!store.applyUpdates({base.identity, base.sessionEpoch, {denseUpdate(base, 0, sequence, 9999)}}));
    QCOMPARE(store.readView().nextSequence(), sequence);
    held.clear(); QCOMPARE(store.metrics().residentPages, quint64(64));
    QVERIFY(store.applyUpdates({base.identity, base.sessionEpoch, {denseUpdate(base, 0, sequence, 9999)}}));
}
void TestRealtimePartition::concurrentReadersObserveWholeBatches() {
    auto base = denseSnapshot(130); base.points[denseId(128)].value = qint64(0);
    PointPartitionStore store; QVERIFY(store.installSnapshot(base));
    std::atomic<bool> stop{false}, failed{false}, started{false}; std::atomic<quint64> checks{0};
    std::thread reader([&] {
        do {
            auto held = store.readView(); const auto a = held.point(denseId(0)); const auto b = held.point(denseId(128));
            const auto sequence = held.nextSequence(); started = true;
            if (!a || !b || std::get<qint64>(a->value) != std::get<qint64>(b->value)) failed = true;
            std::this_thread::yield();
            if (held.nextSequence() != sequence || std::get<qint64>(held.point(denseId(0))->value) != std::get<qint64>(a->value)) failed = true;
            ++checks;
        } while (!stop);
    });
    while (!started) std::this_thread::yield();
    bool applied = true;
    for (int i = 0; i < 1000; ++i) applied = store.applyUpdates({base.identity, base.sessionEpoch,
        {denseUpdate(base, 0, 42 + i * 2, i), denseUpdate(base, 128, 43 + i * 2, i)}}) && applied;
    stop = true; reader.join(); QVERIFY(applied); QVERIFY(!failed); QVERIFY(checks > 0);
    store.markStale();
    QVERIFY(!store.applyUpdates({base.identity, base.sessionEpoch, {denseUpdate(base, 0, 2042, 1)}}));
    auto replacement = base; replacement.identity.configRevision = QStringLiteral("revision-2");
    replacement.identity.streamId = QStringLiteral("stream-2"); ++replacement.sessionEpoch;
    QVERIFY(store.installSnapshot(replacement));
    QVERIFY(!store.applyUpdates({base.identity, base.sessionEpoch, {denseUpdate(base, 0, 42, 1)}}));
    QCOMPARE(store.readView().identity().configRevision, replacement.identity.configRevision);
}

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

void TestRealtimePartition::updatesRemainIsolatedAcrossStoresAndRetainedViews()
{
    auto base = snapshot();
    auto secondPoint = base.points.value(QStringLiteral("point-1"));
    secondPoint.pointId = QStringLiteral("point-2");
    base.points.insert(secondPoint.pointId, secondPoint);
    PointPartitionStore first;
    PointPartitionStore second;
    QVERIFY(first.installSnapshot(base));
    QVERIFY(second.installSnapshot(base));
    const auto firstOld = first.readSnapshot();
    const auto secondOld = second.readSnapshot();

    auto firstUpdate = batchFor(base, 42);
    firstUpdate.updates[0].point.sourceGeneration = 4;
    firstUpdate.updates[0].point.value = DoublePointState::Off;
    QVERIFY(first.applyUpdates(std::move(firstUpdate)));
    const auto firstNew = first.readSnapshot();
    QCOMPARE(firstNew->nextSequence, quint64{43});
    QCOMPARE(firstNew->sourceGenerations.value(QStringLiteral("binding-1")), quint64{4});
    QCOMPARE(firstNew->points.value(QStringLiteral("point-2")).quality.freshness,
             Freshness::Stale);
    for (const auto &old : {firstOld, secondOld}) {
        QCOMPARE(old->nextSequence, quint64{42});
        QCOMPARE(old->sourceGenerations.value(QStringLiteral("binding-1")), quint64{3});
        QCOMPARE(old->points.value(QStringLiteral("point-2")).quality.freshness,
                 Freshness::Fresh);
        QCOMPARE(std::get<DoublePointState>(old->points.value(QStringLiteral("point-1")).value),
                 DoublePointState::On);
    }
    QVERIFY(second.readSnapshot() == secondOld);
    QCOMPARE(base.sourceGenerations.value(QStringLiteral("binding-1")), quint64{3});
    QCOMPARE(base.points.value(QStringLiteral("point-2")).quality.freshness, Freshness::Fresh);

    auto secondUpdate = batchFor(base, 42);
    secondUpdate.updates[0].point.quality.validity = Validity::Bad;
    QVERIFY(second.applyUpdates(std::move(secondUpdate)));
    QCOMPARE(first.readSnapshot()->points.value(QStringLiteral("point-1")).quality.validity,
             Validity::Good);
    first.markStale();
    QCOMPARE(firstNew->availability, PartitionAvailability::Current);
    QCOMPARE(second.readSnapshot()->availability, PartitionAvailability::Current);
}

void TestRealtimePartition::rejectsInvalidBatchPayloadAtomically_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto *mutation : {"nonFinite", "decimalScale", "emptyEnumeration",
                                "oversizedText", "receivedNanos", "sourceNanos",
                                "sourcePrecision", "validity", "freshness", "rawProtocol"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void TestRealtimePartition::rejectsInvalidBatchPayloadAtomically()
{
    QFETCH(QString, mutation);
    PointPartitionStore store;
    const auto base = snapshot();
    QVERIFY(store.installSnapshot(base));
    const auto previous = store.readSnapshot();
    auto invalid = batchFor(base, 42);
    invalid.updates[0].point.sourceGeneration = 4;
    invalid.updates[0].point.value = DoublePointState::Off;
    auto malformed = invalid.updates[0];
    malformed.sequence = 43;
    if (mutation == QStringLiteral("nonFinite"))
        malformed.point.value = std::numeric_limits<double>::infinity();
    else if (mutation == QStringLiteral("decimalScale"))
        malformed.point.value = DecimalValue{12, 19};
    else if (mutation == QStringLiteral("emptyEnumeration"))
        malformed.point.value = EnumerationValue{};
    else if (mutation == QStringLiteral("oversizedText"))
        malformed.point.value = QString(4097, QLatin1Char('x'));
    else if (mutation == QStringLiteral("receivedNanos"))
        malformed.point.receivedTime.nanos = 1000000000;
    else if (mutation == QStringLiteral("sourceNanos"))
        malformed.point.sourceTime->instant.nanos = 1000000000;
    else if (mutation == QStringLiteral("sourcePrecision"))
        malformed.point.sourceTime->instant.nanos = 4000001;
    else if (mutation == QStringLiteral("validity"))
        malformed.point.quality.validity = static_cast<Validity>(99);
    else if (mutation == QStringLiteral("freshness"))
        malformed.point.quality.freshness = static_cast<Freshness>(99);
    else if (mutation == QStringLiteral("rawProtocol"))
        malformed.point.quality.raw->protocol = QStringLiteral("bad/protocol");
    invalid.updates.push_back(std::move(malformed));
    QVERIFY(!store.applyUpdates(std::move(invalid)));
    QVERIFY(store.readSnapshot() == previous);
    QCOMPARE(previous->nextSequence, quint64{42});
    QCOMPARE(previous->sourceGenerations.value(QStringLiteral("binding-1")), quint64{3});
    QCOMPARE(std::get<DoublePointState>(previous->points.value(QStringLiteral("point-1")).value),
             DoublePointState::On);
    // A rejected batch must not consume its sequence or install its generation.
    QVERIFY(store.applyUpdates(batchFor(base, 42)));
    QCOMPARE(store.readSnapshot()->nextSequence, quint64{43});
}

void TestRealtimePartition::rejectsChangedPointOwnershipAtomically_data()
{
    QTest::addColumn<QString>("field");
    QTest::addColumn<QString>("replacement");
    QTest::newRow("invalid-point") << QStringLiteral("point") << QStringLiteral("bad/point");
    QTest::newRow("unknown-point") << QStringLiteral("point") << QStringLiteral("point-2");
    QTest::newRow("invalid-binding") << QStringLiteral("binding") << QStringLiteral("bad/binding");
    QTest::newRow("other-binding") << QStringLiteral("binding") << QStringLiteral("binding-2");
    QTest::newRow("invalid-channel") << QStringLiteral("channel") << QStringLiteral("bad/channel");
    QTest::newRow("other-channel") << QStringLiteral("channel") << QStringLiteral("channel-2");
}

void TestRealtimePartition::rejectsChangedPointOwnershipAtomically()
{
    QFETCH(QString, field);
    QFETCH(QString, replacement);
    PointPartitionStore store;
    const auto base = snapshot();
    QVERIFY(store.installSnapshot(base));
    const auto previous = store.readSnapshot();
    auto invalid = batchFor(base, 42);
    invalid.updates[0].point.value = DoublePointState::Off;
    auto changed = invalid.updates[0];
    changed.sequence = 43;
    if (field == QStringLiteral("point")) changed.point.pointId = replacement;
    if (field == QStringLiteral("binding")) changed.point.bindingId = replacement;
    if (field == QStringLiteral("channel")) changed.point.channelId = replacement;
    invalid.updates.push_back(std::move(changed));
    QVERIFY(!store.applyUpdates(std::move(invalid)));
    QVERIFY(store.readSnapshot() == previous);
    QCOMPARE(previous->nextSequence, quint64{42});
    QCOMPARE(std::get<DoublePointState>(previous->points.value(QStringLiteral("point-1")).value),
             DoublePointState::On);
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
