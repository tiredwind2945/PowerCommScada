#pragma once
#include "ChannelState.h"
#include <QCryptographicHash>
#include <QMetaType>
#include <QVector>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace PowerComm::ForwardWire::Recovery {
inline constexpr qsizetype MaximumRecordBytes=64*1024;
inline constexpr qsizetype MaximumBatchBytes=1024*1024;
inline constexpr qsizetype MaximumBatchRecords=1024;
inline constexpr qsizetype MaximumInFlightFrames=4;
inline constexpr qsizetype MaximumGroupFrames=4;
inline constexpr qsizetype MaximumGroupRecords=MaximumGroupFrames*MaximumBatchRecords;
inline constexpr qsizetype MaximumGroupBytes=MaximumGroupFrames*MaximumBatchBytes;
inline constexpr qsizetype MaximumInFlightBytes=4*MaximumBatchBytes;
inline constexpr qsizetype MaximumPendingFrames=16;
inline constexpr qsizetype MaximumPendingBytes=16*MaximumBatchBytes;
inline constexpr int GroupWaitMilliseconds=5;
inline constexpr qsizetype MaximumDeferredStreams=64;
inline const QString TransportCapability=QStringLiteral("recoveryObservationTransportV2");
inline bool keys(const QJsonObject &o,std::initializer_list<const char*> names) {
    if(o.size()!=qsizetype(names.size()))return false;
    for(const auto name:names)if(!o.contains(QLatin1StringView(name)))return false;
    return true;
}
inline bool signed64(const QJsonValue &v) {
    if(!v.isString())return false;bool ok=false;const auto n=v.toString().toLongLong(&ok);
    return ok&&QString::number(n)==v.toString();
}
inline bool quality(const QJsonValue &v) {
    if(!v.isObject())return false;const auto o=v.toObject();
    if(!keys(o,{"validity","freshness","test","substituted","raw"})
        ||!QSet<QString>{"good","suspect","bad"}.contains(o["validity"].toString())
        ||!QSet<QString>{"fresh","stale","unknown"}.contains(o["freshness"].toString())
        ||!o["test"].isBool()||!o["substituted"].isBool())return false;
    if(o["raw"].isNull())return true;
    const auto raw=o["raw"].toObject();return o["raw"].isObject()&&keys(raw,{"protocol","bits"})
        &&identifier(raw["protocol"].toString())&&uint64(raw["bits"],false);
}
inline bool typedValue(const QJsonValue &v) {
    if(!v.isObject())return false;const auto o=v.toObject();const auto kind=o["kind"].toString();
    if(kind=="decimal")return keys(o,{"kind","coefficient","scale"})&&signed64(o["coefficient"])
        &&o["scale"].isDouble()&&o["scale"].toDouble()==o["scale"].toInt(-1)&&o["scale"].toInt(-1)>=0&&o["scale"].toInt(-1)<=18;
    if(kind=="enumeration")return keys(o,{"kind","code"})&&o["code"].isString()&&!o["code"].toString().isEmpty()&&o["code"].toString().size()<=128;
    if(!keys(o,{"kind","value"}))return false;
    if(kind=="singlePoint")return o["value"].isBool();
    if(kind=="doublePoint")return QSet<QString>{"intermediate","off","on","indeterminate"}.contains(o["value"].toString());
    if(kind=="int64")return signed64(o["value"]);
    if(kind=="uint64")return uint64(o["value"],false);
    if(kind=="float64")return o["value"].isDouble()&&std::isfinite(o["value"].toDouble());
    return kind=="text"&&o["value"].isString()&&o["value"].toString().size()<=4096;
}
inline bool sourceTime(const QJsonValue &v) {
    if(v.isNull())return true;if(!v.isObject())return false;auto o=v.toObject();
    if(!keys(o,{"seconds","nanos","precision","trust"}))return false;
    const auto precision=o.take("precision").toString(),trust=o.take("trust").toString();
    if(!instant(o)||!QSet<QString>{"trusted","untrusted"}.contains(trust)
        ||!QSet<QString>{"second","millisecond","microsecond","nanosecond","unknown"}.contains(precision))return false;
    const auto n=o["nanos"].toInt();return (precision!="second"||n==0)
        &&(precision!="millisecond"||n%1000000==0)&&(precision!="microsecond"||n%1000==0);
}
inline bool point(const QJsonValue &v) {
    if(!v.isObject())return false;const auto o=v.toObject();
    if(!keys(o,{"pointId","bindingId","channelId","sourceGeneration","sequence","value","quality","sourceTime","receivedTime"}))return false;
    for(const auto k:{"pointId","bindingId","channelId"})if(!identifier(o[k].toString()))return false;
    return uint64(o["sourceGeneration"])&&uint64(o["sequence"])&&typedValue(o["value"])
        &&quality(o["quality"])&&sourceTime(o["sourceTime"])&&instant(o["receivedTime"]);
}
inline bool context(const QJsonObject &o) {
    if(!keys(o,{"projectId","nodeId","configRevision","captureId","monotonicEpoch"}))return false;
    for(const auto k:{"projectId","nodeId","configRevision","captureId","monotonicEpoch"})
        if(!identifier(o[k].toString()))return false;
    return true;
}
namespace detail {
inline bool recordV1Fields(const QJsonObject &o) {
    if(!keys(o,{"schemaVersion","streamId","sequence","context","kind","storeSequence","monotonicNanos","point","reason"})
        ||o["schemaVersion"]!=QJsonValue(1)||!identifier(o["streamId"].toString())
        ||!uint64(o["sequence"])||!o["context"].isObject()||!context(o["context"].toObject())
        ||!uint64(o["storeSequence"],false)||!uint64(o["monotonicNanos"],false))return false;
    if(o["kind"]==QJsonValue("observation"))return point(o["point"])&&o["reason"]==QJsonValue("");
    if(o["kind"]!=QJsonValue("gap")||!o["point"].isNull()
        ||!QSet<QString>{"captureStarted","processInterrupted","capacityExceeded","storageFailure","sourceDiscontinuity","captureStopped"}.contains(o["reason"].toString()))return false;
    return o["reason"]!=QJsonValue("captureStarted")||(o["sequence"]==QJsonValue("1")&&o["storeSequence"]==QJsonValue("0")&&o["monotonicNanos"]==QJsonValue("0"));
}
} // namespace detail
inline bool fence(const QJsonObject &o) {
    if(!keys(o,{"schemaVersion","observedTime","previousSequence","previousMonotonicNanos","nodeState","sources","channels"})
        ||o["schemaVersion"]!=QJsonValue(1)||!instant(o["observedTime"])||!uint64(o["previousSequence"],false)||!uint64(o["previousMonotonicNanos"],false)
        ||!QSet<QString>{"running","unknown"}.contains(o["nodeState"].toString())||!o["sources"].isArray()||!o["channels"].isArray())return false;
    if(o["previousSequence"]==QJsonValue("0")&&o["previousMonotonicNanos"]!=QJsonValue("0"))return false;
    const auto sources=o["sources"].toArray(),channels=o["channels"].toArray();if(sources.isEmpty()||sources.size()>128||channels.isEmpty()||channels.size()>128)return false;
    QSet<QString> channelIds,bindingIds;QString prior;
    for(const auto &v:channels){if(!channel(v))return false;const auto id=v.toObject()["channelId"].toString();if(!prior.isEmpty()&&id<=prior)return false;prior=id;channelIds.insert(id);}
    prior.clear();for(const auto &v:sources){if(!v.isObject())return false;const auto s=v.toObject();
        if(!keys(s,{"pointId","bindingId","channelId","sourceGeneration","lastRawSequence","lastStoreSequence","lastMonotonicNanos","validity"})
            ||!identifier(s["pointId"].toString())||!identifier(s["bindingId"].toString())||!channelIds.contains(s["channelId"].toString())
            ||!uint64(s["sourceGeneration"],false)||!uint64(s["lastRawSequence"],false)||!uint64(s["lastStoreSequence"],false)||!uint64(s["lastMonotonicNanos"],false)
            ||!QSet<QString>{"valid","invalid","unknown","baseline"}.contains(s["validity"].toString())||(!prior.isEmpty()&&s["pointId"].toString()<=prior)
            ||bindingIds.contains(s["bindingId"].toString()))return false;
        if(s["validity"]==QJsonValue("valid")&&(!s["sourceGeneration"].toString().toULongLong()||!s["lastStoreSequence"].toString().toULongLong()||!s["lastRawSequence"].toString().toULongLong()))return false;
        if(s["validity"]==QJsonValue("baseline")&&(!s["sourceGeneration"].toString().toULongLong()||s["lastRawSequence"]!=QJsonValue("0")||s["lastStoreSequence"]!=QJsonValue("0")||s["lastMonotonicNanos"]!=QJsonValue("0")))return false;
        prior=s["pointId"].toString();bindingIds.insert(s["bindingId"].toString());
    }
    return true;
}
inline bool sourcePositions(const QJsonObject &positions,quint64 next,quint64 store,quint64 mono) {
    if(positions.size()>128)return false;QSet<QString> bindings;
    for(auto it=positions.constBegin();it!=positions.constEnd();++it){const auto o=it.value().toObject();if(!it.value().isObject()||!keys(o,{"pointId","bindingId","channelId","sourceGeneration","lastRawSequence","lastStoreSequence","lastMonotonicNanos"})||o["pointId"]!=QJsonValue(it.key())||!identifier(it.key())||!identifier(o["bindingId"].toString())||!identifier(o["channelId"].toString())||bindings.contains(o["bindingId"].toString()))return false;
        for(const auto key:{"sourceGeneration","lastRawSequence","lastStoreSequence"})if(!uint64(o[key]))return false;
        if(!uint64(o["lastMonotonicNanos"],false)||o["lastRawSequence"].toString().toULongLong()>=next||o["lastStoreSequence"].toString().toULongLong()>store||o["lastMonotonicNanos"].toString().toULongLong()>mono)return false;bindings.insert(o["bindingId"].toString());
    }return true;
}
namespace detail {
inline bool recordFields(const QJsonObject &o) {
    if(o["schemaVersion"]==QJsonValue(1))return recordV1Fields(o);
    if(o["schemaVersion"]!=QJsonValue(2)||o.size()!=10||!o.contains("fence"))return false;
    if(o["kind"]==QJsonValue("observation")||o["kind"]==QJsonValue("gap")){
        if(!o["fence"].isNull())return false;
        auto original=o;original.remove("fence");original["schemaVersion"]=1;
        return recordV1Fields(original);
    }
    if(!keys(o,{"schemaVersion","streamId","sequence","context","kind","storeSequence","monotonicNanos","point","reason","fence"})
        ||(o["kind"]!=QJsonValue("clockFence")&&o["kind"]!=QJsonValue("sourceValidity"))||!identifier(o["streamId"].toString())||!uint64(o["sequence"])
        ||!context(o["context"].toObject())||!uint64(o["storeSequence"],false)||!uint64(o["monotonicNanos"],false)||!o["point"].isNull()||o["reason"]!=QJsonValue("")
        ||!o["fence"].isObject()||!fence(o["fence"].toObject()))return false;
    const auto f=o["fence"].toObject();if(f["previousSequence"].toString().toULongLong()>=o["sequence"].toString().toULongLong()||f["previousMonotonicNanos"].toString().toULongLong()>o["monotonicNanos"].toString().toULongLong())return false;
    for(const auto &v:f["sources"].toArray()){const auto s=v.toObject();if(s["lastRawSequence"].toString().toULongLong()>=o["sequence"].toString().toULongLong()||s["lastStoreSequence"].toString().toULongLong()>o["storeSequence"].toString().toULongLong()||s["lastMonotonicNanos"].toString().toULongLong()>o["monotonicNanos"].toString().toULongLong())return false;}
    return true;
}
} // namespace detail
inline QByteArray encode(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
// Validate the bounded fields first. Size, storage and hashing all use the
// original record, including schema 2's fence field even when it is null.
inline bool recordWithBytes(const QJsonObject &o,QByteArray *canonical){
    if(canonical)canonical->clear();
    if(!detail::recordFields(o))return false;
    auto bytes=encode(o);
    if(bytes.isEmpty()||bytes.size()>MaximumRecordBytes)return false;
    if(canonical)*canonical=std::move(bytes);
    return true;
}
inline bool record(const QJsonObject &o){return recordWithBytes(o,nullptr);}
inline bool recordV1(const QJsonObject &o){return o["schemaVersion"]==QJsonValue(1)&&record(o);}
inline QByteArray digest(const QJsonObject &o){return QCryptographicHash::hash(encode(o),QCryptographicHash::Sha256).toHex();}
inline bool batch(const QJsonObject &o,qsizetype *canonicalBytes=nullptr,QByteArray *encodedBatch=nullptr){
    if(encodedBatch)encodedBatch->clear();
    if(!keys(o,{"protocolVersion","schemaVersion","messageType","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId","records"})
        ||o["protocolVersion"]!=QJsonValue("1")||(o["schemaVersion"]!=QJsonValue(1)&&o["schemaVersion"]!=QJsonValue(2))||o["messageType"]!=QJsonValue("RecoveryObservationBatch")||!uint64(o["sessionEpoch"])||!o["records"].isArray())return false;
    for(const auto k:{"projectId","nodeId","instanceId","configRevision","streamId"})if(!identifier(o[k].toString()))return false;
    const auto rows=o["records"].toArray();if(rows.isEmpty()||rows.size()>MaximumBatchRecords)return false;
    // Compact JSON adds exactly the record bytes and N-1 commas to the
    // empty envelope. Never allocate a whole frame just to measure it.
    auto envelope=o;envelope["records"]=QJsonArray{};
    const auto empty=encode(envelope);
    auto bytes=empty.size()+rows.size()-1;
    if(bytes>MaximumBatchBytes)return false;
    QByteArray frame;
    qsizetype suffix=0;
    if(encodedBatch){
        // The only array in the validated envelope is records. Reuse the
        // exact compact bytes checked below, including escaped UTF-8.
        const auto marker=QByteArrayLiteral("\"records\":[]");
        const auto index=empty.indexOf(marker);
        if(index<0)return false;
        suffix=index+marker.size()-1;
        frame.reserve(qMin(MaximumBatchBytes,bytes+rows.size()*768));
        frame.append(empty.constData(),suffix);
    }
    quint64 next=0;
    const auto expectedContext=rows.first().toObject()["context"].toObject();
    for(const auto &v:rows){
        const auto r=v.toObject();
        QByteArray canonical;
        if(!v.isObject()||!recordWithBytes(r,&canonical)||canonical.size()>MaximumBatchBytes-bytes)return false;
        bytes+=canonical.size();
        const auto c=r["context"].toObject();const auto n=r["sequence"].toString().toULongLong();
        if(c!=expectedContext||r["schemaVersion"]!=o["schemaVersion"]||r["streamId"]!=o["streamId"]||c["projectId"]!=o["projectId"]||c["nodeId"]!=o["nodeId"]||n==std::numeric_limits<quint64>::max()||(next&&n!=next))return false;
        if(encodedBatch){
            if(next)frame.append(',');
            frame.append(canonical);
        }
        next=n+1;
    }
    if(encodedBatch){
        frame.append(empty.constData()+suffix,empty.size()-suffix);
        if(frame.size()!=bytes)return false;
        *encodedBatch=std::move(frame);
    }
    if(canonicalBytes)*canonicalBytes=bytes;
    return true;
}
// This value can only contain a fully validated batch. Sharing it within a
// process preserves the validation boundary without parsing/encoding the same
// frame at every handoff. Wire-byte accounting remains the receiver's concern.
class ValidatedBatch final {
public:
    static std::optional<ValidatedBatch> fromObject(const QJsonObject &object) {
        qsizetype bytes=0;
        if(!batch(object,&bytes))return std::nullopt;
        return ValidatedBatch(object,bytes);
    }
    static std::optional<ValidatedBatch> fromBytes(const QByteArray &payload) {
        if(payload.size()>MaximumBatchBytes)return std::nullopt;
        QJsonParseError error;
        const auto document=QJsonDocument::fromJson(payload,&error);
        if(error.error!=QJsonParseError::NoError||!document.isObject())return std::nullopt;
        return fromObject(document.object());
    }
    const QJsonObject &object()const{return m_object;}
    qsizetype encodedSize()const{return m_encodedBytes;}
    // All member frames have the same compact envelope. Joining two nonempty
    // record arrays adds exactly one comma and removes one copy of that empty
    // envelope; this remains exact for escaped and UTF-8 record contents.
    bool append(const ValidatedBatch &additional) {
        if(m_envelope!=additional.m_envelope||m_context!=additional.m_context
            ||m_nextSequence!=additional.m_firstSequence
            ||m_count+additional.m_count>MaximumBatchRecords)return false;
        const auto bytes=m_encodedBytes+additional.m_encodedBytes-m_emptyEnvelopeBytes+1;
        if(bytes>MaximumBatchBytes)return false;
        auto rows=m_object["records"].toArray();
        for(const auto &record:additional.m_object["records"].toArray())rows.append(record);
        m_object["records"]=std::move(rows);
        m_count+=additional.m_count;m_nextSequence=additional.m_nextSequence;m_encodedBytes=bytes;
        return true;
    }
private:
    ValidatedBatch(QJsonObject object,qsizetype bytes):m_object(std::move(object)),m_envelope(m_object),m_encodedBytes(bytes) {
        const auto rows=m_object["records"].toArray();
        m_envelope.remove("records");
        auto empty=m_envelope;empty["records"]=QJsonArray{};m_emptyEnvelopeBytes=encode(empty).size();
        m_context=rows.first().toObject()["context"].toObject();m_count=rows.size();
        m_firstSequence=rows.first().toObject()["sequence"].toString().toULongLong();
        m_nextSequence=rows.last().toObject()["sequence"].toString().toULongLong()+1;
    }
    QJsonObject m_object,m_envelope,m_context;
    qsizetype m_encodedBytes=0,m_emptyEnvelopeBytes=0,m_count=0;
    quint64 m_firstSequence=0,m_nextSequence=0;
};

// Center-only transaction input. It has no wire decoder/encoder and cannot be
// converted to ValidatedBatch: each original frame keeps its admission budget.
class ValidatedGroup final {
public:
    explicit ValidatedGroup(const ValidatedBatch &first)
        :m_frames{first},m_records(first.object()["records"].toArray()),
         m_envelope(first.object()),m_context(m_records.first().toObject()["context"].toObject()),
         m_nextSequence(m_records.last().toObject()["sequence"].toString().toULongLong()+1),
         m_encodedBytes(first.encodedSize()) {m_envelope.remove("records");}
    bool append(const ValidatedBatch &additional) {
        const auto &object=additional.object();auto envelope=object;envelope.remove("records");
        const auto rows=object["records"].toArray();
        if(m_frames.size()>=MaximumGroupFrames||m_records.size()+rows.size()>MaximumGroupRecords
            ||m_encodedBytes+additional.encodedSize()>MaximumGroupBytes||envelope!=m_envelope
            ||rows.first().toObject()["context"].toObject()!=m_context
            ||rows.first().toObject()["sequence"].toString().toULongLong()!=m_nextSequence)return false;
        for(const auto &record:rows)m_records.append(record);
        m_frames.append(additional);m_encodedBytes+=additional.encodedSize();
        m_nextSequence=rows.last().toObject()["sequence"].toString().toULongLong()+1;
        return true;
    }
    const QVector<ValidatedBatch> &frames()const{return m_frames;}
    const QJsonArray &records()const{return m_records;}
    QString streamId()const{return m_envelope["streamId"].toString();}
    qsizetype frameCount()const{return m_frames.size();}
    qsizetype recordCount()const{return m_records.size();}
    qsizetype encodedSize()const{return m_encodedBytes;}
private:
    QVector<ValidatedBatch> m_frames;
    QJsonArray m_records;
    QJsonObject m_envelope,m_context;
    quint64 m_nextSequence=0;
    qsizetype m_encodedBytes=0;
};

inline QJsonObject receipt(const QJsonObject &batch,const QString &checkpoint,quint64 next){auto o=batch;o.remove("records");o["messageType"]="RecoveryObservationAck";o["nextSequence"]=QString::number(next);o["checkpointId"]=checkpoint;o["level"]="locallyPersisted";return o;}
inline bool ack(const QJsonObject &o){if(!keys(o,{"protocolVersion","schemaVersion","messageType","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId","nextSequence","checkpointId","level"})
    ||o["protocolVersion"]!=QJsonValue("1")||(o["schemaVersion"]!=QJsonValue(1)&&o["schemaVersion"]!=QJsonValue(2))||o["messageType"]!=QJsonValue("RecoveryObservationAck")||o["level"]!=QJsonValue("locallyPersisted")||!uint64(o["sessionEpoch"])||!uint64(o["nextSequence"]))return false;
    for(const auto k:{"projectId","nodeId","instanceId","configRevision","streamId","checkpointId"})if(!identifier(o[k].toString()))return false;return true;}
inline QJsonObject deferred(QJsonObject envelope){
    for(const auto k:{"records","nextSequence","checkpointId","level"})envelope.remove(k);
    envelope["messageType"]="RecoveryObservationDeferred";envelope["reason"]="publishedSourceUnavailable";return envelope;
}
inline bool validDeferred(const QJsonObject &o){
    if(!keys(o,{"protocolVersion","schemaVersion","messageType","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId","reason"})
        ||o["protocolVersion"]!=QJsonValue("1")||(o["schemaVersion"]!=QJsonValue(1)&&o["schemaVersion"]!=QJsonValue(2))
        ||o["messageType"]!=QJsonValue("RecoveryObservationDeferred")||o["reason"]!=QJsonValue("publishedSourceUnavailable")||!uint64(o["sessionEpoch"]))return false;
    for(const auto k:{"projectId","nodeId","instanceId","configRevision","streamId"})if(!identifier(o[k].toString()))return false;return true;
}
inline bool cursor(const QJsonObject &c){return keys(c,{"streamId","context","nextSequence","lastStoreSequence","storeThroughSequence","monotonicNanos"})&&identifier(c["streamId"].toString())&&context(c["context"].toObject())&&uint64(c["nextSequence"])&&uint64(c["lastStoreSequence"],false)&&uint64(c["storeThroughSequence"],false)&&uint64(c["monotonicNanos"],false)&&c["storeThroughSequence"].toString().toULongLong()>=c["lastStoreSequence"].toString().toULongLong();}
inline bool boundary(const QJsonObject &o){
    if(!keys(o,{"protocolVersion","schemaVersion","messageType","boundaryId","anchorId","projectId","nodeId","instanceId","configRevision","sessionEpoch","pointStreamId","snapshotId","snapshotChunksSha256","cursor"})
        ||o["protocolVersion"]!=QJsonValue("1")||o["schemaVersion"]!=QJsonValue(1)||o["messageType"]!=QJsonValue("RecoveryObservationBoundary")||!uint64(o["sessionEpoch"]))return false;
    for(const auto k:{"boundaryId","anchorId","projectId","nodeId","instanceId","configRevision","pointStreamId","snapshotId"})if(!identifier(o[k].toString()))return false;
    const auto sha=o["snapshotChunksSha256"].toString().toLatin1();if(sha.size()!=64||QByteArray::fromHex(sha).toHex()!=sha)return false;
    const auto c=o["cursor"].toObject();if(!o["cursor"].isObject()||!keys(c,{"streamId","context","nextSequence","lastStoreSequence","storeThroughSequence","monotonicNanos"})
        ||!identifier(c["streamId"].toString())||!context(c["context"].toObject())||!uint64(c["nextSequence"])||!uint64(c["lastStoreSequence"],false)||!uint64(c["storeThroughSequence"],false)||!uint64(c["monotonicNanos"],false)
        ||c["storeThroughSequence"].toString().toULongLong()<c["lastStoreSequence"].toString().toULongLong())return false;
    const auto ctx=c["context"].toObject();for(const auto k:{"projectId","nodeId","configRevision"})if(ctx[k]!=o[k])return false;
    return encode(o).size()<=16*1024;
}
} // namespace PowerComm::ForwardWire::Recovery
Q_DECLARE_METATYPE(PowerComm::ForwardWire::Recovery::ValidatedBatch)
