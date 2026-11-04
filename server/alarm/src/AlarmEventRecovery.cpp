#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/integration/forward/EventBatch.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <limits>
#include <tuple>

namespace powercommscada::alarm {
namespace {
using ForwardEvent = integration::forward_::ForwardEvent;
using Result = persistence::DbResult<AlarmRecoveryCandidate>;
bool id(QStringView text) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(text).hasMatch();
}
bool streamValid(const event::EventStreamId &s) { return id(s.projectId)&&id(s.nodeId)&&id(s.streamId); }
bool keys(const QJsonObject &o, const QSet<QString> &expected) {
    const auto list=o.keys(); return QSet<QString>(list.cbegin(),list.cend())==expected;
}
bool number(const QJsonValue &v, quint64 *out) {
    if(!v.isString()) return false;
    bool ok=false; const auto text=v.toString(); *out=text.toULongLong(&ok);
    return ok && QString::number(*out)==text;
}
bool validTime(realtime::UtcInstant t) { return t.nanos<1000000000; }
bool before(realtime::UtcInstant a,realtime::UtcInstant b) { return std::tie(a.seconds,a.nanos)<std::tie(b.seconds,b.nanos); }
bool elapsed(realtime::UtcInstant a,realtime::UtcInstant b,quint64 millis) {
    if(before(b,a)) return false;
    quint64 seconds=quint64(b.seconds)-quint64(a.seconds), nanos=b.nanos;
    if(nanos<a.nanos) { --seconds; nanos+=1000000000; } nanos-=a.nanos;
    return seconds>millis/1000 || (seconds==millis/1000 && nanos>=(millis%1000)*1000000);
}
QJsonObject timeJson(realtime::UtcInstant t) { return {{"seconds",QString::number(t.seconds)},{"nanos",int(t.nanos)}}; }
bool readTime(const QJsonValue &v,realtime::UtcInstant *out) {
    const auto o=v.toObject(); if(!v.isObject() || !keys(o,{"seconds","nanos"}) || !o["seconds"].isString() || !o["nanos"].isDouble()) return false;
    bool ok=false; const auto text=o["seconds"].toString(); out->seconds=text.toLongLong(&ok);
    const double nanos=o["nanos"].toDouble(-1);
    if(!ok || QString::number(out->seconds)!=text || nanos<0 || nanos>=1000000000 || nanos!=quint32(nanos)) return false;
    out->nanos=quint32(nanos); return true;
}
Result invalid(persistence::DbErrorCode code=persistence::DbErrorCode::InvalidData) {
    return Result::failure({code,QStringLiteral("告警隔离重建输入、规则或检查点无效"),QStringLiteral("ALARM_RECOVERY_INVALID"),false});
}
bool decodeEvent(const QJsonObject &o,ForwardEvent *e) {
    return integration::forward_::EventBatchCodec::decodeEvent(o,e)
        && e->kind==integration::forward_::ForwardEventKind::PointTransition
        && e->pointId && e->bindingId && e->value && e->sequence>0;
}
realtime::PointState pointOf(const ForwardEvent &e) {
    return {*e.pointId,*e.bindingId,e.channelId,e.sourceGeneration,*e.value,e.quality,e.sourceTime,e.receivedTime};
}
QString transitionName(AlarmTransitionKind k) {
    return k==AlarmTransitionKind::Activated ? QStringLiteral("activated")
        : k==AlarmTransitionKind::Recovered ? QStringLiteral("recovered") : QString{};
}
QString recordIdentity(const AlarmRecoveryRecord &r) {
    QJsonObject o{{"projectId",r.stream.projectId},{"nodeId",r.stream.nodeId},{"streamId",r.stream.streamId},
        {"sequence",QString::number(r.sequence)},{"eventId",r.event.value("eventId")},
        {"configRevision",r.configRevision},{"pointId",r.pointId},
        {"ruleFingerprint",r.rule ? QString::fromLatin1(alarmRuleFingerprint(*r.rule)) : QString{}},
        {"kind",r.kind==AlarmRecoveryRecordKind::Transition ? "transition" : "gap"},
        {"code",r.kind==AlarmRecoveryRecordKind::Transition && r.transition ? transitionName(*r.transition)
            : r.gapCode ? alarmRecoveryGapName(*r.gapCode) : QString{}}};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
struct Tracked {
    AlarmRule rule;
    std::optional<QJsonObject> event;
    bool known=false,active=false;
    QString occurrence;
    std::optional<bool> pending;
    std::optional<realtime::UtcInstant> pendingSince;
};
struct RecoveryState { QString revision; QMap<QString,Tracked> rules; };
void reset(Tracked *t) { t->event.reset();t->known=false;t->active=false;t->occurrence.clear();t->pending.reset();t->pendingSince.reset(); }
QByteArray encodeState(const event::EventStreamId &stream,quint64 next,const RecoveryState &s) {
    QJsonArray rules;
    for(const auto &t:s.rules) {
        rules.append(QJsonObject{{"rule",QJsonDocument::fromJson(encodeAlarmRule(t.rule)).object()},
            {"event",t.event ? QJsonValue(*t.event) : QJsonValue::Null},{"known",t.known},{"active",t.active},
            {"occurrenceId",t.occurrence},{"pendingActive",t.pending ? QJsonValue(*t.pending) : QJsonValue::Null},
            {"pendingSince",t.pendingSince ? QJsonValue(timeJson(*t.pendingSince)) : QJsonValue::Null}});
    }
    return QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId",stream.projectId},{"nodeId",stream.nodeId},
        {"streamId",stream.streamId},{"nextSequence",QString::number(next)},{"configRevision",s.revision},{"rules",rules}}).toJson(QJsonDocument::Compact);
}
bool decodeState(const event::EventStreamId &stream,quint64 next,const QByteArray &bytes,RecoveryState *s) {
    if(!streamValid(stream)||next==0||bytes.size()>AlarmEventRecovery::MaximumStateBytes) return false;
    if(bytes.isEmpty()) return next==1;
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes,&parse);const auto o=doc.object();quint64 storedNext=0;
    if(parse.error!=QJsonParseError::NoError || !doc.isObject() || !keys(o,{"schemaVersion","projectId","nodeId","streamId","nextSequence","configRevision","rules"})
        || o["schemaVersion"]!=1 || o["projectId"]!=stream.projectId || o["nodeId"]!=stream.nodeId || o["streamId"]!=stream.streamId
        || !number(o["nextSequence"],&storedNext) || storedNext!=next || !o["configRevision"].isString() || !o["rules"].isArray()) return false;
    s->revision=o["configRevision"].toString();const auto rules=o["rules"].toArray();
    if((!s->revision.isEmpty()&&!id(s->revision)) || rules.size()>AlarmEventRecovery::MaximumRules || (s->revision.isEmpty()&&!rules.isEmpty())) return false;
    for(const auto &value:rules) {
        const auto r=value.toObject();Tracked t;
        if(!value.isObject() || !keys(r,{"rule","event","known","active","occurrenceId","pendingActive","pendingSince"})
            || !r["rule"].isObject() || !decodeAlarmRule(QJsonDocument(r["rule"].toObject()).toJson(QJsonDocument::Compact),&t.rule)
            || t.rule.projectId!=stream.projectId || t.rule.nodeId!=stream.nodeId || t.rule.configRevision!=s->revision
            || !r["known"].isBool() || !r["active"].isBool() || !r["occurrenceId"].isString() || s->rules.contains(t.rule.ruleId)) return false;
        t.known=r["known"].toBool();t.active=r["active"].toBool();t.occurrence=r["occurrenceId"].toString();
        if((!t.occurrence.isEmpty()&&!id(t.occurrence)) || (!t.known&&(t.active||!t.occurrence.isEmpty()))) return false;
        if(!r["event"].isNull()) {
            ForwardEvent e;
            if(!r["event"].isObject() || !decodeEvent(r["event"].toObject(),&e) || e.sequence>=next
                || e.sourceGeneration==0 || e.effectiveConfigRevision!=s->revision || *e.pointId!=t.rule.pointId
                || *e.bindingId!=t.rule.bindingId || e.channelId!=t.rule.channelId) return false;
            t.event=r["event"].toObject();const auto c=evaluateAlarmCondition(t.rule,pointOf(e),t.active);
            if(c==AlarmCondition::Invalid || (t.known && c==AlarmCondition::Indeterminate)) return false;
            if(!t.known && c!=AlarmCondition::Indeterminate
                && evaluateAlarmCondition(t.rule,pointOf(e),false)==evaluateAlarmCondition(t.rule,pointOf(e),true)) return false;
        } else if(t.known || !t.occurrence.isEmpty()) return false;
        if(!r["pendingActive"].isNull()) {
            realtime::UtcInstant since;ForwardEvent e;
            if(!r["pendingActive"].isBool() || !readTime(r["pendingSince"],&since) || !t.known || !t.event
                || !decodeEvent(*t.event,&e) || before(e.receivedTime,since) || r["pendingActive"].toBool()==t.active) return false;
            const auto c=evaluateAlarmCondition(t.rule,pointOf(e),t.active);
            if((c==AlarmCondition::Abnormal)!=r["pendingActive"].toBool()
                || (r["pendingActive"].toBool() ? t.rule.activationDelayMillis : t.rule.recoveryDelayMillis)==0
                || elapsed(since,e.receivedTime,r["pendingActive"].toBool() ? t.rule.activationDelayMillis : t.rule.recoveryDelayMillis)) return false;
            t.pending=r["pendingActive"].toBool();t.pendingSince=since;
        } else if(!r["pendingSince"].isNull()) return false;
        if(t.known && t.event && !t.pending) {
            ForwardEvent e;if(!decodeEvent(*t.event,&e) || (evaluateAlarmCondition(t.rule,pointOf(e),t.active)==AlarmCondition::Abnormal)!=t.active) return false;
        }
        s->rules.insert(t.rule.ruleId,std::move(t));
    }
    return true;
}
AlarmRecoveryRecord makeRecord(const event::EventStreamId &stream,const ForwardEvent &e,const QJsonObject &raw,
    const std::optional<AlarmRule> &rule,realtime::UtcInstant processed) {
    AlarmRecoveryRecord r;r.stream=stream;r.sequence=e.sequence;r.configRevision=e.effectiveConfigRevision;
    r.pointId=*e.pointId;r.event=raw;r.rule=rule;r.processedTime=processed;
    if(rule) {r.ruleId=rule->ruleId;r.ruleVersion=rule->ruleVersion;}return r;
}
}

