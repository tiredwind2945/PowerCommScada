#include "ParsedFrame_p.h"
#include "powercommscada/integration/forward/PointBatchApplier.h"

#include "ForwardWireFields_p.h"

#include <utility>

namespace powercommscada::integration::forward_ {
namespace {

PointBatchApplyOutcome reject(QStringView reason, QString *error)
{
    wire::fail(reason, error);
    return PointBatchApplyOutcome::Rejected;
}

bool sameIdentity(const realtime::PointPartitionIdentity &identity,
                  const PointUpdateBatch &batch)
{
    return identity.projectId == batch.projectId
        && identity.nodeId == batch.nodeId
        && identity.instanceId == batch.instanceId
        && identity.configRevision == batch.configRevision
        && identity.streamId == batch.streamId;
}

}  // namespace

PointBatchApplyOutcome PointBatchApplier::apply(
    QByteArrayView payload, const ForwardSessionGuard &session,
    const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
    realtime::PointPartitionStore *partition,
    PointBatchSequenceGate *sequenceGate, QString *error,
    realtime::PointPartitionBatch *applied)
{
    if (applied) *applied = {};
    if (!partition || !sequenceGate)
        return reject(u"实时分区或序号闸门缺失", error);
    if (payload.isEmpty() || payload.size() > PointUpdateBatchCodec::MaximumPayloadBytes)
        return reject(u"点值批次大小超限", error);
    return wire::ParsedFrame(payload).applyUpdates(session, trustedBindings, partition,
                                                   sequenceGate, error, applied);
}

PointBatchApplyOutcome wire::ParsedFrame::applyUpdates(
    const ForwardSessionGuard &session, const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
    realtime::PointPartitionStore *partition, PointBatchSequenceGate *sequenceGate,
    QString *error, realtime::PointPartitionBatch *applied) const
{
    PointUpdateBatch decoded;
    if (!decodeUpdates(&decoded, error))
        return PointBatchApplyOutcome::Rejected;
    if (!session.allowsPointBatch(decoded, payload.size()))
        return reject(u"当前会话不允许该点值批次", error);
    const ForwardWelcome *welcome = session.welcome();
    const auto current = partition->readView();
    if (!welcome || !current) {
        wire::fail(u"尚无当前快照分区", error);
        return PointBatchApplyOutcome::AwaitingSnapshot;
    }
    if (current.sessionEpoch() != welcome->sessionEpoch
        || current.availability() != realtime::PartitionAvailability::Current) {
        partition->markStale();
        wire::fail(u"实时分区会话已变化或待同步", error);
        return PointBatchApplyOutcome::AwaitingSnapshot;
    }
    if (!sameIdentity(current.identity(), decoded))
        return reject(u"点值批次不属于当前实时分区", error);

    PointBatchSequenceGate candidateGate = *sequenceGate;
    const PointBatchGateOutcome gateOutcome = candidateGate.inspect(decoded);
    if (gateOutcome == PointBatchGateOutcome::Duplicate) {
        if (error) error->clear();
        return PointBatchApplyOutcome::Duplicate;
    }
    if (gateOutcome == PointBatchGateOutcome::AwaitingSnapshot) {
        partition->markStale();
        wire::fail(u"增量闸门尚无可信快照", error);
        return PointBatchApplyOutcome::AwaitingSnapshot;
    }
    if (gateOutcome == PointBatchGateOutcome::ContextMismatch)
        return reject(u"增量闸门流上下文不符", error);
    if (gateOutcome != PointBatchGateOutcome::Accepted) {
        *sequenceGate = std::move(candidateGate);
        partition->markStale();
        wire::fail(u"点值增量不连续，必须重同步", error);
        return PointBatchApplyOutcome::ResyncRequired;
    }

    realtime::PointPartitionBatch batch;
    batch.identity = current.identity();
    batch.sessionEpoch = welcome->sessionEpoch;
    batch.updates.reserve(decoded.updates.size());
    for (PointUpdate &input : decoded.updates) {
        const auto trusted = trustedBindings.constFind(input.pointId);
        if (trusted == trustedBindings.cend()
            || trusted->bindingId != input.bindingId
            || trusted->channelId != input.channelId
            || !wire::sourceValue(trusted->sourceProtocol,trusted->valueKind,input.value,input.quality,trusted->typeId,input.sourceTime)
            || (trusted->sourceProtocol=="iec61850" && !welcome->negotiatedCapabilities.contains("iec61850DataV1"))) {
            partition->markStale();
            wire::fail(u"点值增量归属不符合已发布配置", error);
            return PointBatchApplyOutcome::ResyncRequired;
        }
        realtime::PointPartitionUpdate update;
        update.sequence = input.sequence;
        update.point.pointId = std::move(input.pointId);
        update.point.bindingId = std::move(input.bindingId);
        update.point.channelId = std::move(input.channelId);
        update.point.sourceGeneration = input.sourceGeneration;
        update.point.value = std::move(input.value);
        update.point.quality = std::move(input.quality);
        update.point.sourceTime = std::move(input.sourceTime);
        update.point.receivedTime = input.receivedTime;
        batch.updates.push_back(std::move(update));
    }
    const bool stored = applied ? partition->applyUpdates(batch, error)
                                : partition->applyUpdates(std::move(batch), error);
    if (!stored) {
        partition->markStale();
        return PointBatchApplyOutcome::ResyncRequired;
    }
    *sequenceGate = std::move(candidateGate);
    if (applied) *applied = std::move(batch);
    if (error) error->clear();
    return PointBatchApplyOutcome::Applied;
}

}  // namespace powercommscada::integration::forward_
