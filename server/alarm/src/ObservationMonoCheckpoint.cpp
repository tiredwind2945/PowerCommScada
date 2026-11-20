#include "powercommscada/alarm/ObservationMonoCheckpoint.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
#include "powercommscada/integration/forward/PointUpdateBatch.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <type_traits>
#include <algorithm>
namespace powercommscada::alarm {
namespace R=PowerComm::ForwardWire::Recovery;namespace W=PowerComm::ForwardWire;
namespace {
QJsonObject time(realtime::UtcInstant v){return {{"seconds",QString::number(v.seconds)},{"nanos",int(v.nanos)}};}
QByteArray json(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
}
QByteArray observationMonoInputCommitment(quint64 sequence,QByteArrayView recordSha256,quint64 recordBytes){const auto hash=recordSha256.toByteArray();if(!sequence||hash.size()!=64||QByteArray::fromHex(hash).toHex()!=hash||!recordBytes||recordBytes>64*1024)return {};return json({{"sequence",QString::number(sequence)},{"recordSha256",QString::fromLatin1(hash)},{"recordBytes",QString::number(recordBytes)}})+'\n';}
QByteArray observationMonoInputCommitment(const QJsonObject &record){if(!R::record(record))return {};const auto bytes=R::encode(record);return observationMonoInputCommitment(record["sequence"].toString().toULongLong(),R::digest(record),quint64(bytes.size()));}
QJsonObject observationMonoPointWire(const realtime::PointState &p,quint64 sequence){
    const auto value=std::visit([](const auto &v)->QJsonObject{using T=std::decay_t<decltype(v)>;
        if constexpr(std::is_same_v<T,bool>)return {{"kind","singlePoint"},{"value",v}};
        else if constexpr(std::is_same_v<T,realtime::DoublePointState>){const char *names[]={"intermediate","off","on","indeterminate"};return {{"kind","doublePoint"},{"value",names[int(v)]}};}
        else if constexpr(std::is_same_v<T,qint64>)return {{"kind","int64"},{"value",QString::number(v)}};
        else if constexpr(std::is_same_v<T,quint64>)return {{"kind","uint64"},{"value",QString::number(v)}};
        else if constexpr(std::is_same_v<T,double>)return {{"kind","float64"},{"value",v}};
        else if constexpr(std::is_same_v<T,realtime::DecimalValue>)return {{"kind","decimal"},{"coefficient",QString::number(v.coefficient)},{"scale",v.scale}};
        else if constexpr(std::is_same_v<T,realtime::EnumerationValue>)return {{"kind","enumeration"},{"code",v.code}};
        else return {{"kind","text"},{"value",v}};},p.value);
    const char *validity[]={"good","suspect","bad"},*freshness[]={"fresh","stale","unknown"},*precision[]={"second","millisecond","microsecond","nanosecond","unknown"};
    QJsonObject quality{{"validity",validity[int(p.quality.validity)]},{"freshness",freshness[int(p.quality.freshness)]},{"test",p.quality.test},{"substituted",p.quality.substituted},{"raw",QJsonValue::Null}};
    if(p.quality.raw)quality["raw"]=QJsonObject{{"protocol",p.quality.raw->protocol},{"bits",QString::number(p.quality.raw->bits)}};
    QJsonValue source=QJsonValue::Null;if(p.sourceTime){auto s=time(p.sourceTime->instant);s["precision"]=precision[int(p.sourceTime->precision)];s["trust"]=p.sourceTime->trusted?"trusted":"untrusted";source=s;}
    return {{"pointId",p.pointId},{"bindingId",p.bindingId},{"channelId",p.channelId},{"sourceGeneration",QString::number(p.sourceGeneration)},{"sequence",QString::number(sequence)},{"value",value},{"quality",quality},{"sourceTime",source},{"receivedTime",time(p.receivedTime)}};
}
bool observationMonoPoint(const QJsonObject &p,const QJsonObject &context,QStringView stream,realtime::PointState *out){
    if(!out||!R::point(p)||!R::context(context)||!W::identifier(stream.toString()))return false;integration::forward_::PointUpdateBatch decoded;
    if(!integration::forward_::PointUpdateBatchCodec::decode(json({{"protocolVersion","1"},{"schemaVersion",1},{"messageType","PointUpdateBatch"},{"projectId",context["projectId"]},{"nodeId",context["nodeId"]},{"instanceId",context["captureId"]},{"configRevision",context["configRevision"]},{"streamId",stream.toString()},{"updates",QJsonArray{p}}}),&decoded)||decoded.updates.size()!=1)return false;
    const auto &v=decoded.updates[0];*out={v.pointId,v.bindingId,v.channelId,v.sourceGeneration,v.value,v.quality,v.sourceTime,v.receivedTime};return true;
}
QByteArray observationMonoConditionCheckpoint(const AlarmRuntimeRecord &record){
 if(!observationMono(record.rule)||!validateAlarmRuntimeRecord(record)||record.checkpointBytes.size()<=40)return {};auto object=QJsonDocument::fromJson(record.checkpointBytes.mid(40)).object();auto state=object["state"].toObject();state["rowVersion"]="1";state["acknowledged"]=false;state["acknowledgedBy"]="";state["acknowledgementId"]="";state["acknowledgedTime"]=QJsonValue::Null;state.remove("shelving");object["state"]=state;const auto bytes=json(object);const auto checkpoint=record.checkpointBytes.first(8)+QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)+bytes;AlarmState decoded;return AlarmStateMachine::decodeCheckpoint(record.rule,checkpoint,&decoded)?checkpoint:QByteArray{};
}
QJsonObject monoCatalogJson(const ObservationMonoCheckpoint &c){
 QJsonArray rows;auto bindings=c.coverageCatalog;std::sort(bindings.begin(),bindings.end(),[](const auto &a,const auto &b){return a.pointId<b.pointId;});
 for(const auto &b:bindings)rows.append(QJsonObject{{"pointId",b.pointId},{"bindingId",b.bindingId},{"channelId",b.channelId},{"sourceProtocol",b.sourceProtocol},{"valueKind",b.valueKind},{"typeId",int(b.typeId)}});
 return {{"catalogSha256",QString::fromLatin1(c.catalogDigest.toHex())},{"bindings",rows}};
}
bool validateObservationMonoCheckpoint(const ObservationMonoCheckpoint &c){
    const bool covered=!c.coverageCatalog.isEmpty();QSet<QString> catalogIds;
    if(covered){
        if(c.coverageCatalog.size()>128||c.catalogDigest.size()!=32||W::pointCoverageCatalogDigest(c.context["projectId"].toString(),c.context["configRevision"].toString(),c.context["nodeId"].toString(),c.coverageCatalog)!=c.catalogDigest)return false;
        for(const auto &b:c.coverageCatalog)catalogIds.insert(b.pointId);
    }else if(!c.catalogDigest.isEmpty())return false;
    if(!W::identifier(c.streamId)||!W::identifier(c.baselineBoundaryId)||!R::context(c.context)||c.nextSequence<3||!c.rowVersion||c.rowVersion==std::numeric_limits<quint64>::max()||c.nextSequence==std::numeric_limits<quint64>::max()
        ||(!covered&&c.points.isEmpty())||c.points.size()>128||c.origins.size()!=c.points.size()||c.states.isEmpty()||c.states.size()>MaximumConfiguredAlarmRules||!R::record(c.lastFence)||c.lastFence["schemaVersion"]!=QJsonValue(2)
        ||(c.lastFence["kind"]!=QJsonValue("clockFence")&&c.lastFence["kind"]!=QJsonValue("sourceValidity"))||c.lastFence["streamId"]!=QJsonValue(c.streamId)||c.lastFence["context"]!=QJsonValue(c.context)
        ||c.lastFence["sequence"].toString().toULongLong()>=c.nextSequence||c.lastFence["storeSequence"].toString().toULongLong()>c.lastStoreSequence||c.lastFence["monotonicNanos"].toString().toULongLong()>c.lastMonotonicNanos)return false;
    QSet<QString> points,rules;for(const auto &v:c.lastFence["fence"].toObject()["sources"].toArray())points.insert(v.toObject()["pointId"].toString());if(points!=(covered?catalogIds:QSet<QString>(c.points.keyBegin(),c.points.keyEnd())))return false;
    if(covered){for(const auto &v:c.lastFence["fence"].toObject()["sources"].toArray()){
        const auto source=v.toObject();const auto found=std::find_if(c.coverageCatalog.cbegin(),c.coverageCatalog.cend(),[&](const auto &b){return b.pointId==source["pointId"].toString();});
        if(found==c.coverageCatalog.cend()||source["bindingId"]!=QJsonValue(found->bindingId)||source["channelId"]!=QJsonValue(found->channelId))return false;
        if(!c.points.contains(found->pointId)&&(source["sourceGeneration"]!=QJsonValue("0")||source["lastRawSequence"]!=QJsonValue("0")||source["lastStoreSequence"]!=QJsonValue("0")||source["lastMonotonicNanos"]!=QJsonValue("0")||source["validity"]==QJsonValue("valid")||source["validity"]==QJsonValue("baseline")))return false;
    }}
    for(auto it=c.points.cbegin();it!=c.points.cend();++it){realtime::PointState p;if(!observationMonoPoint(it.value(),c.context,c.streamId,&p)||p.pointId!=it.key()||(covered&&!catalogIds.contains(it.key()))||!c.origins.contains(it.key()))return false;if(covered){const auto b=std::find_if(c.coverageCatalog.cbegin(),c.coverageCatalog.cend(),[&](const auto &v){return v.pointId==it.key();});
        if(b==c.coverageCatalog.cend()||p.bindingId!=b->bindingId||p.channelId!=b->channelId||it.value()["value"].toObject()["kind"]!=QJsonValue(b->valueKind)||(p.quality.raw&&p.quality.raw->protocol!=b->sourceProtocol))return false;}
        const auto o=c.origins[it.key()];if(o.sequence>=c.nextSequence||o.storeSequence>c.lastStoreSequence||o.monotonicNanos>c.lastMonotonicNanos||(!o.sequence&&(o.storeSequence||o.monotonicNanos)))return false;}
    QList<AlarmRuleRecord> catalog;for(const auto &r:c.states){if(!observationMono(r.rule)||r.rule.projectId!=c.context["projectId"].toString()||r.rule.nodeId!=c.context["nodeId"].toString()||r.rule.configRevision!=c.context["configRevision"].toString()||!validateAlarmRuntimeRecord(r)||rules.contains(r.rule.ruleId)
            ||r.state.identity.instanceId!=c.context["captureId"].toString()||r.state.identity.streamId!=c.streamId||r.state.lastSequence!=c.nextSequence-1||!r.state.observationEvidence||r.state.observationEvidence->value("monotonicNanos")!=QJsonValue(QString::number(c.lastMonotonicNanos)))return false;
        if(covered){if(r.state.observationEvidence->value("schemaVersion")!=QJsonValue(2)||r.state.observationEvidence->value("catalogSha256")!=QJsonValue(QString::fromLatin1(c.catalogDigest.toHex())))return false;
            if(!connectionAlarm(r.rule)){const auto b=std::find_if(c.coverageCatalog.cbegin(),c.coverageCatalog.cend(),[&](const auto &v){return v.pointId==r.rule.pointId;});if(b==c.coverageCatalog.cend()||b->bindingId!=r.rule.bindingId||b->channelId!=r.rule.channelId)return false;}}
        else if(r.state.observationEvidence->value("schemaVersion")!=QJsonValue(1))return false;
        rules.insert(r.rule.ruleId);catalog.append({r.rule});if(r.state.lastPoint){auto actual=observationMonoPointWire(*r.state.lastPoint);auto expected=c.points.value(r.rule.pointId);expected["sequence"]="1";if(actual!=expected)return false;}}
    if(!validateAlarmRuleDependencies(catalog))return false;
    QMap<QString,const AlarmRuntimeRecord*> states;for(const auto &r:c.states)states.insert(r.rule.ruleId,&r);
    for(const auto &r:c.states){const auto operands=r.state.observationEvidence->value("operands").toArray();
        if(r.rule.kind!=AlarmConditionKind::CrossPoint){if(!operands.isEmpty())return false;continue;}
        if(operands.size()!=r.rule.inputs.size())return false;
        for(qsizetype i=0;i<operands.size();++i){const auto o=operands[i].toObject();const auto &ref=r.rule.inputs[i];const auto source=states.value(ref.ruleId,nullptr);
            if(!source||o["ruleId"]!=QJsonValue(ref.ruleId)||o["ruleFingerprint"]!=QJsonValue(QString::fromLatin1(alarmRuleFingerprint(source->rule)))||QByteArray::fromBase64(o["checkpointBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors)!=observationMonoConditionCheckpoint(*source))return false;}
    }
    return true;
}
QByteArray encodeObservationMonoCheckpoint(const ObservationMonoCheckpoint &c){
    if(!validateObservationMonoCheckpoint(c))return {};QJsonArray points,states;for(auto it=c.points.cbegin();it!=c.points.cend();++it){const auto o=c.origins[it.key()];points.append(QJsonObject{{"point",it.value()},{"sequence",QString::number(o.sequence)},{"storeSequence",QString::number(o.storeSequence)},{"monotonicNanos",QString::number(o.monotonicNanos)}});}for(const auto &r:c.states)states.append(QJsonDocument::fromJson(encodeAlarmRuntimeRecord(r)).object());
    QJsonObject object{{"schemaVersion",c.coverageCatalog.isEmpty()?1:2},{"streamId",c.streamId},{"baselineBoundaryId",c.baselineBoundaryId},{"context",c.context},{"nextSequence",QString::number(c.nextSequence)},{"rowVersion",QString::number(c.rowVersion)},{"lastStoreSequence",QString::number(c.lastStoreSequence)},{"lastMonotonicNanos",QString::number(c.lastMonotonicNanos)},{"lastFence",c.lastFence},{"points",points},{"states",states}};if(!c.coverageCatalog.isEmpty())object["coverageCatalog"]=monoCatalogJson(c);const auto bytes=json(object);return bytes.size()<=64*1024*1024?bytes:QByteArray{};
}
bool decodeObservationMonoCheckpoint(QByteArrayView bytes,ObservationMonoCheckpoint *out){
    if(!out||bytes.isEmpty()||bytes.size()>64*1024*1024)return false;const auto d=QJsonDocument::fromJson(bytes.toByteArray());const auto o=d.object();auto base=o;base.remove("coverageCatalog");if(!d.isObject()||json(o)!=bytes.toByteArray()||!R::keys(base,{"schemaVersion","streamId","baselineBoundaryId","context","nextSequence","rowVersion","lastStoreSequence","lastMonotonicNanos","lastFence","points","states"})||(o["schemaVersion"]!=QJsonValue(1)&&o["schemaVersion"]!=QJsonValue(2))||(o.contains("coverageCatalog")!=(o["schemaVersion"]==QJsonValue(2)))||!o["points"].isArray()||!o["states"].isArray()||o["points"].toArray().size()>128||o["states"].toArray().size()>MaximumConfiguredAlarmRules)return false;
    for(const auto key:{"nextSequence","rowVersion","lastStoreSequence","lastMonotonicNanos"})if(!W::uint64(o[key],false))return false;
    ObservationMonoCheckpoint c;c.baselineBoundaryId=o["baselineBoundaryId"].toString();c.streamId=o["streamId"].toString();c.context=o["context"].toObject();c.nextSequence=o["nextSequence"].toString().toULongLong();c.rowVersion=o["rowVersion"].toString().toULongLong();c.lastStoreSequence=o["lastStoreSequence"].toString().toULongLong();c.lastMonotonicNanos=o["lastMonotonicNanos"].toString().toULongLong();c.lastFence=o["lastFence"].toObject();
    if(o["schemaVersion"]==QJsonValue(2)){
        const auto catalog=o["coverageCatalog"].toObject();if(!R::keys(catalog,{"catalogSha256","bindings"})||!catalog["bindings"].isArray()||catalog["bindings"].toArray().size()>128)return false;
        c.catalogDigest=QByteArray::fromHex(catalog["catalogSha256"].toString().toLatin1());
        for(const auto &v:catalog["bindings"].toArray()){const auto b=v.toObject();if(!R::keys(b,{"pointId","bindingId","channelId","sourceProtocol","valueKind","typeId"})||!b["typeId"].isDouble()||b["typeId"].toInt(-1)<0||b["typeId"].toInt()>255)return false;c.coverageCatalog.append({b["pointId"].toString(),b["bindingId"].toString(),b["channelId"].toString(),b["sourceProtocol"].toString(),b["valueKind"].toString(),quint8(b["typeId"].toInt())});}
        if(monoCatalogJson(c)!=catalog)return false;
    }
    for(const auto &v:o["points"].toArray()){const auto p=v.toObject();if(!v.isObject()||!R::keys(p,{"point","sequence","storeSequence","monotonicNanos"})||!R::point(p["point"]))return false;for(const auto k:{"sequence","storeSequence","monotonicNanos"})if(!W::uint64(p[k],false))return false;const auto id=p["point"].toObject()["pointId"].toString();if(c.points.contains(id))return false;c.points.insert(id,p["point"].toObject());c.origins.insert(id,{p["sequence"].toString().toULongLong(),p["storeSequence"].toString().toULongLong(),p["monotonicNanos"].toString().toULongLong()});}
    for(const auto &v:o["states"].toArray()){AlarmRuntimeRecord r;if(!v.isObject()||!decodeAlarmRuntimeRecord(json(v.toObject()),&r))return false;c.states.append(std::move(r));}
    if(!validateObservationMonoCheckpoint(c))return false;*out=std::move(c);return true;
}
QByteArray encodeObservationMonoBoundary(const ObservationMonoBoundary &b){
 const auto cp=encodeObservationMonoCheckpoint(b.checkpoint);integration::forward_::AlarmRecoveryAnchor a;
 if(!W::identifier(b.boundaryId)||cp.isEmpty()||!integration::forward_::AlarmRecoveryAnchorCodec::decode(json(b.anchor),&a)||!a.observationCursor||a.observationBoundaryId!=b.boundaryId)return {};
 const auto c=*a.observationCursor;if(c["streamId"]!=QJsonValue(b.checkpoint.streamId)||c["context"]!=QJsonValue(b.checkpoint.context)||c["nextSequence"]!=QJsonValue(QString::number(b.checkpoint.nextSequence))||c["lastStoreSequence"]!=QJsonValue(QString::number(b.checkpoint.lastStoreSequence))||c["monotonicNanos"]!=QJsonValue(QString::number(b.checkpoint.lastMonotonicNanos)))return {};
 auto snapshot=b.snapshot;snapshot.availability=realtime::PartitionAvailability::Current;QByteArray snapshotBytes;
 if(!integration::forward_::AlarmRecoveryAnchorCodec::matchesSnapshot(a,snapshot,a.chunksSha256)||!realtime::PointPartitionCheckpointCodec::encode(b.snapshot,&snapshotBytes)||snapshotBytes.size()>16*1024*1024||snapshot.points.size()!=b.checkpoint.points.size())return {};
 for(auto it=snapshot.points.cbegin();it!=snapshot.points.cend();++it){auto p=b.checkpoint.points.value(it.key());p["sequence"]="1";if(p!=observationMonoPointWire(it.value()))return {};}
 if(!b.checkpoint.coverageCatalog.isEmpty()&&(!snapshot.coverage||snapshot.coverage->catalogDigest!=b.checkpoint.catalogDigest||snapshot.coverage->entries.size()!=b.checkpoint.coverageCatalog.size()))return {};
 return json({{"schemaVersion",b.checkpoint.coverageCatalog.isEmpty()?1:2},{"boundaryId",b.boundaryId},{"checkpoint",QJsonDocument::fromJson(cp).object()},{"anchor",b.anchor},{"boundToAnchor",b.boundToAnchor},{"snapshotBase64",QString::fromLatin1(snapshotBytes.toBase64())}});
}
bool decodeObservationMonoBoundary(QByteArrayView bytes,ObservationMonoBoundary *out){
 if(!out||bytes.size()>128*1024*1024)return false;const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();ObservationMonoBoundary b;
 if(!R::keys(o,{"schemaVersion","boundaryId","checkpoint","anchor","boundToAnchor","snapshotBase64"})||(o["schemaVersion"]!=QJsonValue(1)&&o["schemaVersion"]!=QJsonValue(2))||!o["boundToAnchor"].isBool()||!o["anchor"].isObject()||!o["checkpoint"].isObject()||!decodeObservationMonoCheckpoint(json(o["checkpoint"].toObject()),&b.checkpoint))return false;
 const auto snapshotBytes=QByteArray::fromBase64(o["snapshotBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);if(snapshotBytes.toBase64()!=o["snapshotBase64"].toString().toLatin1()||!realtime::PointPartitionCheckpointCodec::decode(snapshotBytes,&b.snapshot))return false;
 b.boundaryId=o["boundaryId"].toString();b.anchor=o["anchor"].toObject();b.boundToAnchor=o["boundToAnchor"].toBool();if(encodeObservationMonoBoundary(b)!=bytes.toByteArray())return false;*out=std::move(b);return true;
}
bool validateObservationMonoZeroOrigins(const ObservationMonoCheckpoint &c,const ObservationMonoBoundary &b){if(!validateObservationMonoCheckpoint(c)||encodeObservationMonoBoundary(b).isEmpty()||c.baselineBoundaryId!=b.boundaryId||c.streamId!=b.checkpoint.streamId||c.context!=b.checkpoint.context||c.catalogDigest!=b.checkpoint.catalogDigest||b.checkpoint.nextSequence>c.nextSequence)return false;for(auto it=c.origins.cbegin();it!=c.origins.cend();++it)if(!it.value().sequence){if(!b.checkpoint.origins.contains(it.key())||b.checkpoint.origins[it.key()].sequence||c.points[it.key()]!=b.checkpoint.points[it.key()])return false;}return true;}

}
