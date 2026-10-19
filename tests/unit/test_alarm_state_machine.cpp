#include "powercommscada/alarm/AlarmStateMachine.h"
#include "powercommscada/alarm/AlarmRuntimeRecord.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTest>

#include <limits>

using namespace powercommscada;

namespace {
alarm::AlarmRule rule()
{
    alarm::AlarmRule result;
    result.projectId = QStringLiteral("project-1");
    result.nodeId = QStringLiteral("node-1");
    result.ruleId = QStringLiteral("rule-1");
    result.ruleVersion = QStringLiteral("version-1");
    result.configRevision = QStringLiteral("revision-1");
    result.pointId = QStringLiteral("point-1");
    result.bindingId = QStringLiteral("binding-1");
    result.channelId = QStringLiteral("channel-1");
    return result;
}

realtime::PointPartitionIdentity identity()
{
    return {QStringLiteral("project-1"), QStringLiteral("node-1"),
            QStringLiteral("instance-1"), QStringLiteral("revision-1"),
            QStringLiteral("stream-1")};
}

alarm::AlarmInput input(quint64 sequence, bool value,
                        realtime::UtcInstant receivedTime = {100, 0})
{
    alarm::AlarmInput result;
    result.identity = identity();
    result.sequence = sequence;
    result.inputId = QStringLiteral("input-%1").arg(sequence);
    result.point.pointId = QStringLiteral("point-1");
    result.point.bindingId = QStringLiteral("binding-1");
    result.point.channelId = QStringLiteral("channel-1");
    result.point.sourceGeneration = 7;
    result.point.value = value;
    result.point.quality.validity = realtime::Validity::Good;
    result.point.quality.freshness = realtime::Freshness::Fresh;
    result.point.quality.raw = realtime::RawQuality{QStringLiteral("iec104"), 0x1234};
    result.point.sourceTime = realtime::SourceInstant{
        {9000, 123456789}, realtime::TimePrecision::Nanosecond, false};
    result.point.receivedTime = receivedTime;
    return result;
}

bool sameIdentity(const realtime::PointPartitionIdentity &left,
                  const realtime::PointPartitionIdentity &right)
{
    return left.projectId == right.projectId && left.nodeId == right.nodeId
        && left.instanceId == right.instanceId
        && left.configRevision == right.configRevision
        && left.streamId == right.streamId;
}

bool sameInstant(realtime::UtcInstant left, realtime::UtcInstant right)
{
    return left.seconds == right.seconds && left.nanos == right.nanos;
}

bool sameBooleanPoint(const realtime::PointState &left,
                      const realtime::PointState &right)
{
    if (!std::holds_alternative<bool>(left.value)
        || !std::holds_alternative<bool>(right.value)
        || std::get<bool>(left.value) != std::get<bool>(right.value)
        || left.pointId != right.pointId || left.bindingId != right.bindingId
        || left.channelId != right.channelId
        || left.sourceGeneration != right.sourceGeneration
        || !sameInstant(left.receivedTime, right.receivedTime)
        || left.quality.validity != right.quality.validity
        || left.quality.freshness != right.quality.freshness
        || left.quality.test != right.quality.test
        || left.quality.substituted != right.quality.substituted
        || left.quality.raw.has_value() != right.quality.raw.has_value()
        || left.sourceTime.has_value() != right.sourceTime.has_value())
        return false;
    if (left.quality.raw && (left.quality.raw->protocol != right.quality.raw->protocol
                             || left.quality.raw->bits != right.quality.raw->bits))
        return false;
    return !left.sourceTime
        || (sameInstant(left.sourceTime->instant, right.sourceTime->instant)
            && left.sourceTime->precision == right.sourceTime->precision
            && left.sourceTime->trusted == right.sourceTime->trusted);
}

bool baseline(alarm::AlarmStateMachine &machine, const alarm::AlarmInput &boundary)
{
    const auto prepared = machine.prepareBoundary(boundary);
    return prepared.decision == alarm::AlarmDecision::Prepared
        && !prepared.transition && machine.commit(prepared);
}

bool activate(alarm::AlarmStateMachine &machine)
{
    if (!baseline(machine, input(0, false)))
        return false;
    const auto prepared = machine.prepareLive(input(1, true, {101, 0}), {500, 999});
    return prepared.decision == alarm::AlarmDecision::Prepared
        && prepared.transition
        && prepared.transition->kind == alarm::AlarmTransitionKind::Activated
        && machine.commit(prepared);
}

alarm::AlarmAcknowledgement acknowledgement(const alarm::AlarmStateMachine &machine)
{
    return {machine.state().occurrenceId, QStringLiteral("operator-1"),
            QStringLiteral("ack-1"), {700, 456}};
}
}

class TestAlarmStateMachine : public QObject
{
    Q_OBJECT
private slots:
    void compoundConditionsKeepHysteresisQualityAndIntegerPrecision();
    void heartbeatTimeoutRequiresLiveInputAndPreservesEvidence();
    void elapsedDelayPreservesEvidenceAndRejectsStaleFence();
    void boundaryEstablishesStateWithoutInventingEvents();
    void integerRuleTransitionsAndCheckpoint();
    void shelvingPreservesAlarmAndExpiresWithoutReplay();
    void presentationCheckpointRejectsChangedGuidance();
    void transitionsPreserveSourceEvidence();
    void transitionsRetainDoublePointAndIntegerSemantics();
    void preparationWaitsForSuccessfulCommit();
    void concurrentPreparationCannotOverwriteCommittedState();
    void foreignAndMutatedCandidatesCannotCommit();
    void activationAndRecoveryDelaysUseReceiveTime();
    void boundaryDelayRequiresLaterObservations();
    void recoveryBoundaryDelayRequiresLaterObservations();
    void changingConditionCancelsPendingDelay();
    void indeterminateQualityPreservesActiveAndClearsPending();
    void acknowledgementIsIndependentAndIdempotent();
    void recoveryDoesNotImplicitlyAcknowledge();
    void newOccurrenceClearsPreviousAcknowledgement();
    void replayAndMismatchedContextsDoNotMutate();
    void duplicateAndSkippedSequences();
    void generationAndReceiveTimeRegressionRequireResynchronization();
    void explicitStaleBoundaryPreservesOccurrenceAndAcknowledgement();
    void checkpointRestoresStaleWithoutDelayTimers();
    void checkpointRejectsCorruptionAndChangedPublishedRule();
    void checkpointRejectsInconsistentStateWithValidChecksum();
    void invalidIdsAndTimesDoNotMutate();
    void transitionIdsAreDeterministicAndSeparateContexts();
};

void TestAlarmStateMachine::presentationCheckpointRejectsChangedGuidance()
{
    auto config = rule(); config.severity = "major"; config.guidance = QStringLiteral("核验现场");
    alarm::AlarmStateMachine machine(config);
    QVERIFY(baseline(machine, input(0, false)));
    QVERIFY(machine.commit(machine.prepareLive(input(1, true, {101, 0}), {500, 0})));
    const auto saved = machine.checkpoint();
    alarm::AlarmStateMachine restored(config); QVERIFY(restored.restoreStale(saved));
    QVERIFY(restored.state().active); QVERIFY(!restored.state().synchronized);
    auto changed = config; changed.guidance += "!";
    alarm::AlarmStateMachine incompatible(changed); QVERIFY(!incompatible.restoreStale(saved));
    changed = config; changed.severity = "critical";
    alarm::AlarmStateMachine reclassified(changed); QVERIFY(!reclassified.restoreStale(saved));
}

