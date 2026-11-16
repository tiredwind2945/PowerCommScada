#include "powercommscada/integration/forward/PointStreamReceiver.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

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
    realtime::PointPartitionBatch *applied)
{
    if (applied) *applied = {};
    const ForwardWelcome *welcome = session.welcome();
    if (!welcome || payload.isEmpty()
        || payload.size() > PointUpdateBatchCodec::MaximumPayloadBytes
        || payload.size() > welcome->maxBatchBytes)
        return fail(u"点值会话或消息容量无效", error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"点值消息不是有效 JSON 对象", error);
    const QString type = document.object().value(QStringLiteral("messageType")).toString();
    if (type == QStringLiteral("BeginPointSnapshot")) {
        m_hasCursor = false;
        m_cursor = {};
        m_partition->markStale();
        PointSnapshotBoundary begin;
        if (!PointSnapshotTransferCodec::decodeBegin(payload, &begin, error)
            || !session.allowsPointStream(begin.identity))
            return fail(u"快照来源实际修订与可信会话不符", error);
        const auto &caps = welcome->negotiatedCapabilities;
        const bool subset = caps.contains(QStringLiteral("pointSnapshotSubsetV1"))
            && !caps.contains(QStringLiteral("alarmRecoveryAnchorV1"))
            && !caps.contains(QStringLiteral("recoveryObservationsV1"))
            && !caps.contains(QStringLiteral("recoveryObservationsV2"));
        if (!m_staging.begin(payload, *welcome, m_bindings, error, subset))
            return Outcome::Rejected;
        return Outcome::AwaitingSnapshot;
    }
    if (type == QStringLiteral("PointSnapshotChunk")) {
        if (!m_staging.acceptChunk(payload, *welcome, error))
            return Outcome::Rejected;
        return Outcome::AwaitingSnapshot;
    }
    if (type == QStringLiteral("PointSnapshotCursor")) {
        PointSnapshotCursor cursor;
        if (!PointSnapshotCursorCodec::decode(payload, &cursor, error)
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
        if (!m_staging.takeCompleted(*welcome, &image)
            || !PointSnapshotInstaller::install(std::move(image), *welcome,
                                                m_bindings, m_partition.get(),
                                                &m_gate, error)) {
            m_partition->markStale();
            return Outcome::Rejected;
        }
        return Outcome::SnapshotInstalled;
    }
    if (type == QStringLiteral("PointUpdateBatch")) {
        const auto outcome = PointBatchApplier::apply(payload, session, m_bindings,
                                                      m_partition.get(), &m_gate,
                                                      error, applied);
        switch (outcome) {
        case PointBatchApplyOutcome::Applied: return Outcome::BatchApplied;
        case PointBatchApplyOutcome::Duplicate: return Outcome::Duplicate;
        case PointBatchApplyOutcome::AwaitingSnapshot: return Outcome::AwaitingSnapshot;
        case PointBatchApplyOutcome::ResyncRequired: return Outcome::ResyncRequired;
        case PointBatchApplyOutcome::Rejected: return Outcome::Rejected;
        }
    }
    return fail(u"不支持的点值消息类型", error);
}

void PointStreamReceiver::disconnect()
{
    m_staging.clear();
    m_cursor = {};
    m_hasCursor = false;
    m_gate.clear();
    m_partition->markStale();
}

realtime::PointPartitionView PointStreamReceiver::readView() const
{
    return m_partition->readView();
}

std::shared_ptr<const realtime::PointPartitionSnapshot>
PointStreamReceiver::readSnapshot() const
{
    return m_partition->readSnapshot();
}

}  // namespace powercommscada::integration::forward_
