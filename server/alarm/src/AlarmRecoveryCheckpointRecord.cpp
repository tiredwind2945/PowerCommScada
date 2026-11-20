#include "powercommscada/alarm/AlarmRecoveryCheckpointRecord.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>

namespace powercommscada::alarm {
namespace {
using AnchorCodec=integration::forward_::AlarmRecoveryAnchorCodec;
bool integer(const QJsonValue &value,quint64 *out) {
    if(!value.isString())return false;bool ok=false;const auto text=value.toString();*out=text.toULongLong(&ok);
    return ok&&QString::number(*out)==text;
}
bool time(const QJsonValue &value,realtime::UtcInstant *out) {
    if(!value.isObject())return false;const auto object=value.toObject();
    if(object.size()!=2||!object["seconds"].isString()||!object["nanos"].isDouble())return false;
    bool ok=false;const auto seconds=object["seconds"].toString();out->seconds=seconds.toLongLong(&ok);
    const double nanos=object["nanos"].toDouble(-1);
    if(!ok||QString::number(out->seconds)!=seconds||nanos<0||nanos>=1000000000||nanos!=quint32(nanos))return false;
    out->nanos=quint32(nanos);return true;
}
bool sameIdentity(const realtime::PointPartitionIdentity &state,const integration::forward_::PointStreamIdentity &anchor) {
    return state.projectId==anchor.projectId&&state.nodeId==anchor.nodeId&&state.instanceId==anchor.instanceId
        &&state.configRevision==anchor.configRevision&&state.streamId==anchor.streamId;
}
}
QString alarmRecoveryCheckpointId(const integration::forward_::AlarmRecoveryAnchor &anchor,const AlarmRuntimeRecord &runtime) {
    if(!AnchorCodec::validate(anchor)||!validateAlarmRuntimeRecord(runtime))return {};
    const QJsonObject identity{{"recordType","PowerCommSCADA.AlarmRecoveryCheckpoint.v1"},{"anchorId",anchor.anchorId},
        {"ruleFingerprint",QString::fromLatin1(alarmRuleFingerprint(runtime.rule))},
        {"checkpointSha256",QString::fromLatin1(QCryptographicHash::hash(runtime.checkpointBytes,QCryptographicHash::Sha256).toHex())}};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
bool validateAlarmRecoveryCheckpointRecord(const AlarmRecoveryCheckpointRecord &record) {
    const auto &runtime=record.runtime;const auto &state=runtime.state;const auto &anchor=record.anchor;
    if(state.coverageEvidence){
        return record.anchorOrdinal&&record.capturedTime.nanos<1000000000&&AnchorCodec::validate(anchor)&&validateAlarmRuntimeRecord(runtime)
            &&anchor.catalogDigest.size()==32&&state.coverageEvidence->value("catalogSha256")==QJsonValue(QString::fromLatin1(anchor.catalogDigest.toHex()))
            &&state.coverageEvidence->value("sessionEpoch")==QJsonValue(QString::number(anchor.sessionEpoch))
            &&state.coverageEvidence->value("snapshotId")==QJsonValue(anchor.snapshotId)
            &&sameIdentity(state.identity,anchor.identity)&&state.lastSequence==anchor.pointNextSequence-1
            &&record.checkpointId==alarmRecoveryCheckpointId(anchor,runtime);
    }
    if(observationMono(runtime.rule)){
        if(!record.anchorOrdinal||record.capturedTime.nanos>=1000000000||!AnchorCodec::validate(anchor)||!anchor.observationCursor||!validateAlarmRuntimeRecord(runtime)||!state.synchronized||!state.rowVersion)return false;
        if(!anchor.catalogDigest.isEmpty()&&(!state.observationEvidence||state.observationEvidence->value("schemaVersion")!=QJsonValue(2)
            ||state.observationEvidence->value("catalogSha256")!=QJsonValue(QString::fromLatin1(anchor.catalogDigest.toHex()))))return false;
        if(anchor.catalogDigest.isEmpty()&&state.observationEvidence&&state.observationEvidence->value("schemaVersion")==QJsonValue(2))return false;
        const bool missing=!state.lastPoint&&state.observationEvidence&&state.observationEvidence->value("schemaVersion")==QJsonValue(2)&&anchor.catalogDigest.size()==32
            &&state.observationEvidence->value("catalogSha256")==QJsonValue(QString::fromLatin1(anchor.catalogDigest.toHex()))&&state.indeterminate;
        if(!state.lastPoint&&!missing)return false;
        const auto c=*anchor.observationCursor,ctx=c["context"].toObject();return state.identity.projectId==anchor.identity.projectId&&state.identity.nodeId==anchor.identity.nodeId&&state.identity.configRevision==anchor.identity.configRevision&&state.identity.instanceId==ctx["captureId"].toString()&&state.identity.streamId==c["streamId"].toString()&&state.lastSequence+1==c["nextSequence"].toString().toULongLong()&&runtime.rule.projectId==anchor.identity.projectId&&runtime.rule.nodeId==anchor.identity.nodeId&&runtime.rule.configRevision==anchor.identity.configRevision&&(missing||(state.lastPoint->pointId==runtime.rule.pointId&&state.lastPoint->bindingId==runtime.rule.bindingId&&state.lastPoint->channelId==runtime.rule.channelId&&!encodeAlarmAnchorPoint(anchor,*state.lastPoint).isEmpty()))&&record.checkpointId==alarmRecoveryCheckpointId(anchor,runtime);
    }
    return record.anchorOrdinal>0&&record.capturedTime.nanos<1000000000&&AnchorCodec::validate(anchor)
        &&validateAlarmRuntimeRecord(runtime)&&state.synchronized&&state.rowVersion>0&&state.lastPoint
        &&sameIdentity(state.identity,anchor.identity)&&state.lastSequence==anchor.pointNextSequence-1
        &&runtime.rule.projectId==anchor.identity.projectId&&runtime.rule.nodeId==anchor.identity.nodeId
        &&runtime.rule.configRevision==anchor.identity.configRevision&&state.lastPoint->pointId==runtime.rule.pointId
        &&state.lastPoint->bindingId==runtime.rule.bindingId&&state.lastPoint->channelId==runtime.rule.channelId
        &&!encodeAlarmAnchorPoint(anchor,*state.lastPoint).isEmpty()
        &&record.checkpointId==alarmRecoveryCheckpointId(anchor,runtime);
}
bool alarmRecoveryCheckpointMatchesSnapshot(const AlarmRecoveryCheckpointRecord &record,const realtime::PointPartitionSnapshot &snapshot){
    if(!validateAlarmRecoveryCheckpointRecord(record))return false;
    const auto &rule=record.runtime.rule;const auto &state=record.runtime.state;
    if(rule.projectId!=snapshot.identity.projectId||rule.nodeId!=snapshot.identity.nodeId||rule.configRevision!=snapshot.identity.configRevision)return false;
    if(snapshot.coverage){
        const auto entry=snapshot.coverage->entries.constFind(rule.pointId);
        if(entry==snapshot.coverage->entries.cend()||entry->binding.bindingId!=rule.bindingId||entry->binding.channelId!=rule.channelId||snapshot.coverage->catalogDigest!=record.anchor.catalogDigest)return false;
        if(!snapshot.points.contains(rule.pointId))return entry->availability!=realtime::PointAvailability::Current&&(state.coverageEvidence.has_value()||(!state.lastPoint&&state.indeterminate&&state.observationEvidence&&state.observationEvidence->value("schemaVersion")==QJsonValue(2)));
    }
    return snapshot.points.contains(rule.pointId)&&state.lastPoint&&encodeAlarmAnchorPoint(record.anchor,*state.lastPoint)==encodeAlarmAnchorPoint(record.anchor,snapshot.points.value(rule.pointId));
}
bool validateAlarmRecoveryCheckpointRecord(const AlarmRecoveryCheckpointRecord &record,const AlarmRecoveryAnchorView &view) {
    if(!record.runtime.state.lastPoint||!validateAlarmRecoveryCheckpointRecord(record)||!validateAlarmRecoveryAnchorView(view)
        ||record.anchorOrdinal!=view.ordinal||AnchorCodec::json(record.anchor)!=AnchorCodec::json(view.anchor)
        ||encodeAlarmAnchorPoint(record.anchor,*record.runtime.state.lastPoint)!=encodeAlarmAnchorPoint(view.anchor,view.point))return false;
    for(const auto &rule:view.pointRules)
        if(rule.ruleId==record.runtime.rule.ruleId&&alarmRuleFingerprint(rule)==alarmRuleFingerprint(record.runtime.rule))return true;
    return false;
}
QByteArray encodeAlarmRecoveryCheckpointRecord(const AlarmRecoveryCheckpointRecord &record) {
    if(!validateAlarmRecoveryCheckpointRecord(record))return {};
    const auto runtime=encodeAlarmRuntimeRecord(record.runtime);if(runtime.isEmpty())return {};
    const auto bytes=QJsonDocument(QJsonObject{{"schemaVersion",record.anchor.catalogDigest.isEmpty()?1:2},{"checkpointId",record.checkpointId},
        {"anchorOrdinal",QString::number(record.anchorOrdinal)},{"anchor",AnchorCodec::json(record.anchor)},
        {"capturedTime",QJsonObject{{"seconds",QString::number(record.capturedTime.seconds)},{"nanos",int(record.capturedTime.nanos)}}},
        {"provenance","postBoundary"},{"runtime",QJsonDocument::fromJson(runtime).object()}}).toJson(QJsonDocument::Compact);
    return bytes.size()<=MaximumAlarmRecoveryCheckpointBytes?bytes:QByteArray{};
}
bool decodeAlarmRecoveryCheckpointRecord(QByteArrayView bytes,AlarmRecoveryCheckpointRecord *out) {
    if(!out||bytes.isEmpty()||bytes.size()>MaximumAlarmRecoveryCheckpointBytes)return false;
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes.toByteArray(),&parse);const auto object=document.object();AlarmRecoveryCheckpointRecord record;
    if(parse.error!=QJsonParseError::NoError||!document.isObject()||object.size()!=7||(object["schemaVersion"]!=1&&object["schemaVersion"]!=2)
        ||object["provenance"]!="postBoundary"||!object["checkpointId"].isString()
        ||!integer(object["anchorOrdinal"],&record.anchorOrdinal)||!time(object["capturedTime"],&record.capturedTime)
        ||!object["anchor"].isObject()||!object["runtime"].isObject()
        ||!AnchorCodec::decode(QJsonDocument(object["anchor"].toObject()).toJson(QJsonDocument::Compact),&record.anchor)
        ||!decodeAlarmRuntimeRecord(QJsonDocument(object["runtime"].toObject()).toJson(QJsonDocument::Compact),&record.runtime))return false;
    record.checkpointId=object["checkpointId"].toString();if(object["schemaVersion"]!=QJsonValue(record.anchor.catalogDigest.isEmpty()?1:2)||!validateAlarmRecoveryCheckpointRecord(record))return false;
    *out=std::move(record);return true;
}
} // namespace powercommscada::alarm