void TestAlarmStateMachine::shelvingPreservesAlarmAndExpiresWithoutReplay()
{
    alarm::AlarmStateMachine machine(rule());QVERIFY(baseline(machine,input(0,false)));
    QVERIFY(machine.commit(machine.prepareLive(input(1,true,{101,0}),{200,0})));
    alarm::AlarmShelving shelf{machine.state().occurrenceId,"shelf-1","operator-1",QStringLiteral("现场检修"),{300,0},{1200,0}};
    const auto version=machine.state().rowVersion;auto change=machine.prepareShelving(shelf);
    QVERIFY(!change.transition);QVERIFY(machine.commit(change));QCOMPARE(machine.state().rowVersion,version+1);
    QVERIFY(machine.state().active);QVERIFY(!machine.state().acknowledged);QCOMPARE(machine.state().lastSequence,quint64(1));
    QVERIFY(alarm::alarmShelvingActive(shelf,machine.state().occurrenceId,{1199,999999999}));
    QVERIFY(!alarm::alarmShelvingActive(shelf,machine.state().occurrenceId,{1200,0}));
    QVERIFY(!alarm::alarmShelvingActive(shelf,machine.state().occurrenceId,{299,0}));
    auto retry=shelf;retry.time.seconds++;retry.until.seconds++;QCOMPARE(machine.prepareShelving(retry).decision,alarm::AlarmDecision::DuplicateOrOld);
    retry.reason="other";QCOMPARE(machine.prepareShelving(retry).decision,alarm::AlarmDecision::Conflict);
    alarm::AlarmStateMachine restored(rule());QVERIFY(restored.restoreStale(machine.checkpoint()));
    QCOMPARE(restored.state().shelving->reason,shelf.reason);QVERIFY(!restored.state().synchronized);
    auto release=shelf;release.operationId="release-1";release.time={400,0};release.until=release.time;
    QVERIFY(restored.commit(restored.prepareShelving(release)));QVERIFY(restored.state().active);
    QVERIFY(!alarm::alarmShelvingActive(*restored.state().shelving,restored.state().occurrenceId,{401,0}));
    QVERIFY(machine.commit(machine.prepareLive(input(2,false,{102,0}),{400,0})));
    QVERIFY(machine.commit(machine.prepareLive(input(3,true,{103,0}),{401,0})));
    QVERIFY(machine.state().occurrenceId!=shelf.occurrenceId);
    QVERIFY(!alarm::alarmShelvingActive(*machine.state().shelving,machine.state().occurrenceId,{401,0}));
    shelf.until={86701,0};QVERIFY(!alarm::validateAlarmShelving(shelf));
}

void TestAlarmStateMachine::integerRuleTransitionsAndCheckpoint()
{
    auto config = rule(); config.kind = alarm::AlarmConditionKind::IntegerHigh;
    config.threshold = 9007199254740992.0;
    alarm::AlarmStateMachine machine(config);
    auto initial = input(0, false); initial.point.value = qint64{9007199254740991LL};
    QVERIFY(baseline(machine, initial));
    auto next = input(1, false, {101, 0}); next.point.value = qint64{9007199254740993LL};
    const auto activated = machine.prepareLive(next, {500, 0});
    QVERIFY(activated.transition); QCOMPARE(activated.transition->kind, alarm::AlarmTransitionKind::Activated);
    QVERIFY(machine.commit(activated));
    alarm::AlarmStateMachine restored(config); QVERIFY(restored.restoreStale(machine.checkpoint()));
    QCOMPARE(std::get<qint64>(restored.state().lastPoint->value), qint64{9007199254740993LL});
    auto legacy = config; legacy.kind = alarm::AlarmConditionKind::AnalogHigh;
    alarm::AlarmStateMachine incompatible(legacy); QVERIFY(!incompatible.restoreStale(machine.checkpoint()));
    next = input(2, false, {102, 0}); next.point.value = qint64{9007199254740991LL};
    const auto recovered = machine.prepareLive(next, {501, 0});
    QVERIFY(recovered.transition); QCOMPARE(recovered.transition->kind, alarm::AlarmTransitionKind::Recovered);
    QVERIFY(machine.commit(recovered));
}

void TestAlarmStateMachine::boundaryEstablishesStateWithoutInventingEvents()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(machine.checkpoint().isEmpty());
    const auto boundary = input(0, false);
    const auto prepared = machine.prepareBoundary(boundary);
    QCOMPARE(prepared.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!prepared.transition);
    QVERIFY(!machine.state().synchronized);
    QVERIFY(machine.commit(prepared));
    QVERIFY(machine.state().synchronized);
    QVERIFY(!machine.state().active);
    QVERIFY(!machine.state().indeterminate);
    QVERIFY(machine.state().occurrenceId.isEmpty());
    QCOMPARE(machine.state().lastSequence, quint64{0});
    QVERIFY(machine.state().lastPoint);
    QVERIFY(sameBooleanPoint(*machine.state().lastPoint, boundary.point));

    const auto activeBoundary = machine.prepareBoundary(input(25, true, {200, 0}));
    QCOMPARE(activeBoundary.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!activeBoundary.transition);
    QVERIFY(machine.commit(activeBoundary));
    QVERIFY(machine.state().active);
    QVERIFY(!machine.state().occurrenceId.isEmpty());

    const auto normalBoundary = machine.prepareBoundary(input(50, false, {300, 0}));
    QCOMPARE(normalBoundary.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!normalBoundary.transition);
    QVERIFY(machine.commit(normalBoundary));
    QVERIFY(!machine.state().active);
    QVERIFY(!machine.state().acknowledged);
}

