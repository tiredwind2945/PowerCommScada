#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>
#include <type_traits>
#include <zlib.h>

namespace powercommscada::alarm {
namespace {
using Codec = integration::forward_::AlarmRecoveryAnchorCodec;
realtime::PointPartitionSnapshot pointSnapshot(const integration::forward_::AlarmRecoveryAnchor &a,
    const realtime::PointState &p) {
    realtime::PointPartitionSnapshot s;
    s.identity={a.identity.projectId,a.identity.nodeId,a.identity.instanceId,a.identity.configRevision,a.identity.streamId};
    s.snapshotId=a.snapshotId; s.sessionEpoch=a.sessionEpoch; s.nextSequence=a.pointNextSequence;
    s.availability=realtime::PartitionAvailability::Stale;
    s.points.insert(p.pointId,p); s.sourceGenerations.insert(p.bindingId,p.sourceGeneration); return s;
}
bool matchesRule(const integration::forward_::AlarmRecoveryAnchor &a,const realtime::PointState &p,const AlarmRule &r) {
    return validateAlarmRule(r) && r.projectId==a.identity.projectId && r.nodeId==a.identity.nodeId
        && r.configRevision==a.identity.configRevision && r.pointId==p.pointId && r.bindingId==p.bindingId
        && r.channelId==p.channelId && evaluateAlarmCondition(r,p,false)!=AlarmCondition::Invalid;
}
QJsonObject instant(realtime::UtcInstant t) { return {{"seconds",QString::number(t.seconds)},{"nanos",int(t.nanos)}}; }
QJsonObject typed(const realtime::TypedValue &v) {
    return std::visit([](const auto &x)->QJsonObject {
        using T=std::decay_t<decltype(x)>;
        if constexpr(std::is_same_v<T,bool>) return {{"kind","singlePoint"},{"value",x}};
        else if constexpr(std::is_same_v<T,realtime::DoublePointState>) {
            const char *n[]={"intermediate","off","on","indeterminate"}; return {{"kind","doublePoint"},{"value",n[int(x)]}};
        } else if constexpr(std::is_same_v<T,qint64>) return {{"kind","int64"},{"value",QString::number(x)}};
        else if constexpr(std::is_same_v<T,quint64>) return {{"kind","uint64"},{"value",QString::number(x)}};
        else if constexpr(std::is_same_v<T,double>) return {{"kind","float64"},{"value",x}};
        else if constexpr(std::is_same_v<T,realtime::DecimalValue>) return {{"kind","decimal"},{"coefficient",QString::number(x.coefficient)},{"scale",x.scale}};
        else if constexpr(std::is_same_v<T,realtime::EnumerationValue>) return {{"kind","enumeration"},{"code",x.code}};
        else return {{"kind","text"},{"value",x}};
    },v);
}
QJsonObject pointJson(const realtime::PointState &p) {
    const char *v[]={"good","suspect","bad"}, *f[]={"fresh","stale","unknown"};
    const char *precision[]={"second","millisecond","microsecond","nanosecond","unknown"};
    QJsonObject q{{"validity",v[int(p.quality.validity)]},{"freshness",f[int(p.quality.freshness)]},
        {"test",p.quality.test},{"substituted",p.quality.substituted},{"raw",QJsonValue::Null}};
    if(p.quality.raw) q["raw"]=QJsonObject{{"protocol",p.quality.raw->protocol},{"bits",QString::number(p.quality.raw->bits)}};
    QJsonValue source=QJsonValue::Null;
    if(p.sourceTime) { auto t=instant(p.sourceTime->instant); t["precision"]=precision[int(p.sourceTime->precision)];
        t["trust"]=p.sourceTime->trusted?"trusted":"untrusted"; source=t; }
    return {{"pointId",p.pointId},{"bindingId",p.bindingId},{"channelId",p.channelId},
        {"sourceGeneration",QString::number(p.sourceGeneration)},{"value",typed(p.value)},{"quality",q},
        {"sourceTime",source},{"receivedTime",instant(p.receivedTime)}};
}
bool integer(const QJsonValue &v,quint64 *out) {
    static const QRegularExpression p(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    if(!v.isString() || !p.match(v.toString()).hasMatch()) return false;
    bool ok=false; *out=v.toString().toULongLong(&ok); return ok;
}
QByteArray storedSnapshot(QByteArray bytes,int *version) {
    *version=1;
    if(bytes.size()<=MaximumAlarmAnchorSnapshotBytes)return bytes;
    if(bytes.size()>MaximumAlarmAnchorDecodedSnapshotBytes)return {};
    // Keep the durable byte budget. Large admitted point directories use a
    // lossless envelope, while small existing records retain their exact bytes.
    *version=2;auto compressed=qCompress(bytes,3);
    return compressed.size()<=MaximumAlarmAnchorSnapshotBytes?compressed:QByteArray{};
}
bool expandSnapshot(const QByteArray &bytes,QByteArray *out) {
    if(bytes.size()<=4||bytes.size()>MaximumAlarmAnchorSnapshotBytes)return false;
    const auto size=qFromBigEndian<quint32>(bytes.constData());
    if(!size||size>MaximumAlarmAnchorDecodedSnapshotBytes)return false;
    // qUncompress can grow beyond its length hint. Use a fixed output buffer
    // and require an exact complete stream, including no trailing bytes.
    QByteArray expanded(qsizetype(size),Qt::Uninitialized);
    z_stream stream{};
    stream.next_in=reinterpret_cast<Bytef *>(const_cast<char *>(bytes.constData()+4));
    stream.avail_in=uInt(bytes.size()-4);
    stream.next_out=reinterpret_cast<Bytef *>(expanded.data());stream.avail_out=size;
    if(inflateInit(&stream)!=Z_OK)return false;
    const auto status=inflate(&stream,Z_FINISH);
    const bool valid=status==Z_STREAM_END&&stream.total_out==size&&stream.avail_in==0;
    inflateEnd(&stream);
    if(valid)*out=std::move(expanded);
    return valid;
}
}
QByteArray encodeAlarmAnchorPoint(const integration::forward_::AlarmRecoveryAnchor &a,const realtime::PointState &p) {
    if(const auto *dp=std::get_if<realtime::DoublePointState>(&p.value); dp && (int(*dp)<0 || int(*dp)>3)) return {};
    QByteArray b; if(!Codec::validate(a) || !p.sourceGeneration
        || !realtime::PointPartitionCheckpointCodec::encode(pointSnapshot(a,p),&b) || b.size()>32*1024) return {}; return b;
}
bool decodeAlarmAnchorPoint(const integration::forward_::AlarmRecoveryAnchor &a,QByteArrayView b,realtime::PointState *out) {
    realtime::PointPartitionSnapshot s;
    if(!out || b.isEmpty() || b.size()>32*1024 || !Codec::validate(a)
        || !realtime::PointPartitionCheckpointCodec::decode(b,&s) || s.points.size()!=1 || s.sourceGenerations.size()!=1) return false;
    s.availability=realtime::PartitionAvailability::Current;
    // This indexed payload is a real observation, not the full catalog. The
    // enclosing archive owns and validates the coverage commitment.
    auto pointAnchor=a;pointAnchor.catalogDigest.clear();
    if(!Codec::matchesSnapshot(pointAnchor,s,a.chunksSha256) || !s.points.cbegin()->sourceGeneration) return false;
    *out=s.points.cbegin().value(); return true;
}
bool validateAlarmRecoveryAnchorRecord(const AlarmRecoveryAnchorRecord &r) {
    auto s=r.snapshot; s.availability=realtime::PartitionAvailability::Current;
    if(!Codec::matchesSnapshot(r.anchor,s,r.anchor.chunksSha256) || r.rules.size()>MaximumAlarmAnchorRules) return false;
    QByteArray b;int version=1;
    if(!realtime::PointPartitionCheckpointCodec::encode(r.snapshot,&b)||storedSnapshot(std::move(b),&version).isEmpty())return false;
    for(const auto &p:r.snapshot.points) if(!p.sourceGeneration || encodeAlarmAnchorPoint(r.anchor,p).isEmpty()) return false;
    for(auto it=r.snapshot.sourceGenerations.cbegin();it!=r.snapshot.sourceGenerations.cend();++it) if(!it.value()) return false;
    QSet<QString> ids;
    for(const auto &rule:r.rules) {
        if(ids.contains(rule.ruleId))return false;
        if(r.snapshot.coverage){
            if(!validateAlarmRule(rule)||rule.calculation||connectionAlarm(rule)
                ||rule.projectId!=r.anchor.identity.projectId||rule.nodeId!=r.anchor.identity.nodeId
                ||rule.configRevision!=r.anchor.identity.configRevision)return false;
            auto references=alarmRuleReferences(rule);
            references.append({rule.ruleId,rule.pointId,rule.bindingId,rule.channelId});
            for(const auto &ref:references){
                const auto entry=r.snapshot.coverage->entries.constFind(ref.pointId);
                if(entry==r.snapshot.coverage->entries.cend()||entry->binding.bindingId!=ref.bindingId
                    ||entry->binding.channelId!=ref.channelId)return false;
            }
            if(r.snapshot.points.contains(rule.pointId)&&rule.kind!=AlarmConditionKind::CrossPoint
                &&!matchesRule(r.anchor,r.snapshot.points.value(rule.pointId),rule))return false;
        }else if(!r.snapshot.points.contains(rule.pointId)
            || !matchesRule(r.anchor,r.snapshot.points.value(rule.pointId),rule)) return false;
        ids.insert(rule.ruleId);
    }
    return true;
}
QByteArray encodeAlarmRecoveryAnchorRecord(const AlarmRecoveryAnchorRecord &r) {
    if(!validateAlarmRecoveryAnchorRecord(r)) return {};
    // Persist only archival availability. Session identity is retained as evidence.
    auto s=r.snapshot; s.availability=realtime::PartitionAvailability::Stale; QByteArray b;
    if(!realtime::PointPartitionCheckpointCodec::encode(s,&b)) return {};
    int version=1;b=storedSnapshot(std::move(b),&version);if(b.isEmpty())return {};
    if(s.coverage)version+=2;
    QJsonArray rules; for(const auto &rule:r.rules) rules.append(QJsonDocument::fromJson(encodeAlarmRule(rule)).object());
    auto bytes=QJsonDocument(QJsonObject{{"schemaVersion",version},{"ordinal",QString::number(r.ordinal)},
        {"anchor",Codec::json(r.anchor)},{"snapshot",QString::fromLatin1(b.toBase64())},{"rules",rules}}).toJson(QJsonDocument::Compact);
    return bytes.size()<=MaximumAlarmAnchorRecordBytes?bytes:QByteArray{};
}
bool decodeAlarmRecoveryAnchorRecord(QByteArrayView b,AlarmRecoveryAnchorRecord *out) {
    if(!out || b.isEmpty() || b.size()>MaximumAlarmAnchorRecordBytes) return false;
    QJsonParseError parse; auto d=QJsonDocument::fromJson(b.toByteArray(),&parse); auto o=d.object(); AlarmRecoveryAnchorRecord r;
    const auto version=o["schemaVersion"].toInt();
    if(parse.error!=QJsonParseError::NoError || !d.isObject() || o.size()!=5 || version<1||version>4||o["schemaVersion"]!=QJsonValue(version)
        || !integer(o["ordinal"],&r.ordinal) || !o["anchor"].isObject() || !o["snapshot"].isString()
        || !o["rules"].isArray() || !Codec::decode(QJsonDocument(o["anchor"].toObject()).toJson(QJsonDocument::Compact),&r.anchor)) return false;
    const auto encoded=o["snapshot"].toString().toLatin1(); auto bytes=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
    if(bytes.toBase64()!=encoded||bytes.size()>MaximumAlarmAnchorSnapshotBytes)return false;
    if(version==2||version==4){QByteArray expanded;if(!expandSnapshot(bytes,&expanded))return false;bytes=std::move(expanded);}
    if(!realtime::PointPartitionCheckpointCodec::decode(bytes,&r.snapshot))return false;
    if(r.snapshot.coverage.has_value()!=(version>=3)||r.anchor.catalogDigest.isEmpty()==(version>=3))return false;
    const auto rules=o["rules"].toArray(); if(rules.size()>MaximumAlarmAnchorRules) return false;
    for(const auto &v:rules) { AlarmRule rule; if(!v.isObject() || !decodeAlarmRule(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact),&rule)) return false; r.rules.append(rule); }
    if(!validateAlarmRecoveryAnchorRecord(r)) return false;
    r.snapshot.availability=realtime::PartitionAvailability::Stale; *out=std::move(r); return true;
}
bool validateAlarmRecoveryAnchorView(const AlarmRecoveryAnchorView &v) {
    if(!v.ordinal || !Codec::validate(v.anchor) || encodeAlarmAnchorPoint(v.anchor,v.point).isEmpty()
        || !v.receivedNextSequence || !v.consumerNextSequence || v.consumerNextSequence>v.receivedNextSequence
        || v.pointRules.size()>MaximumAlarmAnchorRules) return false;
    const auto status=v.receivedNextSequence<v.anchor.eventReplayFrom?AlarmAnchorInputStatus::Gap
        :v.receivedNextSequence>=v.anchor.eventNextSequence?AlarmAnchorInputStatus::Covered:AlarmAnchorInputStatus::Pending;
    if(v.inputStatus!=status) return false;
    QSet<QString> ids; for(const auto &r:v.pointRules) { if(ids.contains(r.ruleId) || !matchesRule(v.anchor,v.point,r)) return false; ids.insert(r.ruleId); }
    return true;
}
QJsonObject encodeAlarmRecoveryAnchorViewJson(const AlarmRecoveryAnchorView &v) {
    if(!validateAlarmRecoveryAnchorView(v)) return {};
    QJsonArray rules; for(const auto &r:v.pointRules) rules.append(QJsonObject{{"ruleId",r.ruleId},{"ruleVersion",r.ruleVersion},
        {"sha256",QString::fromLatin1(alarmRuleFingerprint(r))}});
    const char *status=v.inputStatus==AlarmAnchorInputStatus::Gap?"gap":v.inputStatus==AlarmAnchorInputStatus::Covered?"covered":"pending";
    return {{"ordinal",QString::number(v.ordinal)},{"anchor",Codec::json(v.anchor)},{"point",pointJson(v.point)},
        {"ruleFingerprints",rules},{"receivedNextSequence",QString::number(v.receivedNextSequence)},
        {"consumerNextSequence",QString::number(v.consumerNextSequence)},{"inputStatus",status}};
}
} // namespace powercommscada::alarm
