#include "powercommscada/integration/forward/PointResume.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

#include <utility>

namespace powercommscada::integration::forward_ {
namespace {

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value.toString()).hasMatch();
}

bool decodeId(const QJsonValue &value, QString *output)
{
    if (!value.isString() || !stableId(value.toString())) return false;
    *output = value.toString();
    return true;
}

bool unsigned64(const QJsonValue &value, quint64 *output, bool positive = false)
{
    static const QRegularExpression pattern(
        QStringLiteral("^(0|[1-9][0-9]*)$"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch())
        return false;
    bool ok = false;
    const quint64 parsed = value.toString().toULongLong(&ok);
    if (!ok || (positive && parsed == 0)) return false;
    *output = parsed;
    return true;
}

bool validIdentity(const PointStreamIdentity &identity)
{
    return stableId(identity.projectId) && stableId(identity.nodeId)
        && stableId(identity.instanceId) && stableId(identity.configRevision)
        && stableId(identity.streamId);
}

bool sameIdentity(const PointStreamIdentity &left,
                  const PointStreamIdentity &right)
{
    return left.projectId == right.projectId && left.nodeId == right.nodeId
        && left.instanceId == right.instanceId
        && left.configRevision == right.configRevision
        && left.streamId == right.streamId;
}

QJsonObject commonFields(const ResumeFrom &request, QString messageType)
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), std::move(messageType)},
        {QStringLiteral("projectId"), request.identity.projectId},
        {QStringLiteral("nodeId"), request.identity.nodeId},
        {QStringLiteral("instanceId"), request.identity.instanceId},
        {QStringLiteral("configRevision"), request.identity.configRevision},
        {QStringLiteral("streamId"), request.identity.streamId},
        {QStringLiteral("sessionEpoch"), QString::number(request.sessionEpoch)},
    };
}

QString gapReasonName(PointDataGapReason reason)
{
    switch (reason) {
    case PointDataGapReason::ContextChanged:
        return QStringLiteral("contextChanged");
    case PointDataGapReason::RetentionExpired:
        return QStringLiteral("retentionExpired");
    case PointDataGapReason::FutureCursor:
        return QStringLiteral("futureCursor");
    case PointDataGapReason::RetentionNotContiguous:
        return QStringLiteral("retentionNotContiguous");
    }
    return {};
}

}  // namespace

bool ResumeFromCodec::decode(QByteArrayView payload, ResumeFrom *request,
                             QString *error)
{
    if (!request || payload.isEmpty() || payload.size() > MaximumPayloadBytes)
        return fail(u"续传请求输出或长度无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"续传请求不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    if (object.size() != 10
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("ResumeFrom")) {
        return fail(u"续传请求版本、类型或字段无效", error);
    }
    ResumeFrom result;
    if (!decodeId(object.value(QStringLiteral("projectId")),
                  &result.identity.projectId)
        || !decodeId(object.value(QStringLiteral("nodeId")),
                     &result.identity.nodeId)
        || !decodeId(object.value(QStringLiteral("instanceId")),
                     &result.identity.instanceId)
        || !decodeId(object.value(QStringLiteral("configRevision")),
                     &result.identity.configRevision)
        || !decodeId(object.value(QStringLiteral("streamId")),
                     &result.identity.streamId)
        || !unsigned64(object.value(QStringLiteral("sessionEpoch")),
                       &result.sessionEpoch, true)
        || !unsigned64(object.value(QStringLiteral("nextSequence")),
                       &result.nextSequence)) {
        return fail(u"续传请求上下文或游标无效", error);
    }
    *request = std::move(result);
    return true;
}

PointResumeDecision PointResumeDecider::decide(
    const ResumeFrom &request, const ForwardWelcome &welcome,
    const RetainedPointWindow &window)
{
    PointResumeDecision decision;
    decision.request = request;
    if (!validIdentity(request.identity) || request.sessionEpoch == 0
        || welcome.sessionEpoch != request.sessionEpoch
        || welcome.nodeId != request.identity.nodeId
        || welcome.instanceId != request.identity.instanceId) {
        return decision;
    }
    const auto revision = welcome.expectedConfigRevisions.constFind(
        request.identity.projectId);
    if (revision == welcome.expectedConfigRevisions.cend()
        || revision->isEmpty()
        || *revision != request.identity.configRevision) {
        return decision;
    }
    if (!validIdentity(window.identity)
        || window.retainedFrom > window.headNextSequence) {
        decision.outcome = PointResumeOutcome::InvalidWindow;
        return decision;
    }
    if (!sameIdentity(request.identity, window.identity)) {
        decision.outcome = PointResumeOutcome::DataGap;
        decision.gapReason = PointDataGapReason::ContextChanged;
        return decision;
    }
    if (!window.contiguous) {
        decision.outcome = PointResumeOutcome::DataGap;
        decision.gapReason = PointDataGapReason::RetentionNotContiguous;
        return decision;
    }
    if (request.nextSequence < window.retainedFrom) {
        decision.outcome = PointResumeOutcome::DataGap;
        decision.gapReason = PointDataGapReason::RetentionExpired;
        return decision;
    }
    if (request.nextSequence > window.headNextSequence) {
        decision.outcome = PointResumeOutcome::DataGap;
        decision.gapReason = PointDataGapReason::FutureCursor;
        return decision;
    }
    decision.outcome = PointResumeOutcome::Replay;
    decision.replayThroughExclusive = window.headNextSequence;
    return decision;
}

bool PointResumeResultCodec::encode(const PointResumeDecision &decision,
                                    QByteArray *payload, QString *error)
{
    if (!payload || !validIdentity(decision.request.identity)
        || decision.request.sessionEpoch == 0
        || (decision.outcome != PointResumeOutcome::Replay
            && decision.outcome != PointResumeOutcome::DataGap)) {
        return fail(u"续传结果不能编码", error);
    }
    QJsonObject object;
    if (decision.outcome == PointResumeOutcome::Replay) {
        if (decision.replayThroughExclusive
            < decision.request.nextSequence) {
            return fail(u"续传高水位早于请求游标", error);
        }
        object = commonFields(decision.request,
                              QStringLiteral("RecoveryBoundary"));
        object.insert(QStringLiteral("replayFrom"),
                      QString::number(decision.request.nextSequence));
        object.insert(QStringLiteral("replayThroughExclusive"),
                      QString::number(decision.replayThroughExclusive));
    } else {
        const QString reason = gapReasonName(decision.gapReason);
        if (reason.isEmpty()) return fail(u"续传缺口原因无效", error);
        object = commonFields(decision.request, QStringLiteral("DataGap"));
        object.insert(QStringLiteral("requestedNextSequence"),
                      QString::number(decision.request.nextSequence));
        object.insert(QStringLiteral("reason"), reason);
        object.insert(QStringLiteral("resnapshotRequired"), true);
    }
    const QByteArray encoded = QJsonDocument(object).toJson(
        QJsonDocument::Compact);
    if (encoded.size() > MaximumPayloadBytes)
        return fail(u"续传结果载荷超限", error);
    *payload = encoded;
    return true;
}

}  // namespace powercommscada::integration::forward_
