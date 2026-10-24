#pragma once
#include "powercommscada/alarm/IRecoveryObservationRepository.h"
#include "powercommscada/alarm/ObservationMonoCheckpoint.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
namespace powercommscada::project {
// Archival continuity only. Deleted positions never become reducer inputs.
// The caller first authenticates each leaf and its committed chunk/baseline SHA chain.
class RecoveryObservationCoverageProof {
public:
    bool append(quint64 sequence,const QJsonObject &p){
        namespace R=PowerComm::ForwardWire::Recovery;namespace W=PowerComm::ForwardWire;
        const auto kind=p["kind"].toString();const bool observation=kind==u"observation",fence=kind==u"clockFence"||kind==u"sourceValidity";
        auto common=p;for(const auto key:{"pointId","bindingId","channelId","sourceGeneration","fenceSha256","previousSequence","previousMonotonicNanos"})common.remove(key);
        if(closed||sequence!=next||sequence==std::numeric_limits<quint64>::max()||!R::keys(common,{"schemaVersion","context","kind","storeSequence","monotonicNanos","terminal"})||!R::context(p["context"].toObject())||!p["terminal"].isBool()||(!observation&&!fence&&kind!=u"gap")||(p["schemaVersion"]!=QJsonValue(1)&&p["schemaVersion"]!=QJsonValue(2))||!W::uint64(p["storeSequence"],false)||!W::uint64(p["monotonicNanos"],false))return false;
        const auto schema=p["schemaVersion"].toInt();const auto store=p["storeSequence"].toString().toULongLong(),mono=p["monotonicNanos"].toString().toULongLong();
        if(sequence==1){context=p["context"].toObject();recordSchemaVersion=schema;if(kind!=u"gap"||p["terminal"]!=QJsonValue(false)||store||mono)return false;}
        if(p["context"]!=QJsonValue(context)||schema!=recordSchemaVersion||mono<lastMono||(observation?store<=lastStore:fence?store<lastStore:store!=lastStore)||p["terminal"]!=QJsonValue(kind==u"gap"&&sequence!=1)||fence&&schema!=2)return false;
        if(observation){if(p.size()!=10)return false;for(const auto key:{"pointId","bindingId","channelId"})if(!W::identifier(p[key].toString()))return false;if(!W::uint64(p["sourceGeneration"]))return false;
            if(schema==2){sources[p["pointId"].toString()]=QJsonObject{{"pointId",p["pointId"]},{"bindingId",p["bindingId"]},{"channelId",p["channelId"]},{"sourceGeneration",p["sourceGeneration"]},{"lastRawSequence",QString::number(sequence)},{"lastStoreSequence",p["storeSequence"]},{"lastMonotonicNanos",p["monotonicNanos"]}};if(sources.size()>128)return false;}
        }else if(fence){const auto sha=p["fenceSha256"].toString().toLatin1();if(p.size()!=9||sha.size()!=64||QByteArray::fromHex(sha).toHex()!=sha||p["previousSequence"]!=QJsonValue(QString::number(lastFenceSequence))||p["previousMonotonicNanos"]!=QJsonValue(QString::number(lastFenceMono))||(lastFenceSequence&&mono-lastFenceMono>1000000000ULL))return false;lastFenceSequence=sequence;lastFenceMono=mono;lastFenceSha256=sha;}
        else if(p.size()!=6)return false;
        if(schema==2&&lastFenceSequence&&kind!=u"gap"&&mono-lastFenceMono>1000000000ULL)return false;
        ++next;lastStore=store;lastMono=mono;lastKind=kind;closed=p["terminal"].toBool();return true;
    }
    bool matches(const alarm::RecoveryObservationStream &head) const{return head.context==context&&head.recordSchemaVersion==recordSchemaVersion&&head.nextSequence==next&&head.lastStoreSequence==lastStore&&head.lastMonotonicNanos==lastMono&&head.captureClosed==closed&&head.lastFenceSequence==lastFenceSequence&&head.lastFenceMonotonicNanos==lastFenceMono&&head.sourcePositions==sources;}
    bool matchesCheckpoint(const alarm::ObservationMonoCheckpoint &c,QByteArrayView lastInputSha256)const{
        namespace R=PowerComm::ForwardWire::Recovery;
        if(!alarm::validateObservationMonoCheckpoint(c)||closed||recordSchemaVersion!=2||c.context!=context||c.nextSequence!=next||c.lastStoreSequence!=lastStore||c.lastMonotonicNanos!=lastMono||c.lastFence["sequence"]!=QJsonValue(QString::number(lastFenceSequence))||c.lastFence["monotonicNanos"]!=QJsonValue(QString::number(lastFenceMono))||R::digest(c.lastFence["fence"].toObject())!=lastFenceSha256||lastInputSha256.size()!=64)return false;
        qsizetype positive=0;for(auto it=c.origins.cbegin();it!=c.origins.cend();++it){const auto source=sources.value(it.key()).toObject();const auto &o=it.value();if(!o.sequence){if(!source.isEmpty())return false;continue;}++positive;const auto point=c.points.value(it.key());if(source.isEmpty()||source["lastRawSequence"]!=QJsonValue(QString::number(o.sequence))||source["lastStoreSequence"]!=QJsonValue(QString::number(o.storeSequence))||source["lastMonotonicNanos"]!=QJsonValue(QString::number(o.monotonicNanos)))return false;for(const auto key:{"pointId","bindingId","channelId","sourceGeneration"})if(source[key]!=point[key])return false;}if(positive!=sources.size())return false;
        const QJsonObject fence{{"sequence",c.lastFence["sequence"]},{"monotonicNanos",c.lastFence["monotonicNanos"]},{"sha256",QString::fromLatin1(R::digest(c.lastFence))}};
        for(const auto &r:c.states){const auto &e=*r.state.observationEvidence;if(e["recordSha256"]!=QJsonValue(QString::fromLatin1(lastInputSha256))||e["recordKind"]!=QJsonValue(lastKind)||e["lastFence"]!=QJsonValue(fence))return false;if(!alarm::connectionAlarm(r.rule)){const auto o=c.origins.value(r.rule.pointId);const QJsonValue expected=o.sequence?QJsonValue(QJsonObject{{"sequence",QString::number(o.sequence)},{"monotonicNanos",QString::number(o.monotonicNanos)}}):QJsonValue(QJsonValue::Null);if(e["lastObservation"]!=expected)return false;}}
        return true;
    }
    static QJsonObject position(const QJsonObject &record){auto p=QJsonObject{{"schemaVersion",record["schemaVersion"]},{"context",record["context"]},{"kind",record["kind"]},{"storeSequence",record["storeSequence"]},{"monotonicNanos",record["monotonicNanos"]},{"terminal",record["kind"]==QJsonValue("gap")&&record["reason"]!=QJsonValue("captureStarted")}};const auto point=record["point"].toObject();for(const auto key:{"pointId","bindingId","channelId","sourceGeneration"})if(point.contains(key))p[key]=point[key];if(record["fence"].isObject()){const auto f=record["fence"].toObject();p["fenceSha256"]=QString::fromLatin1(PowerComm::ForwardWire::Recovery::digest(f));p["previousSequence"]=f["previousSequence"];p["previousMonotonicNanos"]=f["previousMonotonicNanos"];}return p;}
    QJsonObject context,sources;
    quint64 next=1,lastStore=0,lastMono=0,lastFenceSequence=0,lastFenceMono=0;
    QByteArray lastFenceSha256;
    QString lastKind;
    int recordSchemaVersion=1;
    bool closed=false;
};
}