QString alarmRecoveryGapName(AlarmRecoveryGapCode code) {
    switch(code) {
    case AlarmRecoveryGapCode::InitialBaselineMissing:return QStringLiteral("InitialBaselineMissing");
    case AlarmRecoveryGapCode::RuleVersionMissing:return QStringLiteral("RuleVersionMissing");
    case AlarmRecoveryGapCode::SourceChanged:return QStringLiteral("SourceChanged");
    case AlarmRecoveryGapCode::OldGeneration:return QStringLiteral("OldGeneration");
    case AlarmRecoveryGapCode::ReceiveTimeRegression:return QStringLiteral("ReceiveTimeRegression");
    case AlarmRecoveryGapCode::InvalidBindingOrType:return QStringLiteral("InvalidBindingOrType");
    case AlarmRecoveryGapCode::QualityIndeterminate:return QStringLiteral("QualityIndeterminate");
    case AlarmRecoveryGapCode::IncompleteInputBoundary:return QStringLiteral("IncompleteInputBoundary");
    }return {};
}
bool validateAlarmRecoveryRecord(const AlarmRecoveryRecord &r) {
    ForwardEvent e;
    if(!streamValid(r.stream)||!id(r.recordId)||!id(r.configRevision)||!id(r.pointId)||r.complete||!validTime(r.processedTime)
        ||!decodeEvent(r.event,&e)||e.sequence!=r.sequence||e.effectiveConfigRevision!=r.configRevision||*e.pointId!=r.pointId
        ||r.recordId!=recordIdentity(r)) return false;
    if(r.rule) {
        const auto &rule=*r.rule;
        if(!validateAlarmRule(rule)||rule.projectId!=r.stream.projectId||rule.nodeId!=r.stream.nodeId||rule.configRevision!=r.configRevision
            ||rule.pointId!=r.pointId||rule.ruleId!=r.ruleId||rule.ruleVersion!=r.ruleVersion) return false;
    } else if(!r.ruleId.isEmpty()||!r.ruleVersion.isEmpty()) return false;
    if(r.kind==AlarmRecoveryRecordKind::Transition) {
        if(!r.rule||!r.transition||r.gapCode||!id(r.occurrenceId)||transitionName(*r.transition).isEmpty()) return false;
        const auto c=evaluateAlarmCondition(*r.rule,pointOf(e),*r.transition==AlarmTransitionKind::Recovered);
        if(c!=(*r.transition==AlarmTransitionKind::Activated ? AlarmCondition::Abnormal : AlarmCondition::Normal)) return false;
        return *r.transition!=AlarmTransitionKind::Activated || r.occurrenceId==r.recordId;
    }
    return r.kind==AlarmRecoveryRecordKind::Gap && !r.transition && r.gapCode && !alarmRecoveryGapName(*r.gapCode).isEmpty()
        && r.occurrenceId.isEmpty() && (r.rule.has_value() || *r.gapCode==AlarmRecoveryGapCode::RuleVersionMissing);
}
QJsonObject encodeAlarmRecoveryRecordJson(const AlarmRecoveryRecord &r) {
    if(!validateAlarmRecoveryRecord(r)) return {};
    return {{"schemaVersion",1},{"recordId",r.recordId},{"projectId",r.stream.projectId},{"nodeId",r.stream.nodeId},{"streamId",r.stream.streamId},
        {"sequence",QString::number(r.sequence)},{"kind",r.kind==AlarmRecoveryRecordKind::Transition ? "transition" : "gap"},
        {"rule",r.rule ? QJsonValue(QJsonDocument::fromJson(encodeAlarmRule(*r.rule)).object()) : QJsonValue::Null},
        {"ruleId",r.ruleId},{"ruleVersion",r.ruleVersion},{"ruleFingerprint",r.rule ? QString::fromLatin1(alarmRuleFingerprint(*r.rule)) : QString{}},
        {"configRevision",r.configRevision},{"pointId",r.pointId},{"transition",r.transition ? QJsonValue(transitionName(*r.transition)) : QJsonValue::Null},
        {"gapCode",r.gapCode ? QJsonValue(alarmRecoveryGapName(*r.gapCode)) : QJsonValue::Null},
        {"occurrenceId",r.occurrenceId},{"event",r.event},{"processedTime",timeJson(r.processedTime)},{"complete",false}};
}
QByteArray encodeAlarmRecoveryRecord(const AlarmRecoveryRecord &r) {
    const auto object=encodeAlarmRecoveryRecordJson(r);if(object.isEmpty())return {};
    const auto bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);
    return bytes.size()<=AlarmEventRecovery::MaximumRecordBytes ? bytes : QByteArray{};
}
bool decodeAlarmRecoveryRecord(QByteArrayView bytes,AlarmRecoveryRecord *out) {
    if(!out||bytes.isEmpty()||bytes.size()>AlarmEventRecovery::MaximumRecordBytes)return false;
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes.toByteArray(),&parse);const auto o=doc.object();AlarmRecoveryRecord r;
    if(parse.error!=QJsonParseError::NoError||!doc.isObject()||!keys(o,{"schemaVersion","recordId","projectId","nodeId","streamId","sequence","kind","rule",
        "ruleId","ruleVersion","ruleFingerprint","configRevision","pointId","transition","gapCode","occurrenceId","event","processedTime","complete"})
        ||o["schemaVersion"]!=1||!o["complete"].isBool()||o["complete"].toBool()||!number(o["sequence"],&r.sequence)
        ||!o["event"].isObject()||!readTime(o["processedTime"],&r.processedTime))return false;
    for(const QString &key:{QStringLiteral("recordId"),QStringLiteral("projectId"),QStringLiteral("nodeId"),QStringLiteral("streamId"),QStringLiteral("kind"),
        QStringLiteral("ruleId"),QStringLiteral("ruleVersion"),QStringLiteral("ruleFingerprint"),QStringLiteral("configRevision"),QStringLiteral("pointId"),QStringLiteral("occurrenceId")})
        if(!o[key].isString())return false;
    r.recordId=o["recordId"].toString();r.stream={o["projectId"].toString(),o["nodeId"].toString(),o["streamId"].toString()};
    r.ruleId=o["ruleId"].toString();r.ruleVersion=o["ruleVersion"].toString();r.configRevision=o["configRevision"].toString();r.pointId=o["pointId"].toString();
    r.occurrenceId=o["occurrenceId"].toString();r.event=o["event"].toObject();
    if(o["kind"]=="transition")r.kind=AlarmRecoveryRecordKind::Transition;else if(o["kind"]!="gap")return false;
    if(!o["rule"].isNull()) {AlarmRule rule;if(!o["rule"].isObject()||!decodeAlarmRule(QJsonDocument(o["rule"].toObject()).toJson(QJsonDocument::Compact),&rule))return false;r.rule=rule;}
    if(o["ruleFingerprint"].toString()!=(r.rule ? QString::fromLatin1(alarmRuleFingerprint(*r.rule)) : QString{}))return false;
    if(!o["transition"].isNull()) {
        if(o["transition"]=="activated")r.transition=AlarmTransitionKind::Activated;
        else if(o["transition"]=="recovered")r.transition=AlarmTransitionKind::Recovered;else return false;
    }
    if(!o["gapCode"].isNull()) {
        if(!o["gapCode"].isString())return false;
        for(auto code:{AlarmRecoveryGapCode::InitialBaselineMissing,AlarmRecoveryGapCode::RuleVersionMissing,AlarmRecoveryGapCode::SourceChanged,
            AlarmRecoveryGapCode::OldGeneration,AlarmRecoveryGapCode::ReceiveTimeRegression,AlarmRecoveryGapCode::InvalidBindingOrType,
            AlarmRecoveryGapCode::QualityIndeterminate,AlarmRecoveryGapCode::IncompleteInputBoundary})
            if(o["gapCode"].toString()==alarmRecoveryGapName(code))r.gapCode=code;
        if(!r.gapCode)return false;
    }
    if(!validateAlarmRecoveryRecord(r))return false;*out=std::move(r);return true;
}
bool AlarmEventRecovery::validateState(const event::EventStreamId &stream,quint64 next,const QByteArray &bytes) {
    RecoveryState state;return decodeState(stream,next,bytes,&state);
}

