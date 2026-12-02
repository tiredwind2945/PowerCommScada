#include "powercommscada/statistics/PumpFeedbackEvidence.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <algorithm>
#include <limits>

namespace powercommscada::statistics {
namespace {
constexpr qint64 Second = 1000000000;

std::optional<qint64> observedUtc(const QJsonObject &row) {
    const auto timestamp = row["kind"] == "observation"
        ? row["point"].toObject()["receivedTime"].toObject()
        : row["fence"].toObject()["observedTime"].toObject();
    bool ok = false;
    const auto seconds = timestamp["seconds"].toString().toLongLong(&ok);
    const auto nanos = timestamp["nanos"].toInt(-1);
    if (!ok || seconds < 0 || nanos < 0 || nanos >= Second
        || seconds > (std::numeric_limits<qint64>::max() - nanos) / Second) return {};
    return seconds * Second + nanos;
}

realtime::Quality readQuality(const QJsonObject &quality) {
    realtime::Quality q;
    q.validity = quality["validity"] == "good" ? realtime::Validity::Good
        : quality["validity"] == "suspect" ? realtime::Validity::Suspect : realtime::Validity::Bad;
    q.freshness = quality["freshness"] == "fresh" ? realtime::Freshness::Fresh
        : quality["freshness"] == "stale" ? realtime::Freshness::Stale : realtime::Freshness::Unknown;
    q.test = quality["test"].toBool();
    q.substituted = quality["substituted"].toBool();
    const auto raw = quality["raw"].toObject();
    if (!raw.isEmpty()) q.raw = realtime::RawQuality{raw["protocol"].toString(), raw["bits"].toString().toULongLong()};
    return q;
}

QJsonObject fenceSource(const QJsonObject &fence, const Source &source) {
    for (const auto &v : fence["sources"].toArray()) {
        const auto item = v.toObject();
        if (item["pointId"] == source.pointId && item["bindingId"] == source.bindingId
            && item["channelId"] == source.channelId) return item;
    }
    return {};
}

QString captureSession(const QJsonObject &frame) {
    const QJsonArray identity{frame["instanceId"],frame["sessionEpoch"]};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                                        QCryptographicHash::Sha256).toHex().left(48));
}
}

