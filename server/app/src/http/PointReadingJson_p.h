#pragma once
#include "powercommscada/realtime/PointStateJson.h"
#include "powercommscada/transport/HttpTypes.h"

namespace powercommscada::app {

// One ordinary root per node in a response. Keep its identity, never the
// snapshot pages. Covered points can lose trust without a stream change.
class CurrentPointViews final
{
    struct Stamp {
        realtime::PointPartitionIdentity identity;
        QString snapshotId;
        quint64 epoch;
        quint64 next;
        QByteArray catalogDigest;
        QVector<QPair<QString, quint64>> baselines;
    };
    using Reader = std::function<realtime::PointPartitionView(QStringView, QStringView)>;
    QHash<QString, Stamp> m_stamps;

    bool matches(const Reader &reader) const
    {
        for (const auto &stamp : m_stamps) {
            const auto &expected = stamp.identity;
            const auto view = reader(expected.nodeId, expected.projectId);
            if (!view || view.availability() != realtime::PartitionAvailability::Current
                || view.sessionEpoch() != stamp.epoch || view.snapshotId() != stamp.snapshotId
                || view.nextSequence() < stamp.next || view.catalogDigest() != stamp.catalogDigest)
                return false;
            const auto &id = view.identity();
            if (id.nodeId != expected.nodeId || id.projectId != expected.projectId
                || id.instanceId != expected.instanceId || id.configRevision != expected.configRevision
                || id.streamId != expected.streamId) return false;
            for (const auto &baseline : stamp.baselines) {
                const auto evidence = view.evidence(baseline.first);
                if (!evidence || !evidence->available() || evidence->baselineSequence != baseline.second)
                    return false;
            }
        }
        return true;
    }

public:
    void include(const realtime::PointPartitionView &view, QStringView id,
                 const realtime::PointEvidence *covered)
    {
        auto it = m_stamps.find(view.identity().nodeId);
        if (it == m_stamps.end())
            it = m_stamps.insert(view.identity().nodeId, Stamp{view.identity(), view.snapshotId(),
                view.sessionEpoch(), view.nextSequence(), view.catalogDigest(), {}});
        if (covered) it->baselines.append({id.toString(), covered->baselineSequence});
    }

    void protect(transport::HttpResponse &response, const Reader &reader,
                 std::shared_ptr<bool> viewChanged)
    {
        if (m_stamps.isEmpty() || !reader || response.status != 200) return;
        response.outboundGuard = [proof = std::move(*this), reader, prior = std::move(response.outboundGuard),
                                  viewChanged = std::move(viewChanged)](const std::function<void()> &enqueue) {
            // Only the authorized continuation may request a fresh WS read.
            bool changed = false;
            const auto check = [&] {
                changed = !proof.matches(reader);
                if (!changed) enqueue();
            };
            if (prior) {
                if (!prior(check)) return false;
            } else check();
            if (viewChanged) *viewChanged = changed;
            return !changed;
        };
    }
};

inline QJsonObject pointReadingJson(const realtime::PointPartitionView &view,QStringView id,
                                    CurrentPointViews *guard = nullptr,
                                    realtime::UtcInstant *received = nullptr) {
    if(!view)return {};
    const auto evidence=view.evidence(id);
    const bool covered=!view.catalogDigest().isEmpty();
    const auto point=covered?(evidence?evidence->observation:std::nullopt):view.point(id);
    if(!point&&(!covered||!evidence))return {};
    const bool current=covered?evidence->available():view.availability()==realtime::PartitionAvailability::Current;
    QJsonObject result{{"schemaVersion",covered?2:1},{"projectId",view.identity().projectId},{"nodeId",view.identity().nodeId},
        {"instanceId",view.identity().instanceId},{"configRevision",view.identity().configRevision},{"streamId",view.identity().streamId},
        {"sessionEpoch",QString::number(view.sessionEpoch())},{"nextSequence",QString::number(view.nextSequence())},
        {"availability",point?(current?"current":"stale"):"unavailable"},
        {"point",point?QJsonValue(realtime::pointStateJson(*point)):QJsonValue::Null}};
    if(covered){
        const char *names[]={"current","missingFirstValue","sourceUnavailable","channelDisconnected","awaitingBaseline"};
        // Binding identity belongs to the immutable published directory. A
        // missing sample has no source generation, value or timestamps.
        if(!evidence->binding)return {};
        result["coverage"]=QJsonObject{{"schemaVersion",1},{"catalogSha256",QString::fromLatin1(view.catalogDigest().toHex())},
            {"pointAvailability",names[int(evidence->availability)]},{"streamTrusted",evidence->streamTrusted},
            {"baselineSequence",QString::number(evidence->baselineSequence)},
            {"bindingId",evidence->binding->bindingId},{"channelId",evidence->binding->channelId}};
    }
    if (guard && point && current) guard->include(view, id, covered ? &*evidence : nullptr);
    if (received && point && current) *received = point->receivedTime;
    return result;
}
}
