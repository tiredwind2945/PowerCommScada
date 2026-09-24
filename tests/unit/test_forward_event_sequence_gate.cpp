#include "powercommscada/integration/forward/EventBatchSequenceGate.h"

#include <QTest>

#include <limits>

using namespace powercommscada::integration::forward_;

namespace {

PointStreamIdentity identity(QString streamId = QStringLiteral("events-1"))
{
    return {QStringLiteral("project-1"), QStringLiteral("node-1"),
            QStringLiteral("instance-1"), QStringLiteral("revision-1"),
            streamId};
}

ForwardEvent sampleEvent(quint64 sequence, quint64 generation = 3,
                   QString bindingId = QStringLiteral("binding-1"))
{
    ForwardEvent result;
    result.eventId = QStringLiteral("event-%1").arg(sequence);
    result.kind = ForwardEventKind::PointTransition;
    result.pointId = QStringLiteral("point-1");
    result.bindingId = std::move(bindingId);
    result.channelId = QStringLiteral("channel-1");
    result.sourceGeneration = generation;
    result.sequence = sequence;
    result.effectiveConfigRevision = QStringLiteral("revision-1");
    result.origin = EventOrigin::Live;
    result.value = true;
    return result;
}

EventBatch batch(std::initializer_list<ForwardEvent> events)
{
    EventBatch result;
    const auto source = identity();
    result.projectId = source.projectId;
    result.nodeId = source.nodeId;
    result.instanceId = source.instanceId;
    result.configRevision = source.configRevision;
    result.streamId = source.streamId;
    result.events = QVector<ForwardEvent>(events);
    return result;
}

EventSequenceCheckpoint checkpoint(quint64 nextSequence = 20)
{
    EventSequenceCheckpoint result;
    result.identity = identity();
    result.nextSequence = nextSequence;
    result.sourceGenerations = {{QStringLiteral("b:binding-1"), 3}};
    return result;
}

}  // namespace

class TestForwardEventSequenceGate : public QObject
{
    Q_OBJECT

private slots:
    void requiresTrustedCheckpointAndExactContext();
    void proposesContiguousProgressWithoutCommittingIt();
    void isolatesReplayOldSourceAndOldConfig();
    void preservesHistoricalCandidatesAndLocksGaps();
    void boundsSourcesAndHandlesSequenceExhaustion();
};

void TestForwardEventSequenceGate::requiresTrustedCheckpointAndExactContext()
{
    auto seed = checkpoint();
    seed.identity.projectId = QStringLiteral("bad id");
    auto decision = EventBatchSequenceGate::inspect(
        seed, batch({sampleEvent(20)}), EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::InvalidCheckpoint);
    seed = checkpoint();
    auto wrong = batch({sampleEvent(20)});
    wrong.configRevision = QStringLiteral("revision-2");
    decision = EventBatchSequenceGate::inspect(
        seed, wrong, EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::ContextMismatch);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{20});
    QVERIFY(!decision.proposedCheckpoint.gapLocked);
}

void TestForwardEventSequenceGate::proposesContiguousProgressWithoutCommittingIt()
{
    const auto seed = checkpoint();
    const auto first = batch({sampleEvent(20), sampleEvent(21)});
    auto decision = EventBatchSequenceGate::inspect(
        seed, first, EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::AcceptedCandidate);
    QCOMPARE(seed.nextSequence, quint64{20});
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{22});
    QCOMPARE(decision.historicalOnly,
             QVector<bool>({false, false}));

    const auto repeatedBeforeCommit = EventBatchSequenceGate::inspect(
        seed, first, EventReceivePhase::Live);
    QCOMPARE(repeatedBeforeCommit.outcome,
             EventBatchGateOutcome::AcceptedCandidate);
    decision = EventBatchSequenceGate::inspect(
        decision.proposedCheckpoint, batch({sampleEvent(22, 4)}),
        EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::AcceptedCandidate);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{23});
    QCOMPARE(decision.proposedCheckpoint.sourceGenerations.value(
                 QStringLiteral("b:binding-1")), quint64{4});
}

