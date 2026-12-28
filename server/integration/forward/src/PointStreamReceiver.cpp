#include "ParsedFrame_p.h"
#include "powercommscada/integration/forward/PointStreamReceiver.h"
#include "powercommscada/integration/forward/PointEvidenceBatch.h"
#include "ForwardWireFields_p.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

#include <utility>

namespace powercommscada::integration::forward_ {
namespace {

PointStreamReceiver::Outcome fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return PointStreamReceiver::Outcome::Rejected;
}

}  // namespace

PointStreamReceiver::PointStreamReceiver(
    QHash<QString, TrustedSnapshotBinding> bindings,
    std::shared_ptr<realtime::PointPartitionStore> partition)
    : m_bindings(std::move(bindings)),
      m_partition(partition ? std::move(partition)
                            : std::make_shared<realtime::PointPartitionStore>())
{
}

PointStreamReceiver::Outcome PointStreamReceiver::receive(
    QByteArrayView payload, const ForwardSessionGuard &session, QString *error,
    realtime::PointPartitionBatch *applied, realtime::PointEvidenceBatch *evidence,
    const realtime::PointPartitionStore::EvidenceAdmission &admission)
{
    if (applied) *applied = {};
    if (evidence) *evidence = {};
    const ForwardWelcome *welcome = session.welcome();
    if (!welcome || payload.isEmpty()
        || payload.size() > PointUpdateBatchCodec::MaximumPayloadBytes
        || payload.size() > welcome->maxBatchBytes)
        return fail(u"点值会话或消息容量无效", error);
    return receiveFrame(wire::ParsedFrame(payload), session, error, applied, evidence, admission);
}

PointStreamReceiver::Outcome PointStreamReceiver::beginSnapshot(
    const wire::ParsedFrame &frame, const ForwardSessionGuard &session, QString *error)
{
    const auto &welcome = *session.welcome();
    const auto &caps = welcome.negotiatedCapabilities;
    const bool early = frame.document.object().contains(QStringLiteral("recoveryDisplayOnly"));
    const bool switching = m_recovery == RecoveryDisplay::Showing;
    if (m_recovery == RecoveryDisplay::Receiving || m_recovery == RecoveryDisplay::Switching
        || m_recovery == RecoveryDisplay::Complete)
        return fail(u"恢复快照不得交错或回切", error);

    if (early && (m_recovery != RecoveryDisplay::Eligible
                  || !caps.contains(QStringLiteral("recoveryPointDisplayV1"))))
        return fail(u"恢复显示未协商或重复", error);
    auto scope = early ? PointSnapshotScope::RecoveryDisplay : PointSnapshotScope::Complete;
    PointSnapshotBoundary begin;
    if (!PointSnapshotTransferCodec::decodeBegin(frame.payload, &begin, error, scope)
        || !session.allowsPointStream(begin.identity))
        return fail(u"快照来源实际修订与可信会话不符", error);
    if (switching) {
        const auto display = m_displayPartition->readView();
        if (begin.schemaVersion == 3 || !display || display.availability() != realtime::PartitionAvailability::Current
            || display.sessionEpoch() != welcome.sessionEpoch
            || display.identity().streamId == begin.identity.streamId
            || display.snapshotId() == begin.snapshotId)
            return fail(u"恢复显示移交必须在当前会话另建业务流和快照", error);
    }
    const bool subset = !early && !switching && begin.schemaVersion != 3
        && (caps.contains(QStringLiteral("pointDisplaySubsetV1"))
            || (caps.contains(QStringLiteral("pointSnapshotSubsetV1"))
                && !caps.contains(QStringLiteral("alarmRecoveryAnchorV1"))
                && !caps.contains(QStringLiteral("recoveryObservationsV1"))
                && !caps.contains(QStringLiteral("recoveryObservationsV2"))));
    if (subset) scope = PointSnapshotScope::AllowSubset;
    if (!m_staging.begin(frame.payload, welcome, m_bindings, error, scope))
        return Outcome::Rejected;
    m_hasCursor = false;
    m_cursor = {};
    m_partition->markStale();
    if (switching) {
        // Keep the last validated display visible until the complete new image
        // and cursor have passed validation. No updates may cross this fence.
        m_recovery = RecoveryDisplay::Switching;
    } else {
        m_recovery = early ? RecoveryDisplay::Receiving : RecoveryDisplay::Disabled;
        m_displayPartition.reset();
        if (early || (subset && caps.contains(QStringLiteral("pointDisplaySubsetV1"))
                      && begin.pointCount < m_bindings.size()))
            m_displayPartition = std::make_shared<realtime::PointPartitionStore>();
    }
    return Outcome::AwaitingSnapshot;
}

