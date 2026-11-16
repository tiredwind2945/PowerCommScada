#include "powercommscada/realtime/PartitionedPointStore.h"
#include "powercommscada/realtime/PartitionWriterPool.h"
#include <QTest>
#include <atomic>
#include <algorithm>
#include <thread>

using namespace powercommscada::realtime;
using namespace PowerComm::ForwardWire;
namespace {
RuntimePartitionPlan plan(int count = 100000, int channels = 80)
{
    QVector<RuntimePartitionInput> points;
    for (int i = 0; i < count; ++i)
        points.append({QString("p-%1").arg(i, 6, 10, QChar('0')), QString("b-%1").arg(i), QString("c-%1").arg(i % channels)});
    return *buildRuntimePartitionPlan("project", "revision", "node", 1, std::move(points));
}
PointPartitionSnapshot snapshot(const RuntimePartition &partition, QString stream = "stream", quint64 epoch = 1)
{
    PointPartitionSnapshot result;
    result.identity = {"project", "node", "instance", "revision", stream};
    result.snapshotId = "snapshot"; result.sessionEpoch = epoch; result.nextSequence = 1;
    for (const auto &input : partition.points) {
        PointState point;
        point.pointId = input.pointId; point.bindingId = input.bindingId; point.channelId = input.channelId;
        point.sourceGeneration = 1; point.value = qint64(0);
        point.quality = {Validity::Good, Freshness::Fresh, false, false, std::nullopt};
        point.receivedTime = {100, 0};
        result.points.insert(point.pointId, point);
        result.sourceGenerations.insert(point.bindingId, 1);
    }
    return result;
}
PointPartitionBatch update(const PointPartitionSnapshot &base, quint64 sequence)
{
    PointPartitionBatch result{base.identity, base.sessionEpoch, {}};
    auto point = base.points.constBegin().value(); point.value = qint64(sequence);
    result.updates.append({sequence, point}); return result;
}
bool installReady(PartitionedPointStore &store, const RuntimePartitionCursor &cursor, const PointPartitionSnapshot &snap)
{
    return store.installSnapshot(cursor, snap)
        && store.completeSynchronization(cursor, {snap.identity.streamId, snap.snapshotId, snap.nextSequence});
}
}
class PartitionedPointStoreTest : public QObject {
    Q_OBJECT
private slots:
    void inputChannelsComeFromPublishedPlan()
    {
        const auto definition=plan(8,2);PartitionedPointStore store(definition);
        QVERIFY(store.valid());QCOMPARE(store.inputChannelIds(),(QSet<QString>{"c-0","c-1"}));
    }
    void extendedSnapshotPassesWriterWithVersionedPlan()
    {
        const int requested=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_EXTENDED_POINTS");
        const int count=requested==200000?200000:requested==100000?100000:10000;
        QVector<RuntimePartitionInput> inputs;
        for(int i=0;i<count;++i)inputs.append({QString("p-%1").arg(i,6,10,QChar('0')),QString("b-%1").arg(i),"c-0"});
        const auto definition=buildRuntimePartitionPlan("project","revision","node",1,std::move(inputs),nullptr,nullptr,200000);
        QVERIFY(definition);QCOMPARE(definition->partitions.size(),1);
        auto store=std::make_shared<PartitionedPointStore>(*definition);QVERIFY(store->valid());QVERIFY(store->openSession("instance",1));
        const auto cursor=*store->cursor(definition->partitions.first().partitionId);
        auto snap=snapshot(definition->partitions.first());PartitionWriterBudget budget;
        if(count>=100000){budget.partitionBytes=128*1024*1024;budget.nodeBytes=256*1024*1024;}
        PartitionWriterPool pool(store,budget);QVERIFY(pool.valid());
        QVERIFY(pool.submitSnapshot(cursor,snap));QTRY_COMPARE_WITH_TIMEOUT(pool.status().completed,1,10000);
        const auto results=pool.takeResults();QCOMPARE(results.size(),1);QVERIFY2(results.first().applied,qPrintable(results.first().error));
        QVERIFY(pool.submitSynchronizationProof(cursor,{snap.identity.streamId,snap.snapshotId,snap.nextSequence}));
        QTRY_COMPARE_WITH_TIMEOUT(pool.status().completed,1,10000);QVERIFY(pool.takeResults().first().applied);
        QVERIFY(store->captureReadiness().allReady());
    }
    void readsMoreThan4096PointsAcrossPartitions()
    {
        const auto definition=plan(5000,2);PartitionedPointStore store(definition);
        QVERIFY(store.openSession("instance",1));
        QVector<QString> ids;
        for(const auto &partition:definition.partitions){
            QVERIFY(installReady(store,*store.cursor(partition.partitionId),snapshot(partition)));
            for(const auto &point:partition.points)ids.append(point.pointId);
        }
        const auto result=store.read(ids,5000,false);
        QVERIFY(result);QCOMPARE(result->points.size(),5000);
        for(const auto &point:result->points)QVERIFY(point.value.has_value());
        QVERIFY(!store.read(ids,4999,false));
    }
    void readinessProofFencesPlanSessionAndPartitionChanges()
    {
        const auto definition=plan(8,2);PartitionedPointStore store(definition);
        auto proof=store.captureReadiness();QVERIFY(!proof.allReady());QCOMPARE(proof.missing,qsizetype(2));
        QVERIFY(store.openSession("instance",1));
        const auto a=*store.cursor(definition.partitions[0].partitionId);
        const auto b=*store.cursor(definition.partitions[1].partitionId);
        const auto sa=snapshot(definition.partitions[0]),sb=snapshot(definition.partitions[1]);
        QVERIFY(installReady(store,a,sa));QVERIFY(store.installSnapshot(b,sb));
        proof=store.captureReadiness();QVERIFY(!proof.allReady());QCOMPARE(proof.current,qsizetype(1));QCOMPARE(proof.stale,qsizetype(1));
        QVERIFY(!store.validateReadiness(proof));
        QVERIFY(store.completeSynchronization(b,{sb.identity.streamId,sb.snapshotId,1}));
        proof=store.captureReadiness();QVERIFY(proof.allReady());QCOMPARE(proof.partitions.size(),qsizetype(2));
        QVERIFY(store.validateReadiness(proof));
        QVERIFY(store.apply(a,update(sa,1)));QVERIFY(store.validateReadiness(proof)); // newer continuous data is still ready
        auto tampered=proof;tampered.planSha256[0]='!';QVERIFY(!store.validateReadiness(tampered));
        tampered=proof;tampered.partitions[0].snapshotId="wrong";QVERIFY(!store.validateReadiness(tampered));
        tampered=proof;tampered.partitions.removeLast();QVERIFY(!store.validateReadiness(tampered));
        QVERIFY(store.resynchronize(a));QVERIFY(!store.validateReadiness(proof));
        auto degraded=store.captureReadiness();QCOMPARE(degraded.current,qsizetype(1));QCOMPARE(degraded.stale,qsizetype(1));
        QVERIFY(store.openSession("instance-new",2));QVERIFY(!store.validateReadiness(proof));
        QVERIFY(!store.captureReadiness().allReady());
        store.closeSession();QVERIFY(!store.captureReadiness().allReady());
    }
    void publishedSessionRecoversOnlyAfterFreshBarrier()
    {
        const auto definition=plan(8,2);PartitionedPointStore store(definition);
        QVERIFY(store.openSession("instance",1));
        for(const auto &part:definition.partitions)QVERIFY(installReady(store,*store.cursor(part.partitionId),snapshot(part)));
        const auto proof=store.captureReadiness();QVERIFY(store.validateSessionReadiness(proof));
        const auto old=proof.partitions.first().cursor;
        QVERIFY(store.resynchronize(old));QVERIFY(!store.validateSessionReadiness(proof));
        const auto fresh=*store.cursor(old.partitionId);
        const auto definitionPart=std::find_if(definition.partitions.begin(),definition.partitions.end(),[&](const auto &p){return p.partitionId==old.partitionId;});
        QVERIFY(definitionPart!=definition.partitions.end());
        const auto snap=snapshot(*definitionPart,"fresh-stream");
        QVERIFY(store.installSnapshot(fresh,snap));QVERIFY(!store.validateSessionReadiness(proof));
        QVERIFY(!store.completeSynchronization(old,{snap.identity.streamId,snap.snapshotId,1}));
        QVERIFY(store.completeSynchronization(fresh,{snap.identity.streamId,snap.snapshotId,1}));
        QVERIFY(!store.validateReadiness(proof));QVERIFY(store.validateSessionReadiness(proof));
        auto bad=proof;bad.partitions.first().cursor.incarnation=fresh.incarnation+1;QVERIFY(!store.validateSessionReadiness(bad));
        bad=proof;bad.planSha256[0]='!';QVERIFY(!store.validateSessionReadiness(bad));
        bad=proof;bad.partitions.first().expectedPoints++;QVERIFY(!store.validateSessionReadiness(bad));
        bad=proof;bad.partitions.removeLast();QVERIFY(!store.validateSessionReadiness(bad));
        bad=store.captureReadiness();bad.partitions.first().streamId="wrong";QVERIFY(!store.validateSessionReadiness(bad));
        bad=store.captureReadiness();bad.partitions.first().nextSequence++;QVERIFY(!store.validateSessionReadiness(bad));
        QVERIFY(store.openSession("instance",2));
        for(const auto &part:definition.partitions)QVERIFY(installReady(store,*store.cursor(part.partitionId),snapshot(part,"session-2",2)));
        QVERIFY(store.captureReadiness().allReady());QVERIFY(!store.validateSessionReadiness(proof));
        store.closeSession();QVERIFY(!store.validateSessionReadiness(proof));
    }
    void boundedWritersRetainCompletionCreditsAndIsolateOverflow()
    {
        const auto definition = plan(8, 2);
        auto store = std::make_shared<PartitionedPointStore>(definition);
        QVERIFY(store->openSession("instance", 1));
        PartitionWriterBudget budget; budget.partitionTasks = 1;
        PartitionWriterPool pool(store, budget); QVERIFY(pool.valid());
        const auto a = *store->cursor(definition.partitions[0].partitionId);
        const auto b = *store->cursor(definition.partitions[1].partitionId);
        const auto sa = snapshot(definition.partitions[0]), sb = snapshot(definition.partitions[1]);
        QVERIFY(pool.submitSnapshot(a, sa)); QVERIFY(pool.submitSnapshot(b, sb));
        QTRY_COMPARE(pool.status().completed, 2);
        for (const auto &result : pool.takeResults()) QVERIFY(result.applied);
        QVERIFY(pool.submitSynchronizationProof(a, {sa.identity.streamId, sa.snapshotId, 1}));
        QVERIFY(pool.submitSynchronizationProof(b, {sb.identity.streamId, sb.snapshotId, 1}));
        QTRY_COMPARE(pool.status().completed, 2);
        QCOMPARE(pool.status().tasks, 2);
        QVERIFY(pool.status().bytes > 0);
        // A completed task still consumes credits until its result is collected.
        QVERIFY(!pool.submitBatch(a, update(sa, 1)));
        QCOMPARE(store->status().stale, 1); QCOMPARE(store->status().current, 1);
        QCOMPARE(pool.status().rejected, quint64(1));
        const auto results = pool.takeResults(); QCOMPARE(results.size(), 2);
        for (const auto &result : results) QVERIFY(result.applied);
        QCOMPARE(pool.status().bytes, 0);
        QVERIFY(!pool.submitBatch(a, update(sa, 1))); // rejected cursor remains fenced
        QVERIFY(pool.submitBatch(b, update(sb, 1)));
        QTRY_COMPARE(pool.status().completed, 1);
        QVERIFY(pool.takeResults().first().applied);
        pool.stop(); QCOMPARE(store->status().stale, 2);
        QVERIFY(!pool.submitBatch(b, update(sb, 2)));
        QVERIFY(pool.takeResults().isEmpty());
    }
    void fullCapacityBoundedReadAndReadiness()
    {
        const auto definition = plan(); PartitionedPointStore store(definition);
        QVERIFY(store.valid()); QVERIFY(store.openSession("instance", 1));
        QCOMPARE(store.status().missing, 80);
        QStringList requested;
        for (const auto &partition : definition.partitions) {
            const auto cursor = store.cursor(partition.partitionId); QVERIFY(cursor);
            QVERIFY(installReady(store, *cursor, snapshot(partition)));
            requested.append(partition.points.first().pointId);
        }
        QCOMPARE(store.status().current, 80); QCOMPARE(store.status().points, 100000);
        const auto proof=store.captureReadiness();QVERIFY(proof.allReady());QCOMPARE(proof.partitions.size(),qsizetype(80));
        QVERIFY(store.validateReadiness(proof));
        const auto read = store.read(requested); QVERIFY(read); QCOMPARE(read->points.size(), 80);
        for (const auto &point : read->points) QVERIFY(point.value);
        QVERIFY(!store.read(requested, 32));
        requested.append("missing"); QVERIFY(!store.read(requested));
        store.closeSession(); QCOMPARE(store.status().stale, 80);
        QVERIFY(!store.openSession("instance", 1));
    }
    void conditionalSessionCloseRejectsStaleCallback()
    {
        const auto definition = plan(8, 2); PartitionedPointStore store(definition);
        QVERIFY(store.openSession("instance-old", 1));
        QVERIFY(!store.closeSessionIf(u"wrong", 1));
        QVERIFY(!store.closeSessionIf(u"instance-old", 2));
        QVERIFY(store.cursor(definition.partitions[0].partitionId));
        QVERIFY(store.openSession("instance-new", 2));
        QVERIFY(!store.closeSessionIf(u"instance-old", 1));
        QVERIFY(store.cursor(definition.partitions[0].partitionId));
        QVERIFY(store.closeSessionIf(u"instance-new", 2));
        QVERIFY(!store.cursor(definition.partitions[0].partitionId));
    }
    void partitionFailureAndSameSessionResync()
    {
        const auto definition = plan(8, 2); PartitionedPointStore store(definition);
        QVERIFY(store.openSession("instance", 1));
        const auto a = *store.cursor(definition.partitions[0].partitionId);
        const auto b = *store.cursor(definition.partitions[1].partitionId);
        const auto sa = snapshot(definition.partitions[0]), sb = snapshot(definition.partitions[1]);
        QVERIFY(installReady(store, a, sa)); QVERIFY(installReady(store, b, sb));
        const auto point = sa.points.constBegin().key();
        const auto old = store.read({point}); QVERIFY(old);
        QVERIFY(!store.apply(a, update(sa, 9)));
        QCOMPARE(store.status().stale, 1); QCOMPARE(store.status().current, 1);
        QVERIFY(store.apply(b, update(sb, 1)));
        QVERIFY(!store.installSnapshot(a, sa));
        const auto fresh = *store.cursor(a.partitionId); QVERIFY(fresh.incarnation > a.incarnation);
        QVERIFY(!store.installSnapshot(fresh, sa)); // same stream cannot restart
        QVERIFY(store.installSnapshot(fresh, snapshot(definition.partitions[0], "stream-2")));
        QCOMPARE(store.status().stale, 1);
        QVERIFY(store.completeSynchronization(fresh, {"stream-2", "snapshot", 1}));
        QCOMPARE(store.status().current, 2);
        QCOMPARE(std::get<qint64>(old->points.first().value->value), qint64(0));
        QVERIFY(!store.apply(a, update(sa, 1))); // late old-incarnation work
        QCOMPARE(store.status().current, 2);
    }
    void restoreIsStaleAndCorruptionIsLocal()
    {
        const auto definition = plan(8, 2); PartitionedPointStore original(definition);
        QVERIFY(original.openSession("instance", 1));
        for (const auto &partition : definition.partitions)
            QVERIFY(installReady(original, *original.cursor(partition.partitionId), snapshot(partition)));
        auto a = original.checkpoint(definition.partitions[0].partitionId);
        auto b = original.checkpoint(definition.partitions[1].partitionId); QVERIFY(a); QVERIFY(b);
        PartitionedPointStore restored(definition);
        QVERIFY(restored.restore(*a)); b->checkpoint.encodedSnapshot[0] = '!'; QVERIFY(!restored.restore(*b));
        QCOMPARE(restored.status().stale, 1); QCOMPARE(restored.status().missing, 1);
        QVERIFY(restored.openSession("instance", 2));
        QVERIFY(!restored.restore(*a));
        for (const auto &partition : definition.partitions)
            QVERIFY(restored.installSnapshot(*restored.cursor(partition.partitionId), snapshot(partition, "new-stream", 2)));
        QCOMPARE(restored.status().stale, 2);
        for (const auto &partition : definition.partitions)
            QVERIFY(restored.completeSynchronization(*restored.cursor(partition.partitionId), {"new-stream", "snapshot", 1}));
        QCOMPARE(restored.status().current, 2);
    }
    void recoveryNeedsAuthenticatedContinuousBarrier()
    {
        const auto definition = plan(8, 2);
        PartitionedPointStore original(definition);
        QVERIFY(original.openSession("instance", 1));
        for (const auto &partition : definition.partitions)
            QVERIFY(installReady(original, *original.cursor(partition.partitionId), snapshot(partition)));
        auto checkpoint = original.checkpoint(definition.partitions[0].partitionId); QVERIFY(checkpoint);
        PartitionedPointStore restored(definition); QVERIFY(restored.restore(*checkpoint));
        QVERIFY(restored.openSession("instance", 2));
        const auto &partition = definition.partitions[0];
        const auto cursor = *restored.cursor(partition.partitionId);
        const auto snap = snapshot(partition, "recovery-stream", 2);
        QVERIFY(restored.installSnapshot(cursor, snap));
        const auto pointId = snap.points.constBegin().key();
        const auto captured = restored.read({pointId}); QVERIFY(captured);
        QCOMPARE(captured->points.first().view.availability(), PartitionAvailability::Stale);
        QCOMPARE(captured->points.first().view.materializeSnapshot()->availability, PartitionAvailability::Stale);
        QVERIFY(!restored.checkpoint(partition.partitionId));
        QVERIFY(!restored.completeSynchronization(cursor, {"recovery-stream", "snapshot", 2}));
        QVERIFY(restored.apply(cursor, update(snap, 1)));
        QVERIFY(restored.apply(cursor, update(snap, 2)));
        QCOMPARE(restored.status().stale, 1);
        QVERIFY(!restored.completeSynchronization(cursor, {"wrong-stream", "snapshot", 3}));
        QVERIFY(!restored.completeSynchronization(cursor, {"recovery-stream", "wrong-snapshot", 3}));
        QVERIFY(!restored.completeSynchronization(cursor, {"recovery-stream", "snapshot", 2}));
        auto old = cursor; old.sessionEpoch = 1;
        QVERIFY(!restored.completeSynchronization(old, {"recovery-stream", "snapshot", 3}));
        QCOMPARE(restored.versionVector().first().availability, RuntimePartitionAvailability::Stale);
        QVERIFY(restored.completeSynchronization(cursor, {"recovery-stream", "snapshot", 3}));
        QCOMPARE(restored.status().current, 1);
        QCOMPARE(captured->points.first().view.availability(), PartitionAvailability::Stale);
        QCOMPARE(std::get<qint64>(restored.read({pointId})->points.first().value->value), qint64(2));
        QVERIFY(restored.checkpoint(partition.partitionId));
        QVERIFY(!restored.apply(cursor, update(snap, 7)));
        const auto next = *restored.cursor(partition.partitionId);
        QVERIFY(next.incarnation > cursor.incarnation);
        QVERIFY(restored.installSnapshot(next, snapshot(partition, "resync-stream", 2)));
        QVERIFY(!restored.completeSynchronization(cursor, {"resync-stream", "snapshot", 1}));
        QCOMPARE(restored.status().stale, 1);
        QVERIFY(restored.completeSynchronization(next, {"resync-stream", "snapshot", 1}));
        QCOMPARE(restored.status().current, 1);
    }
    void fourOwnersAndSessionFence()
    {
        const auto definition = plan(400, 4); PartitionedPointStore store(definition);
        QVERIFY(store.openSession("instance", 1));
        QVector<RuntimePartitionCursor> cursors;
        QVector<PointPartitionSnapshot> snapshots;
        for (const auto &partition : definition.partitions) {
            cursors.append(*store.cursor(partition.partitionId)); snapshots.append(snapshot(partition));
            QVERIFY(installReady(store, cursors.last(), snapshots.last()));
        }
        std::atomic<int> accepted{0}; std::vector<std::thread> writers;
        for (int i = 0; i < 4; ++i) writers.emplace_back([&, i] {
            for (quint64 seq = 1; seq <= 1000; ++seq)
                if (store.apply(cursors[i], update(snapshots[i], seq))) ++accepted;
        });
        for (auto &writer : writers) writer.join();
        QCOMPARE(accepted.load(), 4000); QCOMPARE(store.status().applied, quint64(4000));
        store.closeSession(); QVERIFY(store.openSession("instance", 2));
        for (int i = 0; i < 4; ++i) QVERIFY(!store.apply(cursors[i], update(snapshots[i], 1001)));
        QCOMPARE(store.status().stale, 4);
    }
    void resyncRetainsRootBudget()
    {
        const auto definition = plan(1, 1); PartitionedPointStore store(definition);
        QVERIFY(store.openSession("instance", 1));
        const auto &partition = definition.partitions.first();
        QList<PartitionedPointRead> retained;
        bool exhausted = false;
        for (int i = 0; i < 300; ++i) {
            const auto cursor = *store.cursor(partition.partitionId);
            if (!store.installSnapshot(cursor, snapshot(partition, QString("s-%1").arg(i)))) {
                exhausted = true; break;
            }
            retained.append(*store.read({partition.points.first().pointId}));
            QVERIFY(store.resynchronize(cursor));
        }
        QVERIFY(exhausted); QCOMPARE(store.status().stale, 1);
        retained.clear();
        QVERIFY(store.installSnapshot(*store.cursor(partition.partitionId), snapshot(partition, "last-stream")));
    }
};
QTEST_GUILESS_MAIN(PartitionedPointStoreTest)
#include "test_partitioned_point_store.moc"
