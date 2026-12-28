#include "powercommscada/integration/forward/PointSnapshotStaging.h"

#include "ForwardWireFields_p.h"
#include "powercomm/forwardwire/PointCoverageCatalog.h"

#include <QJsonValue>
#include <QSet>

#include <utility>

namespace powercommscada::integration::forward_ {
namespace {

bool validId(const QString &value)
{
    QString parsed;
    return wire::id(QJsonValue(value), &parsed);
}

}  // namespace

void PointSnapshotStaging::clear()
{
    m_verifier.clear();
    m_trustedBindings.clear();
    m_image = {};
    m_sessionEpoch = 0;
    m_maxBatchBytes = 0;
    m_receiving = false;
    m_complete = false;
}

bool PointSnapshotStaging::reject(QStringView reason, QString *error)
{
    clear();
    return wire::fail(reason, error);
}

bool PointSnapshotStaging::sameSession(const ForwardWelcome &welcome) const
{
    return m_sessionEpoch != 0 && welcome.sessionEpoch == m_sessionEpoch
        && welcome.maxBatchBytes == m_maxBatchBytes
        && welcome.nodeId == m_image.identity.nodeId
        && welcome.instanceId == m_image.identity.instanceId
        && welcome.expectedConfigRevisions.value(m_image.identity.projectId)
               == m_image.identity.configRevision;
}

bool PointSnapshotStaging::begin(
    QByteArrayView payload, const ForwardWelcome &currentWelcome,
    const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
    QString *error, PointSnapshotScope scope)
{
    clear();
    if (trustedBindings.size() > PointSnapshotTransferCodec::MaximumPoints)
        return wire::fail(u"可信点位数量超限", error);
    QSet<QString> pointIds;
    QHash<QString, QString> channelsByBinding;
    for (auto it = trustedBindings.cbegin(); it != trustedBindings.cend(); ++it) {
        const TrustedSnapshotBinding &binding = it.value();
        if (!validId(it.key()) || !validId(binding.bindingId)
            || !validId(binding.channelId))
            return wire::fail(u"可信点位归属标识无效", error);
        const auto channel = channelsByBinding.constFind(binding.bindingId);
        if (channel != channelsByBinding.cend() && *channel != binding.channelId)
            return wire::fail(u"可信配置中同一绑定归属多个通道", error);
        channelsByBinding.insert(binding.bindingId, binding.channelId);
        pointIds.insert(it.key());
    }
    if (!m_verifier.begin(payload, currentWelcome, pointIds, error, scope)) {
        m_verifier.clear();
        return false;
    }
    PointSnapshotBoundary boundary;
    // verifier 已确认可解码；单独读取边界以固定暂存映像标识。
    if (!PointSnapshotTransferCodec::decodeBegin(payload, &boundary, error, scope))
        return reject(u"快照边界无法读取", error);
    if (boundary.schemaVersion == 3) {
        QVector<PowerComm::ForwardWire::PointCoverageBinding> catalog;
        catalog.reserve(trustedBindings.size());
        for (auto it = trustedBindings.cbegin(); it != trustedBindings.cend(); ++it)
            catalog.append({it.key(), it->bindingId, it->channelId, it->sourceProtocol, it->valueKind, it->typeId});
        if (boundary.catalogDigest != PowerComm::ForwardWire::pointCoverageCatalogDigest(
                boundary.identity.projectId, boundary.identity.configRevision, boundary.identity.nodeId, std::move(catalog)))
            return reject(u"覆盖目录摘要不符合已发布配置", error);
        m_image.catalogDigest = boundary.catalogDigest;
    }
    m_trustedBindings = trustedBindings;
    m_image.identity = std::move(boundary.identity);
    m_image.snapshotId = std::move(boundary.snapshotId);
    m_image.sessionEpoch = currentWelcome.sessionEpoch;
    m_image.nextSequence = boundary.nextSequence;
    m_image.points.reserve(boundary.pointCount);
    m_sessionEpoch = currentWelcome.sessionEpoch;
    m_maxBatchBytes = currentWelcome.maxBatchBytes;
    m_receiving = true;
    if (error) error->clear();
    return true;
}

bool PointSnapshotStaging::acceptChunk(QByteArrayView payload,
                                        const ForwardWelcome &currentWelcome,
                                        QString *error)
{
    if (!m_receiving || !sameSession(currentWelcome))
        return reject(u"快照会话已变化或不可接收", error);
    PointSnapshotChunk chunk;
    if (!m_verifier.acceptChunk(payload, &chunk, error)) {
        clear();
        return false;
    }
    // 先核对整块，再写入暂存区；任何异常都清空前面所有分块。
    for (const PointSnapshotValue &point : chunk.points) {
        const auto trusted = m_trustedBindings.constFind(point.pointId);
        if (trusted == m_trustedBindings.cend()
            || trusted->bindingId != point.bindingId
            || trusted->channelId != point.channelId
            || (point.observed && !wire::sourceValue(trusted->sourceProtocol,trusted->valueKind,point.value,point.quality,trusted->typeId,point.sourceTime))
            || (trusted->sourceProtocol=="iec61850" && !currentWelcome.negotiatedCapabilities.contains("iec61850DataV1")))
            return reject(u"快照点位绑定或通道不符合已发布配置", error);
    }
    for (PointSnapshotValue &point : chunk.points) {
        const QString pointId = point.pointId;
        m_image.points.insert(pointId, std::move(point));
    }
    if (error) error->clear();
    return true;
}

bool PointSnapshotStaging::finish(QByteArrayView payload,
                                   const PointSnapshotCursor &cursor,
                                   const ForwardWelcome &currentWelcome,
                                   QString *error)
{
    if (!m_receiving || !sameSession(currentWelcome))
        return reject(u"快照会话已变化或不可结束", error);
    if (!m_verifier.finish(payload, cursor, error)) {
        clear();
        return false;
    }
    m_image.sourceGenerations = cursor.generationsFromSnapshot
        ? m_verifier.verifiedGenerations() : cursor.sourceGenerations;
    m_receiving = false;
    m_complete = true;
    m_trustedBindings.clear();
    if (error) error->clear();
    return true;
}

bool PointSnapshotStaging::takeCompleted(const ForwardWelcome &currentWelcome,
                                          PointSnapshotImage *image)
{
    if (!image || !m_complete) return false;
    if (!sameSession(currentWelcome)) {
        clear();
        return false;
    }
    *image = std::move(m_image);
    clear();
    return true;
}

}  // namespace powercommscada::integration::forward_