void TestAlarmStateMachine::transitionsPreserveSourceEvidence()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(baseline(machine, input(0, false)));
    auto observation = input(1, true, {102, 765432101});
    const realtime::UtcInstant processed{600, 987654321};
    const auto active = machine.prepareLive(observation, processed);
    QCOMPARE(active.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(active.transition);
    QCOMPARE(active.transition->kind, alarm::AlarmTransitionKind::Activated);
    QVERIFY(sameBooleanPoint(active.transition->point, observation.point));
    QVERIFY(sameIdentity(active.transition->identity, observation.identity));
    QVERIFY(sameInstant(active.transition->processedTime, processed));
    QCOMPARE(active.transition->inputId, observation.inputId);
    QCOMPARE(active.transition->sequence, observation.sequence);
    QCOMPARE(active.transition->ruleVersion, rule().ruleVersion);
    QCOMPARE(active.transition->configRevision, rule().configRevision);
    QVERIFY(machine.commit(active));

    observation = input(2, false, {102, 765432102});
    observation.point.sourceTime.reset();
    observation.point.quality.raw->bits = std::numeric_limits<quint64>::max();
    const auto recovered = machine.prepareLive(observation, {10, 0});
    QCOMPARE(recovered.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(recovered.transition);
    QCOMPARE(recovered.transition->kind, alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(recovered.transition->occurrenceId, active.transition->occurrenceId);
    QVERIFY(sameBooleanPoint(recovered.transition->point, observation.point));
    QVERIFY(sameInstant(recovered.transition->processedTime, {10, 0}));
    QVERIFY(machine.commit(recovered));
    QVERIFY(!machine.state().active);
}

void TestAlarmStateMachine::transitionsRetainDoublePointAndIntegerSemantics()
{
    auto doublePointRule = rule();
    doublePointRule.kind = alarm::AlarmConditionKind::DoublePointEquals;
    alarm::AlarmStateMachine doublePointMachine(doublePointRule);
    auto off = input(0, false);
    off.point.value = realtime::DoublePointState::Off;
    QVERIFY(baseline(doublePointMachine, off));
    auto on = input(1, true, {101, 0});
    on.point.value = realtime::DoublePointState::On;
    const auto activated = doublePointMachine.prepareLive(on, {201, 0});
    QCOMPARE(activated.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(activated.transition);
    QVERIFY(std::holds_alternative<realtime::DoublePointState>(activated.transition->point.value));
    QCOMPARE(std::get<realtime::DoublePointState>(activated.transition->point.value),
             realtime::DoublePointState::On);
    QVERIFY(doublePointMachine.commit(activated));

    auto qualityRule = rule();
    qualityRule.kind = alarm::AlarmConditionKind::QualityAbnormal;
    alarm::AlarmStateMachine qualityMachine(qualityRule);
    auto good = input(0, false);
    good.point.value = quint64{9007199254740993ULL};
    QVERIFY(baseline(qualityMachine, good));
    auto bad = input(1, false, {101, 0});
    bad.point.value = std::numeric_limits<quint64>::max();
    bad.point.quality.validity = realtime::Validity::Bad;
    const auto qualityChange = qualityMachine.prepareLive(bad, {201, 0});
    QCOMPARE(qualityChange.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(qualityChange.transition);
    QVERIFY(std::holds_alternative<quint64>(qualityChange.transition->point.value));
    QCOMPARE(std::get<quint64>(qualityChange.transition->point.value),
             std::numeric_limits<quint64>::max());
    QCOMPARE(qualityChange.transition->point.quality.validity, realtime::Validity::Bad);
    QVERIFY(qualityMachine.commit(qualityChange));
    alarm::AlarmStateMachine restored(qualityRule);
    QVERIFY(restored.restoreStale(qualityMachine.checkpoint()));
    QVERIFY(std::holds_alternative<quint64>(restored.state().lastPoint->value));
    QCOMPARE(std::get<quint64>(restored.state().lastPoint->value),
             std::numeric_limits<quint64>::max());
}

void TestAlarmStateMachine::preparationWaitsForSuccessfulCommit()
{
    alarm::AlarmStateMachine machine(rule());
    const auto initial = machine.prepareBoundary(input(0, false));
    QVERIFY(machine.checkpoint().isEmpty());
    QCOMPARE(machine.state().rowVersion, quint64{0});
    QVERIFY(machine.commit(initial));
    const auto saved = machine.checkpoint();
    const auto first = machine.prepareLive(input(1, true, {101, 0}), {200, 0});
    const auto retry = machine.prepareLive(input(1, true, {101, 0}), {300, 0});
    QCOMPARE(first.decision, alarm::AlarmDecision::Prepared);
    QCOMPARE(retry.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(first.transition && retry.transition);
    QCOMPARE(first.transition->transitionId, retry.transition->transitionId);
    QCOMPARE(first.transition->occurrenceId, retry.transition->occurrenceId);
    QCOMPARE(machine.checkpoint(), saved);
    QVERIFY(!machine.state().active);
    QCOMPARE(machine.state().lastSequence, quint64{0});
    QVERIFY(machine.commit(retry));
    QVERIFY(machine.state().active);
    QCOMPARE(machine.state().lastSequence, quint64{1});
    QVERIFY(!machine.commit(first));
}

void TestAlarmStateMachine::concurrentPreparationCannotOverwriteCommittedState()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(baseline(machine, input(0, false)));
    const auto change = machine.prepareLive(input(1, true, {101, 0}), {200, 0});
    const auto stale = machine.prepareStale();
    QCOMPARE(change.expectedRowVersion, stale.expectedRowVersion);
    QVERIFY(machine.commit(change));
    const auto committed = machine.checkpoint();
    QVERIFY(!machine.commit(stale));
    QCOMPARE(machine.checkpoint(), committed);
    QVERIFY(machine.state().synchronized);
    QVERIFY(machine.state().active);
    QVERIFY(!machine.commit(change));
}

void TestAlarmStateMachine::foreignAndMutatedCandidatesCannotCommit()
{
    alarm::AlarmStateMachine machine(rule());
    alarm::AlarmStateMachine twin(rule());
    QVERIFY(baseline(machine, input(0, false)));
    QVERIFY(baseline(twin, input(0, false)));
    const auto saved = machine.checkpoint();
    const auto foreign = twin.prepareLive(input(1, true, {101, 0}), {201, 0});
    QCOMPARE(foreign.expectedRowVersion, machine.state().rowVersion);
    QVERIFY(!machine.commit(foreign));
    QCOMPARE(machine.checkpoint(), saved);

    const auto authentic = machine.prepareLive(input(1, true, {101, 0}), {201, 0});
    auto alteredState = authentic;
    alteredState.state.active = !alteredState.state.active;
    QVERIFY(!machine.commit(alteredState));
    auto alteredTransition = authentic;
    QVERIFY(alteredTransition.transition);
    alteredTransition.transition->operatorId = QStringLiteral("forged-operator");
    QVERIFY(!machine.commit(alteredTransition));
    auto alteredPoint = authentic;
    QVERIFY(alteredPoint.state.lastPoint);
    alteredPoint.state.lastPoint->value = false;
    QVERIFY(!machine.commit(alteredPoint));
    auto alteredSourceEvidence = authentic;
    alteredSourceEvidence.transition->point.quality.raw->bits ^= 1;
    QVERIFY(!machine.commit(alteredSourceEvidence));
    QCOMPARE(machine.checkpoint(), saved);
    QVERIFY(machine.commit(authentic));
}

void TestAlarmStateMachine::activationAndRecoveryDelaysUseReceiveTime()
{
    auto delayedRule = rule();
    delayedRule.activationDelayMillis = 1000;
    delayedRule.recoveryDelayMillis = 500;
    alarm::AlarmStateMachine machine(delayedRule);
    QVERIFY(baseline(machine, input(0, false)));
    auto change = machine.prepareLive(input(1, true, {100, 200000000}), {900000, 0});
    QCOMPARE(change.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!change.transition);
    QVERIFY(machine.commit(change));
    QVERIFY(!machine.state().active);
    QVERIFY(machine.state().pendingActive && *machine.state().pendingActive);
    QVERIFY(machine.state().pendingSince);
    QVERIFY(sameInstant(*machine.state().pendingSince, {100, 200000000}));

    change = machine.prepareLive(input(2, true, {101, 199999999}), {900001, 0});
    QVERIFY(!change.transition);
    QVERIFY(machine.commit(change));
    change = machine.prepareLive(input(3, true, {101, 200000000}), {1, 0});
    QVERIFY(change.transition);
    QCOMPARE(change.transition->kind, alarm::AlarmTransitionKind::Activated);
    QVERIFY(machine.commit(change));
    QVERIFY(machine.state().active);
    QVERIFY(!machine.state().pendingSince);

    change = machine.prepareLive(input(4, false, {102, 0}), {900002, 0});
    QVERIFY(!change.transition);
    QVERIFY(machine.commit(change));
    change = machine.prepareLive(input(5, false, {102, 499999999}), {900003, 0});
    QVERIFY(!change.transition);
    QVERIFY(machine.commit(change));
    change = machine.prepareLive(input(6, false, {102, 500000000}), {2, 0});
    QVERIFY(change.transition);
    QCOMPARE(change.transition->kind, alarm::AlarmTransitionKind::Recovered);
    QVERIFY(machine.commit(change));
    QVERIFY(!machine.state().active);
}

void TestAlarmStateMachine::boundaryDelayRequiresLaterObservations()
{
    auto delayedRule = rule();
    delayedRule.activationDelayMillis = 1000;
    alarm::AlarmStateMachine machine(delayedRule);
    QVERIFY(baseline(machine, input(0, true, {100, 0})));
    QVERIFY(!machine.state().active);
    QVERIFY(machine.state().pendingActive);
    QVERIFY(machine.state().pendingSince);
    const auto checkpoint = machine.checkpoint();
    // Processing time cannot turn the baseline into an alarm without evidence.
    const auto duplicate = machine.prepareLive(input(0, true, {100, 0}), {999999, 0});
    QCOMPARE(duplicate.decision, alarm::AlarmDecision::DuplicateOrOld);
    QVERIFY(!duplicate.transition);
    QCOMPARE(machine.checkpoint(), checkpoint);
    const auto change = machine.prepareLive(input(9, true, {101, 0}), {1, 0});
    QVERIFY(change.transition);
    QCOMPARE(change.transition->kind, alarm::AlarmTransitionKind::Activated);
    QVERIFY(machine.commit(change));
}

void TestAlarmStateMachine::recoveryBoundaryDelayRequiresLaterObservations()
{
    auto delayedRule = rule();
    delayedRule.recoveryDelayMillis = 1000;
    alarm::AlarmStateMachine machine(delayedRule);
    QVERIFY(activate(machine));
    QVERIFY(machine.commit(machine.prepareAcknowledgement(acknowledgement(machine))));
    const auto occurrence = machine.state().occurrenceId;
    const auto boundary = machine.prepareBoundary(input(10, false, {200, 0}));
    QCOMPARE(boundary.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!boundary.transition);
    QVERIFY(machine.commit(boundary));
    QVERIFY(machine.state().active);
    QVERIFY(machine.state().acknowledged);
    QVERIFY(machine.state().pendingActive && !*machine.state().pendingActive);
    QVERIFY(machine.state().pendingSince);
    QVERIFY(sameInstant(*machine.state().pendingSince, {200, 0}));
    const auto saved = machine.checkpoint();
    QCOMPARE(machine.prepareLive(input(10, false, {200, 0}), {999999, 0}).decision,
             alarm::AlarmDecision::DuplicateOrOld);
    QCOMPARE(machine.checkpoint(), saved);
    const auto beforeDelay = machine.prepareLive(input(20, false, {200, 999999999}), {1, 0});
    QVERIFY(!beforeDelay.transition);
    QVERIFY(machine.commit(beforeDelay));
    QVERIFY(machine.state().active);
    const auto recovered = machine.prepareLive(input(21, false, {201, 0}), {2, 0});
    QVERIFY(recovered.transition);
    QCOMPARE(recovered.transition->kind, alarm::AlarmTransitionKind::Recovered);
    QCOMPARE(recovered.transition->occurrenceId, occurrence);
    QVERIFY(machine.commit(recovered));
    QVERIFY(!machine.state().active);
    QVERIFY(machine.state().acknowledged);
}

void TestAlarmStateMachine::changingConditionCancelsPendingDelay()
{
    auto delayedRule = rule();
    delayedRule.activationDelayMillis = 1000;
    alarm::AlarmStateMachine machine(delayedRule);
    QVERIFY(baseline(machine, input(0, false)));
    QVERIFY(machine.commit(machine.prepareLive(input(1, true, {100, 0}), {200, 0})));
    QVERIFY(machine.state().pendingSince);
    const auto cancelled = machine.prepareLive(input(2, false, {101, 0}), {201, 0});
    QVERIFY(!cancelled.transition);
    QVERIFY(machine.commit(cancelled));
    QVERIFY(!machine.state().pendingSince);
    QVERIFY(!machine.state().pendingActive);
    const auto restarted = machine.prepareLive(input(3, true, {102, 0}), {202, 0});
    QVERIFY(!restarted.transition);
    QVERIFY(machine.commit(restarted));
    QVERIFY(sameInstant(*machine.state().pendingSince, {102, 0}));
}

void TestAlarmStateMachine::indeterminateQualityPreservesActiveAndClearsPending()
{
    auto delayedRule = rule();
    delayedRule.recoveryDelayMillis = 1000;
    alarm::AlarmStateMachine machine(delayedRule);
    QVERIFY(activate(machine));
    const QString occurrence = machine.state().occurrenceId;
    QVERIFY(machine.commit(machine.prepareLive(input(2, false, {102, 0}), {200, 0})));
    QVERIFY(machine.state().pendingSince);
    auto bad = input(3, false, {103, 0});
    bad.point.quality.validity = realtime::Validity::Bad;
    const auto change = machine.prepareLive(bad, {201, 0});
    QCOMPARE(change.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!change.transition);
    QVERIFY(machine.commit(change));
    QVERIFY(machine.state().active);
    QVERIFY(machine.state().indeterminate);
    QCOMPARE(machine.state().occurrenceId, occurrence);
    QVERIFY(!machine.state().pendingSince);
    QVERIFY(!machine.state().pendingActive);

    auto unknownBoundary = input(20, false, {200, 0});
    unknownBoundary.point.quality.freshness = realtime::Freshness::Unknown;
    const auto boundary = machine.prepareBoundary(unknownBoundary);
    QCOMPARE(boundary.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!boundary.transition);
    QVERIFY(machine.commit(boundary));
    QVERIFY(machine.state().active);
    QVERIFY(machine.state().indeterminate);
    QVERIFY(machine.state().synchronized);
    QCOMPARE(machine.state().occurrenceId, occurrence);
    const auto goodAgain = machine.prepareLive(input(21, false, {201, 0}), {301, 0});
    QCOMPARE(goodAgain.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(machine.commit(goodAgain));
    QVERIFY(!machine.state().indeterminate);
    QVERIFY(machine.state().pendingSince);
    const auto recovered = machine.prepareLive(input(22, false, {203, 0}), {303, 0});
    QVERIFY(recovered.transition);
    QVERIFY(machine.commit(recovered));
    QVERIFY(!machine.state().active);
}

void TestAlarmStateMachine::acknowledgementIsIndependentAndIdempotent()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(activate(machine));
    const auto ack = acknowledgement(machine);
    const auto prepared = machine.prepareAcknowledgement(ack);
    QCOMPARE(prepared.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(prepared.transition);
    QCOMPARE(prepared.transition->kind, alarm::AlarmTransitionKind::Acknowledged);
    QCOMPARE(prepared.transition->operatorId, ack.operatorId);
    QVERIFY(sameInstant(prepared.transition->processedTime, ack.time));
    QVERIFY(!machine.state().acknowledged);
    QVERIFY(machine.commit(machine.prepareLive(input(2, true, {102, 0}), {202, 0})));
    const auto afterObservation = machine.prepareAcknowledgement(ack);
    QVERIFY(afterObservation.transition);
    QCOMPARE(afterObservation.transition->transitionId, prepared.transition->transitionId);
    QCOMPARE(afterObservation.transition->sequence, quint64{2});
    auto reconnectedBoundary = input(0, true, {103, 0});
    reconnectedBoundary.identity.streamId = QStringLiteral("stream-after-ack-preparation");
    QVERIFY(baseline(machine, reconnectedBoundary));
    const auto afterReconnect = machine.prepareAcknowledgement(ack);
    QVERIFY(afterReconnect.transition);
    QCOMPARE(afterReconnect.transition->transitionId, prepared.transition->transitionId);
    QCOMPARE(afterReconnect.transition->identity.streamId, reconnectedBoundary.identity.streamId);
    QCOMPARE(afterReconnect.transition->sequence, quint64{0});
    QVERIFY(!machine.commit(prepared));
    QVERIFY(!machine.commit(afterObservation));
    QVERIFY(machine.commit(afterReconnect));
    QVERIFY(machine.state().active);
    QVERIFY(machine.state().acknowledged);
    QCOMPARE(machine.state().acknowledgedBy, ack.operatorId);
    QCOMPARE(machine.state().acknowledgementId, ack.acknowledgementId);
    QVERIFY(machine.state().acknowledgedTime);
    QVERIFY(sameInstant(*machine.state().acknowledgedTime, ack.time));
    const auto saved = machine.checkpoint();
    const auto retry = machine.prepareAcknowledgement(ack);
    QCOMPARE(retry.decision, alarm::AlarmDecision::DuplicateOrOld);
    QVERIFY(!retry.transition);
    QVERIFY(!machine.commit(retry));
    QCOMPARE(machine.checkpoint(), saved);

    auto wrongOccurrence = ack;
    wrongOccurrence.occurrenceId = QStringLiteral("another-occurrence");
    wrongOccurrence.acknowledgementId = QStringLiteral("ack-2");
    const auto refused = machine.prepareAcknowledgement(wrongOccurrence);
    QVERIFY(refused.decision != alarm::AlarmDecision::Prepared);
    QVERIFY(!machine.commit(refused));
    QCOMPARE(machine.checkpoint(), saved);
}

void TestAlarmStateMachine::recoveryDoesNotImplicitlyAcknowledge()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(activate(machine));
    const auto occurrence = machine.state().occurrenceId;
    const auto recovered = machine.prepareLive(input(2, false, {102, 0}), {202, 0});
    QVERIFY(recovered.transition);
    QVERIFY(machine.commit(recovered));
    QVERIFY(!machine.state().active);
    QVERIFY(!machine.state().acknowledged);
    QCOMPARE(machine.state().occurrenceId, occurrence);
    const auto acknowledged = machine.prepareAcknowledgement(acknowledgement(machine));
    QCOMPARE(acknowledged.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(acknowledged.transition);
    QVERIFY(machine.commit(acknowledged));
    QVERIFY(!machine.state().active);
    QVERIFY(machine.state().acknowledged);
}

void TestAlarmStateMachine::newOccurrenceClearsPreviousAcknowledgement()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(activate(machine));
    const auto previousOccurrence = machine.state().occurrenceId;
    QVERIFY(machine.commit(machine.prepareAcknowledgement(acknowledgement(machine))));
    QVERIFY(machine.commit(machine.prepareLive(input(2, false, {102, 0}), {202, 0})));
    QVERIFY(machine.state().acknowledged);
    const auto activated = machine.prepareLive(input(3, true, {103, 0}), {203, 0});
    QVERIFY(activated.transition);
    QVERIFY(machine.commit(activated));
    QVERIFY(machine.state().active);
    QVERIFY(machine.state().occurrenceId != previousOccurrence);
    QVERIFY(!machine.state().acknowledged);
    QVERIFY(machine.state().acknowledgedBy.isEmpty());
    QVERIFY(machine.state().acknowledgementId.isEmpty());
    QVERIFY(!machine.state().acknowledgedTime);
}

void TestAlarmStateMachine::replayAndMismatchedContextsDoNotMutate()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(baseline(machine, input(0, false)));
    const auto saved = machine.checkpoint();
    auto replay = input(1, true, {101, 0});
    replay.origin = alarm::AlarmInputOrigin::Replay;
    QCOMPARE(machine.prepareLive(replay, {201, 0}).decision,
             alarm::AlarmDecision::ReplayRejected);
    QCOMPARE(machine.prepareBoundary(replay).decision, alarm::AlarmDecision::ReplayRejected);
    QCOMPARE(machine.checkpoint(), saved);

    auto mismatched = input(1, true, {101, 0});
    mismatched.identity.configRevision = QStringLiteral("revision-2");
    const auto wrongRevision = machine.prepareLive(mismatched, {201, 0});
    QVERIFY(wrongRevision.decision == alarm::AlarmDecision::ContextMismatch
            || wrongRevision.decision == alarm::AlarmDecision::Invalid);
    QVERIFY(!machine.commit(wrongRevision));
    const auto wrongBoundary = machine.prepareBoundary(mismatched);
    QVERIFY(wrongBoundary.decision == alarm::AlarmDecision::ContextMismatch
            || wrongBoundary.decision == alarm::AlarmDecision::Invalid);
    QVERIFY(!machine.commit(wrongBoundary));
    auto wrongNodeBoundary = input(1, true, {101, 0});
    wrongNodeBoundary.identity.nodeId = QStringLiteral("node-2");
    QCOMPARE(machine.prepareBoundary(wrongNodeBoundary).decision,
             alarm::AlarmDecision::ContextMismatch);
    for (int field = 0; field < 7; ++field) {
        mismatched = input(1, true, {101, 0});
        switch (field) {
        case 0: mismatched.identity.projectId = QStringLiteral("project-2"); break;
        case 1: mismatched.identity.nodeId = QStringLiteral("node-2"); break;
        case 2: mismatched.identity.instanceId = QStringLiteral("instance-2"); break;
        case 3: mismatched.identity.streamId = QStringLiteral("stream-2"); break;
        case 4: mismatched.point.pointId = QStringLiteral("point-2"); break;
        case 5: mismatched.point.bindingId = QStringLiteral("binding-2"); break;
        case 6: mismatched.point.channelId = QStringLiteral("channel-2"); break;
        }
        const auto refused = machine.prepareLive(mismatched, {201, 0});
        if (field >= 1 && field <= 3)
            QCOMPARE(refused.decision, alarm::AlarmDecision::ContextMismatch);
        else
            QVERIFY(refused.decision == alarm::AlarmDecision::ContextMismatch
                    || refused.decision == alarm::AlarmDecision::Invalid);
        QVERIFY(!refused.transition);
        QVERIFY(!machine.commit(refused));
        QCOMPARE(machine.checkpoint(), saved);
    }
}

void TestAlarmStateMachine::duplicateAndSkippedSequences()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(baseline(machine, input(5, false)));
    const auto saved = machine.checkpoint();
    QCOMPARE(machine.prepareLive(input(5, true), {200, 0}).decision,
             alarm::AlarmDecision::DuplicateOrOld);
    QCOMPARE(machine.prepareLive(input(4, true), {200, 0}).decision,
             alarm::AlarmDecision::DuplicateOrOld);
    QCOMPARE(machine.checkpoint(), saved);
    // Other points in a shared stream legitimately consume intervening values.
    const auto skipped = machine.prepareLive(input(100, true, {101, 0}), {201, 0});
    QCOMPARE(skipped.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(skipped.transition);
    QVERIFY(machine.commit(skipped));
    QCOMPARE(machine.state().lastSequence, quint64{100});
}

void TestAlarmStateMachine::generationAndReceiveTimeRegressionRequireResynchronization()
{
    for (int reason = 0; reason < 3; ++reason) {
        alarm::AlarmStateMachine machine(rule());
        QVERIFY(activate(machine));
        const auto saved = machine.checkpoint();
        auto changed = input(2, false, {102, 0});
        if (reason == 0)
            changed.point.sourceGeneration = 8;
        else if (reason == 1)
            changed.point.sourceGeneration = 6;
        else
            changed.point.receivedTime = {100, 999999999};
        const auto resync = machine.prepareLive(changed, {202, 0});
        QCOMPARE(resync.decision, alarm::AlarmDecision::ResyncRequired);
        QVERIFY(!resync.transition);
        QCOMPARE(machine.checkpoint(), saved);
        QVERIFY(machine.commit(resync));
        QVERIFY(!machine.state().synchronized);
        QVERIFY(machine.state().active);
        QCOMPARE(machine.state().lastSequence, quint64{1});
        QCOMPARE(machine.prepareLive(input(3, false, {103, 0}), {203, 0}).decision,
                 alarm::AlarmDecision::NotSynchronized);
        changed.identity.streamId = QStringLiteral("stream-resync");
        const auto boundary = machine.prepareBoundary(changed);
        QCOMPARE(boundary.decision, alarm::AlarmDecision::Prepared);
        QVERIFY(!boundary.transition);
        QVERIFY(machine.commit(boundary));
        QVERIFY(machine.state().synchronized);
        QVERIFY(!machine.state().active);
    }
}

void TestAlarmStateMachine::explicitStaleBoundaryPreservesOccurrenceAndAcknowledgement()
{
    auto delayedRule = rule();
    delayedRule.recoveryDelayMillis = 1000;
    alarm::AlarmStateMachine machine(delayedRule);
    QVERIFY(activate(machine));
    QVERIFY(machine.commit(machine.prepareAcknowledgement(acknowledgement(machine))));
    QVERIFY(machine.commit(machine.prepareLive(input(2, false, {102, 0}), {202, 0})));
    QVERIFY(machine.state().pendingSince);
    const auto occurrence = machine.state().occurrenceId;
    const auto stale = machine.prepareStale();
    QCOMPARE(stale.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(!stale.transition);
    QVERIFY(machine.state().synchronized);
    QVERIFY(machine.commit(stale));
    QVERIFY(!machine.state().synchronized);
    QVERIFY(machine.state().active);
    QVERIFY(machine.state().acknowledged);
    QCOMPARE(machine.state().occurrenceId, occurrence);
    QVERIFY(!machine.state().pendingSince);
    QVERIFY(!machine.state().pendingActive);
    auto newStream = input(0, true, {110, 0});
    newStream.identity.streamId = QStringLiteral("stream-2");
    const auto boundary = machine.prepareBoundary(newStream);
    QVERIFY(!boundary.transition);
    QVERIFY(machine.commit(boundary));
    QVERIFY(machine.state().synchronized);
    QVERIFY(machine.state().active);
    QVERIFY(machine.state().acknowledged);
    QCOMPARE(machine.state().occurrenceId, occurrence);
}

void TestAlarmStateMachine::checkpointRestoresStaleWithoutDelayTimers()
{
    auto delayedRule = rule();
    delayedRule.recoveryDelayMillis = 1000;
    alarm::AlarmStateMachine original(delayedRule);
    QVERIFY(activate(original));
    QVERIFY(original.commit(original.prepareAcknowledgement(acknowledgement(original))));
    QVERIFY(original.commit(original.prepareLive(input(2, false, {102, 0}), {202, 0})));
    QVERIFY(original.state().pendingSince);
    const auto checkpoint = original.checkpoint();
    QVERIFY(!checkpoint.isEmpty());

    alarm::AlarmStateMachine restored(delayedRule);
    QVERIFY(restored.restoreStale(checkpoint));
    QVERIFY(!restored.state().synchronized);
    QVERIFY(restored.state().active);
    QVERIFY(restored.state().acknowledged);
    QCOMPARE(restored.state().occurrenceId, original.state().occurrenceId);
    QCOMPARE(restored.state().acknowledgementId, original.state().acknowledgementId);
    QCOMPARE(restored.state().acknowledgedBy, original.state().acknowledgedBy);
    QVERIFY(sameInstant(*restored.state().acknowledgedTime,
                        *original.state().acknowledgedTime));
    QVERIFY(restored.state().lastPoint);
    QVERIFY(sameBooleanPoint(*restored.state().lastPoint, *original.state().lastPoint));
    QVERIFY(!restored.state().pendingSince);
    QVERIFY(!restored.state().pendingActive);
    const auto saved = restored.checkpoint();
    QCOMPARE(restored.prepareLive(input(3, false, {103, 0}), {999999, 0}).decision,
             alarm::AlarmDecision::NotSynchronized);
    QCOMPARE(restored.checkpoint(), saved);
    QVERIFY(!restored.restoreStale(checkpoint));
    auto boundary = input(0, true, {200, 0});
    boundary.identity.streamId = QStringLiteral("stream-after-restart");
    QVERIFY(baseline(restored, boundary));
    QVERIFY(restored.state().acknowledged);
    QCOMPARE(restored.state().occurrenceId, original.state().occurrenceId);
    QCOMPARE(restored.state().lastSequence, quint64{0});
    QVERIFY(!original.restoreStale(checkpoint));
}

void TestAlarmStateMachine::checkpointRejectsCorruptionAndChangedPublishedRule()
{
    alarm::AlarmStateMachine original(rule());
    QVERIFY(activate(original));
    const auto checkpoint = original.checkpoint();
    QCOMPARE(checkpoint.left(8), QByteArrayLiteral("PCSA0001"));
    auto unknownVersion = QJsonDocument::fromJson(checkpoint.mid(40)).object();
    QVERIFY(!unknownVersion.isEmpty());
    unknownVersion.insert(QStringLiteral("schemaVersion"), 999);
    const auto unknownBody = QJsonDocument(unknownVersion).toJson(QJsonDocument::Compact);
    const auto unknownSchema = checkpoint.left(8)
        + QCryptographicHash::hash(unknownBody, QCryptographicHash::Sha256) + unknownBody;
    auto unknownEnvelope = checkpoint;
    unknownEnvelope[7] = '2';
    auto corruptedHash = checkpoint;
    corruptedHash[8] = static_cast<char>(corruptedHash[8] ^ 1);
    const QList<QByteArray> damaged{
        QByteArray{}, QByteArrayLiteral("not-json"), checkpoint.left(checkpoint.size() / 2),
        unknownSchema, unknownEnvelope, corruptedHash};
    for (const auto &bytes : damaged) {
        alarm::AlarmStateMachine restored(rule());
        QVERIFY(!restored.restoreStale(bytes));
        QVERIFY(restored.checkpoint().isEmpty());
        QCOMPARE(restored.state().rowVersion, quint64{0});
    }
    for (int field = 0; field < 4; ++field) {
        auto changedRule = rule();
        switch (field) {
        case 0: changedRule.ruleVersion = QStringLiteral("version-2"); break;
        case 1: changedRule.configRevision = QStringLiteral("revision-2"); break;
        case 2: changedRule.activationDelayMillis = 1; break;
        case 3: changedRule.booleanValue = false; break;
        }
        alarm::AlarmStateMachine restored(changedRule);
        QVERIFY(!restored.restoreStale(checkpoint));
        QVERIFY(restored.checkpoint().isEmpty());
    }
}

void TestAlarmStateMachine::checkpointRejectsInconsistentStateWithValidChecksum()
{
    alarm::AlarmStateMachine original(rule());
    QVERIFY(activate(original));
    QVERIFY(original.commit(original.prepareAcknowledgement(acknowledgement(original))));
    const auto checkpoint = original.checkpoint();
    const auto body = QJsonDocument::fromJson(checkpoint.mid(40)).object();
    QVERIFY(!body.isEmpty());
    const auto envelope = [&checkpoint](const QByteArray &json) {
        return checkpoint.left(8) + QCryptographicHash::hash(json, QCryptographicHash::Sha256)
            + json;
    };

    for (int mutation = 0; mutation < 11; ++mutation) {
        auto changed = body;
        auto state = changed.value(QStringLiteral("state")).toObject();
        switch (mutation) {
        case 0:
            changed.insert(QStringLiteral("schemaVersion"), 2);
            break;
        case 1:
            state.insert(QStringLiteral("acknowledgedBy"), QString{});
            break;
        case 2:
            state.insert(QStringLiteral("acknowledged"), false);
            break;
        case 3: {
            auto context = state.value(QStringLiteral("identity")).toObject();
            context.insert(QStringLiteral("nodeId"), QStringLiteral("another-node"));
            state.insert(QStringLiteral("identity"), context);
            break;
        }
        case 4:
            state.insert(QStringLiteral("pendingActive"), false);
            state.insert(QStringLiteral("pendingSince"), QJsonValue::Null);
            break;
        case 5:
            state.insert(QStringLiteral("indeterminate"), true);
            break;
        case 6:
            state.insert(QStringLiteral("unknownField"), true);
            break;
        case 7:
            state.insert(QStringLiteral("rowVersion"), QStringLiteral("03"));
            break;
        case 8: {
            auto time = state.value(QStringLiteral("acknowledgedTime")).toObject();
            time.insert(QStringLiteral("nanos"), 1000000000);
            state.insert(QStringLiteral("acknowledgedTime"), time);
            break;
        }
        case 9:
            state.insert(QStringLiteral("occurrenceId"), QString{});
            break;
        case 10:
            changed.insert(QStringLiteral("unknownField"), true);
            break;
        }
        changed.insert(QStringLiteral("state"), state);
        const auto bytes = envelope(QJsonDocument(changed).toJson(QJsonDocument::Compact));
        // Each tampered body has a correct SHA256, so rejection must inspect
        // published context, field formats and relationships within the state.
        alarm::AlarmStateMachine restored(rule());
        QVERIFY2(!restored.restoreStale(bytes),
                 qPrintable(QStringLiteral("accepted invalid state mutation %1").arg(mutation)));
        QVERIFY(restored.checkpoint().isEmpty());
        QCOMPARE(restored.state().rowVersion, quint64{0});
        QVERIFY(restored.restoreStale(checkpoint));
        QVERIFY(restored.state().active);
        QVERIFY(restored.state().acknowledged);
    }

    const auto oversized = envelope(QJsonDocument(body).toJson(QJsonDocument::Compact)
                                    + QByteArray(64 * 1024, ' '));
    QVERIFY(oversized.size() > 64 * 1024);
    alarm::AlarmStateMachine restored(rule());
    QVERIFY(!restored.restoreStale(oversized));
    QVERIFY(restored.checkpoint().isEmpty());
    QCOMPARE(restored.state().rowVersion, quint64{0});
}

void TestAlarmStateMachine::invalidIdsAndTimesDoNotMutate()
{
    alarm::AlarmStateMachine machine(rule());
    QVERIFY(baseline(machine, input(0, false)));
    const auto saved = machine.checkpoint();
    const QStringList invalidIds{QString{}, QStringLiteral("../input"),
                                 QStringLiteral("input with space"), QString(65, QLatin1Char('a'))};
    for (const auto &id : invalidIds) {
        auto invalid = input(1, true, {101, 0});
        invalid.inputId = id;
        const auto prepared = machine.prepareLive(invalid, {201, 0});
        QCOMPARE(prepared.decision, alarm::AlarmDecision::Invalid);
        QVERIFY(!machine.commit(prepared));
        QCOMPARE(machine.checkpoint(), saved);
    }
    auto invalid = input(1, true, {101, 1000000000});
    QCOMPARE(machine.prepareLive(invalid, {201, 0}).decision, alarm::AlarmDecision::Invalid);
    invalid = input(1, true, {101, 0});
    invalid.point.sourceTime->instant.nanos = 1000000000;
    QCOMPARE(machine.prepareLive(invalid, {201, 0}).decision, alarm::AlarmDecision::Invalid);
    QCOMPARE(machine.prepareLive(input(1, true, {101, 0}), {201, 1000000000}).decision,
             alarm::AlarmDecision::Invalid);
    QCOMPARE(machine.checkpoint(), saved);

    auto maximumId = input(1, true, {101, 0});
    maximumId.inputId = QString(64, QLatin1Char('a'));
    const auto accepted = machine.prepareLive(maximumId, {201, 0});
    QCOMPARE(accepted.decision, alarm::AlarmDecision::Prepared);
    QVERIFY(machine.commit(accepted));
    auto badAck = acknowledgement(machine);
    badAck.time.nanos = 1000000000;
    const auto active = machine.checkpoint();
    QCOMPARE(machine.prepareAcknowledgement(badAck).decision, alarm::AlarmDecision::Invalid);
    badAck = acknowledgement(machine);
    badAck.operatorId = QStringLiteral("invalid/operator");
    QCOMPARE(machine.prepareAcknowledgement(badAck).decision, alarm::AlarmDecision::Invalid);
    QCOMPARE(machine.checkpoint(), active);
}

void TestAlarmStateMachine::transitionIdsAreDeterministicAndSeparateContexts()
{
    const auto transitionId = [](const alarm::AlarmRule &publishedRule,
                                 alarm::AlarmInput boundary,
                                 alarm::AlarmInput observation) {
        alarm::AlarmStateMachine machine(publishedRule);
        if (!baseline(machine, boundary))
            return QString{};
        const auto result = machine.prepareLive(observation, {200, 0});
        return result.transition ? result.transition->transitionId : QString{};
    };
    const auto first = transitionId(rule(), input(0, false), input(1, true, {101, 0}));
    QVERIFY(QRegularExpression(QStringLiteral("\\A[0-9a-f]{64}\\z")).match(first).hasMatch());
    QCOMPARE(first, transitionId(rule(), input(0, false), input(1, true, {101, 0})));
    auto otherRule = rule();
    otherRule.ruleId = QStringLiteral("rule-2");
    QVERIFY(first != transitionId(otherRule, input(0, false), input(1, true, {101, 0})));
    auto boundary = input(0, false);
    auto observation = input(1, true, {101, 0});
    boundary.identity.streamId = observation.identity.streamId = QStringLiteral("stream-2");
    QVERIFY(first != transitionId(rule(), boundary, observation));
    observation = input(1, true, {101, 0});
    observation.inputId = QStringLiteral("other-input");
    QVERIFY(first != transitionId(rule(), input(0, false), observation));

    // Delimiter-bearing valid IDs must not create ambiguous tuple concatenation.
    auto leftRule = rule();
    auto rightRule = rule();
    leftRule.projectId = QStringLiteral("a:b");
    leftRule.ruleId = QStringLiteral("c");
    rightRule.projectId = QStringLiteral("a");
    rightRule.ruleId = QStringLiteral("b:c");
    auto leftBoundary = input(0, false);
    auto leftObservation = input(1, true, {101, 0});
    leftBoundary.identity.projectId = leftObservation.identity.projectId = leftRule.projectId;
    auto rightBoundary = input(0, false);
    auto rightObservation = input(1, true, {101, 0});
    rightBoundary.identity.projectId = rightObservation.identity.projectId = rightRule.projectId;
    const auto leftId = transitionId(leftRule, leftBoundary, leftObservation);
    const auto rightId = transitionId(rightRule, rightBoundary, rightObservation);
    QVERIFY(!leftId.isEmpty());
    QVERIFY(!rightId.isEmpty());
    QVERIFY(leftId != rightId);
}

void TestAlarmStateMachine::elapsedDelayPreservesEvidenceAndRejectsStaleFence()
{
    auto r=rule(); r.activationDelayMillis=1000; r.recoveryDelayMillis=500;
    alarm::AlarmStateMachine machine(r);
    QVERIFY(baseline(machine,input(0,false)));
    const auto observation=input(1,true,{101,0});
    QVERIFY(machine.commit(machine.prepareLive(observation,{101,0})));
    const auto version=machine.state().rowVersion;
    QCOMPARE(machine.prepareElapsed(version,999,{200,0}).decision,alarm::AlarmDecision::DuplicateOrOld);
    QCOMPARE(machine.prepareElapsed(version,1000,{100,0}).decision,alarm::AlarmDecision::Invalid);
    QCOMPARE(machine.prepareElapsed(version+1,1000,{102,0}).decision,alarm::AlarmDecision::Conflict);
    const auto due=machine.prepareElapsed(version,1000,{102,0});
    QVERIFY(due.transition); QCOMPARE(due.transition->kind,alarm::AlarmTransitionKind::Activated);
    QCOMPARE(due.transition->inputId,QStringLiteral("alarm-delay"));
    QCOMPARE(due.state.lastSequence,quint64(1));
    QVERIFY(sameBooleanPoint(due.transition->point,observation.point));
    QVERIFY(!machine.state().active); // Preparation is not a durable commit.
    QVERIFY(machine.commit(due));
    alarm::AlarmState decoded;
    QVERIFY(alarm::AlarmStateMachine::decodeCheckpoint(r,machine.checkpoint(),&decoded));
    QCOMPARE(machine.prepareElapsed(machine.state().rowVersion,2000,{103,0}).decision,alarm::AlarmDecision::DuplicateOrOld);
    const auto normal=input(2,false,{104,0});
    QVERIFY(machine.commit(machine.prepareLive(normal,{104,0})));
    const auto recovery=machine.prepareElapsed(machine.state().rowVersion,500,{104,500000000});
    QVERIFY(recovery.transition); QCOMPARE(recovery.transition->kind,alarm::AlarmTransitionKind::Recovered);
    QVERIFY(sameBooleanPoint(recovery.transition->point,normal.point));
    QVERIFY(machine.commit(recovery));
    QVERIFY(machine.commit(machine.prepareLive(input(3,true,{105,0}),{105,0})));
    alarm::AlarmStateMachine restored(r); QVERIFY(restored.restoreStale(machine.checkpoint()));
    QCOMPARE(restored.prepareElapsed(restored.state().rowVersion,1000,{106,0}).decision,alarm::AlarmDecision::NotSynchronized);
    auto bad=input(4,true,{105,100000000}); bad.point.quality.validity=realtime::Validity::Bad;
    QVERIFY(machine.commit(machine.prepareLive(bad,{105,100000000})));
    QCOMPARE(machine.prepareElapsed(machine.state().rowVersion,1000,{106,0}).decision,alarm::AlarmDecision::NotSynchronized);
}

void TestAlarmStateMachine::heartbeatTimeoutRequiresLiveInputAndPreservesEvidence()
{
    auto r=rule();r.kind=alarm::AlarmConditionKind::HeartbeatTimeout;r.severity="warning";r.activationDelayMillis=1000;
    alarm::AlarmStateMachine machine(r);
    QVERIFY(baseline(machine,input(0,false)));QVERIFY(machine.state().indeterminate);
    QCOMPARE(machine.prepareElapsed(machine.state().rowVersion,5000,{200,0}).decision,alarm::AlarmDecision::NotSynchronized);
    const auto observation=input(1,false,{101,0});
    QVERIFY(machine.commit(machine.prepareLive(observation,{101,0})));
    QVERIFY(machine.state().pendingActive);QVERIFY(!machine.state().active);
    auto version=machine.state().rowVersion;
    QCOMPARE(machine.prepareElapsed(version,999,{200,0}).decision,alarm::AlarmDecision::DuplicateOrOld);
    QCOMPARE(machine.prepareElapsed(version,1000,{101,999999999}).decision,alarm::AlarmDecision::DuplicateOrOld);
    auto changed=machine.prepareLive(input(2,false,{102,0}),{102,0});QVERIFY(!changed.transition);QVERIFY(machine.commit(changed));
    QCOMPARE(machine.prepareElapsed(version,2000,{103,0}).decision,alarm::AlarmDecision::Conflict);
    auto due=machine.prepareElapsed(machine.state().rowVersion,1000,{103,0});QVERIFY(due.transition);
    QCOMPARE(due.transition->inputId,QStringLiteral("alarm-heartbeat-timeout"));
    QVERIFY(alarm::validateAlarmTransition(r,*due.transition));
    auto forged=*due.transition;forged.processedTime={102,0};QVERIFY(!alarm::validateAlarmTransition(r,forged));
    QCOMPARE(due.state.lastSequence,quint64(2));QCOMPARE(due.transition->point.receivedTime.seconds,qint64(102));
    QVERIFY(machine.commit(due));const auto occurrence=machine.state().occurrenceId;
    QVERIFY(machine.commit(machine.prepareAcknowledgement({occurrence,"user-1","ack-1",{103,0}})));
    auto recovered=machine.prepareLive(input(3,true,{104,0}),{104,0});QVERIFY(recovered.transition);
    QCOMPARE(recovered.transition->kind,alarm::AlarmTransitionKind::Recovered);
    QVERIFY(alarm::validateAlarmTransition(r,*recovered.transition));QVERIFY(machine.commit(recovered));
    QVERIFY(machine.state().acknowledged);QVERIFY(machine.state().pendingActive);
    alarm::AlarmState decoded;QVERIFY(alarm::AlarmStateMachine::decodeCheckpoint(r,machine.checkpoint(),&decoded));
    alarm::AlarmStateMachine restored(r);QVERIFY(restored.restoreStale(machine.checkpoint()));
    QCOMPARE(restored.prepareElapsed(restored.state().rowVersion,9999,{200,0}).decision,alarm::AlarmDecision::NotSynchronized);
    due=machine.prepareElapsed(machine.state().rowVersion,1000,{105,0});QVERIFY(due.transition);QVERIFY(machine.commit(due));
    QVERIFY(machine.state().occurrenceId!=occurrence);QVERIFY(!machine.state().acknowledged);
    auto bad=input(4,false,{106,0});bad.point.quality.test=true;
    QVERIFY(machine.commit(machine.prepareLive(bad,{106,0})));QVERIFY(machine.state().indeterminate);
    QVERIFY(!machine.state().pendingActive);QVERIFY(machine.state().active);
    auto replay=input(5,true,{107,0});replay.origin=alarm::AlarmInputOrigin::Replay;
    QCOMPARE(machine.prepareLive(replay,{107,0}).decision,alarm::AlarmDecision::ReplayRejected);
    QVERIFY(machine.commit(machine.prepareBoundary(input(5,true,{107,0}))));QVERIFY(machine.state().active);QVERIFY(machine.state().indeterminate);
}

void TestAlarmStateMachine::compoundConditionsKeepHysteresisQualityAndIntegerPrecision()
{
    auto r=rule();r.kind=alarm::AlarmConditionKind::Compound;r.severity="warning";r.combination=alarm::AlarmCombination::Any;
    r.conditions={{alarm::AlarmConditionKind::AnalogLow,10,1},{alarm::AlarmConditionKind::AnalogHigh,30,1}};
    auto sample=input(0,false);sample.point.value=20.0;
    alarm::AlarmStateMachine machine(r);QVERIFY(baseline(machine,sample));
    const auto send=[&](quint64 seq,double value){auto x=input(seq,false,{100+qint64(seq),0});x.point.value=value;return machine.prepareLive(x,{100+qint64(seq),0});};
    auto next=send(1,30);QVERIFY(next.transition);QVERIFY(machine.commit(next));
    next=send(2,29.5);QVERIFY(!next.transition);QVERIFY(machine.commit(next));QVERIFY(machine.state().active);
    next=send(3,29);QVERIFY(next.transition);QCOMPARE(next.transition->kind,alarm::AlarmTransitionKind::Recovered);QVERIFY(machine.commit(next));
    next=send(4,10);QVERIFY(next.transition);QVERIFY(machine.commit(next));
    next=send(5,11);QVERIFY(next.transition);QVERIFY(machine.commit(next));QVERIFY(!machine.state().active);
    auto bad=input(6,false,{106,0});bad.point.value=40.0;bad.point.quality.validity=realtime::Validity::Bad;
    next=machine.prepareLive(bad,{106,0});QVERIFY(!next.transition);QVERIFY(machine.commit(next));QVERIFY(machine.state().indeterminate);
    alarm::AlarmState decoded;QVERIFY(alarm::AlarmStateMachine::decodeCheckpoint(r,machine.checkpoint(),&decoded));
    r.combination=alarm::AlarmCombination::All;r.conditions={{alarm::AlarmConditionKind::AnalogHigh,10,1},{alarm::AlarmConditionKind::AnalogLow,30,1}};
    sample.point.value=20.0;QCOMPARE(alarm::evaluateAlarmCondition(r,sample.point,false),alarm::AlarmCondition::Abnormal);
    sample.point.value=9.0;QCOMPARE(alarm::evaluateAlarmCondition(r,sample.point,true),alarm::AlarmCondition::Normal);
    r.combination=alarm::AlarmCombination::Any;r.conditions={{alarm::AlarmConditionKind::IntegerHigh,0x1p63,0},{alarm::AlarmConditionKind::IntegerLow,-0x1p63,0}};
    sample.point.value=std::numeric_limits<qint64>::max();QCOMPARE(alarm::evaluateAlarmCondition(r,sample.point,false),alarm::AlarmCondition::Normal);
    sample.point.value=std::numeric_limits<qint64>::min();QCOMPARE(alarm::evaluateAlarmCondition(r,sample.point,false),alarm::AlarmCondition::Abnormal);
    sample.point.value=1.0;QCOMPARE(alarm::evaluateAlarmCondition(r,sample.point,false),alarm::AlarmCondition::Invalid);
    r.conditions[0].kind=alarm::AlarmConditionKind::AnalogHigh;QVERIFY(!alarm::validateAlarmRule(r));
    r.conditions[0].kind=alarm::AlarmConditionKind::Compound;QVERIFY(!alarm::validateAlarmRule(r));
}

QTEST_APPLESS_MAIN(TestAlarmStateMachine)
#include "test_alarm_state_machine.moc"
