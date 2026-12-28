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
    if(!v.isString())return false;
    const auto text=v.toString();
    bool ok=false;
    const auto n=text.toLongLong(&ok);
    return ok&&QString::number(n)==text;
}
namespace detail {
// These short, fixed vocabularies are checked for every raw record. Compare
// borrowed strings without materializing QStrings or allocating a hash table.
inline bool oneOf(const QJsonValue &value,std::initializer_list<QAnyStringView> choices) {
    if(!value.isString())return false;
    const auto text=value.toStringView();
    for(const auto choice:choices)if(text==choice)return true;
    return false;
}
} // namespace detail
inline bool quality(const QJsonValue &v) {
    // Each field below rejects Undefined. An exact size check thus rejects
    // unknown keys without first looking up every required key twice.
    const auto o=v.toObject();
    if(o.size()!=5||!detail::oneOf(o[u"validity"],{u"good",u"suspect",u"bad"})
        ||!detail::oneOf(o[u"freshness"],{u"fresh",u"stale",u"unknown"})
        ||!o[u"test"].isBool()||!o[u"substituted"].isBool())return false;
    const auto rawValue=o[u"raw"];
    if(rawValue.isNull())return true;
    const auto raw=rawValue.toObject();
    return raw.size()==2&&identifier(raw[u"protocol"].toString())&&uint64(raw[u"bits"],false);
}
inline bool typedValue(const QJsonValue &v) {
    const auto o=v.toObject();
    const auto kindValue=o[u"kind"];
    const auto kind=kindValue.toStringView();
    if(kind==u"decimal"){
        const auto scale=o[u"scale"];
        const auto n=scale.toInt(-1);
        return o.size()==3&&signed64(o[u"coefficient"])&&scale.isDouble()
            &&scale.toDouble()==n&&n>=0&&n<=18;
    }
    if(o.size()!=2)return false;
    if(kind==u"enumeration"){
        const auto code=o[u"code"].toString();
        return !code.isEmpty()&&code.size()<=128;
    }
    const auto value=o[u"value"];
    if(kind==u"singlePoint")return value.isBool();
    if(kind==u"doublePoint")return detail::oneOf(value,{u"intermediate",u"off",u"on",u"indeterminate"});
    if(kind==u"int64")return signed64(value);
    if(kind==u"uint64")return uint64(value,false);
    if(kind==u"float64")return value.isDouble()&&std::isfinite(value.toDouble());
    // Length limits use QString's UTF-16 units, not the view's storage encoding.
    return kind==u"text"&&value.isString()&&value.toString().size()<=4096;
}
inline bool sourceTime(const QJsonValue &v) {
    if(v.isNull())return true;
    const auto o=v.toObject();
    // Apply instant()'s two scalar constraints in place. Removing precision
    // and trust first would detach the object for every source timestamp.
    if(o.size()!=4||!signed64(o[u"seconds"])||!detail::oneOf(o[u"trust"],{u"trusted",u"untrusted"}))return false;
    const auto nanos=o[u"nanos"];
    const auto n=nanos.toInt(-1);
    if(!nanos.isDouble()||nanos.toDouble()!=n||n<0||n>=1000000000)return false;
    const auto precisionValue=o[u"precision"];
    const auto precision=precisionValue.toStringView();
    if(precision==u"second")return n==0;
    if(precision==u"millisecond")return n%1000000==0;
    if(precision==u"microsecond")return n%1000==0;
    return precision==u"nanosecond"||precision==u"unknown";
}
inline bool point(const QJsonValue &v) {
    const auto o=v.toObject();
    if(o.size()!=9)return false;
    for(const auto k:{"pointId","bindingId","channelId"})if(!identifier(o[QLatin1StringView(k)].toString()))return false;
    return uint64(o[u"sourceGeneration"])&&uint64(o[u"sequence"])&&typedValue(o[u"value"])
        &&quality(o[u"quality"])&&sourceTime(o[u"sourceTime"])&&instant(o[u"receivedTime"]);
}
inline bool context(const QJsonObject &o) {
    if(o.size()!=5)return false;
    for(const auto k:{"projectId","nodeId","configRevision","captureId","monotonicEpoch"})
        if(!identifier(o[QLatin1StringView(k)].toString()))return false;
    return true;
}
inline bool fence(const QJsonObject &o) {
    if(!keys(o,{"schemaVersion","observedTime","previousSequence","previousMonotonicNanos","nodeState","sources","channels"})
        ||o["schemaVersion"]!=QJsonValue(1)||!instant(o["observedTime"])||!uint64(o["previousSequence"],false)||!uint64(o["previousMonotonicNanos"],false)
        ||!detail::oneOf(o[u"nodeState"],{u"running",u"unknown"})||!o["sources"].isArray()||!o["channels"].isArray())return false;
    if(o["previousSequence"]==QJsonValue("0")&&o["previousMonotonicNanos"]!=QJsonValue("0"))return false;
    const auto sources=o["sources"].toArray(),channels=o["channels"].toArray();if(sources.isEmpty()||sources.size()>128||channels.isEmpty()||channels.size()>128)return false;
    QSet<QString> channelIds,bindingIds;QString prior;
    for(const auto &v:channels){if(!channel(v))return false;const auto id=v.toObject()["channelId"].toString();if(!prior.isEmpty()&&id<=prior)return false;prior=id;channelIds.insert(id);}
    prior.clear();for(const auto &v:sources){if(!v.isObject())return false;const auto s=v.toObject();
        if(!keys(s,{"pointId","bindingId","channelId","sourceGeneration","lastRawSequence","lastStoreSequence","lastMonotonicNanos","validity"})
            ||!identifier(s["pointId"].toString())||!identifier(s["bindingId"].toString())||!channelIds.contains(s["channelId"].toString())
            ||!uint64(s["sourceGeneration"],false)||!uint64(s["lastRawSequence"],false)||!uint64(s["lastStoreSequence"],false)||!uint64(s["lastMonotonicNanos"],false)
            ||!detail::oneOf(s[u"validity"],{u"valid",u"invalid",u"unknown",u"baseline"})||(!prior.isEmpty()&&s["pointId"].toString()<=prior)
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
    // Validate the common fields directly on the original object. Version 2
    // observations and gaps must explicitly carry a null fence.
    const auto version=o[u"schemaVersion"];
    const bool v2=version==QJsonValue(2);
    if((!v2&&version!=QJsonValue(1))||o.size()!=(v2?10:9))return false;
    const auto sequence=o[u"sequence"],store=o[u"storeSequence"],mono=o[u"monotonicNanos"];
    if(!identifier(o[u"streamId"].toString())||!uint64(sequence)||!context(o[u"context"].toObject())
        ||!uint64(store,false)||!uint64(mono,false))return false;
    const auto kindValue=o[u"kind"],reason=o[u"reason"];
    const auto kind=kindValue.toStringView();
    if(!reason.isString())return false;
    if(kind==u"observation"||kind==u"gap"){
        if(v2&&!o[u"fence"].isNull())return false;
        if(kind==u"observation")return reason.toStringView().isEmpty()&&point(o[u"point"]);
        if(!o[u"point"].isNull()||!oneOf(reason,{u"captureStarted",u"processInterrupted",u"capacityExceeded",
            u"storageFailure",u"sourceDiscontinuity",u"captureStopped"}))return false;
        return reason.toStringView()!=u"captureStarted"||(sequence.toStringView()==u"1"
            &&store.toStringView()==u"0"&&mono.toStringView()==u"0");
    }
    if(!v2||(kind!=u"clockFence"&&kind!=u"sourceValidity")||!o[u"point"].isNull()
        ||!reason.toStringView().isEmpty())return false;
    const auto f=o[u"fence"].toObject();
    if(!fence(f))return false;
    const auto n=sequence.toString().toULongLong();
    const auto lastStore=store.toString().toULongLong();
    const auto lastMono=mono.toString().toULongLong();
    if(f[u"previousSequence"].toString().toULongLong()>=n
        ||f[u"previousMonotonicNanos"].toString().toULongLong()>lastMono)return false;
    const auto sources=f[u"sources"].toArray();
    for(const auto &v:sources){
        const auto s=v.toObject();
        if(s[u"lastRawSequence"].toString().toULongLong()>=n
            ||s[u"lastStoreSequence"].toString().toULongLong()>lastStore
            ||s[u"lastMonotonicNanos"].toString().toULongLong()>lastMono)return false;
    }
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
namespace detail {
inline bool checkBatch(const QJsonObject &o,qsizetype *canonicalBytes,QByteArray *encodedBatch,
                       QVector<QByteArray> *validatedRecords){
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
    if(validatedRecords)validatedRecords->reserve(rows.size());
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
        if(validatedRecords)validatedRecords->append(std::move(canonical));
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
} // namespace detail
inline bool batch(const QJsonObject &o,qsizetype *canonicalBytes=nullptr,QByteArray *encodedBatch=nullptr){
    return detail::checkBatch(o,canonicalBytes,encodedBatch,nullptr);
}
// This value can only contain a fully validated batch. Sharing it within a
// process preserves the validation boundary without parsing/encoding the same
// frame at every handoff. Wire-byte accounting remains the receiver's concern.
class ValidatedBatch final {
public:
    static std::optional<ValidatedBatch> fromObject(const QJsonObject &object) {
        qsizetype bytes=0;
        QVector<QByteArray> canonical;
        if(!detail::checkBatch(object,&bytes,nullptr,&canonical))return std::nullopt;
        return ValidatedBatch(object,bytes,std::move(canonical));
    }
    static std::optional<ValidatedBatch> fromBytes(const QByteArray &payload) {
        if(payload.size()>MaximumBatchBytes)return std::nullopt;
        QJsonParseError error;
        const auto document=QJsonDocument::fromJson(payload,&error);
        if(error.error!=QJsonParseError::NoError||!document.isObject())return std::nullopt;
        return fromObject(document.object());
    }
    const QJsonObject &object()const{return m_object;}
    // These are the exact compact bytes used to enforce the frame's size,
    // never a slice of the peer's original (possibly noncanonical) JSON.
    const QVector<QByteArray> &canonicalRecords()const{return m_canonical;}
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
        m_canonical+=additional.m_canonical;
        m_count+=additional.m_count;m_nextSequence=additional.m_nextSequence;m_encodedBytes=bytes;
        return true;
    }
private:
    ValidatedBatch(QJsonObject object,qsizetype bytes,QVector<QByteArray> canonical)
        :m_object(std::move(object)),m_envelope(m_object),m_canonical(std::move(canonical)),m_encodedBytes(bytes) {
        const auto rows=m_object["records"].toArray();
        m_envelope.remove("records");
        auto empty=m_envelope;empty["records"]=QJsonArray{};m_emptyEnvelopeBytes=encode(empty).size();
        m_context=rows.first().toObject()["context"].toObject();m_count=rows.size();
        m_firstSequence=rows.first().toObject()["sequence"].toString().toULongLong();
        m_nextSequence=rows.last().toObject()["sequence"].toString().toULongLong()+1;
    }
    QJsonObject m_object,m_envelope,m_context;
    QVector<QByteArray> m_canonical;
    qsizetype m_encodedBytes=0,m_emptyEnvelopeBytes=0,m_count=0;
    quint64 m_firstSequence=0,m_nextSequence=0;
};

// Center-only transaction input. It has no wire decoder/encoder and cannot be
// converted to ValidatedBatch: each original frame keeps its admission budget.
class ValidatedGroup final {
public:
    explicit ValidatedGroup(const ValidatedBatch &first)
        :m_frames{first},m_records(first.object()["records"].toArray()),m_canonical(first.canonicalRecords()),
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
        m_canonical+=additional.canonicalRecords();
        m_frames.append(additional);m_encodedBytes+=additional.encodedSize();
        m_nextSequence=rows.last().toObject()["sequence"].toString().toULongLong()+1;
        return true;
    }
    const QVector<ValidatedBatch> &frames()const{return m_frames;}
    const QJsonArray &records()const{return m_records;}
    const QVector<QByteArray> &canonicalRecords()const{return m_canonical;}
    QString streamId()const{return m_envelope["streamId"].toString();}
    qsizetype frameCount()const{return m_frames.size();}
    qsizetype recordCount()const{return m_records.size();}
    qsizetype encodedSize()const{return m_encodedBytes;}
private:
    QVector<ValidatedBatch> m_frames;
    QJsonArray m_records;
    QVector<QByteArray> m_canonical;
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