bool projectPumpFeedback(const Plan &plan, qint64 from, const QJsonObject &frame, const QJsonArray &rows,
                         const QJsonObject &position, EvidenceBatch *out, QString *error) {
    auto fail = [&](const char *code){ if (error) *error = QString::fromLatin1(code); return false; };
    if (!out || plan.sources.size()!=1 || plan.devices.size()!=1 || rows.isEmpty()
        || frame["schemaVersion"]!=2) return fail("PUMP_EVIDENCE_INPUT_INVALID");
    const auto &source = plan.sources.first();
    const auto ctx = rows.first().toObject()["context"].toObject();
    EvidenceBatch batch{plan.projectId,plan.revisionId,source.nodeId,frame["streamId"].toString(),
                        ctx["monotonicEpoch"].toString(),plan.sha256,{},captureSession(frame)};
    if (ctx["nodeId"]!=source.nodeId || ctx["projectId"]!=plan.projectId || ctx["configRevision"]!=plan.revisionId)
        return fail("PUMP_EVIDENCE_IDENTITY");
    const bool same = position["streamId"]==batch.streamId && position["epoch"]==batch.epoch;
    const auto next = same ? position["nextSequence"].toString().toULongLong() : 0;
    auto floor = std::max(from,position["lastUtcNanos"].toString().toLongLong());
    bool reset = !same || position["captureSessionId"]!=batch.captureSessionId;
    std::optional<qint64> offset;
    if (same) {
        offset = floor - position["lastMonotonicNanos"].toString().toLongLong();
    } else {
        bool reachesWatermark = position.isEmpty();
        for (const auto &v : rows) {
            const auto r = v.toObject();
            if (auto utc=observedUtc(r)) {
                bool ok;
                const auto mono=r["monotonicNanos"].toString().toLongLong(&ok);
                if (!ok) return fail("PUMP_EVIDENCE_CLOCK_RANGE");
                if (!offset) offset = *utc - mono;
                if (*utc >= floor) reachesWatermark = true;
            }
        }
        // An unseen backlog entirely before the current capture cannot replace it.
        if (!reachesWatermark) offset.reset();
    }
    if (!offset) { *out = std::move(batch); return true; }
    for (const auto &v : rows) {
        const auto row = v.toObject();
        EvidenceRecord record;
        auto &input = record.input;
        input.sequence = row["sequence"].toString().toULongLong();
        if (input.sequence < next) continue; // the durable inbox verified this exact raw prefix
        if (next && batch.records.isEmpty() && input.sequence != next) return fail("PUMP_EVIDENCE_SEQUENCE_GAP");
        bool fits;
        const auto mono = row["monotonicNanos"].toString().toLongLong(&fits);
        if (!fits || mono<0 || *offset>std::numeric_limits<qint64>::max()-mono) return fail("PUMP_EVIDENCE_CLOCK_RANGE");
        auto utc = *offset + mono;
        const auto observed = observedUtc(row);
        // Both individual samples and fences use the Forward receive clock. Allow
        // acquisition timestamp resolution and scheduling jitter within one native fence period.
        if (observed && (utc<0 || std::max(utc,*observed)-std::min(utc,*observed)>Second)) {
            utc = *observed;
            offset = utc - mono;
            reset = true;
        }
        const bool beforeFloor = utc < floor;
        input.utcNanos = std::max(floor,utc);
        input.monotonicNanos = quint64(mono);
        input.epoch = batch.epoch;
        input.original = {{"captureId",ctx["captureId"]},{"storeSequence",row["storeSequence"]},{"kind",row["kind"]}};
        const auto point = row["point"].toObject();
        const auto fence = row["fence"].toObject();
        if (!beforeFloor && row["kind"]=="observation" && point["pointId"]==source.pointId) {
            if (point["bindingId"]!=source.bindingId || point["channelId"]!=source.channelId
                || point["value"].toObject()["kind"]!=source.valueKind) return fail("PUMP_EVIDENCE_SOURCE_MISMATCH");
            record.pointId=source.pointId; record.bindingId=source.bindingId; record.channelId=source.channelId;
            input.kind=reset ? InputKind::Baseline : InputKind::Observation;
            input.sourceGeneration=point["sourceGeneration"].toString().toULongLong();
            input.value=point["value"].toObject();
            input.quality=readQuality(point["quality"].toObject());
            input.original["receivedTime"]=point["receivedTime"];
            input.original["sourceTime"]=point["sourceTime"];
        } else if (reset || beforeFloor || row["kind"]=="gap") {
            input.kind=InputKind::Gap;
            input.reason=beforeFloor ? QStringLiteral("clockDiscontinuity")
                : row["kind"]=="gap" ? row["reason"].toString() : QStringLiteral("awaitingBaseline");
        } else if (!fence.isEmpty()) {
            const auto proof=fenceSource(fence,source);
            if (proof.isEmpty()) return fail("PUMP_EVIDENCE_FENCE_SOURCE");
            input.original["source"]=proof;
            input.original["observedTime"]=fence["observedTime"];
            bool channelRunning=false;
            for (const auto &v : fence["channels"].toArray()) {
                const auto channel=v.toObject();
                if (channel["channelId"]==source.channelId) {
                    channelRunning=channel["state"]=="running" && channel["generation"]==proof["sourceGeneration"];
                    break;
                }
            }
            input.kind=fence["nodeState"]=="running" && channelRunning && proof["validity"]=="valid"
                ? InputKind::Fence : InputKind::Gap;
            if (input.kind==InputKind::Gap) input.reason=QStringLiteral("sourceUnavailable");
        } else {
            input.kind=InputKind::Skip;
        }
        batch.records.append(std::move(record));
        reset=false;
        floor=std::max(floor,utc);
    }
    *out=std::move(batch);
    return true;
}
}
