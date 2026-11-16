#include "powercommscada/integration/forward/PointSnapshotInstaller.h"

#include "ForwardWireFields_p.h"

#include <utility>

namespace powercommscada::integration::forward_ {

bool PointSnapshotInstaller::install(
    PointSnapshotImage image, const ForwardWelcome &currentWelcome,
    const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
    realtime::PointPartitionStore *partition,
    PointBatchSequenceGate *sequenceGate, QString *error)
{
    const auto &caps = currentWelcome.negotiatedCapabilities;
    const bool subset = caps.contains(QStringLiteral("pointSnapshotSubsetV1"))
        && !caps.contains(QStringLiteral("alarmRecoveryAnchorV1"))
        && !caps.contains(QStringLiteral("recoveryObservationsV1"))
        && !caps.contains(QStringLiteral("recoveryObservationsV2"));
    if (!partition || !sequenceGate || image.sessionEpoch == 0
        || currentWelcome.sessionEpoch != image.sessionEpoch
        || currentWelcome.nodeId != image.identity.nodeId
        || currentWelcome.instanceId != image.identity.instanceId
        || currentWelcome.expectedConfigRevisions.value(image.identity.projectId)
               != image.identity.configRevision
        || (subset ? image.points.size() > trustedBindings.size()
                   : trustedBindings.size() != image.points.size())
        || image.points.size() > realtime::PointPartitionStore::MaximumPoints
        || image.sourceGenerations.size()
               > realtime::PointPartitionStore::MaximumSourceBindings)
        return wire::fail(u"快照安装会话、配置或容量无效", error);

    realtime::PointPartitionSnapshot candidate;
    candidate.identity = {image.identity.projectId, image.identity.nodeId,
                          image.identity.instanceId, image.identity.configRevision,
                          image.identity.streamId};
    candidate.snapshotId = image.snapshotId;
    candidate.sessionEpoch = image.sessionEpoch;
    candidate.nextSequence = image.nextSequence;
    candidate.sourceGenerations = std::move(image.sourceGenerations);
    candidate.points.reserve(image.points.size());
    for (auto it = image.points.begin(); it != image.points.end(); ++it) {
        PointSnapshotValue &input = it.value();
        const auto trusted = trustedBindings.constFind(it.key());
        if (trusted == trustedBindings.cend() || input.pointId != it.key()
            || input.bindingId != trusted->bindingId
            || input.channelId != trusted->channelId
            || !wire::sourceValue(trusted->sourceProtocol,trusted->valueKind,input.value,input.quality,trusted->typeId,input.sourceTime)
            || (trusted->sourceProtocol=="iec61850" && !currentWelcome.negotiatedCapabilities.contains("iec61850DataV1"))
            || !candidate.sourceGenerations.contains(input.bindingId)
            || candidate.sourceGenerations.value(input.bindingId)
                   != input.sourceGeneration)
            return wire::fail(u"快照安装点位归属或来源代次无效", error);
        realtime::PointState point;
        point.pointId = input.pointId;
        point.bindingId = input.bindingId;
        point.channelId = input.channelId;
        point.sourceGeneration = input.sourceGeneration;
        point.value = std::move(input.value);
        point.quality = std::move(input.quality);
        point.sourceTime = std::move(input.sourceTime);
        point.receivedTime = input.receivedTime;
        candidate.points.insert(it.key(), std::move(point));
    }
    if (sequenceGate->nextSequence() > candidate.nextSequence)
        return wire::fail(u"快照安装游标落后于已接收增量", error);
    PointBatchSequenceGate preparedGate;
    if (!preparedGate.establishFromSnapshot(image.identity, candidate.nextSequence,
                                            candidate.sourceGenerations))
        return wire::fail(u"快照无法建立增量序号闸门", error);
    if (!partition->installSnapshot(std::move(candidate), error))
        return false;
    *sequenceGate = std::move(preparedGate);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::integration::forward_