void TestForwardEventSequenceGate::isolatesReplayOldSourceAndOldConfig()
{
    auto replay = sampleEvent(21);
    replay.origin = EventOrigin::Replay;
    auto oldSource = sampleEvent(22, 2);
    auto oldConfig = sampleEvent(23);
    oldConfig.effectiveConfigRevision = QStringLiteral("revision-old");
    auto decision = EventBatchSequenceGate::inspect(
        checkpoint(), batch({sampleEvent(20), replay, oldSource, oldConfig}),
        EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::AcceptedCandidate);
    QCOMPARE(decision.historicalOnly,
             QVector<bool>({false, true, true, true}));
    QCOMPARE(decision.proposedCheckpoint.sourceGenerations.value(
                 QStringLiteral("b:binding-1")), quint64{3});

    decision = EventBatchSequenceGate::inspect(
        checkpoint(), batch({sampleEvent(20)}), EventReceivePhase::Recovering);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::AcceptedCandidate);
    QCOMPARE(decision.historicalOnly, QVector<bool>({true}));
}

void TestForwardEventSequenceGate::preservesHistoricalCandidatesAndLocksGaps()
{
    const auto seed = checkpoint();
    auto decision = EventBatchSequenceGate::inspect(
        seed, batch({sampleEvent(18), sampleEvent(19)}), EventReceivePhase::Live);
    QCOMPARE(decision.outcome,
             EventBatchGateOutcome::HistoricalLookupRequired);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{20});
    QVERIFY(!decision.proposedCheckpoint.gapLocked);

    decision = EventBatchSequenceGate::inspect(
        seed, batch({sampleEvent(19), sampleEvent(20)}), EventReceivePhase::Live);
    QCOMPARE(decision.outcome,
             EventBatchGateOutcome::HistoricalLookupRequired);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{20});

    decision = EventBatchSequenceGate::inspect(
        seed, batch({sampleEvent(22)}), EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::ResyncRequired);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{20});
    QVERIFY(decision.proposedCheckpoint.gapLocked);
    QCOMPARE(EventBatchSequenceGate::inspect(
                 decision.proposedCheckpoint, batch({sampleEvent(20)}),
                 EventReceivePhase::Live).outcome,
             EventBatchGateOutcome::ResyncRequired);

    decision = EventBatchSequenceGate::inspect(
        seed, batch({sampleEvent(20), sampleEvent(22)}), EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::ResyncRequired);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{20});
    QVERIFY(decision.historicalOnly.isEmpty());
}

void TestForwardEventSequenceGate::boundsSourcesAndHandlesSequenceExhaustion()
{
    auto seed = checkpoint(1);
    seed.sourceGenerations.clear();
    for (qsizetype index = 0;
         index < EventBatchSequenceGate::MaximumSourceKeys; ++index) {
        seed.sourceGenerations.insert(
            QStringLiteral("b:binding-%1").arg(index), 1);
    }
    auto decision = EventBatchSequenceGate::inspect(
        seed, batch({sampleEvent(1, 1, QStringLiteral("new-binding"))}),
        EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::CapacityExceeded);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, quint64{1});
    QVERIFY(decision.proposedCheckpoint.gapLocked);

    constexpr quint64 maximum = std::numeric_limits<quint64>::max();
    seed = checkpoint(maximum);
    decision = EventBatchSequenceGate::inspect(
        seed, batch({sampleEvent(maximum)}), EventReceivePhase::Live);
    QCOMPARE(decision.outcome, EventBatchGateOutcome::AcceptedCandidate);
    QVERIFY(decision.proposedCheckpoint.sequenceExhausted);
    QCOMPARE(decision.proposedCheckpoint.nextSequence, maximum);
    QCOMPARE(EventBatchSequenceGate::inspect(
                 decision.proposedCheckpoint, batch({sampleEvent(maximum)}),
                 EventReceivePhase::Live).outcome,
             EventBatchGateOutcome::HistoricalLookupRequired);
}

QTEST_GUILESS_MAIN(TestForwardEventSequenceGate)
#include "test_forward_event_sequence_gate.moc"
