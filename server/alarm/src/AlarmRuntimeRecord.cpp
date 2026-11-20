#include "powercommscada/alarm/AlarmRuntimeRecord.h"
#include "powercommscada/alarm/CalculatedAlarmEvidence.h"
#include "powercommscada/alarm/ObservationMonoEvidence.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

#include <limits>
#include <type_traits>

namespace powercommscada::alarm {
namespace {
bool id(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
bool unsigned64(const QJsonValue &value, quint64 *out)
{
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) return false;
    bool ok = false; *out = value.toString().toULongLong(&ok); return ok;
}
bool keys(const QJsonObject &object, const QSet<QString> &expected)
{
    const auto names = object.keys();
    return QSet<QString>(names.cbegin(), names.cend()) == expected;
}
QJsonObject instant(realtime::UtcInstant time)
{
    return {{"seconds", QString::number(time.seconds)}, {"nanos", int(time.nanos)}};
}
bool readInstant(const QJsonValue &value, realtime::UtcInstant *out)
{
    const auto object = value.toObject();
    static const QRegularExpression pattern(QStringLiteral("\\A-?(0|[1-9][0-9]*)\\z"));
    if (!value.isObject() || !keys(object, {"seconds", "nanos"})
        || !object["seconds"].isString() || !pattern.match(object["seconds"].toString()).hasMatch()
        || !object["nanos"].isDouble()) return false;
    bool ok = false; out->seconds = object["seconds"].toString().toLongLong(&ok);
    const double nanos = object["nanos"].toDouble(-1);
    if (!ok || nanos < 0 || nanos >= 1000000000 || nanos != quint32(nanos)) return false;
    out->nanos = quint32(nanos); return true;
}
QJsonObject identity(const realtime::PointPartitionIdentity &value)
{
    return {{"projectId", value.projectId}, {"nodeId", value.nodeId},
        {"instanceId", value.instanceId}, {"configRevision", value.configRevision}, {"streamId", value.streamId}};
}
bool sameIdentity(const realtime::PointPartitionIdentity &a, const realtime::PointPartitionIdentity &b)
{
    return identity(a) == identity(b);
}
bool readIdentity(const QJsonValue &value, realtime::PointPartitionIdentity *out)
{
    const auto object = value.toObject();
    if (!value.isObject() || !keys(object, {"projectId", "nodeId", "instanceId", "configRevision", "streamId"})) return false;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!it.value().isString() || !id(it.value().toString())) return false;
    *out = {object["projectId"].toString(), object["nodeId"].toString(), object["instanceId"].toString(),
        object["configRevision"].toString(), object["streamId"].toString()};
    return true;
}
QByteArray pointBytes(const realtime::PointPartitionIdentity &context, const realtime::PointState &point,
                      quint64 sequence)
{
    if (sequence == std::numeric_limits<quint64>::max()) return {};
    realtime::PointPartitionSnapshot snapshot;
    snapshot.identity = context; snapshot.snapshotId = QStringLiteral("alarm-transition");
    snapshot.sessionEpoch = 1; snapshot.nextSequence = sequence + 1;
    snapshot.availability = realtime::PartitionAvailability::Stale;
    snapshot.sourceGenerations.insert(point.bindingId, point.sourceGeneration);
    snapshot.points.insert(point.pointId, point);
    QByteArray bytes;
    if (!realtime::PointPartitionCheckpointCodec::encode(snapshot, &bytes) || bytes.size() > 32 * 1024) return {};
    return bytes;
}
QJsonObject typedValue(const realtime::TypedValue &input)
{
    return std::visit([](const auto &value) -> QJsonObject {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, bool>) return {{"kind", "singlePoint"}, {"value", value}};
        else if constexpr (std::is_same_v<T, realtime::DoublePointState>) {
            const char *names[] = {"intermediate", "off", "on", "indeterminate"};
            return {{"kind", "doublePoint"}, {"value", names[int(value)]}};
        } else if constexpr (std::is_same_v<T, qint64>) return {{"kind", "int64"}, {"value", QString::number(value)}};
        else if constexpr (std::is_same_v<T, quint64>) return {{"kind", "uint64"}, {"value", QString::number(value)}};
        else if constexpr (std::is_same_v<T, double>) return {{"kind", "float64"}, {"value", value}};
        else if constexpr (std::is_same_v<T, realtime::DecimalValue>)
            return {{"kind", "decimal"}, {"coefficient", QString::number(value.coefficient)}, {"scale", value.scale}};
        else if constexpr (std::is_same_v<T, realtime::EnumerationValue>) return {{"kind", "enumeration"}, {"code", value.code}};
        else return {{"kind", "text"}, {"value", value}};
    }, input);
}
QJsonObject pointJson(const realtime::PointState &point)
{
    const char *validity[] = {"good", "suspect", "bad"};
    const char *freshness[] = {"fresh", "stale", "unknown"};
    const char *precision[] = {"second", "millisecond", "microsecond", "nanosecond", "unknown"};
    QJsonObject quality{{"validity", validity[int(point.quality.validity)]}, {"freshness", freshness[int(point.quality.freshness)]},
        {"test", point.quality.test}, {"substituted", point.quality.substituted}, {"raw", QJsonValue::Null}};
    if (point.quality.raw) quality["raw"] = QJsonObject{{"protocol", point.quality.raw->protocol},
        {"bits", QString::number(point.quality.raw->bits)}};
    QJsonValue source = QJsonValue::Null;
    if (point.sourceTime) {
        auto object = instant(point.sourceTime->instant);
        object["precision"] = precision[int(point.sourceTime->precision)];
        object["trust"] = point.sourceTime->trusted ? "trusted" : "untrusted"; source = object;
    }
    return {{"pointId", point.pointId}, {"bindingId", point.bindingId}, {"channelId", point.channelId},
        {"sourceGeneration", QString::number(point.sourceGeneration)}, {"value", typedValue(point.value)},
        {"quality", quality}, {"sourceTime", source}, {"receivedTime", instant(point.receivedTime)}};
}
QJsonObject observationEvidenceJson(const QJsonObject &evidence,bool publicView)
{
    auto result=evidence;
    if(publicView){QJsonArray operands;for(const auto &v:evidence["operands"].toArray()){auto operand=v.toObject();operand.remove("checkpointBase64");operands.append(operand);}result["operands"]=operands;}
    return result;
}
QJsonObject stateJson(const AlarmState &state, bool publicPoint)
{
    if(state.calculationEvidence)return calculatedAlarmStateJson(state);
    QJsonValue point = QJsonValue::Null;
    if (state.lastPoint) point = publicPoint ? QJsonValue(pointJson(*state.lastPoint))
        : QJsonValue(QString::fromLatin1(pointBytes(state.identity, *state.lastPoint, state.lastSequence).toBase64()));
    QJsonObject object{{"rowVersion", QString::number(state.rowVersion)}, {"synchronized", state.synchronized}, {"active", state.active},
        {"acknowledged", state.acknowledged}, {"indeterminate", state.indeterminate}, {"occurrenceId", state.occurrenceId},
        {"acknowledgedBy", state.acknowledgedBy}, {"acknowledgementId", state.acknowledgementId},
        {"acknowledgedTime", state.acknowledgedTime ? QJsonValue(instant(*state.acknowledgedTime)) : QJsonValue::Null},
        {"identity", identity(state.identity)}, {"lastSequence", QString::number(state.lastSequence)}, {"lastPoint", point},
        {"pendingActive", state.pendingActive ? QJsonValue(*state.pendingActive) : QJsonValue::Null},
        {"pendingSince", state.pendingSince ? QJsonValue(instant(*state.pendingSince)) : QJsonValue::Null}};
    if(state.shelving)object["shelving"]=encodeAlarmShelving(*state.shelving);
    if(state.composite)object["composite"]=publicPoint?publicAlarmCompositeEvidence(*state.composite):encodeAlarmCompositeEvidence(*state.composite);
    if(state.connection)object["connection"]=encodeAlarmConnectionEvidence(*state.connection);
    if(state.observationEvidence)object["observationEvidence"]=observationEvidenceJson(*state.observationEvidence,publicPoint);
    if(state.coverageEvidence)object["coverageEvidence"]=*state.coverageEvidence;
    return object;
}
QString kind(AlarmTransitionKind value)
{
    switch (value) {
    case AlarmTransitionKind::Activated: return QStringLiteral("activated");
    case AlarmTransitionKind::Recovered: return QStringLiteral("recovered");
    case AlarmTransitionKind::Acknowledged: return QStringLiteral("acknowledged");
    }
    return {};
}
QJsonObject transitionJson(const AlarmTransition &value, bool publicPoint)
{
    if(value.calculationEvidence)return calculatedAlarmTransitionJson(value);
    QJsonObject object{{"transitionId", value.transitionId}, {"occurrenceId", value.occurrenceId}, {"projectId", value.projectId},
        {"ruleId", value.ruleId}, {"ruleVersion", value.ruleVersion}, {"configRevision", value.configRevision},
        {"pointId", value.pointId}, {"kind", kind(value.kind)}, {"inputId", value.inputId}, {"operatorId", value.operatorId},
        {"sequence", QString::number(value.sequence)}, {"identity", identity(value.identity)},
        {"point", publicPoint ? QJsonValue(pointJson(value.point))
            : QJsonValue(QString::fromLatin1(pointBytes(value.identity, value.point, value.sequence).toBase64()))},
        {"processedTime", instant(value.processedTime)}};
    if(value.composite)object["composite"]=publicPoint?publicAlarmCompositeEvidence(*value.composite):encodeAlarmCompositeEvidence(*value.composite);
    if(value.connection){object["connection"]=encodeAlarmConnectionEvidence(*value.connection);object["point"]=QJsonValue::Null;}
    if(value.observationEvidence){object["observationEvidence"]=observationEvidenceJson(*value.observationEvidence,publicPoint);if(value.point.pointId.isEmpty())object["point"]=QJsonValue::Null;}
    return object;
}
bool document(QByteArrayView bytes, qsizetype maximum, QJsonObject *object)
{
    if (bytes.isEmpty() || bytes.size() > maximum) return false;
    QJsonParseError error; const auto parsed = QJsonDocument::fromJson(bytes.toByteArray(), &error);
    if (error.error != QJsonParseError::NoError || !parsed.isObject()
        || parsed.toJson(QJsonDocument::Compact) != bytes.toByteArray()) return false;
    *object = parsed.object(); return true;
}
}

