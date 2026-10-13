#include "powercommscada/alarm/AlarmAnchorReplay.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <tuple>

namespace powercommscada::alarm {
namespace {
using Result = persistence::DbResult<AlarmAnchorReplayReport>;
using Event = integration::forward_::ForwardEvent;
QString conditionName(AlarmAnchorReplayCondition c)
{
    switch (c) {
    case AlarmAnchorReplayCondition::Normal: return QStringLiteral("normal");
    case AlarmAnchorReplayCondition::Abnormal: return QStringLiteral("abnormal");
    case AlarmAnchorReplayCondition::Indeterminate: return QStringLiteral("indeterminate");
    case AlarmAnchorReplayCondition::Unsupported: return QStringLiteral("unsupported");
    }
    return {};
}
QString comparisonName(AlarmAnchorReplayComparison c)
{
    switch (c) {
    case AlarmAnchorReplayComparison::Match: return QStringLiteral("match");
    case AlarmAnchorReplayComparison::Mismatch: return QStringLiteral("mismatch");
    case AlarmAnchorReplayComparison::Indeterminate: return QStringLiteral("indeterminate");
    case AlarmAnchorReplayComparison::Unsupported: return QStringLiteral("unsupported");
    }
    return {};
}
AlarmAnchorReplayCondition condition(const AlarmRule &r, const realtime::PointState &p)
{
    switch (evaluateAlarmCondition(r,p,false)) {
    case AlarmCondition::Normal: return AlarmAnchorReplayCondition::Normal;
    case AlarmCondition::Abnormal: return AlarmAnchorReplayCondition::Abnormal;
    default: return AlarmAnchorReplayCondition::Indeterminate;
    }
}
bool certain(AlarmAnchorReplayCondition c)
{
    return c == AlarmAnchorReplayCondition::Normal || c == AlarmAnchorReplayCondition::Abnormal;
}
bool before(realtime::UtcInstant a, realtime::UtcInstant b)
{
    return std::tie(a.seconds,a.nanos) < std::tie(b.seconds,b.nanos);
}
QJsonObject pointJson(const AlarmRecoveryAnchorView &source, const realtime::PointState &point)
{
    auto view = source; view.point = point; view.pointRules.clear();
    return encodeAlarmRecoveryAnchorViewJson(view).value(QStringLiteral("point")).toObject();
}
QJsonObject endpointJson(const AlarmRecoveryAnchorView &view)
{
    return {{QStringLiteral("ordinal"),QString::number(view.ordinal)},
        {QStringLiteral("anchorId"),view.anchor.anchorId},
        {QStringLiteral("snapshotId"),view.anchor.snapshotId},
        {QStringLiteral("eventNextSequence"),QString::number(view.anchor.eventNextSequence)},
        {QStringLiteral("point"),pointJson(view,view.point)}};
}
QJsonObject transitionJson(const AlarmAnchorReplayTransition &t)
{
    return {{QStringLiteral("recordId"),t.recordId},{QStringLiteral("occurrenceId"),t.occurrenceId},
        {QStringLiteral("occurrenceOrigin"),t.occurrenceOrigin == AlarmAnchorReplayOccurrenceOrigin::Snapshot ? QStringLiteral("snapshot") : QStringLiteral("event")},
        {QStringLiteral("ruleId"),t.rule.ruleId},{QStringLiteral("ruleVersion"),t.rule.ruleVersion},
        {QStringLiteral("ruleFingerprint"),QString::fromLatin1(alarmRuleFingerprint(t.rule))},
        {QStringLiteral("transition"),t.transition == AlarmTransitionKind::Activated ? QStringLiteral("activated") : QStringLiteral("recovered")},
        {QStringLiteral("event"),t.event}};
}
QJsonObject gapJson(const AlarmAnchorReplayGap &g)
{
    return {{QStringLiteral("code"),g.code},{QStringLiteral("ruleId"),g.ruleId},
        {QStringLiteral("fromSequence"),QString::number(g.fromSequence)},
        {QStringLiteral("toSequence"),QString::number(g.toSequence)}};
}
QJsonObject reportJson(const AlarmAnchorReplayReport &r)
{
    QJsonArray rules, transitions, gaps;
    for (const auto &result : r.rules)
        rules.append(QJsonObject{{QStringLiteral("ruleId"),result.rule.ruleId},
            {QStringLiteral("ruleVersion"),result.rule.ruleVersion},
            {QStringLiteral("sha256"),QString::fromLatin1(alarmRuleFingerprint(result.rule))},
            {QStringLiteral("rule"),QJsonDocument::fromJson(encodeAlarmRule(result.rule)).object()},
            {QStringLiteral("baselineCondition"),conditionName(result.baselineCondition)},
            {QStringLiteral("candidateCondition"),conditionName(result.candidateCondition)},
            {QStringLiteral("endCondition"),conditionName(result.endCondition)},
            {QStringLiteral("comparison"),comparisonName(result.comparison)}});
    for (const auto &t : r.transitions) transitions.append(transitionJson(t));
    for (const auto &g : r.gaps) gaps.append(gapJson(g));
    return {{QStringLiteral("schemaVersion"),1},{QStringLiteral("projectId"),r.start.anchor.identity.projectId},
        {QStringLiteral("pointId"),r.start.point.pointId},{QStringLiteral("nodeId"),r.start.anchor.identity.nodeId},
        {QStringLiteral("configRevision"),r.start.anchor.identity.configRevision},
        {QStringLiteral("eventStreamId"),r.start.anchor.eventStreamId},{QStringLiteral("captureId"),r.start.anchor.captureId},
        {QStringLiteral("start"),endpointJson(r.start)},{QStringLiteral("end"),endpointJson(r.end)},
        {QStringLiteral("coverage"),QStringLiteral("soeOnly")},{QStringLiteral("complete"),false},
        {QStringLiteral("installable"),false},{QStringLiteral("checkedNextSequence"),QString::number(r.checkedNextSequence)},
        {QStringLiteral("pointInputCount"),int(r.pointInputCount)},
        {QStringLiteral("pointComparison"),QJsonObject{{QStringLiteral("comparison"),comparisonName(r.pointComparison)},
            {QStringLiteral("candidate"),r.candidatePoint ? QJsonValue(pointJson(r.start,*r.candidatePoint)) : QJsonValue::Null}}},
        {QStringLiteral("rules"),rules},{QStringLiteral("transitions"),transitions},{QStringLiteral("gaps"),gaps},
        {QStringLiteral("processedTime"),QJsonObject{{QStringLiteral("seconds"),QString::number(r.processedTime.seconds)},
            {QStringLiteral("nanos"),int(r.processedTime.nanos)}}}};
}
QString identity(const AlarmAnchorReplayReport &report, const AlarmRule &rule,
    const QString &kind, const QJsonObject &event = {})
{
    const QJsonObject basis{{QStringLiteral("schemaVersion"),1},
        {QStringLiteral("projectId"),report.start.anchor.identity.projectId},
        {QStringLiteral("nodeId"),report.start.anchor.identity.nodeId},
        {QStringLiteral("eventStreamId"),report.start.anchor.eventStreamId},
        {QStringLiteral("captureId"),report.start.anchor.captureId},
        {QStringLiteral("startAnchorId"),report.start.anchor.anchorId},
        {QStringLiteral("ruleFingerprint"),QString::fromLatin1(alarmRuleFingerprint(rule))},
        {QStringLiteral("kind"),kind},{QStringLiteral("eventId"),event.value(QStringLiteral("eventId"))},
        {QStringLiteral("sequence"),event.value(QStringLiteral("sequence"))}};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(basis).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
Result reject(persistence::DbErrorCode code = persistence::DbErrorCode::InvalidData)
{
    return Result::failure({code,QStringLiteral("告警边界核对范围、原证据或容量无效"),
        QStringLiteral("ALARM_ANCHOR_REPLAY_INVALID"),false});
}
Result reduce(const AlarmRecoveryAnchorView &start, const AlarmRecoveryAnchorView &end,
    const QJsonArray &events, realtime::UtcInstant processed)
{
    const auto &a = start.anchor; const auto &b = end.anchor;
    if (!validateAlarmRecoveryAnchorView(start) || !validateAlarmRecoveryAnchorView(end)
        || processed.nanos >= 1000000000) return reject();
    if (start.ordinal >= end.ordinal || a.anchorId == b.anchorId
        || a.identity.projectId != b.identity.projectId || a.identity.nodeId != b.identity.nodeId
        || a.identity.configRevision != b.identity.configRevision || a.eventStreamId != b.eventStreamId
        || a.captureId != b.captureId || start.point.pointId != end.point.pointId
        || start.point.bindingId != end.point.bindingId || start.point.channelId != end.point.channelId
        || a.eventNextSequence > b.eventNextSequence)
        return reject(persistence::DbErrorCode::Conflict);
    if (events.size() > AlarmAnchorReplay::MaximumInputs || b.eventNextSequence - a.eventNextSequence > quint64(AlarmAnchorReplay::MaximumInputs)
        || QJsonDocument(events).toJson(QJsonDocument::Compact).size() > AlarmAnchorReplay::MaximumInputBytes
        || start.pointRules.size() > AlarmAnchorReplay::MaximumRules) return reject(persistence::DbErrorCode::CapacityExceeded);
    QMap<QString,AlarmRule> originals; QMap<QString,QByteArray> frozen;
    for (const auto &rule : start.pointRules) originals.insert(rule.ruleId,rule);
    for (const auto &rule : end.pointRules) frozen.insert(rule.ruleId,alarmRuleFingerprint(rule));
    if (originals.size() != frozen.size()) return reject(persistence::DbErrorCode::Conflict);
    for (const auto &rule : originals)
        if (!frozen.contains(rule.ruleId) || frozen.value(rule.ruleId) != alarmRuleFingerprint(rule)) return reject(persistence::DbErrorCode::Conflict);
    AlarmAnchorReplayReport report;
    report.start = start; report.end = end; report.inputEvents = events; report.processedTime = processed;
    report.checkedNextSequence = a.eventNextSequence; report.candidatePoint = start.point;
    struct Tracked { bool valid = false; QString occurrence; AlarmAnchorReplayOccurrenceOrigin origin = AlarmAnchorReplayOccurrenceOrigin::Event; };
    QVector<Tracked> tracked;
    qsizetype bytes = QJsonDocument(reportJson(report)).toJson(QJsonDocument::Compact).size();
    auto gap = [&](const QString &code, const QString &ruleId, quint64 from, quint64 through) {
        AlarmAnchorReplayGap value{code,ruleId,from,through};
        bytes += QJsonDocument(gapJson(value)).toJson(QJsonDocument::Compact).size() + 1;
        if (report.gaps.size() >= AlarmAnchorReplay::MaximumGaps || bytes > AlarmAnchorReplay::MaximumReportBytes) return false;
        report.gaps.append(std::move(value)); return true;
    };
    if (!gap(QStringLiteral("SoeOnlyCoverage"),{},a.eventNextSequence,b.eventNextSequence))
        return reject(persistence::DbErrorCode::CapacityExceeded);
    for (const auto &rule : originals) {
        AlarmAnchorReplayRuleResult result; result.rule = rule; Tracked state;
        if (rule.activationDelayMillis || rule.recoveryDelayMillis) {
            result.baselineCondition = result.candidateCondition = result.endCondition = AlarmAnchorReplayCondition::Unsupported;
            result.comparison = AlarmAnchorReplayComparison::Unsupported;
            if (!gap(QStringLiteral("DelayStateMissing"),rule.ruleId,a.eventNextSequence,a.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
        } else if (rule.hysteresis != 0.0) {
            result.baselineCondition = result.candidateCondition = result.endCondition = AlarmAnchorReplayCondition::Unsupported;
            result.comparison = AlarmAnchorReplayComparison::Unsupported;
            if (!gap(QStringLiteral("HysteresisStateMissing"),rule.ruleId,a.eventNextSequence,a.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
        } else {
            result.baselineCondition = result.candidateCondition = condition(rule,start.point);
            result.endCondition = condition(rule,end.point); state.valid = certain(result.baselineCondition);
            if (!state.valid && !gap(QStringLiteral("BaselineIndeterminate"),rule.ruleId,a.eventNextSequence,a.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
            if (result.baselineCondition == AlarmAnchorReplayCondition::Abnormal) {
                state.occurrence = identity(report,rule,QStringLiteral("snapshot-occurrence"));
                state.origin = AlarmAnchorReplayOccurrenceOrigin::Snapshot;
            }
        }
        report.rules.append(std::move(result)); tracked.append(std::move(state));
    }
    bool pointTrusted = true, rangeTrusted = true;
    realtime::UtcInstant previousTime = start.point.receivedTime;
    QSet<QString> ids;
    auto invalidate = [&] {
        pointTrusted = false; report.candidatePoint.reset();
        for (qsizetype i=0;i<tracked.size();++i) {
            tracked[i].valid = false;
            if (report.rules[i].candidateCondition != AlarmAnchorReplayCondition::Unsupported)
                report.rules[i].candidateCondition = AlarmAnchorReplayCondition::Indeterminate;
        }
    };
    for (const auto &value : events) {
        Event event;
        if (!value.isObject() || !integration::forward_::EventBatchCodec::decodeEvent(value.toObject(),&event)) {
            if (!gap(QStringLiteral("InvalidEvent"),{},report.checkedNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
            rangeTrusted = false; invalidate(); break;
        }
        if (event.sequence != report.checkedNextSequence || event.sequence >= b.eventNextSequence) {
            if (!gap(QStringLiteral("SequenceGap"),{},report.checkedNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
            rangeTrusted = false; invalidate(); break;
        }
        if (ids.contains(event.eventId)) {
            if (!gap(QStringLiteral("DuplicateEventId"),{},report.checkedNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
            rangeTrusted = false; invalidate(); break;
        }
        ids.insert(event.eventId); ++report.checkedNextSequence;
        const bool target = event.pointId && *event.pointId == start.point.pointId;
        if (target) ++report.pointInputCount;
        if (event.effectiveConfigRevision != a.identity.configRevision) {
            if (!gap(QStringLiteral("RevisionChanged"),{},event.sequence,event.sequence+1)) return reject(persistence::DbErrorCode::CapacityExceeded);
            invalidate(); continue;
        }
        if (!target) continue;
        QString invalid;
        if (event.kind != integration::forward_::ForwardEventKind::PointTransition || !event.bindingId || !event.value
            || *event.bindingId != start.point.bindingId || event.channelId != start.point.channelId
            || (event.value && event.value->index() != start.point.value.index())) invalid = QStringLiteral("InvalidBindingOrType");
        else if (event.sourceGeneration != start.point.sourceGeneration)
            invalid = event.sourceGeneration < start.point.sourceGeneration ? QStringLiteral("OldGeneration") : QStringLiteral("SourceChanged");
        else if (before(event.receivedTime,previousTime)) invalid = QStringLiteral("ReceiveTimeRegression");
        if (!invalid.isEmpty()) {
            if (!gap(invalid,{},event.sequence,event.sequence+1)) return reject(persistence::DbErrorCode::CapacityExceeded);
            invalidate(); continue;
        }
        previousTime = event.receivedTime;
        const realtime::PointState point{*event.pointId,*event.bindingId,event.channelId,event.sourceGeneration,
            *event.value,event.quality,event.sourceTime,event.receivedTime};
        if (pointTrusted) report.candidatePoint = point;
        for (qsizetype i=0;i<report.rules.size();++i) {
            auto &result = report.rules[i]; auto &state = tracked[i];
            if (result.candidateCondition == AlarmAnchorReplayCondition::Unsupported || !state.valid) continue;
            const auto next = condition(result.rule,point);
            if (!certain(next)) {
                state.valid = false; result.candidateCondition = AlarmAnchorReplayCondition::Indeterminate;
                if (!gap(QStringLiteral("QualityIndeterminate"),result.rule.ruleId,event.sequence,event.sequence+1)) return reject(persistence::DbErrorCode::CapacityExceeded);
                continue;
            }
            if (next != result.candidateCondition) {
                AlarmAnchorReplayTransition transition;
                transition.rule = result.rule; transition.event = value.toObject();
                transition.transition = next == AlarmAnchorReplayCondition::Abnormal ? AlarmTransitionKind::Activated : AlarmTransitionKind::Recovered;
                transition.recordId = identity(report,result.rule,next == AlarmAnchorReplayCondition::Abnormal ? QStringLiteral("activated") : QStringLiteral("recovered"),transition.event);
                if (transition.transition == AlarmTransitionKind::Activated) {
                    state.occurrence = transition.recordId; state.origin = AlarmAnchorReplayOccurrenceOrigin::Event;
                }
                transition.occurrenceId = state.occurrence; transition.occurrenceOrigin = state.origin;
                bytes += QJsonDocument(transitionJson(transition)).toJson(QJsonDocument::Compact).size()+1;
                if (report.transitions.size() >= AlarmAnchorReplay::MaximumTransitions || bytes > AlarmAnchorReplay::MaximumReportBytes)
                    return reject(persistence::DbErrorCode::CapacityExceeded);
                report.transitions.append(std::move(transition));
            }
            result.candidateCondition = next;
        }
    }
    if (rangeTrusted && report.checkedNextSequence != b.eventNextSequence) {
        if (!gap(QStringLiteral("SequenceGap"),{},report.checkedNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
        invalidate();
    }
    if (end.point.value.index() != start.point.value.index()) {
        if (!gap(QStringLiteral("InvalidBindingOrType"),{},b.eventNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
        invalidate();
    } else if (end.point.sourceGeneration != start.point.sourceGeneration) {
        if (!gap(QStringLiteral("SourceChanged"),{},b.eventNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
        invalidate();
    } else if (before(end.point.receivedTime,previousTime)) {
        if (!gap(QStringLiteral("ReceiveTimeRegression"),{},b.eventNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
        invalidate();
    }
    report.pointComparison = report.candidatePoint
        ? (pointJson(start,*report.candidatePoint) == pointJson(end,end.point) ? AlarmAnchorReplayComparison::Match : AlarmAnchorReplayComparison::Mismatch)
        : AlarmAnchorReplayComparison::Indeterminate;
    if (report.pointComparison == AlarmAnchorReplayComparison::Mismatch
        && !gap(QStringLiteral("EndEvidenceMismatch"),{},b.eventNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
    for (qsizetype i=0;i<report.rules.size();++i) {
        auto &result = report.rules[i];
        if (result.comparison == AlarmAnchorReplayComparison::Unsupported) continue;
        if (!certain(result.endCondition)) {
            if (!gap(QStringLiteral("EndConditionIndeterminate"),result.rule.ruleId,b.eventNextSequence,b.eventNextSequence)) return reject(persistence::DbErrorCode::CapacityExceeded);
        }
        result.comparison = tracked[i].valid && certain(result.candidateCondition) && certain(result.endCondition)
            ? (result.candidateCondition == result.endCondition ? AlarmAnchorReplayComparison::Match : AlarmAnchorReplayComparison::Mismatch)
            : AlarmAnchorReplayComparison::Indeterminate;
    }
    if (QJsonDocument(reportJson(report)).toJson(QJsonDocument::Compact).size() > AlarmAnchorReplay::MaximumReportBytes)
        return reject(persistence::DbErrorCode::CapacityExceeded);
    return Result::success(std::move(report));
}
} // namespace

persistence::DbResult<AlarmAnchorReplayReport> AlarmAnchorReplay::prepare(
    const AlarmRecoveryAnchorView &start, const AlarmRecoveryAnchorView &end,
    const QJsonArray &events, realtime::UtcInstant processed)
{
    return reduce(start,end,events,processed);
}
bool validateAlarmAnchorReplayReport(const AlarmAnchorReplayReport &report)
{
    if (report.pointInputCount < 0 || report.pointInputCount > AlarmAnchorReplay::MaximumInputs)
        return false;
    for (const auto &transition : report.transitions)
        if ((transition.transition != AlarmTransitionKind::Activated && transition.transition != AlarmTransitionKind::Recovered)
            || (transition.occurrenceOrigin != AlarmAnchorReplayOccurrenceOrigin::Snapshot
                && transition.occurrenceOrigin != AlarmAnchorReplayOccurrenceOrigin::Event)) return false;
    const auto checked = reduce(report.start,report.end,report.inputEvents,report.processedTime);
    return checked && reportJson(checked.value()) == reportJson(report);
}
QJsonObject encodeAlarmAnchorReplayReportJson(const AlarmAnchorReplayReport &report)
{
    return validateAlarmAnchorReplayReport(report) ? reportJson(report) : QJsonObject{};
}
} // namespace powercommscada::alarm
