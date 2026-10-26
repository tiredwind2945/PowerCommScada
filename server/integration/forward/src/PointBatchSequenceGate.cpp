#include "powercommscada/integration/forward/PointBatchSequenceGate.h"

#include <QRegularExpression>

#include <limits>

namespace powercommscada::integration::forward_ {
namespace {

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}

bool valid(const PointStreamIdentity &identity)
{
    return stableId(identity.projectId) && stableId(identity.nodeId)
        && stableId(identity.instanceId) && stableId(identity.configRevision)
        && stableId(identity.streamId);
}

bool matches(const PointStreamIdentity &identity,
             const PointUpdateBatch &batch)
{
    return identity.projectId == batch.projectId
        && identity.nodeId == batch.nodeId
        && identity.instanceId == batch.instanceId
        && identity.configRevision == batch.configRevision
        && identity.streamId == batch.streamId;
}

}  // namespace

bool PointBatchSequenceGate::establishFromSnapshot(
    PointStreamIdentity identity, quint64 nextSequence,
    QHash<QString, quint64> sourceGenerations)
{
    if (!valid(identity) || sourceGenerations.size() > MaximumSourceBindings)
        return false;
    for (auto it = sourceGenerations.cbegin();
         it != sourceGenerations.cend(); ++it) {
        if (!stableId(it.key())) return false;
    }
    m_identity = std::move(identity);
    m_sourceGenerations = std::move(sourceGenerations);
    m_nextSequence = nextSequence;
    m_initialized = true;
    m_resyncRequired = false;
    m_exhausted = false;
    return true;
}

PointBatchGateOutcome PointBatchSequenceGate::inspect(
    const PointUpdateBatch &batch)
{
    if (!m_initialized) return PointBatchGateOutcome::AwaitingSnapshot;
    if (m_resyncRequired) return PointBatchGateOutcome::ResyncRequired;
    if (!matches(m_identity, batch))
        return PointBatchGateOutcome::ContextMismatch;
    if (batch.updates.isEmpty()
        || batch.updates.size() > PointUpdateBatchCodec::MaximumUpdates) {
        m_resyncRequired = true;
        return PointBatchGateOutcome::ResyncRequired;
    }

    const quint64 first = batch.updates.constFirst().sequence;
    const quint64 last = batch.updates.constLast().sequence;
    if (m_exhausted || last < m_nextSequence)
        return PointBatchGateOutcome::Duplicate;
    if (first != m_nextSequence) {
        m_resyncRequired = true;
        return PointBatchGateOutcome::ResyncRequired;
    }

    QHash<QString, quint64> staged;
    qsizetype newBindings = 0;
    quint64 expected = m_nextSequence;
    bool exhausted = false;
    for (const PointUpdate &update : batch.updates) {
        if (exhausted || update.sequence != expected
            || !stableId(update.bindingId)) {
            m_resyncRequired = true;
            return PointBatchGateOutcome::ResyncRequired;
        }
        const auto stagedIt = staged.constFind(update.bindingId);
        const auto currentIt = m_sourceGenerations.constFind(update.bindingId);
        const bool known = stagedIt != staged.cend()
            || currentIt != m_sourceGenerations.cend();
        const quint64 currentGeneration = stagedIt != staged.cend()
            ? *stagedIt : currentIt != m_sourceGenerations.cend()
                ? *currentIt : 0;
        if (known && update.sourceGeneration < currentGeneration) {
            m_resyncRequired = true;
            return PointBatchGateOutcome::ResyncRequired;
        }
        if (!known && m_sourceGenerations.size() + newBindings
                          >= MaximumSourceBindings) {
            m_resyncRequired = true;
            return PointBatchGateOutcome::CapacityExceeded;
        }
        if (!known) ++newBindings;
        if (!known || update.sourceGeneration != currentGeneration)
            staged.insert(update.bindingId, update.sourceGeneration);
        if (expected == std::numeric_limits<quint64>::max())
            exhausted = true;
        else
            ++expected;
    }

    for (auto it = staged.cbegin(); it != staged.cend(); ++it)
        m_sourceGenerations.insert(it.key(), it.value());
    m_nextSequence = expected;
    m_exhausted = exhausted;
    return PointBatchGateOutcome::Accepted;
}

void PointBatchSequenceGate::clear()
{
    m_identity = {};
    m_sourceGenerations.clear();
    m_nextSequence = 0;
    m_initialized = false;
    m_resyncRequired = false;
    m_exhausted = false;
}

}  // namespace powercommscada::integration::forward_