bool validateAlarmRuntimeRecord(const AlarmRuntimeRecord &record)
{
    AlarmState decoded;
    return record.checkpointBytes.size() <= MaximumAlarmStateBytes
        && AlarmStateMachine::decodeCheckpoint(record.rule, record.checkpointBytes, &decoded)
        && stateJson(decoded, false) == stateJson(record.state, false);
}
bool validateAlarmTransition(const AlarmRule &rule, const AlarmTransition &value)
{
    if(observationMono(rule))return validateObservationMonoTransition(rule,value);
    if(value.observationEvidence)return false;
    if(rule.calculation){AlarmTransition checked;return value.calculationEvidence&&!value.connection&&!value.composite&&value.identity.nodeId.isEmpty()&&value.identity.instanceId.isEmpty()&&value.identity.streamId.isEmpty()&&value.point.bindingId.isEmpty()&&value.point.channelId.isEmpty()&&!value.point.sourceGeneration
        &&readCalculatedAlarmTransition(rule,calculatedAlarmTransitionJson(value),&checked);}
    if(value.calculationEvidence)return false;
    if(connectionAlarm(rule)){
        if(!validateAlarmRule(rule)||!value.connection||!alarmConnectionMatches(rule,*value.connection)
            ||!id(value.transitionId)||!id(value.occurrenceId)||!id(value.inputId)||value.projectId!=rule.projectId
            ||value.ruleId!=rule.ruleId||value.ruleVersion!=rule.ruleVersion||value.configRevision!=rule.configRevision||value.pointId!=rule.pointId
            ||value.identity.projectId!=rule.projectId||value.identity.nodeId!=rule.nodeId||value.identity.configRevision!=rule.configRevision
            ||value.identity.instanceId!=value.connection->runtimeId||value.identity.streamId!=alarmConnectionStream(*value.connection)
            ||value.sequence!=alarmConnectionSequence(*value.connection)||value.processedTime.nanos>=1000000000)return false;
        if(value.kind==AlarmTransitionKind::Acknowledged)return id(value.operatorId);
        if(!value.operatorId.isEmpty())return false;
        if(value.kind==AlarmTransitionKind::Recovered)return value.connection->connected && value.inputId==(value.connection->channel?u"channel-connection":u"node-connection");
        if(value.kind!=AlarmTransitionKind::Activated||!abnormalConnection(*value.connection)||value.inputId!=(value.connection->channel?u"channel-connection-delay":u"node-connection-delay"))return false;
        const auto start=value.connection->observedTime,end=value.processedTime;
        if(end.seconds<start.seconds||(end.seconds==start.seconds&&end.nanos<start.nanos))return false;
        const auto seconds=quint64(end.seconds)-quint64(start.seconds);
        return seconds>86401 || qint64(seconds)*1000000000LL+qint64(end.nanos)-qint64(start.nanos)>=qint64(rule.activationDelayMillis)*1000000LL;
    }
    if(value.connection)return false;
    if (!validateAlarmRule(rule) || !id(value.transitionId) || !id(value.occurrenceId) || !id(value.inputId)
        || value.projectId != rule.projectId || value.ruleId != rule.ruleId || value.ruleVersion != rule.ruleVersion
        || value.configRevision != rule.configRevision || value.pointId != rule.pointId
        || value.identity.projectId != rule.projectId || value.identity.nodeId != rule.nodeId
        || value.identity.configRevision != rule.configRevision || value.point.pointId != rule.pointId
        || value.point.bindingId != rule.bindingId || value.point.channelId != rule.channelId
        || value.processedTime.nanos >= 1000000000 || kind(value.kind).isEmpty()
        || pointBytes(value.identity, value.point, value.sequence).isEmpty()) return false;
    if(rule.kind==AlarmConditionKind::CrossPoint){
        if(!value.composite)return false;realtime::PointState anchor;realtime::UtcInstant received;
        const auto condition=evaluateAlarmCompositeEvidence(rule,*value.composite,value.identity,value.sequence,&anchor,&received);
        if(condition==AlarmCondition::Invalid||pointBytes(value.identity,anchor,value.sequence)!=pointBytes(value.identity,value.point,value.sequence))return false;
        if(value.kind==AlarmTransitionKind::Acknowledged)return id(value.operatorId);
        if(!value.operatorId.isEmpty()||(value.inputId!=u"cross-point-live"&&value.inputId!=u"cross-point-elapsed")
            ||value.processedTime.seconds<received.seconds||(value.processedTime.seconds==received.seconds&&value.processedTime.nanos<received.nanos))return false;
        return condition==(value.kind==AlarmTransitionKind::Activated?AlarmCondition::Abnormal:AlarmCondition::Normal);
    }
    if(value.composite)return false;
    if (value.kind == AlarmTransitionKind::Acknowledged) return id(value.operatorId);
    if (!value.operatorId.isEmpty()) return false;
    if (rule.kind == AlarmConditionKind::HeartbeatTimeout) {
        if (evaluateAlarmCondition(rule, value.point, false) != AlarmCondition::Normal) return false;
        if (value.kind == AlarmTransitionKind::Recovered) return value.inputId != u"alarm-heartbeat-timeout";
        const auto start = value.point.receivedTime, end = value.processedTime;
        if (value.inputId != u"alarm-heartbeat-timeout" || end.seconds < start.seconds
            || (end.seconds == start.seconds && end.nanos < start.nanos)) return false;
        const auto seconds = quint64(end.seconds) - quint64(start.seconds);
        if (seconds > 86401) return true;
        const auto nanos = qint64(seconds) * 1000000000LL + qint64(end.nanos) - qint64(start.nanos);
        return nanos >= qint64(rule.activationDelayMillis) * 1000000LL;
    }
    return evaluateAlarmCondition(rule, value.point, value.kind == AlarmTransitionKind::Recovered)
        == (value.kind == AlarmTransitionKind::Activated ? AlarmCondition::Abnormal : AlarmCondition::Normal);
}
QByteArray encodeAlarmRuntimeRecord(const AlarmRuntimeRecord &record)
{
    if (!validateAlarmRuntimeRecord(record)) return {};
    return QJsonDocument(QJsonObject{{"schemaVersion", record.state.coverageEvidence?6:observationMono(record.rule)?(record.state.observationEvidence&&record.state.observationEvidence->value("schemaVersion")==QJsonValue(2)?7:5):record.rule.calculation?4:record.rule.kind==AlarmConditionKind::CrossPoint ? 3 : connectionAlarm(record.rule) ? 2 : 1}, {"rule", QJsonDocument::fromJson(encodeAlarmRule(record.rule)).object()},
        {"checkpointBase64", QString::fromLatin1(record.checkpointBytes.toBase64())}}).toJson(QJsonDocument::Compact);
}
bool decodeAlarmRuntimeRecord(QByteArrayView bytes, AlarmRuntimeRecord *out)
{
    QJsonObject object;
    if (!out || !document(bytes, 96 * 1024, &object) || !keys(object, {"schemaVersion", "rule", "checkpointBase64"})
        || (object["schemaVersion"] != 1 && object["schemaVersion"] != 2 && object["schemaVersion"] != 3 && object["schemaVersion"] != 4 && object["schemaVersion"] != 5 && object["schemaVersion"] != 6 && object["schemaVersion"] != 7) || !object["rule"].isObject() || !object["checkpointBase64"].isString()) return false;
    AlarmRuntimeRecord record;
    if (!decodeAlarmRule(QJsonDocument(object["rule"].toObject()).toJson(QJsonDocument::Compact), &record.rule)) return false;
    const auto encoded = object["checkpointBase64"].toString().toLatin1();
    record.checkpointBytes = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (record.checkpointBytes.toBase64() != encoded
        || !AlarmStateMachine::decodeCheckpoint(record.rule, record.checkpointBytes, &record.state)
        || !validateAlarmRuntimeRecord(record)) return false;
    if(object["schemaVersion"]!=QJsonValue(record.state.coverageEvidence?6:observationMono(record.rule)?(record.state.observationEvidence&&record.state.observationEvidence->value("schemaVersion")==QJsonValue(2)?7:5):record.rule.calculation?4:record.rule.kind==AlarmConditionKind::CrossPoint?3:connectionAlarm(record.rule)?2:1))return false;
    *out = std::move(record); return true;
}
QByteArray encodeAlarmTransitionRecord(const AlarmTransitionRecord &record)
{
    if (!validateAlarmTransition(record.rule, record.transition)) return {};
    const auto bytes = QJsonDocument(QJsonObject{{"schemaVersion", observationMono(record.rule)?5:record.rule.calculation?4:record.rule.kind==AlarmConditionKind::CrossPoint ? 3 : connectionAlarm(record.rule) ? 2 : 1}, {"ordinal", QString::number(record.ordinal)},
        {"rule", QJsonDocument::fromJson(encodeAlarmRule(record.rule)).object()},
        {"transition", transitionJson(record.transition, false)}}).toJson(QJsonDocument::Compact);
    return bytes.size() <= MaximumAlarmTransitionBytes ? bytes : QByteArray{};
}
bool decodeAlarmTransitionRecord(QByteArrayView bytes, AlarmTransitionRecord *out)
{
    QJsonObject object;
    if (!out || !document(bytes, MaximumAlarmTransitionBytes, &object) || !keys(object, {"schemaVersion", "ordinal", "rule", "transition"})
        || (object["schemaVersion"] != 1 && object["schemaVersion"] != 2 && object["schemaVersion"] != 3 && object["schemaVersion"] != 4 && object["schemaVersion"] != 5) || !object["rule"].isObject() || !object["transition"].isObject()) return false;
    AlarmTransitionRecord record;
    if (!unsigned64(object["ordinal"], &record.ordinal)
        || !decodeAlarmRule(QJsonDocument(object["rule"].toObject()).toJson(QJsonDocument::Compact), &record.rule)) return false;
    if(object["schemaVersion"]!=QJsonValue(observationMono(record.rule)?5:record.rule.calculation?4:record.rule.kind==AlarmConditionKind::CrossPoint?3:connectionAlarm(record.rule)?2:1))return false;
    auto &value = record.transition; const auto entry = object["transition"].toObject();
    if(record.rule.calculation){if(!readCalculatedAlarmTransition(record.rule,entry,&value)||!validateAlarmTransition(record.rule,value))return false;*out=std::move(record);return true;}
    QSet<QString> fields{"transitionId","occurrenceId","projectId","ruleId","ruleVersion","configRevision","pointId","kind","inputId","operatorId","sequence","identity","point","processedTime"};
    const bool connection=connectionAlarm(record.rule)&&!observationMono(record.rule);
    if(observationMono(record.rule)){fields.insert("observationEvidence");if(!entry["observationEvidence"].isObject())return false;value.observationEvidence=entry["observationEvidence"].toObject();}
    if(connection)fields.insert("connection");
    if(record.rule.kind==AlarmConditionKind::CrossPoint&&!observationMono(record.rule))fields.insert("composite");
    if(!keys(entry,fields))return false;
    for (const auto &key : {"transitionId", "occurrenceId", "projectId", "ruleId", "ruleVersion", "configRevision", "pointId", "kind", "inputId", "operatorId"})
        if (!entry[key].isString()) return false;
    value.transitionId = entry["transitionId"].toString(); value.occurrenceId = entry["occurrenceId"].toString();
    value.projectId = entry["projectId"].toString(); value.ruleId = entry["ruleId"].toString(); value.ruleVersion = entry["ruleVersion"].toString();
    value.configRevision = entry["configRevision"].toString(); value.pointId = entry["pointId"].toString();
    value.inputId = entry["inputId"].toString(); value.operatorId = entry["operatorId"].toString();
    const auto name = entry["kind"].toString();
    if (name == "activated") value.kind = AlarmTransitionKind::Activated;
    else if (name == "recovered") value.kind = AlarmTransitionKind::Recovered;
    else if (name == "acknowledged") value.kind = AlarmTransitionKind::Acknowledged;
    else return false;
    if (!unsigned64(entry["sequence"], &value.sequence) || value.sequence == std::numeric_limits<quint64>::max()
        || !readIdentity(entry["identity"], &value.identity) || !readInstant(entry["processedTime"], &value.processedTime)) return false;
    if(connection){
        AlarmConnectionEvidence e;
        if(!entry["point"].isNull()||!decodeAlarmConnectionEvidence(entry["connection"],&e))return false;
        value.connection=e;
        if(!validateAlarmTransition(record.rule,value))return false;
        *out=std::move(record);return true;
    }
    if(observationMono(record.rule)&&(connectionAlarm(record.rule)||(value.kind==AlarmTransitionKind::Acknowledged&&value.observationEvidence->value("schemaVersion")==QJsonValue(2)&&entry["point"].isNull()))){if(!entry["point"].isNull()||!validateAlarmTransition(record.rule,value))return false;*out=std::move(record);return true;}
    if(record.rule.kind==AlarmConditionKind::CrossPoint&&!observationMono(record.rule)){AlarmCompositeEvidence e;if(!decodeAlarmCompositeEvidence(entry["composite"],&e))return false;value.composite=std::move(e);}
    if(!entry["point"].isString())return false;
    const auto encoded = entry["point"].toString().toLatin1();
    const auto decoded = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
    realtime::PointPartitionSnapshot snapshot;
    if (decoded.toBase64() != encoded || decoded.size() > 32 * 1024
        || !realtime::PointPartitionCheckpointCodec::decode(decoded, &snapshot) || snapshot.points.size() != 1
        || snapshot.sourceGenerations.size() != 1 || snapshot.snapshotId != "alarm-transition" || snapshot.sessionEpoch != 1
        || snapshot.nextSequence != value.sequence + 1 || snapshot.sequenceExhausted
        || !sameIdentity(snapshot.identity, value.identity)) return false;
    value.point = snapshot.points.cbegin().value();
    if (!validateAlarmTransition(record.rule, value)) return false;
    *out = std::move(record); return true;
}
QJsonObject encodeAlarmStateJson(const AlarmRuntimeRecord &record)
{
    if (!validateAlarmRuntimeRecord(record)) return {};
    return {{"rule", QJsonDocument::fromJson(encodeAlarmRule(record.rule)).object()}, {"state", stateJson(record.state, true)}};
}
QJsonObject encodeAlarmTransitionJson(const AlarmTransitionRecord &record)
{
    if (!validateAlarmTransition(record.rule, record.transition)) return {};
    return {{"ordinal", QString::number(record.ordinal)}, {"transition", transitionJson(record.transition, true)}};
}
} // namespace powercommscada::alarm