PointStreamReceiver::Outcome PointStreamReceiver::receiveFrame(
    const wire::ParsedFrame &frame, const ForwardSessionGuard &session, QString *error,
    realtime::PointPartitionBatch *applied, realtime::PointEvidenceBatch *evidence,
    const realtime::PointPartitionStore::EvidenceAdmission &admission)
{
    if (applied) *applied = {};
    if (evidence) *evidence = {};
    const auto payload = frame.payload;
    const auto *welcome = session.welcome();
    if (!welcome || payload.isEmpty() || payload.size() > PointUpdateBatchCodec::MaximumPayloadBytes
        || payload.size() > welcome->maxBatchBytes)
        return fail(u"点值会话或消息容量无效", error);
    const auto &document = frame.document;
    if (!document.isObject())
        return fail(u"点值消息不是有效 JSON 对象", error);
    const QString type = document.object().value(QStringLiteral("messageType")).toString();
    if (type == QStringLiteral("BeginPointSnapshot"))
        return beginSnapshot(frame, session, error);
    const bool switching = m_recovery == RecoveryDisplay::Switching;
    if ((switching || m_recovery == RecoveryDisplay::Receiving)
        && (type == QStringLiteral("PointUpdateBatch") || (m_hasCursor && type != QStringLiteral("EndPointSnapshot"))))
        return fail(u"恢复快照未完整接收或游标顺序无效", error);
    if (type == QStringLiteral("PointSnapshotChunk")) {
        if (!m_staging.acceptChunk(payload, *welcome, error))
            return Outcome::Rejected;
        return Outcome::AwaitingSnapshot;
    }
    if (type == QStringLiteral("PointSnapshotCursor")) {
        PointSnapshotCursor cursor;
        if (m_recovery == RecoveryDisplay::Showing || m_recovery == RecoveryDisplay::Complete
            || !PointSnapshotCursorCodec::decode(payload, &cursor, error)
            || !session.allowsSnapshotCursor(cursor)) {
            m_staging.clear();
            m_hasCursor = false;
            return fail(u"快照游标不属于当前会话", error);
        }
        m_cursor = std::move(cursor);
        m_hasCursor = true;
        return Outcome::AwaitingSnapshot;
    }
    if (type == QStringLiteral("EndPointSnapshot")) {
        if (!m_hasCursor || !m_staging.finish(payload, m_cursor, *welcome, error)) {
            m_staging.clear();
            m_hasCursor = false;
            return Outcome::Rejected;
        }
        PointSnapshotImage image;
        m_hasCursor = false;
        const auto &target = m_displayPartition && !switching ? m_displayPartition : m_partition;
        PointBatchSequenceGate businessGate;
        if (!m_staging.takeCompleted(*welcome, &image))
            return fail(u"快照暂存已失效", error);
        if (switching && image.sourceGenerations != m_displayPartition->readView().sourceGenerations())
            return fail(u"恢复显示移交时来源代次已变化", error);
        if (!PointSnapshotInstaller::install(std::move(image), *welcome, m_bindings,
                                             target.get(), switching ? &businessGate : &m_gate, error)) {
            m_partition->markStale();
            return Outcome::Rejected;
        }
        if (switching) {
            m_gate = std::move(businessGate);
            m_displayPartition.reset();
            m_recovery = RecoveryDisplay::Complete;
            if (welcome->negotiatedCapabilities.contains(QStringLiteral("recoveryPointPreviewV1")))
                m_previewWindow = PreviewWindow::Handoff;
        } else if (m_recovery == RecoveryDisplay::Receiving) {
            m_recovery = RecoveryDisplay::Showing;
        }
        return Outcome::SnapshotInstalled;
    }
    if (type == QStringLiteral("PointDependencyEvidenceBatch")) {
        // A consumer must explicitly accept typed lifecycle evidence. Never
        // turn status or recovery baselines into legacy observation batches.
        if (!evidence || !welcome->negotiatedCapabilities.contains(QStringLiteral("pointDependencyIsolationV1"))
            || m_displayPartition) return fail(u"未协商点依赖证据或未接入消费者", error);
        realtime::PointEvidenceBatch decoded;
        if (!frame.decodeEvidence(&decoded, error)) {
            m_partition->markStale(); return Outcome::ResyncRequired;
        }
        const auto &id = decoded.identity;
        if (!session.allowsPointStream({id.projectId, id.nodeId, id.instanceId, id.configRevision, id.streamId}))
            return fail(u"点覆盖证据不属于当前授权流", error);
        decoded.sessionEpoch = welcome->sessionEpoch;
        for (const auto &change : decoded.changes) {
            if (!change.observation) continue;
            const auto &point = *change.observation;
            const auto trusted = m_bindings.constFind(point.pointId);
            if (trusted == m_bindings.cend() || point.bindingId != trusted->bindingId || point.channelId != trusted->channelId
                || !wire::sourceValue(trusted->sourceProtocol, trusted->valueKind, point.value, point.quality, trusted->typeId, point.sourceTime)
                || (trusted->sourceProtocol == "iec61850" && !welcome->negotiatedCapabilities.contains("iec61850DataV1"))) {
                m_partition->markStale(); return fail(u"点覆盖观测不符合发布配置", error);
            }
        }
        if (!(admission ? m_partition->admitEvidence(decoded, admission, error)
                       : m_partition->applyEvidence(decoded, error))) {
            m_partition->markStale(); return Outcome::ResyncRequired;
        }
        *evidence = std::move(decoded);
        return Outcome::EvidenceApplied;
    }
    if (type == QStringLiteral("PointUpdateBatch")) {
        // Exact batch boundaries are fixed by the preview. Reject any
        // substitution before the business partition or consumers can see it.
        if (m_preview && QCryptographicHash::hash(frame.document.toJson(QJsonDocument::Compact),
                    QCryptographicHash::Sha256) != m_preview->digests.head())
            return fail(u"业务批次与已验证的预览不符", error);
        const auto outcome = frame.applyUpdates(session, m_bindings,
                                                      (m_displayPartition ? m_displayPartition : m_partition).get(), &m_gate,
                                                      error, applied);
        switch (outcome) {
        case PointBatchApplyOutcome::Applied:
            if (m_preview) {
                m_preview->digests.dequeue();
                if (m_preview->digests.isEmpty()) m_preview.reset();
            }
            if (!m_preview) m_previewWindow = PreviewWindow::Closed;
            return Outcome::BatchApplied;
        case PointBatchApplyOutcome::Duplicate: return Outcome::Duplicate;
        case PointBatchApplyOutcome::AwaitingSnapshot: return Outcome::AwaitingSnapshot;
        case PointBatchApplyOutcome::ResyncRequired: return Outcome::ResyncRequired;
        case PointBatchApplyOutcome::Rejected: return Outcome::Rejected;
        }
    }
    return fail(u"不支持的点值消息类型", error);
}

