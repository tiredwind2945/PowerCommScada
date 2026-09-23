#include "powercommscada/integration/forward/PointBatchSequenceGate.h"

#include <QTest>

#include <limits>

using namespace powercommscada::integration::forward_;

namespace {

PointStreamIdentity stream(QString id = QStringLiteral("stream-1"))
{
    return {QStringLiteral("project-1"), QStringLiteral("node-1"),
            QStringLiteral("instance-1"), QStringLiteral("revision-1"), id};
}

PointUpdateBatch batch(quint64 first, quint64 last,
                       quint64 generation = 3,
                       QString bindingId = QStringLiteral("binding-1"))
{
    PointUpdateBatch result;
    const auto identity = stream();
    result.projectId = identity.projectId;
    result.nodeId = identity.nodeId;
    result.instanceId = identity.instanceId;
    result.configRevision = identity.configRevision;
    result.streamId = identity.streamId;
    for (quint64 sequence = first; sequence <= last; ++sequence) {
        PointUpdate update;
        update.pointId = QStringLiteral("point-1");
        update.bindingId = bindingId;
        update.channelId = QStringLiteral("channel-1");
        update.sourceGeneration = generation;
        update.sequence = sequence;
        result.updates.push_back(std::move(update));
        if (sequence == std::numeric_limits<quint64>::max()) break;
    }
    return result;
}

}  // namespace

class TestForwardSequenceGate : public QObject
{
    Q_OBJECT

private slots:
    void requiresTrustedSnapshotAndExactContext();
    void acceptsContiguousBatchesAndDropsDuplicates();
    void gapAndOldGenerationRequireResyncWithoutAdvancing();
    void boundsSourcesAndHandlesSequenceExhaustion();
};

void TestForwardSequenceGate::requiresTrustedSnapshotAndExactContext()
{
    PointBatchSequenceGate gate;
    QCOMPARE(gate.inspect(batch(11, 11)), PointBatchGateOutcome::AwaitingSnapshot);
    QVERIFY(!gate.establishFromSnapshot(stream(QStringLiteral("bad id")), 11, {}));
    QVERIFY(gate.establishFromSnapshot(stream(), 11,
                                       {{QStringLiteral("binding-1"), 3}}));
    auto wrong = batch(11, 11);
    wrong.configRevision = QStringLiteral("revision-2");
    QCOMPARE(gate.inspect(wrong), PointBatchGateOutcome::ContextMismatch);
    QCOMPARE(gate.nextSequence(), quint64{11});
    QVERIFY(!gate.isAwaitingResync());
    QCOMPARE(gate.inspect(batch(11, 11)), PointBatchGateOutcome::Accepted);
}

void TestForwardSequenceGate::acceptsContiguousBatchesAndDropsDuplicates()
{
    PointBatchSequenceGate gate;
    QVERIFY(gate.establishFromSnapshot(stream(), 18,
                                       {{QStringLiteral("binding-1"), 3}}));
    QCOMPARE(gate.inspect(batch(18, 19)), PointBatchGateOutcome::Accepted);
    QCOMPARE(gate.nextSequence(), quint64{20});
    QCOMPARE(gate.inspect(batch(18, 19)), PointBatchGateOutcome::Duplicate);
    QCOMPARE(gate.inspect(batch(20, 20, 4)), PointBatchGateOutcome::Accepted);
    QCOMPARE(gate.nextSequence(), quint64{21});
    QVERIFY(!gate.isAwaitingResync());
}

void TestForwardSequenceGate::gapAndOldGenerationRequireResyncWithoutAdvancing()
{
    PointBatchSequenceGate gate;
    QVERIFY(gate.establishFromSnapshot(stream(), 20,
                                       {{QStringLiteral("binding-1"), 3}}));
    QCOMPARE(gate.inspect(batch(22, 22)), PointBatchGateOutcome::ResyncRequired);
    QCOMPARE(gate.nextSequence(), quint64{20});
    QCOMPARE(gate.inspect(batch(20, 20)), PointBatchGateOutcome::ResyncRequired);

    QVERIFY(gate.establishFromSnapshot(stream(QStringLiteral("stream-2")), 30,
                                       {{QStringLiteral("binding-1"), 4}}));
    auto internalGap = batch(30, 31, 4);
    internalGap.streamId = QStringLiteral("stream-2");
    internalGap.updates[1].sequence = 32;
    QCOMPARE(gate.inspect(internalGap), PointBatchGateOutcome::ResyncRequired);
    QCOMPARE(gate.nextSequence(), quint64{30});

    QVERIFY(gate.establishFromSnapshot(stream(QStringLiteral("stream-2")), 30,
                                       {{QStringLiteral("binding-1"), 4}}));
    auto oldGeneration = batch(30, 31, 3);
    oldGeneration.streamId = QStringLiteral("stream-2");
    QCOMPARE(gate.inspect(oldGeneration), PointBatchGateOutcome::ResyncRequired);
    QCOMPARE(gate.nextSequence(), quint64{30});
    QVERIFY(gate.isAwaitingResync());
}

void TestForwardSequenceGate::boundsSourcesAndHandlesSequenceExhaustion()
{
    PointBatchSequenceGate gate;
    QHash<QString, quint64> generations;
    for (qsizetype index = 0;
         index < PointBatchSequenceGate::MaximumSourceBindings; ++index) {
        generations.insert(QStringLiteral("binding-%1").arg(index), 1);
    }
    QVERIFY(gate.establishFromSnapshot(stream(), 1, generations));
    QCOMPARE(gate.inspect(batch(1, 1, 1, QStringLiteral("new-binding"))),
             PointBatchGateOutcome::CapacityExceeded);
    QCOMPARE(gate.nextSequence(), quint64{1});
    QVERIFY(gate.isAwaitingResync());

    gate.clear();
    generations.remove(QStringLiteral("binding-0"));
    QVERIFY(gate.establishFromSnapshot(stream(), 1, generations));
    auto fillsLastSlot = batch(1, 2, 1);
    fillsLastSlot.updates[0].bindingId = QStringLiteral("binding-1");
    fillsLastSlot.updates[1].bindingId = QStringLiteral("new-binding");
    QCOMPARE(gate.inspect(fillsLastSlot), PointBatchGateOutcome::Accepted);
    QCOMPARE(gate.nextSequence(), quint64{3});

    gate.clear();
    constexpr quint64 maximum = std::numeric_limits<quint64>::max();
    QVERIFY(gate.establishFromSnapshot(stream(), maximum, {}));
    QCOMPARE(gate.inspect(batch(maximum, maximum)),
             PointBatchGateOutcome::Accepted);
    QCOMPARE(gate.inspect(batch(maximum, maximum)),
             PointBatchGateOutcome::Duplicate);
}

QTEST_GUILESS_MAIN(TestForwardSequenceGate)
#include "test_forward_sequence_gate.moc"
