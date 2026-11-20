#include "powercommscada/alarm/AlarmStateMachine.h"
#include "powercommscada/alarm/AlarmCoverageEvidence.h"
#include "powercommscada/alarm/CalculatedAlarmEvidence.h"
#include "powercommscada/alarm/ObservationMonoEvidence.h"

#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <limits>
#include <tuple>
#include <utility>

namespace powercommscada::alarm {
namespace {
constexpr qsizetype MaximumCheckpointBytes = 64 * 1024;
constexpr char CheckpointMagic[] = "PCSA0001";

bool id(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
bool validTime(realtime::UtcInstant value) { return value.nanos < 1000000000; }
bool before(realtime::UtcInstant a, realtime::UtcInstant b)
{
    return std::tie(a.seconds, a.nanos) < std::tie(b.seconds, b.nanos);
}
bool elapsed(realtime::UtcInstant start, realtime::UtcInstant through, quint64 millis)
{
    if (before(through, start)) return false;
    // Unsigned subtraction also covers opposite signs without signed overflow.
    quint64 seconds = quint64(through.seconds) - quint64(start.seconds);
    quint64 nanos = through.nanos;
    if (nanos < start.nanos) { --seconds; nanos += 1000000000; }
    nanos -= start.nanos;
    return seconds > millis / 1000
        || (seconds == millis / 1000 && nanos >= (millis % 1000) * 1000000);
}
bool sameIdentity(const realtime::PointPartitionIdentity &a,
                  const realtime::PointPartitionIdentity &b)
{
    return a.projectId == b.projectId && a.nodeId == b.nodeId
        && a.instanceId == b.instanceId && a.configRevision == b.configRevision
        && a.streamId == b.streamId;
}
QJsonObject instant(realtime::UtcInstant time)
{
    return {{"seconds", QString::number(time.seconds)}, {"nanos", int(time.nanos)}};
}
QJsonObject identityJson(const realtime::PointPartitionIdentity &value)
{
    return {{"projectId", value.projectId}, {"nodeId", value.nodeId},
        {"instanceId", value.instanceId}, {"configRevision", value.configRevision},
        {"streamId", value.streamId}};
}
QByteArray pointBytes(const realtime::PointPartitionIdentity &identity,
                      const realtime::PointState &point, quint64 sequence)
{
    realtime::PointPartitionSnapshot snapshot;
    snapshot.identity = identity;
    snapshot.snapshotId = QStringLiteral("alarm-state");
    // Required solely by the existing point-value container codec; this fixed
    // marker conveys no authenticated session or live-data validity.
    snapshot.sessionEpoch = 1;
    snapshot.nextSequence = sequence + 1;
    snapshot.availability = realtime::PartitionAvailability::Stale;
    snapshot.sourceGenerations.insert(point.bindingId, point.sourceGeneration);
    snapshot.points.insert(point.pointId, point);
    QByteArray bytes;
    if (!realtime::PointPartitionCheckpointCodec::encode(snapshot, &bytes)
        || bytes.size() > MaximumCheckpointBytes / 2) return {};
    return bytes;
}
QJsonObject stateJson(const AlarmState &state)
{
    if(state.calculationEvidence)return calculatedAlarmStateJson(state);
    QJsonObject object{{"rowVersion", QString::number(state.rowVersion)},
        {"synchronized", state.synchronized}, {"active", state.active},
        {"acknowledged", state.acknowledged}, {"indeterminate", state.indeterminate},
        {"occurrenceId", state.occurrenceId}, {"acknowledgedBy", state.acknowledgedBy},
        {"acknowledgementId", state.acknowledgementId},
        {"acknowledgedTime", state.acknowledgedTime
            ? QJsonValue(instant(*state.acknowledgedTime)) : QJsonValue::Null},
        {"identity", identityJson(state.identity)},
        {"lastSequence", QString::number(state.lastSequence)},
        {"lastPoint", state.lastPoint
            ? QJsonValue(QString::fromLatin1(pointBytes(state.identity, *state.lastPoint,
                                                        state.lastSequence).toBase64()))
            : QJsonValue::Null},
        {"pendingActive", state.pendingActive ? QJsonValue(*state.pendingActive) : QJsonValue::Null},
        {"pendingSince", state.pendingSince ? QJsonValue(instant(*state.pendingSince)) : QJsonValue::Null}};
    if(state.shelving)object["shelving"]=encodeAlarmShelving(*state.shelving);
    if(state.connection)object["connection"]=encodeAlarmConnectionEvidence(*state.connection);
    if(state.composite)object["composite"]=encodeAlarmCompositeEvidence(*state.composite);
    if(state.observationEvidence)object["observationEvidence"]=*state.observationEvidence;
    if(state.coverageEvidence)object["coverageEvidence"]=*state.coverageEvidence;
    return object;
}
QJsonObject transitionJson(const AlarmTransition &transition)
{
    if(transition.calculationEvidence)return calculatedAlarmTransitionJson(transition);
    QJsonObject object{{"transitionId", transition.transitionId}, {"occurrenceId", transition.occurrenceId},
        {"projectId", transition.projectId}, {"ruleId", transition.ruleId},
        {"ruleVersion", transition.ruleVersion}, {"configRevision", transition.configRevision},
        {"pointId", transition.pointId}, {"kind", int(transition.kind)},
        {"inputId", transition.inputId}, {"operatorId", transition.operatorId},
        {"sequence", QString::number(transition.sequence)},
        {"identity", identityJson(transition.identity)},
        {"point", QString::fromLatin1(pointBytes(transition.identity, transition.point,
                                                 transition.sequence).toBase64())},
        {"processedTime", instant(transition.processedTime)}};
    if(transition.composite)object["composite"]=encodeAlarmCompositeEvidence(*transition.composite);
    if(transition.connection){object["connection"]=encodeAlarmConnectionEvidence(*transition.connection);object["point"]=QJsonValue::Null;}
    if(transition.observationEvidence){object["observationEvidence"]=*transition.observationEvidence;if(transition.point.pointId.isEmpty())object["point"]=QJsonValue::Null;}
    return object;
}
QByteArray seal(const PreparedAlarmChange &change, const AlarmRule &rule)
{
    const QJsonObject object{{"rule", QString::fromLatin1(alarmRuleFingerprint(rule))},
        {"decision", int(change.decision)},
        {"expectedRowVersion", QString::number(change.expectedRowVersion)},
        {"state", stateJson(change.state)},
        {"transition", change.transition ? QJsonValue(transitionJson(*change.transition)) : QJsonValue::Null}};
    return QCryptographicHash::hash(QJsonDocument(object).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
}
QString stableId(const AlarmRule &rule, const AlarmInput &input, QStringView kind,
                 QStringView occurrence = {})
{
    const QJsonObject object{{"rule", QString::fromLatin1(alarmRuleFingerprint(rule))},
        {"identity", identityJson(input.identity)}, {"sequence", QString::number(input.sequence)},
        {"generation", QString::number(input.point.sourceGeneration)}, {"inputId", input.inputId},
        {"kind", kind.toString()}, {"occurrence", occurrence.toString()}};
    return QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(object).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
}
AlarmTransition transitionOf(const AlarmRule &rule, const AlarmInput &input,
    QStringView occurrence, AlarmTransitionKind kind, realtime::UtcInstant processed)
{
    AlarmTransition result;
    result.transitionId = stableId(rule, input,
        kind == AlarmTransitionKind::Activated ? u"activated" : u"recovered", occurrence);
    result.occurrenceId = occurrence.toString();
    result.projectId = rule.projectId; result.ruleId = rule.ruleId;
    result.ruleVersion = rule.ruleVersion; result.configRevision = rule.configRevision;
    result.pointId = rule.pointId; result.kind = kind; result.inputId = input.inputId;
    result.sequence = input.sequence; result.identity = input.identity;
    result.point = input.point; result.processedTime = processed;
    return result;
}
AlarmTransition connectionTransition(const AlarmRule &rule,const AlarmState &state,AlarmTransitionKind kind,realtime::UtcInstant time,QString inputId) {
    AlarmTransition result;result.projectId=rule.projectId;result.configRevision=rule.configRevision;
    result.ruleId=rule.ruleId;result.ruleVersion=rule.ruleVersion;result.pointId=rule.pointId;
    result.kind=kind;result.occurrenceId=state.occurrenceId;result.identity=state.identity;
    result.sequence=state.lastSequence;result.connection=state.connection;result.processedTime=time;result.inputId=std::move(inputId);
    const auto bytes=QJsonDocument(QJsonObject{{"rule",QString::fromLatin1(alarmRuleFingerprint(rule))},
        {"connection",encodeAlarmConnectionEvidence(*state.connection)},{"kind",int(kind)},{"occurrence",state.occurrenceId}}).toJson(QJsonDocument::Compact);
    result.transitionId=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());return result;
}
void clearPending(AlarmState *state)
{
    state->pendingActive.reset(); state->pendingSince.reset();
}
void beginOccurrence(AlarmState *state, const AlarmRule &rule, const AlarmInput &input,
                     QStringView kind)
{
    state->occurrenceId = stableId(rule, input, kind);
    state->acknowledged = false; state->acknowledgedBy.clear();
    state->acknowledgementId.clear(); state->acknowledgedTime.reset();
}
bool exactKeys(const QJsonObject &object, const QSet<QString> &keys)
{
    const auto names = object.keys();
    return QSet<QString>(names.cbegin(), names.cend()) == keys;
}
bool unsigned64(const QJsonValue &value, quint64 *out)
{
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) return false;
    bool ok = false; *out = value.toString().toULongLong(&ok); return ok;
}
bool readTime(const QJsonValue &value, realtime::UtcInstant *out)
{
    static const QRegularExpression pattern(QStringLiteral("\\A-?(0|[1-9][0-9]*)\\z"));
    const auto object = value.toObject();
    if (!value.isObject() || !exactKeys(object, {"seconds", "nanos"})
        || !object["seconds"].isString()
        || !pattern.match(object["seconds"].toString()).hasMatch()
        || !object["nanos"].isDouble()) return false;
    bool ok = false; out->seconds = object["seconds"].toString().toLongLong(&ok);
    const double nanos = object["nanos"].toDouble(-1);
    if (!ok || nanos < 0 || nanos >= 1000000000 || nanos != quint32(nanos)) return false;
    out->nanos = quint32(nanos); return true;
}
bool readIdentity(const QJsonValue &value, realtime::PointPartitionIdentity *out)
{
    const auto object = value.toObject();
    if (!value.isObject() || !exactKeys(object,
        {"projectId", "nodeId", "instanceId", "configRevision", "streamId"})) return false;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!it.value().isString() || !id(it.value().toString())) return false;
    *out = {object["projectId"].toString(), object["nodeId"].toString(),
        object["instanceId"].toString(), object["configRevision"].toString(), object["streamId"].toString()};
    return true;
}
bool readState(const QJsonValue &value, const AlarmRule &rule, AlarmState *out)
{
    const auto object = value.toObject();
    QSet<QString> fields{"rowVersion", "synchronized", "active", "acknowledged",
        "indeterminate", "occurrenceId", "acknowledgedBy", "acknowledgementId", "acknowledgedTime",
        "identity", "lastSequence", "lastPoint", "pendingActive", "pendingSince"};
    if(object.contains("shelving"))fields.insert("shelving");
    const bool coverage = object.contains("coverageEvidence");
    if (coverage) {
        fields.insert("coverageEvidence");
        if (!object["coverageEvidence"].isObject()
            || !validateAlarmCoverageEvidence(rule, object["coverageEvidence"].toObject())) return false;
        out->coverageEvidence = object["coverageEvidence"].toObject();
    }
    if(observationMono(rule)) { if (!coverage || object.contains("observationEvidence")) fields.insert("observationEvidence"); }
    else {if(connectionAlarm(rule))fields.insert("connection");if(rule.kind==AlarmConditionKind::CrossPoint
        && (!coverage || object.contains("composite")))fields.insert("composite");}
    if (!value.isObject() || !exactKeys(object, fields)) return false;
    if(object.contains("shelving")){AlarmShelving item;if(!decodeAlarmShelving(object["shelving"],&item))return false;out->shelving=item;}
    for (const QString &key : {QStringLiteral("synchronized"), QStringLiteral("active"),
                              QStringLiteral("acknowledged"), QStringLiteral("indeterminate")})
        if (!object[key].isBool()) return false;
    for (const QString &key : {QStringLiteral("occurrenceId"), QStringLiteral("acknowledgedBy"),
                              QStringLiteral("acknowledgementId")})
        if (!object[key].isString() || (!object[key].toString().isEmpty()
            && !id(object[key].toString()))) return false;
    if (!unsigned64(object["rowVersion"], &out->rowVersion) || out->rowVersion == 0
        || out->rowVersion == std::numeric_limits<quint64>::max()
        || !unsigned64(object["lastSequence"], &out->lastSequence)
        || out->lastSequence == std::numeric_limits<quint64>::max()
        || !readIdentity(object["identity"], &out->identity)
        || out->identity.projectId != rule.projectId
        || out->identity.nodeId != rule.nodeId
        || out->identity.configRevision != rule.configRevision
        || (connectionAlarm(rule) ? !object["lastPoint"].isNull()
            : !object["lastPoint"].isString() && !((coverage||(observationMono(rule)&&object["observationEvidence"].toObject()["schemaVersion"]==QJsonValue(2))) && object["lastPoint"].isNull()))) return false;
    if(connectionAlarm(rule)&&!observationMono(rule)){
        AlarmConnectionEvidence connection;
        if(!decodeAlarmConnectionEvidence(object["connection"],&connection) || out->identity.instanceId!=connection.runtimeId
            || !alarmConnectionMatches(rule,connection) || out->identity.streamId!=alarmConnectionStream(connection) || out->lastSequence!=alarmConnectionSequence(connection))return false;
        out->connection=connection;
    } else if(!connectionAlarm(rule) && !object["lastPoint"].isNull()) {
    const auto encoded = object["lastPoint"].toString().toLatin1();
    const auto bytes = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
    realtime::PointPartitionSnapshot image;
    if (encoded.size() > MaximumCheckpointBytes / 2 || bytes.toBase64() != encoded
        || !realtime::PointPartitionCheckpointCodec::decode(bytes, &image)
        || image.points.size() != 1 || image.sourceGenerations.size() != 1
        || image.snapshotId != QStringLiteral("alarm-state") || image.sessionEpoch != 1
        || image.sequenceExhausted || image.nextSequence != out->lastSequence + 1
        || !sameIdentity(image.identity, out->identity)) return false;
    out->lastPoint = image.points.cbegin().value();
    }
    if(rule.kind==AlarmConditionKind::CrossPoint&&!observationMono(rule)&&object.contains("composite")){
        AlarmCompositeEvidence e;if(!decodeAlarmCompositeEvidence(object["composite"],&e))return false;out->composite=std::move(e);
    }
    out->active = object["active"].toBool(); out->acknowledged = object["acknowledged"].toBool();
    out->indeterminate = object["indeterminate"].toBool(); out->synchronized = object["synchronized"].toBool();
    out->occurrenceId = object["occurrenceId"].toString();
    out->acknowledgedBy = object["acknowledgedBy"].toString();
    out->acknowledgementId = object["acknowledgementId"].toString();
    if (!object["acknowledgedTime"].isNull()) {
        realtime::UtcInstant time;
        if (!readTime(object["acknowledgedTime"], &time)) return false;
        out->acknowledgedTime = time;
    }
    if ((out->active || out->acknowledged) && out->occurrenceId.isEmpty()) return false;
    if (out->acknowledged != (!out->acknowledgedBy.isEmpty() && !out->acknowledgementId.isEmpty()
                              && out->acknowledgedTime.has_value())) return false;
    if (!out->acknowledged && (!out->acknowledgedBy.isEmpty() || !out->acknowledgementId.isEmpty()
                               || out->acknowledgedTime)) return false;
    if (coverage) {
        if (out->synchronized || !out->indeterminate || !object["pendingActive"].isNull()
            || !object["pendingSince"].isNull()) return false;
        if (object.contains("observationEvidence")) {
            if (!object["observationEvidence"].isObject()) return false;
            out->observationEvidence = object["observationEvidence"].toObject();
            if (!validateObservationMonoEvidence(rule, *out)) return false;
        }
        if (!out->lastPoint) return !out->active && !out->acknowledged && out->occurrenceId.isEmpty()
            && !out->composite && !out->observationEvidence;
        if (out->composite) return evaluateAlarmCompositeEvidence(rule, *out->composite, out->identity,
            out->lastSequence) != AlarmCondition::Invalid;
        return rule.kind != AlarmConditionKind::CrossPoint
            && evaluateAlarmCondition(rule, *out->lastPoint, out->active) != AlarmCondition::Invalid;
    }
    if(observationMono(rule)){
        if(!object["pendingSince"].isNull()||!object["observationEvidence"].isObject())return false;
        if(!object["pendingActive"].isNull()){if(!object["pendingActive"].isBool())return false;out->pendingActive=object["pendingActive"].toBool();}
        out->observationEvidence=object["observationEvidence"].toObject();return validateObservationMonoEvidence(rule,*out);
    }
    if (!object["pendingActive"].isNull()) {
        realtime::UtcInstant time;
        if (!object["pendingActive"].isBool() || !readTime(object["pendingSince"], &time)
            || object["pendingActive"].toBool() == out->active
            || before(out->connection ? out->connection->observedTime : out->lastPoint->receivedTime, time)
            || !out->synchronized || out->indeterminate) return false;
        out->pendingActive = object["pendingActive"].toBool(); out->pendingSince = time;
    } else if (!object["pendingSince"].isNull()) return false;
    if(out->connection){
        if(!out->synchronized)return out->indeterminate && !out->pendingActive;
        const auto &e=*out->connection;
        if(out->indeterminate)return !e.connected && (e.channel || !abnormalConnection(e)) && !out->pendingActive;
        if(e.connected)return !out->active && !out->pendingActive;
        if(!abnormalConnection(e))return false;
        return out->active ? !out->pendingActive : out->pendingActive && *out->pendingActive
            && out->pendingSince->seconds==e.observedTime.seconds && out->pendingSince->nanos==e.observedTime.nanos;
    }
    if(out->composite){
        realtime::PointState anchor;const auto condition=evaluateAlarmCompositeEvidence(rule,*out->composite,out->identity,out->lastSequence,&anchor);
        if(condition==AlarmCondition::Invalid||out->pendingActive||out->pendingSince
            ||pointBytes(out->identity,anchor,out->lastSequence)!=pointBytes(out->identity,*out->lastPoint,out->lastSequence))return false;
        if(!out->synchronized)return out->indeterminate;
        return out->indeterminate==(condition==AlarmCondition::Indeterminate)
            &&(out->indeterminate||out->active==(condition==AlarmCondition::Abnormal));
    }
    const auto condition = evaluateAlarmCondition(rule, *out->lastPoint, out->active);
    if (condition == AlarmCondition::Invalid) return false;
    if (rule.kind == AlarmConditionKind::HeartbeatTimeout) {
        // A snapshot cannot establish liveness; persisted pending evidence is
        // tied to the last actual input, never to a reconstructed timer.
        if (!out->synchronized) return out->indeterminate && !out->pendingActive;
        if (out->indeterminate) return !out->pendingActive;
        if (condition != AlarmCondition::Normal) return false;
        if (out->pendingActive) return *out->pendingActive && !out->active
            && out->pendingSince->seconds == out->lastPoint->receivedTime.seconds
            && out->pendingSince->nanos == out->lastPoint->receivedTime.nanos;
        return out->active;
    }
    if (out->synchronized) {
        if (out->indeterminate != (condition == AlarmCondition::Indeterminate)) return false;
        if (!out->indeterminate) {
            const bool desired = condition == AlarmCondition::Abnormal;
            if (out->pendingActive) {
                const quint64 delay = desired ? rule.activationDelayMillis : rule.recoveryDelayMillis;
                if (*out->pendingActive != desired || delay == 0
                    || elapsed(*out->pendingSince, out->lastPoint->receivedTime, delay)) return false;
            } else if (desired != out->active) return false;
        }
    } else if (!out->indeterminate || out->pendingActive) return false;
    return true;
}
} // namespace

