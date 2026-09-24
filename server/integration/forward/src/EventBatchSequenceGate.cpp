#include "powercommscada/integration/forward/EventBatchSequenceGate.h"

#include <QRegularExpression>
#include <QSet>

#include <limits>

namespace powercommscada::integration::forward_ {
namespace {

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value.toString()).hasMatch();
}

bool validIdentity(const PointStreamIdentity &identity)
{
    return stableId(identity.projectId) && stableId(identity.nodeId)
        && stableId(identity.instanceId) && stableId(identity.configRevision)
        && stableId(identity.streamId);
}

bool sameIdentity(const PointStreamIdentity &identity, const EventBatch &batch)
{
    return identity.projectId == batch.projectId
        && identity.nodeId == batch.nodeId
        && identity.instanceId == batch.instanceId
        && identity.configRevision == batch.configRevision
        && identity.streamId == batch.streamId;
}

bool validKey(QStringView key)
{
    return (key.startsWith(u"b:") || key.startsWith(u"c:"))
        && stableId(key.mid(2));
}

bool validCheckpoint(const EventSequenceCheckpoint &checkpoint)
{
    if (!validIdentity(checkpoint.identity)
        || checkpoint.sourceGenerations.size()
               > EventBatchSequenceGate::MaximumSourceKeys
        || (checkpoint.sequenceExhausted
            && checkpoint.nextSequence
                   != std::numeric_limits<quint64>::max())) {
        return false;
    }
    for (auto it = checkpoint.sourceGenerations.cbegin();
         it != checkpoint.sourceGenerations.cend(); ++it) {
        if (!validKey(it.key())) return false;
    }
    return true;
}

QString sourceKey(const ForwardEvent &event)
{
    return event.bindingId ? QStringLiteral("b:") + *event.bindingId
                           : QStringLiteral("c:") + event.channelId;
}

}  // namespace

EventBatchGateDecision EventBatchSequenceGate::inspect(
    const EventSequenceCheckpoint &trustedCheckpoint,
    const EventBatch &batch, EventReceivePhase phase)
{
    EventBatchGateDecision decision;
    decision.proposedCheckpoint = trustedCheckpoint;
    if (!validCheckpoint(trustedCheckpoint)
        || (phase != EventReceivePhase::Recovering
            && phase != EventReceivePhase::Live)) {
        return decision;
    }
    if (trustedCheckpoint.gapLocked) {
        decision.outcome = EventBatchGateOutcome::ResyncRequired;
        return decision;
    }
    if (!sameIdentity(trustedCheckpoint.identity, batch)) {
        decision.outcome = EventBatchGateOutcome::ContextMismatch;
        return decision;
    }
    if (batch.events.isEmpty()
        || batch.events.size() > EventBatchCodec::MaximumEvents) {
        decision.proposedCheckpoint.gapLocked = true;
        decision.outcome = EventBatchGateOutcome::ResyncRequired;
        return decision;
    }
    const quint64 first = batch.events.constFirst().sequence;
    const quint64 last = batch.events.constLast().sequence;
    if (trustedCheckpoint.sequenceExhausted
        || last < trustedCheckpoint.nextSequence
        || first < trustedCheckpoint.nextSequence) {
        decision.outcome = EventBatchGateOutcome::HistoricalLookupRequired;
        return decision;
    }
    if (first != trustedCheckpoint.nextSequence) {
        decision.proposedCheckpoint.gapLocked = true;
        decision.outcome = EventBatchGateOutcome::ResyncRequired;
        return decision;
    }

    QHash<QString, quint64> stagedGenerations;
    QSet<QString> batchEventIds;
    qsizetype newKeys = 0;
    quint64 expected = trustedCheckpoint.nextSequence;
    bool exhausted = false;
    decision.historicalOnly.reserve(batch.events.size());
    for (const ForwardEvent &event : batch.events) {
        if (exhausted || event.sequence != expected
            || !stableId(event.eventId)
            || !stableId(event.effectiveConfigRevision)
            || !stableId(event.channelId)
            || (event.bindingId && !stableId(*event.bindingId))
            || batchEventIds.contains(event.eventId)
            || (event.origin != EventOrigin::Live
                && event.origin != EventOrigin::Replay)) {
            decision.proposedCheckpoint.gapLocked = true;
            decision.historicalOnly.clear();
            decision.outcome = EventBatchGateOutcome::ResyncRequired;
            return decision;
        }
        batchEventIds.insert(event.eventId);
        const QString key = sourceKey(event);
        const auto stagedIt = stagedGenerations.constFind(key);
        const auto currentIt = trustedCheckpoint.sourceGenerations.constFind(key);
        const bool known = stagedIt != stagedGenerations.cend()
            || currentIt != trustedCheckpoint.sourceGenerations.cend();
        const quint64 currentGeneration = stagedIt != stagedGenerations.cend()
            ? *stagedIt : currentIt != trustedCheckpoint.sourceGenerations.cend()
                ? *currentIt : 0;
        if (!known && trustedCheckpoint.sourceGenerations.size() + newKeys
                          >= MaximumSourceKeys) {
            decision.proposedCheckpoint.gapLocked = true;
            decision.historicalOnly.clear();
            decision.outcome = EventBatchGateOutcome::CapacityExceeded;
            return decision;
        }
        if (!known) ++newKeys;
        const bool oldGeneration = known
            && event.sourceGeneration < currentGeneration;
        if (!oldGeneration)
            stagedGenerations.insert(key, event.sourceGeneration);
        decision.historicalOnly.push_back(
            phase == EventReceivePhase::Recovering
            || event.origin == EventOrigin::Replay || oldGeneration
            || event.effectiveConfigRevision != batch.configRevision);
        if (expected == std::numeric_limits<quint64>::max())
            exhausted = true;
        else
            ++expected;
    }

    for (auto it = stagedGenerations.cbegin();
         it != stagedGenerations.cend(); ++it) {
        decision.proposedCheckpoint.sourceGenerations.insert(it.key(),
                                                              it.value());
    }
    decision.proposedCheckpoint.nextSequence = expected;
    decision.proposedCheckpoint.sequenceExhausted = exhausted;
    decision.outcome = EventBatchGateOutcome::AcceptedCandidate;
    return decision;
}

}  // namespace powercommscada::integration::forward_