Result AlarmEventRecovery::prepare(const event::EventConsumerPage &page,const PolicyLoader &load,realtime::UtcInstant processedTime) {
    const auto &cp=page.checkpoint;RecoveryState state;
    if(!load||!validTime(processedTime)||cp.consumerId!=consumerId()||cp.rowVersion==std::numeric_limits<quint64>::max()
        ||(!cp.rowVersion&&(cp.nextSequence!=1||!cp.stateBytes.isEmpty()))||page.events.size()>MaximumInputs
        ||QJsonDocument(page.events).toJson(QJsonDocument::Compact).size()>MaximumInputBytes
        ||!decodeState(cp.stream,cp.nextSequence,cp.stateBytes,&state))return invalid();
    AlarmRecoveryCandidate result;result.expected=cp;result.nextSequence=cp.nextSequence;
    QHash<QString,std::optional<QVector<AlarmRule>>> policies;qsizetype outputBytes=0;
    bool catalogVerified=false;
    auto append=[&](AlarmRecoveryRecord r) {
        r.recordId=recordIdentity(r);if(r.transition==AlarmTransitionKind::Activated)r.occurrenceId=r.recordId;
        const auto bytes=encodeAlarmRecoveryRecord(r);if(bytes.isEmpty()||result.records.size()>=MaximumRecords||outputBytes+bytes.size()>MaximumOutputBytes)return false;
        outputBytes+=bytes.size();result.records.append(std::move(r));return true;
    };
    for(const auto &value:page.events) {
        ForwardEvent e;
        if(!value.isObject()||!decodeEvent(value.toObject(),&e)||e.sequence!=result.nextSequence||result.nextSequence==std::numeric_limits<quint64>::max())return invalid();
        const auto raw=value.toObject();++result.nextSequence;++result.processed;
        if(!policies.contains(e.effectiveConfigRevision)) {
            const auto loaded=load(cp.stream.projectId,e.effectiveConfigRevision,cp.stream.nodeId);
            if(!loaded)return Result::failure(loaded.error());
            if(loaded.value()) {
                QSet<QString> ids;if(loaded.value()->size()>MaximumRules)return invalid(persistence::DbErrorCode::CapacityExceeded);
                for(const auto &rule:*loaded.value()) {
                    if(!validateAlarmRule(rule)||rule.projectId!=cp.stream.projectId||rule.nodeId!=cp.stream.nodeId||rule.configRevision!=e.effectiveConfigRevision||ids.contains(rule.ruleId))return invalid();
                    ids.insert(rule.ruleId);
                }
            }
            policies.insert(e.effectiveConfigRevision,loaded.value());
        }
        const auto &catalog=policies[e.effectiveConfigRevision];
        if(!catalog) {
            state.revision=e.effectiveConfigRevision;state.rules.clear();catalogVerified=false;
            auto r=makeRecord(cp.stream,e,raw,std::nullopt,processedTime);r.gapCode=AlarmRecoveryGapCode::RuleVersionMissing;
            if(!append(r))return invalid(persistence::DbErrorCode::CapacityExceeded);continue;
        }
        if(state.revision!=e.effectiveConfigRevision) {state.revision=e.effectiveConfigRevision;state.rules.clear();catalogVerified=false;}
        if(state.rules.isEmpty())for(const auto &rule:*catalog) {Tracked t;t.rule=rule;state.rules.insert(rule.ruleId,std::move(t));}
        // The catalog is frozen within this bounded page and reduction never
        // edits a tracked rule. Verify restored definitions once per contiguous
        // revision, including after a missing-version gap, not once per event.
        if(!catalogVerified) {
            if(state.rules.size()!=catalog->size())return invalid();
            for(const auto &rule:*catalog) {
                const auto existing=state.rules.constFind(rule.ruleId);
                if(existing==state.rules.cend()||alarmRuleFingerprint(existing->rule)!=alarmRuleFingerprint(rule))return invalid();
            }
            catalogVerified=true;
        }
        for(auto it=state.rules.begin();it!=state.rules.end();++it) {
            auto &t=it.value();if(t.rule.pointId!=*e.pointId)continue;
            auto gap=[&](AlarmRecoveryGapCode code){auto r=makeRecord(cp.stream,e,raw,t.rule,processedTime);r.gapCode=code;return append(r);};
            if(t.rule.kind==AlarmConditionKind::HeartbeatTimeout) {
                reset(&t);if(!gap(AlarmRecoveryGapCode::IncompleteInputBoundary))return invalid(persistence::DbErrorCode::CapacityExceeded);continue;
            }
            if(e.sourceGeneration==0) {reset(&t);if(!gap(AlarmRecoveryGapCode::InvalidBindingOrType))return invalid(persistence::DbErrorCode::CapacityExceeded);continue;}
            bool baselineGap=false;ForwardEvent previous;
            if(t.event) {
                if(!decodeEvent(*t.event,&previous))return invalid();
                if(e.sourceGeneration<previous.sourceGeneration) {if(!gap(AlarmRecoveryGapCode::OldGeneration))return invalid(persistence::DbErrorCode::CapacityExceeded);continue;}
                if(e.sourceGeneration>previous.sourceGeneration) {reset(&t);baselineGap=true;if(!gap(AlarmRecoveryGapCode::SourceChanged))return invalid(persistence::DbErrorCode::CapacityExceeded);}
                else if(before(e.receivedTime,previous.receivedTime)) {reset(&t);baselineGap=true;if(!gap(AlarmRecoveryGapCode::ReceiveTimeRegression))return invalid(persistence::DbErrorCode::CapacityExceeded);}
            }
            const auto point=pointOf(e);const auto condition=evaluateAlarmCondition(t.rule,point,t.active);
            if(condition==AlarmCondition::Invalid) {reset(&t);if(!gap(AlarmRecoveryGapCode::InvalidBindingOrType))return invalid(persistence::DbErrorCode::CapacityExceeded);continue;}
            if(condition==AlarmCondition::Indeterminate) {
                reset(&t);t.event=raw;if(!gap(AlarmRecoveryGapCode::QualityIndeterminate))return invalid(persistence::DbErrorCode::CapacityExceeded);continue;
            }
            if(!t.known) {
                if(!baselineGap&&!t.event && !gap(AlarmRecoveryGapCode::InitialBaselineMissing))return invalid(persistence::DbErrorCode::CapacityExceeded);
                const auto normal=evaluateAlarmCondition(t.rule,point,false),active=evaluateAlarmCondition(t.rule,point,true);
                if(normal==active) {t.known=true;t.active=normal==AlarmCondition::Abnormal;}
                else if(t.event&&!baselineGap && !gap(AlarmRecoveryGapCode::IncompleteInputBoundary))return invalid(persistence::DbErrorCode::CapacityExceeded);
                t.event=raw;continue;
            }
            const bool desired=condition==AlarmCondition::Abnormal;
            if(desired==t.active) {t.pending.reset();t.pendingSince.reset();t.event=raw;continue;}
            const auto delay=desired?t.rule.activationDelayMillis:t.rule.recoveryDelayMillis;
            if(!t.pending || *t.pending!=desired) {t.pending=desired;t.pendingSince=e.receivedTime;}
            if(delay && !elapsed(*t.pendingSince,e.receivedTime,delay)) {t.event=raw;continue;}
            if(!desired&&t.occurrence.isEmpty()) {
                if(!gap(AlarmRecoveryGapCode::InitialBaselineMissing))return invalid(persistence::DbErrorCode::CapacityExceeded);
            } else {
                auto r=makeRecord(cp.stream,e,raw,t.rule,processedTime);r.kind=AlarmRecoveryRecordKind::Transition;
                r.transition=desired?AlarmTransitionKind::Activated:AlarmTransitionKind::Recovered;r.occurrenceId=t.occurrence;
                if(!append(r))return invalid(persistence::DbErrorCode::CapacityExceeded);
                if(desired)t.occurrence=result.records.constLast().occurrenceId;
            }
            t.active=desired;t.pending.reset();t.pendingSince.reset();t.event=raw;
        }
    }
    result.stateBytes=encodeState(cp.stream,result.nextSequence,state);
    if(result.stateBytes.size()>MaximumStateBytes)return invalid(persistence::DbErrorCode::CapacityExceeded);
    if(!validateState(cp.stream,result.nextSequence,result.stateBytes))return invalid();
    return Result::success(std::move(result));
}
} // namespace powercommscada::alarm