bool PointStreamReceiver::allowDeferredPreview(const ForwardWelcome &welcome)
{
    if (m_previewWindow != PreviewWindow::Closed || m_preview || m_displayPartition
        || !welcome.negotiatedCapabilities.contains(QStringLiteral("pointAckPreviewV1")))
        return false;
    const auto view = m_partition->readView();
    if (!view || view.availability() != realtime::PartitionAvailability::Current
        || view.sessionEpoch() != welcome.sessionEpoch || view.nextSequence() <= 1
        || !view.catalogDigest().isEmpty() || view.pointCount() != m_bindings.size())
        return false;
    m_previewWindow = PreviewWindow::DeferredAck;
    return true;
}

bool PointStreamReceiver::applyPreview(const wire::ParsedFrame &frame,
    const ForwardSessionGuard &session, realtime::PointPartitionBatch *applied)
{
    const auto *welcome = session.welcome();
    if (!welcome || !applied || m_previewWindow == PreviewWindow::Closed
        || (m_previewWindow == PreviewWindow::Handoff && m_recovery != RecoveryDisplay::Complete)
        || (m_previewWindow == PreviewWindow::DeferredAck
            && !welcome->negotiatedCapabilities.contains(QStringLiteral("pointAckPreviewV1")))
        || frame.payload.size() > welcome->maxBatchBytes
        || !welcome->negotiatedCapabilities.contains(QStringLiteral("recoveryPointPreviewV1")))
        return false;
    auto object = frame.document.object();
    if (object["messageType"] != QJsonValue("PointPreviewBatch")) return false;
    object["messageType"] = QStringLiteral("PointUpdateBatch");
    const auto normalized = QJsonDocument(object).toJson(QJsonDocument::Compact);
    const auto business = m_partition->readView();
    if (!business || business.availability() != realtime::PartitionAvailability::Current) return false;
    if (!m_preview) {
        m_preview = std::make_unique<HandoffPreview>();
        m_preview->partition = m_partition->fork();
        m_preview->gate = m_gate;
    }
    // One COW root shares the business partition's original page budget.
    // Retain only bounded digests, never a second log of point updates.
    constexpr int MaximumBatches = 512, MaximumUpdates = 131072;
    if (m_preview->batches >= MaximumBatches
        || PointBatchApplier::apply(normalized, session, m_bindings, m_preview->partition.get(),
                                   &m_preview->gate, nullptr, applied) != PointBatchApplyOutcome::Applied
        || applied->updates.size() > MaximumUpdates - m_preview->updates)
        return false;
    for (const auto &update : std::as_const(applied->updates))
        if (update.point.sourceGeneration != business.sourceGenerations().value(update.point.bindingId))
            return false;
    m_preview->digests.enqueue(QCryptographicHash::hash(normalized, QCryptographicHash::Sha256));
    m_preview->updates += int(applied->updates.size());
    ++m_preview->batches;
    return true;
}

realtime::PointPartitionView PointStreamReceiver::previewView() const
{
    if (!m_preview || m_partition->readView().availability() != realtime::PartitionAvailability::Current)
        return {};
    return m_preview->partition->readView();
}

void PointStreamReceiver::disconnect()
{
    m_staging.clear();
    m_cursor = {};
    m_hasCursor = false;
    m_gate.clear();
    m_preview.reset();
    m_previewWindow = PreviewWindow::Closed;
    m_partition->markStale();
    if (m_displayPartition) m_displayPartition->markStale();
}

realtime::PointPartitionView PointStreamReceiver::readView() const
{
    return (m_displayPartition ? m_displayPartition : m_partition)->readView();
}

std::shared_ptr<const realtime::PointPartitionSnapshot>
PointStreamReceiver::readSnapshot() const
{
    return m_partition->readSnapshot();
}

}  // namespace powercommscada::integration::forward_
