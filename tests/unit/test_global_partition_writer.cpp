#include "powercommscada/realtime/GlobalPartitionWriterPool.h"

#include <QTest>

using namespace powercommscada::realtime;
using namespace PowerComm::ForwardWire;
namespace {
RuntimePartitionPlan makePlan(QString revision, QString node, int channels, QString project = "project")
{
    QVector<RuntimePartitionInput> inputs;
    for (int i = 0; i < channels; ++i)
        inputs.append({QString("p%1").arg(i), QString("b%1").arg(i), QString("c%1").arg(i)});
    return *buildRuntimePartitionPlan(std::move(project), std::move(revision), std::move(node), 1, std::move(inputs));
}
PointPartitionSnapshot makeSnapshot(const RuntimePartitionPlan &plan, int index, quint64 epoch = 1)
{
    PointPartitionSnapshot s;
    s.identity = {plan.projectId, plan.nodeId, "instance", plan.revisionId, "stream"};
    s.snapshotId = "snapshot"; s.sessionEpoch = epoch; s.nextSequence = 1;
    for (const auto &input : plan.partitions[index].points) {
        PointState p;
        p.pointId = input.pointId; p.bindingId = input.bindingId; p.channelId = input.channelId;
        p.sourceGeneration = 1; p.value = qint64(0);
        p.quality = {Validity::Good, Freshness::Fresh, false, false, std::nullopt};
        p.receivedTime = {100, 0};
        s.points.insert(p.pointId, p); s.sourceGenerations.insert(p.bindingId, 1);
    }
    return s;
}
PointPartitionBatch update(const PointPartitionSnapshot &s, quint64 sequence)
{
    PointPartitionBatch b{s.identity, s.sessionEpoch, {}};
    auto p = s.points.constBegin().value(); p.value = qint64(sequence);
    b.updates.append({sequence, p}); return b;
}
}
class GlobalPartitionWriterTest : public QObject {
    Q_OBJECT
private slots:
    void extendedSnapshotUsesTrustedRoute()
    {
        const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_EXTENDED_POINTS")==100000?100000:10000;
        QVector<RuntimePartitionInput> inputs;
        for(int i=0;i<count;++i)inputs.append({QString("p-%1").arg(i,6,10,QChar('0')),QString("b-%1").arg(i),"channel"});
        const auto plan=buildRuntimePartitionPlan("project","revision","node",1,std::move(inputs),nullptr,nullptr,100000);
        QVERIFY(plan);auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",1));
        GlobalPartitionWriterBudget budget;if(count==100000){budget.perNode.partitionBytes=128*1024*1024;budget.perNode.nodeBytes=256*1024*1024;}
        GlobalPartitionWriterPool pool(budget);PartitionWriterRoute route{"project","revision","node",1};QVERIFY(pool.installRoute(route,store));
        const auto cursor=*store->cursor(plan->partitions.first().partitionId);const auto snap=makeSnapshot(*plan,0);
        QVERIFY(pool.submitSnapshot(route,cursor,snap));QTRY_COMPARE_WITH_TIMEOUT(pool.status().completed,1,10000);
        const auto result=pool.takeResults();QCOMPARE(result.size(),1);QVERIFY2(result.first().write.applied,qPrintable(result.first().write.error));
        QVERIFY(pool.submitSynchronizationProof(route,cursor,{snap.identity.streamId,snap.snapshotId,1}));
        QTRY_COMPARE_WITH_TIMEOUT(pool.status().completed,1,10000);QVERIFY(pool.takeResults().first().write.applied);
        QVERIFY(store->captureReadiness().allReady());
    }
    void isolatedOverflowRetainsCompletionCredit()
    {
        const auto pa = makePlan("rev-a", "node-a", 2), pb = makePlan("rev-b", "node-b", 1);
        auto a = std::make_shared<PartitionedPointStore>(pa), b = std::make_shared<PartitionedPointStore>(pb);
        QVERIFY(a->openSession("instance", 1)); QVERIFY(b->openSession("instance", 1));
        GlobalPartitionWriterBudget budget; budget.perNode.partitionTasks = 1;
        GlobalPartitionWriterPool pool(budget); QVERIFY(pool.valid());
        const PartitionWriterRoute ra{"project", "rev-a", "node-a", 1}, rb{"project", "rev-b", "node-b", 1};
        QVERIFY(pool.installRoute(ra, a)); QVERIFY(pool.installRoute(rb, b));
        const auto ca = *a->cursor(pa.partitions[0].partitionId), cb = *a->cursor(pa.partitions[1].partitionId);
        const auto cc = *b->cursor(pb.partitions[0].partitionId);
        const auto sa = makeSnapshot(pa, 0), sb = makeSnapshot(pa, 1), sc = makeSnapshot(pb, 0);
        QVERIFY(pool.submitSnapshot(ra, ca, sa)); QVERIFY(pool.submitSnapshot(ra, cb, sb)); QVERIFY(pool.submitSnapshot(rb, cc, sc));
        QTRY_COMPARE(pool.status().completed, 3);
        for (const auto &r : pool.takeResults()) QVERIFY(r.write.applied);
        QVERIFY(pool.submitSynchronizationProof(ra, ca, {sa.identity.streamId, sa.snapshotId, 1}));
        QVERIFY(pool.submitSynchronizationProof(ra, cb, {sb.identity.streamId, sb.snapshotId, 1}));
        QVERIFY(pool.submitSynchronizationProof(rb, cc, {sc.identity.streamId, sc.snapshotId, 1}));
        QTRY_COMPARE(pool.status().completed, 3);
        QCOMPARE(pool.nodeStatus(u"node-a").tasks, 2);
        QVERIFY(!pool.submitBatch(ra, ca, update(sa, 1)));
        QCOMPARE(a->status().stale, 1); QCOMPARE(a->status().current, 1); QCOMPARE(b->status().current, 1);
        QCOMPARE(pool.nodeStatus(u"node-a").rejected, quint64(1));
        QCOMPARE(pool.nodeStatus(u"node-b").rejected, quint64(0));
        for (const auto &r : pool.takeResults()) QVERIFY(r.write.applied);
        QCOMPARE(pool.status().bytes, 0);
        QVERIFY(pool.submitBatch(ra, cb, update(sb, 1))); QVERIFY(pool.submitBatch(rb, cc, update(sc, 1)));
        QTRY_COMPARE(pool.status().completed, 2);
        for (const auto &r : pool.takeResults()) QVERIFY(r.write.applied);
    }
    void samePartitionOrderAndRouteFence()
    {
        const auto plan = makePlan("revision", "node", 1);
        auto old = std::make_shared<PartitionedPointStore>(plan);
        QVERIFY(old->openSession("instance", 1));
        GlobalPartitionWriterPool pool;
        PartitionWriterRoute route{"project", "revision", "node", 7};
        QVERIFY(pool.installRoute(route, old));
        const auto cursor = *old->cursor(plan.partitions.first().partitionId);
        const auto snap = makeSnapshot(plan, 0);
        QVERIFY(pool.submitSnapshot(route, cursor, snap));
        for (quint64 seq = 1; seq <= 6; ++seq) QVERIFY(pool.submitBatch(route, cursor, update(snap, seq)));
        QVERIFY(pool.submitSynchronizationProof(route, cursor, {snap.identity.streamId, snap.snapshotId, 7}));
        QTRY_COMPARE(pool.status().completed, 8);
        const auto results = pool.takeResults();
        for (int i = 0; i < results.size(); ++i) {
            QVERIFY(results[i].write.applied);
            QCOMPARE(results[i].write.ticket, quint64(i + 1));
            QCOMPARE(results[i].route.version, quint64(7));
        }
        const auto read = old->read({plan.partitions.first().points.first().pointId}); QVERIFY(read);
        QCOMPARE(std::get<qint64>(read->points.first().value->value), qint64(6));
        auto replacement = std::make_shared<PartitionedPointStore>(plan);
        QVERIFY(replacement->openSession("instance", 2));
        auto newer = route; newer.version = 8;
        QVERIFY(pool.installRoute(newer, replacement));
        QCOMPARE(old->status().stale, 1);
        QVERIFY(!pool.submitBatch(route, cursor, update(snap, 7)));
        QVERIFY(!pool.installRoute(route, old));
        const auto current = *replacement->cursor(plan.partitions.first().partitionId);
        QVERIFY(pool.submitSnapshot(newer, current, makeSnapshot(plan, 0, 2)));
        QTRY_COMPARE(pool.status().completed, 1);
        const auto completion = pool.takeResults().first(); QVERIFY(completion.write.applied);
        QCOMPARE(completion.route.version, quint64(8));
        QVERIFY(pool.removeRoute(newer)); QVERIFY(!pool.installRoute(newer, replacement));
        QVERIFY(!pool.submitBatch(newer, current, update(makeSnapshot(plan, 0, 2), 1)));
    }
    void nodeBudgetIncludesDifferentProjectsAndRevisions()
    {
        const auto p1 = makePlan("rev-1", "node", 2), p2 = makePlan("rev-2", "node", 1, "other-project");
        auto a = std::make_shared<PartitionedPointStore>(p1), b = std::make_shared<PartitionedPointStore>(p2);
        QVERIFY(a->openSession("instance", 1)); QVERIFY(b->openSession("instance", 1));
        GlobalPartitionWriterBudget budget; budget.perNode.partitionTasks = 1; budget.perNode.nodeTasks = 2;
        GlobalPartitionWriterPool pool(budget);
        PartitionWriterRoute ra{"project", "rev-1", "node", 1}, rb{"other-project", "rev-2", "node", 1};
        QVERIFY(pool.installRoute(ra, a)); QVERIFY(pool.installRoute(rb, b));
        for (int i = 0; i < 2; ++i) {
            const auto c = *a->cursor(p1.partitions[i].partitionId);
            QVERIFY(pool.submitSnapshot(ra, c, makeSnapshot(p1, i)));
        }
        QTRY_COMPARE(pool.status().completed, 2);
        for (const auto &r : pool.takeResults()) QVERIFY(r.write.applied);
        for (int i = 0; i < 2; ++i) {
            const auto snap = makeSnapshot(p1, i);
            QVERIFY(pool.submitSynchronizationProof(ra, *a->cursor(p1.partitions[i].partitionId),
                {snap.identity.streamId, snap.snapshotId, 1}));
        }
        QTRY_COMPARE(pool.status().completed, 2);
        const auto c = *b->cursor(p2.partitions[0].partitionId);
        QVERIFY(!pool.submitSnapshot(rb, c, makeSnapshot(p2, 0)));
        QCOMPARE(pool.nodeStatus(u"node").tasks, 2);
        QCOMPARE(a->status().current, 2);
        pool.takeResults();
        QVERIFY(pool.submitSnapshot(rb, *b->cursor(c.partitionId), makeSnapshot(p2, 0)));
        QTRY_COMPARE(pool.status().completed, 1);
        QVERIFY(pool.takeResults().first().write.applied);
    }
    void byteBudgetAndStaleCompletion()
    {
        const auto plan = makePlan("revision", "node", 1);
        auto old = std::make_shared<PartitionedPointStore>(plan);
        QVERIFY(old->openSession("instance", 1));
        GlobalPartitionWriterBudget tiny;
        tiny.perNode.partitionBytes = 1024;
        tiny.perNode.nodeBytes = 1024;
        tiny.globalBytes = 1024;
        GlobalPartitionWriterPool limited(tiny); QVERIFY(limited.valid());
        PartitionWriterRoute route{"project", "revision", "node", 1};
        QVERIFY(limited.installRoute(route, old));
        const auto cursor = *old->cursor(plan.partitions.first().partitionId);
        QVERIFY(!limited.submitSnapshot(route, cursor, makeSnapshot(plan, 0)));
        QCOMPARE(limited.status().rejected, quint64(1));
        QCOMPARE(limited.status().tasks, 0);
        limited.stop();

        // An invalid sender-controlled map key is still resident payload and
        // must be charged even before ownership validation rejects it.
        auto largeKeyStore = std::make_shared<PartitionedPointStore>(plan);
        QVERIFY(largeKeyStore->openSession("instance", 1));
        GlobalPartitionWriterBudget keyBudget;
        keyBudget.perNode.partitionBytes = 1024 * 1024;
        keyBudget.perNode.nodeBytes = 1024 * 1024;
        keyBudget.globalBytes = 1024 * 1024;
        GlobalPartitionWriterPool keyPool(keyBudget); QVERIFY(keyPool.installRoute(route, largeKeyStore));
        auto oversizedKey = makeSnapshot(plan, 0);
        const auto point = oversizedKey.points.constBegin().value();
        oversizedKey.points.clear(); oversizedKey.points.insert(QString(600000, QChar('x')), point);
        QVERIFY(!keyPool.submitSnapshot(route, *largeKeyStore->cursor(plan.partitions.first().partitionId), oversizedKey));
        QCOMPARE(keyPool.status().rejected, quint64(1));
        QCOMPARE(keyPool.status().tasks, 0);
        keyPool.stop();

        old = std::make_shared<PartitionedPointStore>(plan);
        QVERIFY(old->openSession("instance", 1));
        GlobalPartitionWriterPool pool; QVERIFY(pool.installRoute(route, old));
        QVERIFY(pool.submitSnapshot(route, *old->cursor(plan.partitions.first().partitionId), makeSnapshot(plan, 0)));
        QTRY_COMPARE(pool.status().completed, 1);
        auto replacement = std::make_shared<PartitionedPointStore>(plan);
        QVERIFY(replacement->openSession("instance", 2));
        auto newer = route; newer.version = 2;
        QVERIFY(pool.installRoute(newer, replacement));
        // Even a successful result from the old route carries its old version;
        // the outstation caller can reject it before producing any ACK.
        const auto late = pool.takeResults().first();
        QVERIFY(late.write.applied); QCOMPARE(late.route.version, quint64(1));
        QCOMPARE(replacement->status().missing, 1);
        QVERIFY(pool.submitSnapshot(newer, *replacement->cursor(plan.partitions.first().partitionId), makeSnapshot(plan, 0, 2)));
        QTRY_COMPARE(pool.status().completed, 1);
        QVERIFY(pool.takeResults().first().write.applied);
    }
};
QTEST_GUILESS_MAIN(GlobalPartitionWriterTest)
#include "test_global_partition_writer.moc"
