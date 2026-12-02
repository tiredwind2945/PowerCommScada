#include "powercommscada/statistics/StatisticsConsumer.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSet>
#include <limits>

namespace powercommscada::statistics {
namespace {
bool fail(QString *e,const char *code){if(e)*e=QString::fromLatin1(code);return false;}
bool number(const QJsonValue &v,quint64 *n){bool ok=false;if(!v.isString())return false;*n=v.toString().toULongLong(&ok);return ok&&QString::number(*n)==v.toString();}
bool instant(const QJsonValue &v,qint64 *n){quint64 value=0;if(!number(v,&value)||value>quint64(std::numeric_limits<qint64>::max()))return false;*n=qint64(value);return true;}
QByteArray hash(const QJsonObject &o){return QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);}
const QStringList kinds{"baseline","observation","fence","unavailable","gap","end","skip"};
const QStringList validities{"good","suspect","bad"},freshnesses{"fresh","stale","unknown"};
QJsonObject qualityJson(const realtime::Quality &q){return {{"validity",validities.value(int(q.validity))},{"freshness",freshnesses.value(int(q.freshness))},{"test",q.test},{"substituted",q.substituted},
    {"raw",q.raw?QJsonValue(QJsonObject{{"protocol",q.raw->protocol},{"bits",QString::number(q.raw->bits)}}):QJsonValue(QJsonValue::Null)}};}
bool exact(const QJsonObject &o,const QStringList &keys){if(o.size()!=keys.size())return false;for(const auto &k:keys)if(!o.contains(k))return false;return true;}
bool qualityDecode(const QJsonObject &o,realtime::Quality *q){
    const auto v=validities.indexOf(o["validity"].toString()),f=freshnesses.indexOf(o["freshness"].toString());
    if(!exact(o,{"validity","freshness","test","substituted","raw"})||v<0||f<0||!o["test"].isBool()||!o["substituted"].isBool())return false;
    q->validity=realtime::Validity(v);q->freshness=realtime::Freshness(f);q->test=o["test"].toBool();q->substituted=o["substituted"].toBool();
    if(!o["raw"].isNull()){const auto raw=o["raw"].toObject();quint64 bits;if(!exact(raw,{"protocol","bits"})||!equipment::isEquipmentIdentifier(raw["protocol"].toString())||!number(raw["bits"],&bits))return false;q->raw=realtime::RawQuality{raw["protocol"].toString(),bits};}return true;
}
}
QJsonObject evidenceBatchJson(const EvidenceBatch &b){
    QJsonArray rows;for(const auto &r:b.records){const auto &i=r.input;rows.append(QJsonObject{{"kind",kinds.value(int(i.kind))},{"sequence",QString::number(i.sequence)},
        {"monotonicNanos",QString::number(i.monotonicNanos)},{"utcNanos",QString::number(i.utcNanos)},{"sourceGeneration",QString::number(i.sourceGeneration)},
        {"pointId",r.pointId},{"channelId",r.channelId},{"bindingId",r.bindingId},{"value",i.value},{"quality",qualityJson(i.quality)},{"reason",i.reason},{"original",i.original}});}
    QJsonObject encoded{{"schemaVersion",b.captureSessionId.isEmpty()?1:2},{"projectId",b.projectId},{"revisionId",b.revisionId},{"nodeId",b.nodeId},{"streamId",b.streamId},{"epoch",b.epoch},
        {"planSha256",QString::fromLatin1(b.planSha256.toHex())},{"records",rows}};
    if (!b.captureSessionId.isEmpty()) encoded["captureSessionId"] = b.captureSessionId;
    return encoded;
}
bool decodeEvidenceBatch(QByteArrayView payload,EvidenceBatch *out,QString *error){
    if(!out||payload.isEmpty()||payload.size()>1024*1024)return fail(error,"STATISTICS_BATCH_BUDGET");
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(payload.toByteArray(),&parse);auto o=doc.object();
    QString session;
    if (o.contains("captureSessionId")) {
        session = o.take("captureSessionId").toString();
        if (!equipment::isEquipmentIdentifier(session)) return fail(error,"STATISTICS_BATCH_IDENTITY");
    }
    if(parse.error!=QJsonParseError::NoError||!exact(o,{"schemaVersion","projectId","revisionId","nodeId","streamId","epoch","planSha256","records"})||o["schemaVersion"]!=(session.isEmpty()?1:2)||!o["records"].isArray())return fail(error,"STATISTICS_BATCH_INVALID");
    EvidenceBatch b;b.captureSessionId=session;b.projectId=o["projectId"].toString();b.revisionId=o["revisionId"].toString();b.nodeId=o["nodeId"].toString();b.streamId=o["streamId"].toString();b.epoch=o["epoch"].toString();
    for(const auto &id:{b.projectId,b.revisionId,b.nodeId,b.streamId,b.epoch})if(!equipment::isEquipmentIdentifier(id))return fail(error,"STATISTICS_BATCH_IDENTITY");
    const auto sha=o["planSha256"].toString();b.planSha256=QByteArray::fromHex(sha.toLatin1());if(b.planSha256.size()!=32||QString::fromLatin1(b.planSha256.toHex())!=sha)return fail(error,"STATISTICS_BATCH_IDENTITY");
    const auto rows=o["records"].toArray();if(rows.isEmpty()||rows.size()>1024)return fail(error,"STATISTICS_BATCH_BUDGET");
    for(const auto &v:rows){const auto r=v.toObject();EvidenceRecord x;auto &i=x.input;
        if(!exact(r,{"kind","sequence","monotonicNanos","utcNanos","sourceGeneration","pointId","channelId","bindingId","value","quality","reason","original"}))return fail(error,"STATISTICS_RECORD_INVALID");
        const auto kind=kinds.indexOf(r["kind"].toString());if(kind<0||(kind==int(InputKind::Skip)&&session.isEmpty())||!number(r["sequence"],&i.sequence)||!i.sequence||!number(r["monotonicNanos"],&i.monotonicNanos)
            ||!instant(r["utcNanos"],&i.utcNanos)||!number(r["sourceGeneration"],&i.sourceGeneration)||!r["value"].isObject()||!r["quality"].isObject()||!r["original"].isObject()
            ||!r["reason"].isString()||r["reason"].toString().size()>128||!qualityDecode(r["quality"].toObject(),&i.quality))return fail(error,"STATISTICS_RECORD_INVALID");
        i.kind=InputKind(kind);i.epoch=b.epoch;i.value=r["value"].toObject();i.original=r["original"].toObject();i.reason=r["reason"].toString();
        for(const auto &key:{"pointId","channelId","bindingId"})if(!r[key].isString()||(!r[key].toString().isEmpty()&&!equipment::isEquipmentIdentifier(r[key].toString())))return fail(error,"STATISTICS_RECORD_IDENTITY");
        x.pointId=r["pointId"].toString();x.channelId=r["channelId"].toString();x.bindingId=r["bindingId"].toString();b.records.append(std::move(x));
    }
    *out=std::move(b);return true;
}
StatisticsConsumer::StatisticsConsumer(Plan p,qint64 from):m_plan(std::move(p)),m_enabledFrom(from){
    for(const auto &d:m_plan.devices){
        for(const QString role:{QStringLiteral("running"),QStringLiteral("fault")}){
            if(role==u"fault"&&!d.config.fault)continue;
            const auto point=role==u"running"?d.runningPointId:d.faultPointId;const auto &s=m_plan.sources[point];const auto key=d.equipmentId+"/"+role;
            const auto mapping=role==u"running"?d.config.running:*d.config.fault;
            m_signals.insert(key,{d.equipmentId,role,point,s.nodeId,s.channelId,SignalMachine(mapping,from)});
            m_byPoint[point].append(key);m_byChannel[s.nodeId+"/"+s.channelId].append(key);m_byNode[s.nodeId].append(key);
        }
    }
}
bool StatisticsConsumer::apply(const EvidenceBatch &batch,ConsumerStep *out,QString *error){
    EvidenceBatch b;if(!decodeEvidenceBatch(QJsonDocument(evidenceBatchJson(batch)).toJson(QJsonDocument::Compact),&b,error))return false;
    if(!out||b.projectId!=m_plan.projectId||b.revisionId!=m_plan.revisionId||b.planSha256!=m_plan.sha256||!m_byNode.contains(b.nodeId))return fail(error,"STATISTICS_PLAN_MISMATCH");
    auto position=m_positions.value(b.nodeId);const auto digest=hash(evidenceBatchJson(b));
    const auto &initial=b.records.front().input;
    const auto first=initial.sequence;
    const bool changed=position.started&&(position.streamId!=b.streamId||position.epoch!=b.epoch);
    if (changed || (!position.started && !b.captureSessionId.isEmpty())) {
        // Only a native capture with an explicit discontinuity can start a new cursor.
        if (b.captureSessionId.isEmpty() || (initial.kind!=InputKind::Gap && initial.kind!=InputKind::Baseline)
            || (changed && position.epoch==b.epoch)) return fail(error,"STATISTICS_STREAM_CHANGED");
        position=ConsumerPosition{};
        position.nextSequence=first;
    }
    if(position.started&&position.lastBatchFrom==first&&position.lastBatchSha256==digest){*out={b.nodeId,b.streamId,position.nextSequence,{},true};return true;}
    if(first!=position.nextSequence)return fail(error,"STATISTICS_SEQUENCE_GAP");
    auto signalStates=m_signals;ConsumerStep result{b.nodeId,b.streamId,position.nextSequence,{},false};
    QHash<QString,int> changeIndex;
    for(const auto &record:b.records){const auto &i=record.input;
        if(i.sequence!=position.nextSequence||i.sequence==std::numeric_limits<quint64>::max()
            ||i.monotonicNanos<position.lastMonotonicNanos||i.utcNanos<std::max(m_enabledFrom,position.lastUtcNanos))return fail(error,"STATISTICS_RECORD_ORDER");
        QStringList targets;
        if(i.kind==InputKind::Observation||i.kind==InputKind::Baseline){
            const auto source=m_plan.sources.constFind(record.pointId);
            if(source==m_plan.sources.cend()||source->nodeId!=b.nodeId||source->bindingId!=record.bindingId||source->channelId!=record.channelId
                ||i.value["kind"]!=source->valueKind||!i.sourceGeneration)return fail(error,"STATISTICS_SOURCE_MISMATCH");
            targets=m_byPoint.value(record.pointId);
        }else if(i.kind==InputKind::Unavailable){
            if(record.channelId.isEmpty())return fail(error,"STATISTICS_SCOPE_INVALID");
            if(record.pointId.isEmpty()){if(!record.bindingId.isEmpty())return fail(error,"STATISTICS_SCOPE_INVALID");targets=m_byChannel.value(b.nodeId+"/"+record.channelId);}
            else{const auto s=m_plan.sources.constFind(record.pointId);if(s==m_plan.sources.cend()||s->nodeId!=b.nodeId||s->channelId!=record.channelId||s->bindingId!=record.bindingId)return fail(error,"STATISTICS_SCOPE_INVALID");targets=m_byPoint.value(record.pointId);}
        }else{
            if(!record.pointId.isEmpty()||!record.channelId.isEmpty()||!record.bindingId.isEmpty()||i.sourceGeneration)return fail(error,"STATISTICS_SCOPE_INVALID");
            targets=m_byNode.value(b.nodeId);
        }
        if(i.kind==InputKind::Skip){
            if(b.captureSessionId.isEmpty())return fail(error,"STATISTICS_SCOPE_INVALID");
            targets.clear();
        }else if(targets.isEmpty())return fail(error,"STATISTICS_SCOPE_INVALID");
        for(const auto &key:targets){auto &signal=signalStates[key];const auto before=signal.machine.checkpoint();Step step;auto input=i;
            // A node clock fence cannot seed an unobserved point. Keep its first
            // interval unknown until a real baseline arrives.
            if(!before.started&&input.kind!=InputKind::Baseline&&input.kind!=InputKind::End)input.kind=InputKind::Gap;
            if(!signal.machine.advance(input,&step,error))return false;
            if(!changeIndex.contains(key)){changeIndex.insert(key,result.changes.size());result.changes.append({signal.equipmentId,signal.role,before,signal.machine.checkpoint(),std::move(step)});}
            else{auto &change=result.changes[changeIndex[key]];change.after=signal.machine.checkpoint();change.step.intervals+=step.intervals;change.step.edges+=step.edges;}
        }
        position.captureSessionId=b.captureSessionId;position.started=true;position.streamId=b.streamId;position.epoch=b.epoch;position.nextSequence=i.sequence+1;
        position.lastMonotonicNanos=i.monotonicNanos;position.lastUtcNanos=i.utcNanos;
    }
    position.lastBatchFrom=first;position.lastBatchSha256=digest;result.nextSequence=position.nextSequence;
    m_positions[b.nodeId]=position;m_signals=std::move(signalStates);*out=std::move(result);return true;
}
QJsonObject StatisticsConsumer::checkpoint()const{
    QJsonArray signalStates,positions;
    bool native=false;
    for(auto i=m_signals.begin();i!=m_signals.end();++i)signalStates.append(QJsonObject{{"key",i.key()},{"pointId",i->pointId},{"state",checkpointJson(i->machine.checkpoint())}});
    for(auto i=m_positions.begin();i!=m_positions.end();++i){const auto &p=i.value();QJsonObject position{{"nodeId",i.key()},{"streamId",p.streamId},{"epoch",p.epoch},{"nextSequence",QString::number(p.nextSequence)},
        {"lastMonotonicNanos",QString::number(p.lastMonotonicNanos)},{"lastUtcNanos",QString::number(p.lastUtcNanos)},{"lastBatchFrom",QString::number(p.lastBatchFrom)},{"lastBatchSha256",QString::fromLatin1(p.lastBatchSha256.toHex())}};
        if(!p.captureSessionId.isEmpty()){native=true;position["captureSessionId"]=p.captureSessionId;}
        positions.append(position);}
    return {{"schemaVersion",native?2:1},{"planSha256",QString::fromLatin1(m_plan.sha256.toHex())},{"enabledFromNanos",QString::number(m_enabledFrom)},{"signals",signalStates},{"positions",positions}};
}
bool StatisticsConsumer::restore(const QJsonObject &o,QString *error){
    const bool native=o["schemaVersion"]==2;
    qint64 from;if(!exact(o,{"schemaVersion","planSha256","enabledFromNanos","signals","positions"})||(!native&&o["schemaVersion"]!=1)
        ||o["planSha256"]!=QString::fromLatin1(m_plan.sha256.toHex())||!instant(o["enabledFromNanos"],&from)||from!=m_enabledFrom
        ||!o["signals"].isArray()||!o["positions"].isArray()||o["signals"].toArray().size()!=m_signals.size()||o["positions"].toArray().size()>m_byNode.size())return fail(error,"STATISTICS_CHECKPOINT_INVALID");
    auto signalStates=m_signals;QSet<QString> seen;QMap<QString,ConsumerPosition> positions;
    for(const auto &v:o["positions"].toArray()){auto x=v.toObject();ConsumerPosition p;
        if(x.contains("captureSessionId")){
            p.captureSessionId=x.take("captureSessionId").toString();
            if(!native||!equipment::isEquipmentIdentifier(p.captureSessionId))return fail(error,"STATISTICS_CHECKPOINT_INVALID");
        }
        const auto node=x["nodeId"].toString();
        if(!exact(x,{"nodeId","streamId","epoch","nextSequence","lastMonotonicNanos","lastUtcNanos","lastBatchFrom","lastBatchSha256"})||!m_byNode.contains(node)||positions.contains(node)
            ||!equipment::isEquipmentIdentifier(x["streamId"].toString())||!equipment::isEquipmentIdentifier(x["epoch"].toString())
            ||!number(x["nextSequence"],&p.nextSequence)||p.nextSequence<2||!number(x["lastMonotonicNanos"],&p.lastMonotonicNanos)||!instant(x["lastUtcNanos"],&p.lastUtcNanos)||p.lastUtcNanos<from
            ||!number(x["lastBatchFrom"],&p.lastBatchFrom)||!p.lastBatchFrom||p.lastBatchFrom>=p.nextSequence)return fail(error,"STATISTICS_CHECKPOINT_INVALID");
        p.streamId=x["streamId"].toString();p.epoch=x["epoch"].toString();p.started=true;p.lastBatchSha256=QByteArray::fromHex(x["lastBatchSha256"].toString().toLatin1());
        if(p.lastBatchSha256.size()!=32||QString::fromLatin1(p.lastBatchSha256.toHex())!=x["lastBatchSha256"].toString())return fail(error,"STATISTICS_CHECKPOINT_INVALID");positions.insert(node,p);
    }
    for(const auto &v:o["signals"].toArray()){const auto x=v.toObject();const auto key=x["key"].toString();Checkpoint c;
        if(!exact(x,{"key","pointId","state"})||!signalStates.contains(key)||seen.contains(key)||x["pointId"]!=signalStates[key].pointId||!decodeCheckpoint(x["state"].toObject(),&c,error)||c.enabledFromNanos!=from)return fail(error,"STATISTICS_CHECKPOINT_INVALID");
        const auto position=positions.value(signalStates[key].nodeId);
        if(c.started&&(!position.started||c.epoch!=position.epoch||c.lastSequence>=position.nextSequence||c.lastMonotonicNanos>position.lastMonotonicNanos||c.lastUtcNanos>position.lastUtcNanos))return fail(error,"STATISTICS_CHECKPOINT_POSITION");
        const auto &d=m_plan.devices[signalStates[key].equipmentId];signalStates[key].machine=SignalMachine(signalStates[key].role==u"running"?d.config.running:*d.config.fault,c);seen.insert(key);
    }
    m_signals=std::move(signalStates);m_positions=std::move(positions);return true;
}
} // namespace powercommscada::statistics
