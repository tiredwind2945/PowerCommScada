#include "powercommscada/alarm/AlarmCheckpointReplay.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <limits>

namespace powercommscada::alarm {
namespace {
using Result = persistence::DbResult<AlarmCheckpointReplayReport>;
QString conditionName(AlarmAnchorReplayCondition value)
{
    switch(value) {
    case AlarmAnchorReplayCondition::Normal:return QStringLiteral("normal");
    case AlarmAnchorReplayCondition::Abnormal:return QStringLiteral("abnormal");
    case AlarmAnchorReplayCondition::Indeterminate:return QStringLiteral("indeterminate");
    case AlarmAnchorReplayCondition::Unsupported:return QStringLiteral("unsupported");
    }
    return {};
}
QString comparisonName(AlarmAnchorReplayComparison value)
{
    switch(value) {
    case AlarmAnchorReplayComparison::Match:return QStringLiteral("match");
    case AlarmAnchorReplayComparison::Mismatch:return QStringLiteral("mismatch");
    case AlarmAnchorReplayComparison::Indeterminate:return QStringLiteral("indeterminate");
    case AlarmAnchorReplayComparison::Unsupported:return QStringLiteral("unsupported");
    }
    return {};
}
AlarmAnchorReplayCondition condition(const AlarmRule &rule,const AlarmState &state,const realtime::PointState &point)
{
    if(state.indeterminate) return AlarmAnchorReplayCondition::Indeterminate;
    const auto result=evaluateAlarmCondition(rule,point,state.active);
    return result==AlarmCondition::Normal?AlarmAnchorReplayCondition::Normal
        :result==AlarmCondition::Abnormal?AlarmAnchorReplayCondition::Abnormal:AlarmAnchorReplayCondition::Indeterminate;
}
QJsonObject instant(realtime::UtcInstant value)
{return {{"seconds",QString::number(value.seconds)},{"nanos",int(value.nanos)}};}
QJsonObject candidateJson(const AlarmState &state)
{
    return {{"active",state.active},{"indeterminate",state.indeterminate},{"occurrenceId",state.occurrenceId},
        {"acknowledged",state.acknowledged},{"acknowledgedBy",state.acknowledgedBy},{"acknowledgementId",state.acknowledgementId},
        {"acknowledgedTime",state.acknowledgedTime?QJsonValue(instant(*state.acknowledgedTime)):QJsonValue::Null},
        {"pendingActive",state.pendingActive?QJsonValue(*state.pendingActive):QJsonValue::Null},
        {"pendingSince",state.pendingSince?QJsonValue(instant(*state.pendingSince)):QJsonValue::Null}};
}
QJsonObject acknowledgementJson(const AlarmState &state)
{
    const auto json=candidateJson(state);
    return {{"acknowledged",json["acknowledged"]},{"acknowledgedBy",json["acknowledgedBy"]},
        {"acknowledgementId",json["acknowledgementId"]},{"acknowledgedTime",json["acknowledgedTime"]}};
}
QJsonValue checkpointJson(const std::optional<AlarmRecoveryCheckpointRecord> &record)
{
    if(!record) return QJsonValue::Null;
    return QJsonObject{{"checkpointId",record->checkpointId},{"capturedTime",instant(record->capturedTime)},
        {"provenance","postBoundary"},{"state",encodeAlarmStateJson(record->runtime)["state"]}};
}
QJsonObject transitionJson(const AlarmCheckpointReplayTransition &value)
{
    return {{"recordId",value.recordId},{"occurrenceId",value.occurrenceId},
        {"occurrenceOrigin",value.occurrenceOrigin==AlarmCheckpointReplayOccurrenceOrigin::Checkpoint?"checkpoint":"event"},
        {"ruleId",value.rule.ruleId},{"ruleVersion",value.rule.ruleVersion},
        {"ruleFingerprint",QString::fromLatin1(alarmRuleFingerprint(value.rule))},
        {"transition",value.transition==AlarmTransitionKind::Activated?"activated":"recovered"},{"event",value.event}};
}
QJsonObject gapJson(const AlarmAnchorReplayGap &gap)
{
    return {{"code",gap.code},{"ruleId",gap.ruleId},{"fromSequence",QString::number(gap.fromSequence)},
        {"toSequence",QString::number(gap.toSequence)}};
}
QJsonObject reportJson(const AlarmCheckpointReplayReport &report)
{
    auto output=encodeAlarmAnchorReplayReportJson(report.pointEvidence);
    output["schemaVersion"]=2;
    QJsonArray rules,transitions,gaps;
    for(const auto &r:report.rules)
        rules.append(QJsonObject{{"rule",QJsonDocument::fromJson(encodeAlarmRule(r.rule)).object()},
            {"ruleId",r.rule.ruleId},{"ruleVersion",r.rule.ruleVersion},{"sha256",QString::fromLatin1(alarmRuleFingerprint(r.rule))},
            {"baselineCondition",conditionName(r.baselineCondition)},{"candidateCondition",conditionName(r.candidateCondition)},
            {"endCondition",conditionName(r.endCondition)},{"comparison",comparisonName(r.comparison)},
            {"startCheckpoint",checkpointJson(r.startCheckpoint)},{"endCheckpoint",checkpointJson(r.endCheckpoint)},
            {"candidateState",r.candidateState?QJsonValue(candidateJson(*r.candidateState)):QJsonValue::Null}});
    for(const auto &t:report.transitions) transitions.append(transitionJson(t));
    for(const auto &g:report.gaps) gaps.append(gapJson(g));
    output["rules"]=rules; output["transitions"]=transitions; output["gaps"]=gaps;
    return output;
}
Result reject(persistence::DbErrorCode code=persistence::DbErrorCode::InvalidData)
{return Result::failure({code,QStringLiteral("原告警检查点核对证据或容量无效"),QStringLiteral("ALARM_CHECKPOINT_REPLAY_INVALID"),false});}
QString transitionId(const AlarmRecoveryCheckpointRecord &checkpoint,const AlarmRule &rule,
    AlarmTransitionKind kind,const QJsonObject &event)
{
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(QJsonObject{{"schemaVersion",2},
        {"checkpointId",checkpoint.checkpointId},{"ruleFingerprint",QString::fromLatin1(alarmRuleFingerprint(rule))},
        {"kind",kind==AlarmTransitionKind::Activated?"activated":"recovered"},
        {"eventId",event["eventId"]},{"sequence",event["sequence"]}}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
Result reduce(const AlarmRecoveryAnchorView &start,const AlarmRecoveryAnchorView &end,
    const QVector<AlarmRecoveryCheckpointRecord> &starts,const QVector<AlarmRecoveryCheckpointRecord> &ends,
    const QJsonArray &events,realtime::UtcInstant processed)
{
    if(!validateAlarmRecoveryAnchorView(start)||!validateAlarmRecoveryAnchorView(end)) return reject();
    if(starts.size()>AlarmAnchorReplay::MaximumRules||ends.size()>AlarmAnchorReplay::MaximumRules)
        return reject(persistence::DbErrorCode::CapacityExceeded);
    QMap<QString,AlarmRule> originals; QMap<QString,QByteArray> frozen;
    for(const auto &r:start.pointRules) originals.insert(r.ruleId,r);
    for(const auto &r:end.pointRules) frozen.insert(r.ruleId,alarmRuleFingerprint(r));
    if(originals.size()!=frozen.size()) return reject(persistence::DbErrorCode::Conflict);
    for(const auto &r:originals) if(frozen.value(r.ruleId)!=alarmRuleFingerprint(r)) return reject(persistence::DbErrorCode::Conflict);
    QMap<QString,AlarmRecoveryCheckpointRecord> begin,finish;
    for(const auto &record:starts) {
        if(!validateAlarmRecoveryCheckpointRecord(record,start)||begin.contains(record.runtime.rule.ruleId)) return reject();
        begin.insert(record.runtime.rule.ruleId,record);
    }
    for(const auto &record:ends) {
        if(!validateAlarmRecoveryCheckpointRecord(record,end)||finish.contains(record.runtime.rule.ruleId)) return reject();
        finish.insert(record.runtime.rule.ruleId,record);
    }
    // v1 remains unchanged. Only its point/range evidence is used; clearing
    // private rules prevents discarded v1 transition work exhausting v2 limits.
    auto pointStart=start,pointEnd=end; pointStart.pointRules.clear(); pointEnd.pointRules.clear();
    const auto evidence=AlarmAnchorReplay::prepare(pointStart,pointEnd,events,processed);
    if(!evidence) return Result::failure(evidence.error());
    AlarmCheckpointReplayReport report;
    report.start=start; report.end=end; report.startCheckpoints=starts; report.endCheckpoints=ends;
    report.inputEvents=events; report.processedTime=processed; report.pointEvidence=evidence.value(); report.gaps=evidence.value().gaps;
    quint64 blocked=std::numeric_limits<quint64>::max();
    for(const auto &g:report.gaps)
        if(g.code!=u"SoeOnlyCoverage"&&g.code!=u"EndEvidenceMismatch") blocked=qMin(blocked,g.fromSequence);
    auto gap=[&](QString code,const QString &ruleId,quint64 from,quint64 through) {
        if(report.gaps.size()>=AlarmAnchorReplay::MaximumGaps) return false;
        report.gaps.append({std::move(code),ruleId,from,through}); return true;
    };
    QSet<QString> acknowledgementChanges;
    auto acknowledgementGap=[&](const QString &ruleId) {
        if(acknowledgementChanges.contains(ruleId)) return true;
        if(!gap(QStringLiteral("AcknowledgementEvidenceChanged"),ruleId,
            end.anchor.eventNextSequence,end.anchor.eventNextSequence)) return false;
        acknowledgementChanges.insert(ruleId); return true;
    };
    QVector<AlarmCheckpointReplayOccurrenceOrigin> origins;
    for(const auto &rule:originals) {
        AlarmCheckpointReplayRuleResult result; result.rule=rule;
        if(begin.contains(rule.ruleId)) result.startCheckpoint=begin.value(rule.ruleId);
        else if(!gap(QStringLiteral("StateCheckpointMissing"),rule.ruleId,start.anchor.eventNextSequence,start.anchor.eventNextSequence))
            return reject(persistence::DbErrorCode::CapacityExceeded);
        if(finish.contains(rule.ruleId)) result.endCheckpoint=finish.value(rule.ruleId);
        else if(!gap(QStringLiteral("StateCheckpointMissing"),rule.ruleId,end.anchor.eventNextSequence,end.anchor.eventNextSequence))
            return reject(persistence::DbErrorCode::CapacityExceeded);
        // Original human acknowledgement evidence is independently observable
        // for the same real occurrence, even when input coverage prevents a
        // candidate (for example delay rules or a quality gap).
        if(result.startCheckpoint&&result.endCheckpoint) {
            const auto &first=result.startCheckpoint->runtime.state;
            const auto &last=result.endCheckpoint->runtime.state;
            if(!first.occurrenceId.isEmpty()&&first.occurrenceId==last.occurrenceId
                &&acknowledgementJson(first)!=acknowledgementJson(last)&&!acknowledgementGap(rule.ruleId))
                return reject(persistence::DbErrorCode::CapacityExceeded);
        }
        if(rule.activationDelayMillis||rule.recoveryDelayMillis) {
            result.baselineCondition=result.candidateCondition=result.endCondition=AlarmAnchorReplayCondition::Unsupported;
            result.comparison=AlarmAnchorReplayComparison::Unsupported;
            if(!gap(QStringLiteral("DelayInputCoverageMissing"),rule.ruleId,start.anchor.eventNextSequence,end.anchor.eventNextSequence))
                return reject(persistence::DbErrorCode::CapacityExceeded);
        } else {
            if(result.startCheckpoint) {
                const auto &state=result.startCheckpoint->runtime.state;
                result.baselineCondition=result.candidateCondition=condition(rule,state,start.point);
                if(result.baselineCondition!=AlarmAnchorReplayCondition::Indeterminate) result.candidateState=state;
                else if(!gap(QStringLiteral("BaselineIndeterminate"),rule.ruleId,start.anchor.eventNextSequence,start.anchor.eventNextSequence))
                    return reject(persistence::DbErrorCode::CapacityExceeded);
            }
            if(result.endCheckpoint) result.endCondition=condition(rule,result.endCheckpoint->runtime.state,end.point);
        }
        report.rules.append(std::move(result)); origins.append(AlarmCheckpointReplayOccurrenceOrigin::Checkpoint);
    }
    qsizetype outputBytes=QJsonDocument(reportJson(report)).toJson(QJsonDocument::Compact).size();
    if(outputBytes>AlarmAnchorReplay::MaximumReportBytes) return reject(persistence::DbErrorCode::CapacityExceeded);
    for(const auto &raw:events) {
        integration::forward_::ForwardEvent event;
        if(!raw.isObject()||!integration::forward_::EventBatchCodec::decodeEvent(raw.toObject(),&event)
            ||event.sequence>=report.pointEvidence.checkedNextSequence) break;
        if(event.sequence>=blocked) break;
        if(!event.pointId||*event.pointId!=start.point.pointId) continue;
        if(!event.bindingId||!event.value) break;
        const realtime::PointState point{*event.pointId,*event.bindingId,event.channelId,event.sourceGeneration,
            *event.value,event.quality,event.sourceTime,event.receivedTime};
        for(qsizetype i=0;i<report.rules.size();++i) {
            auto &r=report.rules[i]; if(!r.candidateState) continue;
            auto &state=*r.candidateState;
            const auto judged=evaluateAlarmCondition(r.rule,point,state.active);
            if(judged==AlarmCondition::Indeterminate||judged==AlarmCondition::Invalid) {
                r.candidateState.reset(); r.candidateCondition=AlarmAnchorReplayCondition::Indeterminate;
                if(!gap(judged==AlarmCondition::Invalid?QStringLiteral("InvalidBindingOrType"):QStringLiteral("QualityIndeterminate"),
                    r.rule.ruleId,event.sequence,event.sequence+1)) return reject(persistence::DbErrorCode::CapacityExceeded);
                continue;
            }
            const bool active=judged==AlarmCondition::Abnormal;
            if(active!=state.active) {
                AlarmCheckpointReplayTransition transition;
                transition.rule=r.rule; transition.event=raw.toObject();
                transition.transition=active?AlarmTransitionKind::Activated:AlarmTransitionKind::Recovered;
                transition.recordId=transitionId(*r.startCheckpoint,r.rule,transition.transition,transition.event);
                if(active) {
                    state.occurrenceId=transition.recordId; state.acknowledged=false; state.acknowledgedBy.clear();
                    state.acknowledgementId.clear(); state.acknowledgedTime.reset(); origins[i]=AlarmCheckpointReplayOccurrenceOrigin::Event;
                }
                transition.occurrenceId=state.occurrenceId; transition.occurrenceOrigin=origins[i];
                outputBytes+=QJsonDocument(transitionJson(transition)).toJson(QJsonDocument::Compact).size()+1;
                if(report.transitions.size()>=AlarmAnchorReplay::MaximumTransitions||outputBytes>AlarmAnchorReplay::MaximumReportBytes)
                    return reject(persistence::DbErrorCode::CapacityExceeded);
                report.transitions.append(std::move(transition));
            }
            state.active=active; state.indeterminate=false; state.pendingActive.reset(); state.pendingSince.reset();
            r.candidateCondition=active?AlarmAnchorReplayCondition::Abnormal:AlarmAnchorReplayCondition::Normal;
        }
    }
    for(auto &r:report.rules) {
        if(r.comparison==AlarmAnchorReplayComparison::Unsupported) continue;
        if(blocked!=std::numeric_limits<quint64>::max()) {
            r.candidateState.reset(); r.candidateCondition=AlarmAnchorReplayCondition::Indeterminate;
        }
        if(!r.endCheckpoint||!r.candidateState) {r.comparison=AlarmAnchorReplayComparison::Indeterminate;continue;}
        const auto &actual=r.endCheckpoint->runtime.state; const auto &candidate=*r.candidateState;
        const bool ackSame=acknowledgementJson(candidate)==acknowledgementJson(actual);
        if(!ackSame&&!acknowledgementGap(r.rule.ruleId)) return reject(persistence::DbErrorCode::CapacityExceeded);
        if(actual.indeterminate) {
            r.comparison=AlarmAnchorReplayComparison::Indeterminate;
            if(!gap(QStringLiteral("EndConditionIndeterminate"),r.rule.ruleId,end.anchor.eventNextSequence,end.anchor.eventNextSequence))
                return reject(persistence::DbErrorCode::CapacityExceeded);
        } else r.comparison=candidate.active==actual.active&&candidate.indeterminate==actual.indeterminate&&ackSame
            ?AlarmAnchorReplayComparison::Match:AlarmAnchorReplayComparison::Mismatch;
    }
    if(QJsonDocument(reportJson(report)).toJson(QJsonDocument::Compact).size()>AlarmAnchorReplay::MaximumReportBytes)
        return reject(persistence::DbErrorCode::CapacityExceeded);
    return Result::success(std::move(report));
}
} // namespace
persistence::DbResult<AlarmCheckpointReplayReport> AlarmCheckpointReplay::prepare(
    const AlarmRecoveryAnchorView &start,const AlarmRecoveryAnchorView &end,
    const QVector<AlarmRecoveryCheckpointRecord> &starts,const QVector<AlarmRecoveryCheckpointRecord> &ends,
    const QJsonArray &events,realtime::UtcInstant processed)
{return reduce(start,end,starts,ends,events,processed);}
bool validateAlarmCheckpointReplayReport(const AlarmCheckpointReplayReport &report)
{
    for(const auto &t:report.transitions)
        if((t.transition!=AlarmTransitionKind::Activated&&t.transition!=AlarmTransitionKind::Recovered)
            ||(t.occurrenceOrigin!=AlarmCheckpointReplayOccurrenceOrigin::Checkpoint&&t.occurrenceOrigin!=AlarmCheckpointReplayOccurrenceOrigin::Event)) return false;
    const auto checked=reduce(report.start,report.end,report.startCheckpoints,report.endCheckpoints,report.inputEvents,report.processedTime);
    return checked&&reportJson(checked.value())==reportJson(report);
}
QJsonObject encodeAlarmCheckpointReplayReportJson(const AlarmCheckpointReplayReport &report)
{return validateAlarmCheckpointReplayReport(report)?reportJson(report):QJsonObject{};}
} // namespace powercommscada::alarm