AlarmStateMachine::AlarmStateMachine(AlarmRule rule) : m_rule(std::move(rule)) {}

PreparedAlarmChange AlarmStateMachine::candidate() const
{
    PreparedAlarmChange result;
    if (!validateAlarmRule(m_rule) || m_state.rowVersion >= std::numeric_limits<quint64>::max() - 1)
        return result;
    result.decision = AlarmDecision::Prepared; result.expectedRowVersion = m_state.rowVersion;
    result.state = m_state; ++result.state.rowVersion;
    return result;
}
PreparedAlarmChange AlarmStateMachine::finish(PreparedAlarmChange result) const
{
    if (result.decision == AlarmDecision::Prepared || result.decision == AlarmDecision::ResyncRequired) {
        result.m_owner = this; result.m_seal = seal(result, m_rule);
    }
    return result;
}
bool AlarmStateMachine::inputMatches(const AlarmInput &input) const
{
    const auto &identity = input.identity;
    return identity.projectId == m_rule.projectId && identity.nodeId == m_rule.nodeId
        && identity.configRevision == m_rule.configRevision
        && id(identity.nodeId) && id(identity.instanceId) && id(identity.streamId)
        && id(input.inputId) && input.sequence != std::numeric_limits<quint64>::max()
        && evaluateAlarmCondition(m_rule, input.point, m_state.active) != AlarmCondition::Invalid;
}
PreparedAlarmChange AlarmStateMachine::prepareCalculated(const QJsonObject &e,realtime::UtcInstant processed,bool boundary) const {
    auto result=candidate();if(result.decision!=AlarmDecision::Prepared)return result;
    history::HistorySample sample;if(!m_rule.calculation||!validTime(processed)||!calculatedAlarmEvidence(m_rule,e,&sample)||before(processed,sample.point.receivedTime)){result.decision=AlarmDecision::Invalid;return result;}
    if(m_state.calculationEvidence){const auto &old=*m_state.calculationEvidence;
        if(old["executionId"]==e["executionId"]){if(sample.sequence<=m_state.lastSequence&&!(boundary&&!m_state.synchronized&&sample.sequence==m_state.lastSequence&&old==e)){result.decision=sample.sequence==m_state.lastSequence&&old!=e?AlarmDecision::Conflict:AlarmDecision::DuplicateOrOld;return result;}
            if(m_state.lastPoint&&before(sample.point.receivedTime,m_state.lastPoint->receivedTime)){result.decision=AlarmDecision::Conflict;return result;}
            if(!boundary&&m_state.synchronized&&sample.sequence!=m_state.lastSequence+1){result.state.synchronized=false;result.state.indeterminate=true;clearPending(&result.state);result.decision=AlarmDecision::ResyncRequired;return finish(std::move(result));}}
        else if(!boundary){result.decision=AlarmDecision::ContextMismatch;return result;}
    }
    if(!boundary&&(!m_state.synchronized||!m_state.calculationEvidence)){result.decision=AlarmDecision::NotSynchronized;return result;}
    auto &state=result.state;state.identity=sample.identity;state.lastPoint=sample.point;state.lastSequence=sample.sequence;state.calculationEvidence=e;clearPending(&state);
    const auto condition=e["value"].isNull()?AlarmCondition::Indeterminate:evaluateAlarmCondition(m_rule,sample.point,state.active);
    if(condition==AlarmCondition::Invalid||condition==AlarmCondition::Indeterminate){state.synchronized=false;state.indeterminate=true;return finish(std::move(result));}
    state.synchronized=true;state.indeterminate=false;const bool desired=condition==AlarmCondition::Abnormal;
    const auto stable=[&](QStringView kind,QStringView occurrence={}){return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(QJsonObject{{"rule",QString::fromLatin1(alarmRuleFingerprint(m_rule))},{"executionId",e["executionId"]},{"sequence",e["sequence"]},{"kind",kind.toString()},{"occurrence",occurrence.toString()}}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());};
    if(desired!=state.active){state.active=desired;if(desired){state.occurrenceId=stable(boundary?u"calculated-boundary":u"calculated-occurrence");state.acknowledged=false;state.acknowledgedBy.clear();state.acknowledgementId.clear();state.acknowledgedTime.reset();}
        if(!boundary){AlarmTransition transition;transition.projectId=m_rule.projectId;transition.configRevision=m_rule.configRevision;transition.ruleId=m_rule.ruleId;transition.ruleVersion=m_rule.ruleVersion;transition.pointId=m_rule.pointId;transition.kind=desired?AlarmTransitionKind::Activated:AlarmTransitionKind::Recovered;transition.inputId=QStringLiteral("calculated-live");transition.sequence=sample.sequence;transition.identity=sample.identity;transition.point=sample.point;transition.processedTime=processed;transition.occurrenceId=state.occurrenceId;transition.transitionId=stable(desired?u"calculated-activated":u"calculated-recovered",state.occurrenceId);transition.calculationEvidence=e;result.transition=std::move(transition);}}
    return finish(std::move(result));
}
PreparedAlarmChange AlarmStateMachine::prepareComposite(const AlarmCompositeEvidence &e,
    const realtime::PointPartitionIdentity &identity,quint64 sequence,realtime::UtcInstant processed,bool boundary,bool timed) const
{
    auto result=candidate();if(result.decision!=AlarmDecision::Prepared)return result;
    realtime::PointState anchor;realtime::UtcInstant received;
    const auto condition=evaluateAlarmCompositeEvidence(m_rule,e,identity,sequence,&anchor,&received);
    if(condition==AlarmCondition::Invalid||!validTime(processed)||sequence==std::numeric_limits<quint64>::max()
        ||(!boundary&&before(processed,received))){result.decision=AlarmDecision::Invalid;return result;}
    if(!boundary){
        if(!m_state.synchronized||!m_state.composite){result.decision=AlarmDecision::NotSynchronized;return result;}
        if(!sameIdentity(identity,m_state.identity)){result.decision=AlarmDecision::ContextMismatch;return result;}
        if(sequence<m_state.lastSequence||(sequence==m_state.lastSequence&&(!timed||encodeAlarmCompositeEvidence(e)==encodeAlarmCompositeEvidence(*m_state.composite)))){
            result.decision=AlarmDecision::DuplicateOrOld;return result;
        }
        for(qsizetype i=0;i<e.operands.size();++i){
            AlarmState old,next;
            if(alarmRuleFingerprint(e.operands[i].rule)!=alarmRuleFingerprint(m_state.composite->operands[i].rule)
                ||!decodeCheckpoint(e.operands[i].rule,e.operands[i].checkpoint,&next)
                ||!decodeCheckpoint(m_state.composite->operands[i].rule,m_state.composite->operands[i].checkpoint,&old)
                ||!old.lastPoint||!next.lastPoint||next.lastSequence<old.lastSequence
                ||next.lastPoint->sourceGeneration!=old.lastPoint->sourceGeneration
                ||before(next.lastPoint->receivedTime,old.lastPoint->receivedTime)){
                result.decision=AlarmDecision::ContextMismatch;return result;
            }
        }
    }
    auto &state=result.state;state.coverageEvidence.reset();state.identity=identity;state.lastSequence=sequence;state.lastPoint=anchor;state.composite=e;
    state.synchronized=true;state.indeterminate=condition==AlarmCondition::Indeterminate;clearPending(&state);
    if(!state.indeterminate){
        const bool desired=condition==AlarmCondition::Abnormal;
        if(desired!=state.active){
            state.active=desired;
            const auto proof=QJsonDocument(encodeAlarmCompositeEvidence(e)).toJson(QJsonDocument::Compact);
            if(desired){state.occurrenceId=QString::fromLatin1(QCryptographicHash::hash(alarmRuleFingerprint(m_rule)+proof,QCryptographicHash::Sha256).toHex());
                state.acknowledged=false;state.acknowledgedBy.clear();state.acknowledgementId.clear();state.acknowledgedTime.reset();}
            if(!boundary){
                const AlarmInput input{identity,sequence,timed?QStringLiteral("cross-point-elapsed"):QStringLiteral("cross-point-live"),AlarmInputOrigin::Live,anchor};
                result.transition=transitionOf(m_rule,input,state.occurrenceId,desired?AlarmTransitionKind::Activated:AlarmTransitionKind::Recovered,processed);
                result.transition->composite=e;
                result.transition->transitionId=QString::fromLatin1(QCryptographicHash::hash(alarmRuleFingerprint(m_rule)+proof+QByteArray::number(int(result.transition->kind))+state.occurrenceId.toUtf8(),QCryptographicHash::Sha256).toHex());
            }
        }
    }
    return finish(std::move(result));
}
PreparedAlarmChange AlarmStateMachine::prepareConnection(const AlarmConnectionEvidence &e,realtime::UtcInstant processed) const {
    auto result=candidate();
    if(result.decision!=AlarmDecision::Prepared)return result;
    if(!alarmConnectionMatches(m_rule,e) || !validTime(processed)
        || before(processed,e.observedTime)){result.decision=AlarmDecision::Invalid;return result;}
    const auto old=m_state.connection;
    if(e.channel){
        const auto &c=*e.channel;
        if(old && old->runtimeId==e.runtimeId && e.sessionEpoch<old->sessionEpoch){result.decision=AlarmDecision::DuplicateOrOld;return result;}
        const bool sameSession=old && old->channel && old->runtimeId==e.runtimeId && old->sessionEpoch==e.sessionEpoch
            && (*old->channel)["instanceId"]==c["instanceId"];
        const auto generation=c["channel"].toObject()["generation"].toString().toULongLong();
        if(sameSession && (alarmConnectionSequence(e)<=alarmConnectionSequence(*old)
            || (generation && generation<(*old->channel)["channel"].toObject()["generation"].toString().toULongLong()))) {
            result.decision=AlarmDecision::DuplicateOrOld;return result;
        }
        const bool sameGeneration=sameSession && generation && generation==(*old->channel)["channel"].toObject()["generation"].toString().toULongLong();
        const bool armed=sameGeneration && m_state.synchronized && !m_state.indeterminate
            && (old->connected || abnormalConnection(*old));
        auto &state=result.state;state.connection=e;state.lastPoint.reset();state.lastSequence=alarmConnectionSequence(e);
        state.identity={m_rule.projectId,m_rule.nodeId,e.runtimeId,m_rule.configRevision,alarmConnectionStream(e)};
        state.synchronized=true;clearPending(&state);
        state.indeterminate=!e.connected && (!abnormalConnection(e) || !armed);
        if(e.connected){
            if(state.active){state.active=false;result.transition=connectionTransition(m_rule,state,AlarmTransitionKind::Recovered,processed,"channel-connection");}
        }else if(!state.indeterminate){
            if(old && abnormalConnection(*old))state.connection->observedTime=old->observedTime;
            if(!state.active){state.pendingActive=true;state.pendingSince=state.connection->observedTime;}
        }
        return finish(std::move(result));
    }
    if(e.connected){
        if(old && old->runtimeId==e.runtimeId && e.sessionEpoch<=old->sessionEpoch){result.decision=AlarmDecision::DuplicateOrOld;return result;}
    }else if(!old || !m_state.synchronized || old->runtimeId!=e.runtimeId || old->sessionEpoch!=e.sessionEpoch || !old->connected){
        result.decision=AlarmDecision::DuplicateOrOld;return result;
    }
    auto &state=result.state;state.connection=e;state.lastPoint.reset();state.lastSequence=e.sessionEpoch;
    state.identity={m_rule.projectId,m_rule.nodeId,e.runtimeId,m_rule.configRevision,QStringLiteral("node-connection")};
    state.synchronized=true;state.indeterminate=!e.connected&&!abnormalConnection(e);clearPending(&state);
    if(e.connected){
        if(state.active){state.active=false;result.transition=connectionTransition(m_rule,state,AlarmTransitionKind::Recovered,processed,"node-connection");}
    }else if(!state.indeterminate && !state.active){state.pendingActive=true;state.pendingSince=e.observedTime;}
    return finish(std::move(result));
}
PreparedAlarmChange AlarmStateMachine::prepareBoundary(const AlarmInput &input) const
{
    auto result = candidate();
    if (result.decision != AlarmDecision::Prepared) return result;
    if (input.origin == AlarmInputOrigin::Replay) { result.decision = AlarmDecision::ReplayRejected; return result; }
    if (input.identity.projectId != m_rule.projectId || input.identity.nodeId != m_rule.nodeId
        || input.identity.configRevision != m_rule.configRevision
        || input.point.pointId != m_rule.pointId || input.point.bindingId != m_rule.bindingId
        || input.point.channelId != m_rule.channelId) {
        result.decision = AlarmDecision::ContextMismatch; return result;
    }
    if (input.origin != AlarmInputOrigin::Live || !inputMatches(input)) {
        result.decision = AlarmDecision::Invalid; return result;
    }
    if (m_state.lastPoint && sameIdentity(input.identity, m_state.identity)
        && (input.sequence < m_state.lastSequence
            || input.point.sourceGeneration < m_state.lastPoint->sourceGeneration
            || before(input.point.receivedTime, m_state.lastPoint->receivedTime))) {
        result.decision = AlarmDecision::Conflict; return result;
    }
    auto &state = result.state;
    state.coverageEvidence.reset();
    state.identity = input.identity; state.lastSequence = input.sequence; state.lastPoint = input.point;
    clearPending(&state);
    const auto condition = evaluateAlarmCondition(m_rule, input.point, state.active);
    state.indeterminate = condition == AlarmCondition::Indeterminate;
    // A verified full boundary establishes stream continuity even when its
    // point quality cannot decide a value alarm. Later good observations must
    // be able to resume evaluation without a needless reconnect loop.
    state.synchronized = true;
    if (m_rule.kind == AlarmConditionKind::HeartbeatTimeout) {
        state.indeterminate = true;
        return finish(std::move(result));
    }
    if (!state.indeterminate) {
        const bool abnormal = condition == AlarmCondition::Abnormal;
        if (!abnormal && state.active) {
            if (m_rule.recoveryDelayMillis == 0) state.active = false;
            else { state.pendingActive = false; state.pendingSince = input.point.receivedTime; }
        }
        else if (abnormal && !state.active) {
            if (m_rule.activationDelayMillis == 0) {
                state.active = true; beginOccurrence(&state, m_rule, input, u"boundary");
            } else {
                state.pendingActive = true; state.pendingSince = input.point.receivedTime;
            }
        }
    }
    return finish(std::move(result));
}
PreparedAlarmChange AlarmStateMachine::prepareLive(const AlarmInput &input,
                                                   realtime::UtcInstant processedTime) const
{
    auto result = candidate();
    if (result.decision != AlarmDecision::Prepared) return result;
    if (input.origin == AlarmInputOrigin::Replay) { result.decision = AlarmDecision::ReplayRejected; return result; }
    if (input.identity.projectId != m_rule.projectId || input.identity.nodeId != m_rule.nodeId
        || input.identity.configRevision != m_rule.configRevision
        || input.point.pointId != m_rule.pointId || input.point.bindingId != m_rule.bindingId
        || input.point.channelId != m_rule.channelId) {
        result.decision = AlarmDecision::ContextMismatch; return result;
    }
    if (input.origin != AlarmInputOrigin::Live || !validTime(processedTime)
        || !inputMatches(input)) { result.decision = AlarmDecision::Invalid; return result; }
    if (!m_state.synchronized || !m_state.lastPoint) { result.decision = AlarmDecision::NotSynchronized; return result; }
    if (!sameIdentity(input.identity, m_state.identity)) { result.decision = AlarmDecision::ContextMismatch; return result; }
    if (input.sequence <= m_state.lastSequence) { result.decision = AlarmDecision::DuplicateOrOld; return result; }
    if (input.point.sourceGeneration != m_state.lastPoint->sourceGeneration
        || before(input.point.receivedTime, m_state.lastPoint->receivedTime)) {
        result = prepareStale(); result.decision = AlarmDecision::ResyncRequired;
        return finish(std::move(result));
    }
    auto &state = result.state;
    state.lastSequence = input.sequence; state.lastPoint = input.point;
    const auto condition = evaluateAlarmCondition(m_rule, input.point, state.active);
    state.indeterminate = condition == AlarmCondition::Indeterminate;
    if (state.indeterminate) { clearPending(&state); return finish(std::move(result)); }
    if (m_rule.kind == AlarmConditionKind::HeartbeatTimeout) {
        if (state.active) {
            state.active = false;
            result.transition = transitionOf(m_rule, input, state.occurrenceId,
                AlarmTransitionKind::Recovered, processedTime);
        }
        state.pendingActive = true; state.pendingSince = input.point.receivedTime;
        return finish(std::move(result));
    }
    const bool desired = condition == AlarmCondition::Abnormal;
    if (desired == state.active) { clearPending(&state); return finish(std::move(result)); }
    if (!state.pendingActive || *state.pendingActive != desired) {
        state.pendingActive = desired; state.pendingSince = input.point.receivedTime;
    }
    const quint64 delay = desired ? m_rule.activationDelayMillis : m_rule.recoveryDelayMillis;
    if (elapsed(*state.pendingSince, input.point.receivedTime, delay)) {
        state.active = desired; clearPending(&state);
        if (desired) beginOccurrence(&state, m_rule, input, u"occurrence");
        result.transition = transitionOf(m_rule, input, state.occurrenceId,
            desired ? AlarmTransitionKind::Activated : AlarmTransitionKind::Recovered, processedTime);
    }
    return finish(std::move(result));
}
PreparedAlarmChange AlarmStateMachine::prepareElapsed(quint64 expectedRowVersion,
    quint64 elapsedMillis, realtime::UtcInstant processedTime) const
{
    auto result = candidate();
    if (result.decision != AlarmDecision::Prepared) return result;
    if (!validTime(processedTime)) { result.decision = AlarmDecision::Invalid; return result; }
    if (expectedRowVersion != m_state.rowVersion) { result.decision = AlarmDecision::Conflict; return result; }
    if(connectionAlarm(m_rule)){
        if(!m_state.synchronized || m_state.indeterminate || !m_state.connection){result.decision=AlarmDecision::NotSynchronized;return result;}
        if(!m_state.pendingActive || !*m_state.pendingActive || !m_state.pendingSince || m_state.active){result.decision=AlarmDecision::DuplicateOrOld;return result;}
        if(!abnormalConnection(*m_state.connection) || elapsedMillis<m_rule.activationDelayMillis
            || !elapsed(*m_state.pendingSince,processedTime,m_rule.activationDelayMillis)){result.decision=AlarmDecision::DuplicateOrOld;return result;}
        auto &state=result.state;state.active=true;state.acknowledged=false;state.acknowledgedBy.clear();state.acknowledgementId.clear();state.acknowledgedTime.reset();clearPending(&state);
        state.occurrenceId=QString::fromLatin1(QCryptographicHash::hash(alarmRuleFingerprint(m_rule)+QJsonDocument(encodeAlarmConnectionEvidence(*state.connection)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
        result.transition=connectionTransition(m_rule,state,AlarmTransitionKind::Activated,processedTime,state.connection->channel?"channel-connection-delay":"node-connection-delay");
        return finish(std::move(result));
    }
    if (!m_state.synchronized || m_state.indeterminate || !m_state.lastPoint) {
        result.decision = AlarmDecision::NotSynchronized; return result;
    }
    if (!m_state.pendingActive || !m_state.pendingSince) {
        result.decision = AlarmDecision::DuplicateOrOld; return result;
    }
    const bool desired = *m_state.pendingActive;
    const auto condition = evaluateAlarmCondition(m_rule, *m_state.lastPoint, m_state.active);
    if (condition != (m_rule.kind == AlarmConditionKind::HeartbeatTimeout ? AlarmCondition::Normal : desired ? AlarmCondition::Abnormal : AlarmCondition::Normal)
        || desired == m_state.active || before(processedTime, m_state.lastPoint->receivedTime)) {
        result.decision = AlarmDecision::Invalid; return result;
    }
    const quint64 delay = desired ? m_rule.activationDelayMillis : m_rule.recoveryDelayMillis;
    // Both clocks must agree: wall-clock jumps alone never complete a delay.
    if (elapsedMillis < delay || !elapsed(*m_state.pendingSince, processedTime, delay)) {
        result.decision = AlarmDecision::DuplicateOrOld; return result;
    }
    auto &state = result.state;
    const AlarmInput input{state.identity, state.lastSequence, m_rule.kind == AlarmConditionKind::HeartbeatTimeout
        ? QStringLiteral("alarm-heartbeat-timeout") : QStringLiteral("alarm-delay"),
                          AlarmInputOrigin::Live, *state.lastPoint};
    state.active = desired; clearPending(&state);
    if (desired) beginOccurrence(&state, m_rule, input, u"elapsed-occurrence");
    result.transition = transitionOf(m_rule, input, state.occurrenceId,
        desired ? AlarmTransitionKind::Activated : AlarmTransitionKind::Recovered, processedTime);
    return finish(std::move(result));
}
PreparedAlarmChange AlarmStateMachine::prepareAcknowledgement(const AlarmAcknowledgement &ack) const
{
    if(m_rule.calculation){auto result=candidate();if(result.decision!=AlarmDecision::Prepared)return result;
        if(!m_state.calculationEvidence||!m_state.synchronized||m_state.indeterminate||m_state.occurrenceId.isEmpty()||ack.occurrenceId!=m_state.occurrenceId||!id(ack.operatorId)||!id(ack.acknowledgementId)||!validTime(ack.time)||m_state.acknowledged){result.decision=AlarmDecision::Invalid;return result;}
        auto &state=result.state;state.acknowledged=true;state.acknowledgedBy=ack.operatorId;state.acknowledgementId=ack.acknowledgementId;state.acknowledgedTime=ack.time;
        AlarmTransition t;t.projectId=m_rule.projectId;t.configRevision=m_rule.configRevision;t.ruleId=m_rule.ruleId;t.ruleVersion=m_rule.ruleVersion;t.pointId=m_rule.pointId;t.kind=AlarmTransitionKind::Acknowledged;t.inputId=ack.acknowledgementId;t.operatorId=ack.operatorId;t.sequence=state.lastSequence;t.identity=state.identity;t.point=*state.lastPoint;t.processedTime=ack.time;t.occurrenceId=state.occurrenceId;t.auditContext=ack.auditContext;t.calculationEvidence=state.calculationEvidence;
        t.transitionId=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(QJsonObject{{"rule",QString::fromLatin1(alarmRuleFingerprint(m_rule))},{"occurrence",state.occurrenceId},{"acknowledgementId",ack.acknowledgementId}}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());result.transition=std::move(t);return finish(std::move(result));}

    auto result = candidate();
    if (result.decision != AlarmDecision::Prepared) return result;
    if (!id(ack.occurrenceId) || !id(ack.operatorId) || !id(ack.acknowledgementId)
        || !validTime(ack.time) || (!m_state.lastPoint && !m_state.connection && !m_state.observationEvidence)) { result.decision = AlarmDecision::Invalid; return result; }
    if (ack.occurrenceId != m_state.occurrenceId) { result.decision = AlarmDecision::Conflict; return result; }
    if (m_state.acknowledged) {
        result.decision = ack.acknowledgementId == m_state.acknowledgementId
            && ack.operatorId == m_state.acknowledgedBy ? AlarmDecision::DuplicateOrOld : AlarmDecision::Conflict;
        return result;
    }
    auto &state = result.state;
    state.acknowledged = true; state.acknowledgedBy = ack.operatorId;
    state.acknowledgementId = ack.acknowledgementId; state.acknowledgedTime = ack.time;
    if(state.observationEvidence){AlarmTransition t;t.projectId=m_rule.projectId;t.configRevision=m_rule.configRevision;t.ruleId=m_rule.ruleId;t.ruleVersion=m_rule.ruleVersion;t.pointId=m_rule.pointId;t.kind=AlarmTransitionKind::Acknowledged;t.inputId=ack.acknowledgementId;t.sequence=state.lastSequence;t.identity=state.identity;if(state.lastPoint)t.point=*state.lastPoint;t.processedTime=ack.time;t.occurrenceId=state.occurrenceId;t.observationEvidence=state.observationEvidence;result.transition=std::move(t);}
    else if(state.connection) result.transition=connectionTransition(m_rule,state,AlarmTransitionKind::Acknowledged,ack.time,ack.acknowledgementId);
    else {const AlarmInput input{state.identity,state.lastSequence,ack.acknowledgementId,AlarmInputOrigin::Live,*state.lastPoint};
        result.transition=transitionOf(m_rule,input,state.occurrenceId,AlarmTransitionKind::Acknowledged,ack.time);}
    result.transition->composite=state.composite;
    result.transition->operatorId = ack.operatorId;
    result.transition->auditContext = ack.auditContext;
    // The acknowledgement identity must survive an intervening point update
    // or reconnection while the same command is retried for this occurrence.
    const QJsonObject ackIdentity{{"rule", QString::fromLatin1(alarmRuleFingerprint(m_rule))},
        {"occurrenceId", ack.occurrenceId}, {"acknowledgementId", ack.acknowledgementId},
        {"operatorId", ack.operatorId}, {"kind", QStringLiteral("acknowledged")}};
    result.transition->transitionId = QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(ackIdentity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
    return finish(std::move(result));
}
bool validateAlarmShelving(const AlarmShelving &value)
{
    if(!id(value.occurrenceId)||!id(value.operationId)||!id(value.operatorId)||value.reason.trimmed().isEmpty()
        ||value.reason.size()>512||!validTime(value.time)||!validTime(value.until)||before(value.until,value.time)
        ||value.until.nanos!=value.time.nanos||quint64(value.until.seconds)-quint64(value.time.seconds)>86400)return false;
    for(auto c:value.reason)if(c.unicode()<32 && c!=QChar('\n')&&c!=QChar('\r')&&c!=QChar('\t'))return false;
    return true;
}
QJsonObject encodeAlarmShelving(const AlarmShelving &value)
{
    if(!validateAlarmShelving(value))return {};
    QJsonObject object{{"occurrenceId",value.occurrenceId},{"operationId",value.operationId},{"operatorId",value.operatorId},
        {"reason",value.reason},{"time",instant(value.time)},{"until",instant(value.until)}};
    if(value.ruleScope)object["scope"]="rule";
    return object;
}
bool decodeAlarmShelving(const QJsonValue &value,AlarmShelving *out)
{
    if(!out||!value.isObject())return false;const auto object=value.toObject();
    auto legacy=object;legacy.remove("scope");
    if(!exactKeys(legacy,{"occurrenceId","operationId","operatorId","reason","time","until"}) || (object.contains("scope")&&object["scope"]!="rule"))return false;
    for(auto key:{"occurrenceId","operationId","operatorId","reason"})if(!object[key].isString())return false;
    AlarmShelving result;result.ruleScope=object.contains("scope");result.occurrenceId=object["occurrenceId"].toString();result.operationId=object["operationId"].toString();
    result.operatorId=object["operatorId"].toString();result.reason=object["reason"].toString();
    if(!readTime(object["time"],&result.time)||!readTime(object["until"],&result.until)||!validateAlarmShelving(result))return false;
    *out=result;return true;
}
bool alarmShelvingActive(const AlarmShelving &value,QStringView occurrence,realtime::UtcInstant now)
{return validateAlarmShelving(value)&&(value.ruleScope||value.occurrenceId==occurrence)&&(value.ruleScope||!before(now,value.time))&&before(now,value.until);}

PreparedAlarmChange AlarmStateMachine::prepareShelving(const AlarmShelving &operation) const
{
    if(m_rule.calculation)return {};
    auto result=candidate();if(result.decision!=AlarmDecision::Prepared)return result;
    if(!validateAlarmShelving(operation) || (!m_state.lastPoint && !m_state.connection && !m_state.observationEvidence)){result.decision=AlarmDecision::Invalid;return result;}
    if(operation.occurrenceId!=(operation.ruleScope?m_rule.ruleId:m_state.occurrenceId)){result.decision=AlarmDecision::Conflict;return result;}
    if(m_state.shelving && operation.operationId==m_state.shelving->operationId){
        const auto &old=*m_state.shelving;
        // A retry uses a fresh server clock but cannot change operator, reason or duration.
        const bool same=operation.ruleScope==old.ruleScope && operation.occurrenceId==old.occurrenceId && operation.operatorId==old.operatorId && operation.reason==old.reason
            && operation.until.seconds-operation.time.seconds==old.until.seconds-old.time.seconds;
        result.decision=same?AlarmDecision::DuplicateOrOld:AlarmDecision::Conflict;return result;
    }
    if(before(operation.time,operation.until) && ((!operation.ruleScope && !m_state.active) || !m_state.synchronized || m_state.indeterminate)){
        result.decision=AlarmDecision::NotSynchronized;return result;
    }
    result.state.shelving=operation;return finish(std::move(result));
}

PreparedAlarmChange AlarmStateMachine::prepareUnavailable(const QJsonObject &evidence) const
{
    auto result = candidate();
    if (result.decision != AlarmDecision::Prepared) return result;
    if (!validateAlarmCoverageEvidence(m_rule, evidence)) { result.decision = AlarmDecision::Invalid; return result; }
    if (m_state.coverageEvidence && *m_state.coverageEvidence == evidence) {
        result.decision = AlarmDecision::DuplicateOrOld; return result;
    }
    const auto sequence = evidence["sequence"].toString().toULongLong();
    if (m_state.coverageEvidence && (*m_state.coverageEvidence)["identity"] == evidence["identity"]
        && (evidence["sessionEpoch"].toString().toULongLong() < (*m_state.coverageEvidence)["sessionEpoch"].toString().toULongLong()
            || sequence <= (*m_state.coverageEvidence)["sequence"].toString().toULongLong())) {
        result.decision = AlarmDecision::Conflict; return result;
    }
    if (m_state.lastPoint && identityJson(m_state.identity) == evidence["identity"].toObject()
        && sequence < m_state.lastSequence) { result.decision = AlarmDecision::Conflict; return result; }
    if (!m_state.lastPoint) {
        if (!readIdentity(evidence["identity"], &result.state.identity)
            || !unsigned64(evidence["sequence"], &result.state.lastSequence)) {
            result.decision = AlarmDecision::Invalid; return result;
        }
    }
    result.state.coverageEvidence = evidence;
    result.state.synchronized = false; result.state.indeterminate = true;
    clearPending(&result.state); staleObservationMonoEvidence(result.state);
    return finish(std::move(result));
}
PreparedAlarmChange AlarmStateMachine::prepareStale() const
{
    auto result = candidate();
    if (result.decision != AlarmDecision::Prepared) return result;
    result.state.synchronized = false; result.state.indeterminate = true;
    clearPending(&result.state);
    staleObservationMonoEvidence(result.state);
    return finish(std::move(result));
}
bool AlarmStateMachine::commit(const PreparedAlarmChange &prepared)
{
    if ((prepared.decision != AlarmDecision::Prepared && prepared.decision != AlarmDecision::ResyncRequired)
        || prepared.m_owner != this || prepared.m_seal.isEmpty()
        || prepared.expectedRowVersion != m_state.rowVersion
        || prepared.state.rowVersion != m_state.rowVersion + 1
        || prepared.m_seal != seal(prepared, m_rule)) return false;
    m_state = prepared.state; return true;
}
QByteArray AlarmStateMachine::checkpoint() const
{
    if (!validateAlarmRule(m_rule) || (m_state.coverageEvidence ? !validateAlarmCoverageEvidence(m_rule, *m_state.coverageEvidence) : observationMono(m_rule)?!validateObservationMonoEvidence(m_rule,m_state):m_rule.calculation?!m_state.calculationEvidence:(!m_state.connection && (!m_state.lastPoint
        || pointBytes(m_state.identity, *m_state.lastPoint, m_state.lastSequence).isEmpty())))) return {};
    const QJsonObject object{{"schemaVersion", m_state.coverageEvidence ? 8 : m_state.observationEvidence ? (m_state.observationEvidence->value("schemaVersion")==QJsonValue(2)?9:7) : m_state.calculationEvidence ? 6 : m_state.composite ? 5 : m_state.connection ? 4 : m_state.shelving ? (m_state.shelving->ruleScope ? 3 : 2) : 1},
        {"ruleFingerprint", QString::fromLatin1(alarmRuleFingerprint(m_rule))}, {"state", stateJson(m_state)}};
    const auto body = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (body.size() > MaximumCheckpointBytes - 40) return {};
    return QByteArray(CheckpointMagic, 8) + QCryptographicHash::hash(body, QCryptographicHash::Sha256) + body;
}
QByteArray AlarmStateMachine::checkpoint(const PreparedAlarmChange &prepared) const
{
    if ((prepared.decision != AlarmDecision::Prepared && prepared.decision != AlarmDecision::ResyncRequired)
        || prepared.m_owner != this || prepared.expectedRowVersion != m_state.rowVersion
        || prepared.state.rowVersion != m_state.rowVersion + 1
        || prepared.m_seal != seal(prepared, m_rule) || (!prepared.state.lastPoint && !prepared.state.connection && !prepared.state.observationEvidence && !prepared.state.coverageEvidence)) return {};
    const QJsonObject object{{"schemaVersion", prepared.state.coverageEvidence ? 8 : prepared.state.observationEvidence ? (prepared.state.observationEvidence->value("schemaVersion")==QJsonValue(2)?9:7) : prepared.state.calculationEvidence ? 6 : prepared.state.composite ? 5 : prepared.state.connection ? 4 : prepared.state.shelving ? (prepared.state.shelving->ruleScope ? 3 : 2) : 1},
        {"ruleFingerprint", QString::fromLatin1(alarmRuleFingerprint(m_rule))}, {"state", stateJson(prepared.state)}};
    const auto body = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (body.size() > MaximumCheckpointBytes - 40) return {};
    return QByteArray(CheckpointMagic, 8) + QCryptographicHash::hash(body, QCryptographicHash::Sha256) + body;
}
bool AlarmStateMachine::decodeCheckpoint(const AlarmRule &rule, const QByteArray &bytes, AlarmState *out)
{
    if (!out || !validateAlarmRule(rule) || bytes.size() <= 40
        || bytes.size() > MaximumCheckpointBytes || bytes.first(8) != QByteArray(CheckpointMagic, 8)) return false;
    const auto body = bytes.mid(40);
    if (bytes.mid(8, 32) != QCryptographicHash::hash(body, QCryptographicHash::Sha256)) return false;
    const auto document = QJsonDocument::fromJson(body);
    const auto object = document.object();
    if (!document.isObject() || QJsonDocument(object).toJson(QJsonDocument::Compact) != body
        || !exactKeys(object, {"schemaVersion", "ruleFingerprint", "state"})
        || object["schemaVersion"] != QJsonValue(object["state"].toObject().contains("coverageEvidence")?8:observationMono(rule)?(object["state"].toObject()["observationEvidence"].toObject()["schemaVersion"]==QJsonValue(2)?9:7):rule.calculation?6:rule.kind==AlarmConditionKind::CrossPoint ? 5 : connectionAlarm(rule) ? 4 : object["state"].toObject().contains("shelving") ? (object["state"].toObject()["shelving"].toObject().contains("scope") ? 3 : 2) : 1)
        || object["ruleFingerprint"] != QJsonValue(QString::fromLatin1(alarmRuleFingerprint(rule)))) return false;
    AlarmState state;
    if (!(rule.calculation?readCalculatedAlarmState(rule,object["state"].toObject(),&state):readState(object["state"], rule, &state)) || (state.shelving && state.shelving->ruleScope && state.shelving->occurrenceId!=rule.ruleId)) return false;
    *out = std::move(state); return true;
}
bool AlarmStateMachine::restoreStale(const QByteArray &bytes)
{
    if (m_state.rowVersion != 0) return false;
    AlarmState state;
    if (!decodeCheckpoint(m_rule, bytes, &state)) return false;
    state.synchronized = false; state.indeterminate = true; clearPending(&state);
    staleObservationMonoEvidence(state);
    m_state = std::move(state); return true;
}
} // namespace powercommscada::alarm
