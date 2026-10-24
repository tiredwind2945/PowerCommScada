#include "powercommscada/history/HistorySample.h"

#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <utility>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSet>
#include <cmath>

namespace powercommscada::history {
namespace {
bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool exact(const QJsonObject &o,const QSet<QString> &keys) { const auto names=o.keys();return QSet<QString>(names.begin(),names.end())==keys; }
bool id(const QJsonValue &v) { static const QRegularExpression p(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));return v.isString()&&p.match(v.toString()).hasMatch(); }
bool number(const QJsonValue &v,quint64 *out) { bool ok=false;const auto x=v.toString().toULongLong(&ok);if(!v.isString()||!ok||QString::number(x)!=v.toString())return false;*out=x;return true; }
bool signedNumber(const QJsonValue &v,qint64 *out) { bool ok=false;const auto x=v.toString().toLongLong(&ok);if(!v.isString()||!ok||QString::number(x)!=v.toString())return false;*out=x;return true; }
bool instant(const QJsonValue &v,realtime::UtcInstant *out) {if(!v.isObject())return false;const auto o=v.toObject();if(!exact(o,{"seconds","nanos"})||!signedNumber(o["seconds"],&out->seconds)||!o["nanos"].isDouble()||o["nanos"].toDouble()!=o["nanos"].toInt()||o["nanos"].toInt()<0||o["nanos"].toInt()>=1000000000)return false;out->nanos=quint32(o["nanos"].toInt());return true;}
bool quality(const QJsonValue &v,realtime::Quality *out) {
 if(!v.isObject())return false;const auto o=v.toObject();if(!exact(o,{"validity","freshness","test","substituted","raw"})||!o["test"].isBool()||!o["substituted"].isBool())return false;
 const QStringList valid{"good","suspect","bad"},fresh{"fresh","stale","unknown"};const int a=valid.indexOf(o["validity"].toString()),b=fresh.indexOf(o["freshness"].toString());if(a<0||b<0)return false;
 out->validity=realtime::Validity(a);out->freshness=realtime::Freshness(b);out->test=o["test"].toBool();out->substituted=o["substituted"].toBool();
 if(!o["raw"].isNull()){const auto raw=o["raw"].toObject();quint64 bits=0;if(!exact(raw,{"protocol","bits"})||!id(raw["protocol"])||!number(raw["bits"],&bits))return false;out->raw=realtime::RawQuality{raw["protocol"].toString(),bits};}return true;
}
bool value(const QJsonValue &v,realtime::TypedValue *out) {
 if(!v.isObject())return false;const auto o=v.toObject();const auto kind=o["kind"].toString();
 if(kind==u"singlePoint"&&exact(o,{"kind","value"})&&o["value"].isBool()){*out=o["value"].toBool();return true;}
 if(kind==u"int64"&&exact(o,{"kind","value"})){qint64 n=0;if(!signedNumber(o["value"],&n))return false;*out=n;return true;}
 if(kind==u"uint64"&&exact(o,{"kind","value"})){quint64 n=0;if(!number(o["value"],&n))return false;*out=n;return true;}
 if(kind==u"float64"&&exact(o,{"kind","value"})&&o["value"].isDouble()&&std::isfinite(o["value"].toDouble())){*out=o["value"].toDouble();return true;}
 if(kind==u"decimal"&&exact(o,{"kind","coefficient","scale"})){qint64 n=0;const auto scale=o["scale"];if(!signedNumber(o["coefficient"],&n)||!scale.isDouble()||scale.toDouble()!=scale.toInt()||scale.toInt()<0||scale.toInt()>18)return false;*out=realtime::DecimalValue{n,scale.toInt()};return true;}
 if(kind==u"doublePoint"&&exact(o,{"kind","value"})){const QStringList states{"intermediate","off","on","indeterminate"};const int index=states.indexOf(o["value"].toString());if(index<0)return false;*out=realtime::DoublePointState(index);return true;}
 if(kind==u"enumeration"&&exact(o,{"kind","code"})&&o["code"].isString()&&!o["code"].toString().isEmpty()&&o["code"].toString().size()<=128){*out=realtime::EnumerationValue{o["code"].toString()};return true;}
 if(kind==u"text"&&exact(o,{"kind","value"})&&o["value"].isString()&&o["value"].toString().size()<=4096){*out=o["value"].toString();return true;}return false;
}
bool sourceTime(const QJsonValue &v) {if(v.isNull())return true;auto o=v.toObject();if(!exact(o,{"seconds","nanos","precision","trust"}))return false;auto at=o;at.remove("precision");at.remove("trust");realtime::UtcInstant t;if(!instant(at,&t)||!QSet<QString>{"trusted","untrusted"}.contains(o["trust"].toString()))return false;const auto p=o["precision"].toString();return (p==u"second"&&t.nanos==0)||(p==u"millisecond"&&t.nanos%1000000==0)||(p==u"microsecond"&&t.nanos%1000==0)||p==u"nanosecond"||p==u"unknown";}
QString sampleName(quint64 sequence)
{
    return QStringLiteral("sample-%1").arg(sequence);
}
}  // namespace

bool HistorySampleCodec::fromCalculated(const QJsonObject &o,HistorySample *out,QString *error) {
 if(!out||QJsonDocument(o).toJson(QJsonDocument::Compact).size()>MaximumBytes-40||!exact(o,{"schemaVersion","sourceKind","projectId","configRevision","pointId","definitionSha256","executionId","sequence","availability","value","quality","sourceTime","calculatedAt","dependencies","evidence","errorCode"})||o["schemaVersion"]!=QJsonValue(1)||o["sourceKind"]!=QJsonValue("calculated")||!id(o["projectId"])||!id(o["configRevision"])||!id(o["pointId"])||!id(o["executionId"])||!o["sourceTime"].isNull()||!o["errorCode"].isString()||o["errorCode"].toString().size()>64||!QRegularExpression(QStringLiteral("\\A[a-f0-9]{64}\\z")).match(o["definitionSha256"].toString()).hasMatch())return fail(u"计算历史字段或身份无效",error);
 HistorySample result;result.identity.projectId=o["projectId"].toString();result.identity.configRevision=o["configRevision"].toString();result.point.pointId=o["pointId"].toString();
 if(!number(o["sequence"],&result.sequence)||!result.sequence||!instant(o["calculatedAt"],&result.point.receivedTime)||!quality(o["quality"],&result.point.quality)||!o["dependencies"].isArray()||!o["evidence"].isArray())return fail(u"计算历史时间或质量无效",error);
 const bool available=o["availability"]==QJsonValue("current");if(available?o["value"].isNull()||!o["errorCode"].toString().isEmpty()||!value(o["value"],&result.point.value):o["availability"]!=QJsonValue("unavailable")||!o["value"].isNull()||o["errorCode"].toString().isEmpty()||result.point.quality.validity!=realtime::Validity::Bad)return fail(u"计算历史有效性无效",error);
 QSet<QString> dependencies;for(const auto &v:o["dependencies"].toArray()){if(!id(v)||v==o["pointId"]||dependencies.contains(v.toString())||dependencies.size()>=64)return fail(u"计算依赖无效",error);dependencies.insert(v.toString());}
 if(dependencies.isEmpty()||o["evidence"].toArray().size()>64)return fail(u"计算依赖或证据预算无效",error);
 QSet<QString> evidence;for(const auto &v:o["evidence"].toArray()) {const auto e=v.toObject();const auto kind=e["evidenceKind"].toString();const auto sequenceKey=kind==u"snapshotBoundary"?QStringLiteral("nextSequence"):QStringLiteral("sequence");auto fields=QSet<QString>{"pointId","nodeId","streamId","sourceGeneration","evidenceKind","value","quality","sourceTime","receivedTime"};fields.insert(sequenceKey);quint64 n=0;realtime::TypedValue typed;realtime::Quality q;realtime::UtcInstant at;
 if(!exact(e,fields)||!dependencies.contains(e["pointId"].toString())||evidence.contains(e["pointId"].toString())||!id(e["nodeId"])||!id(e["streamId"])||!number(e["sourceGeneration"],&n)||!n||!number(e[sequenceKey],&n)||!QSet<QString>{"snapshotBoundary","increment"}.contains(kind)||!value(e["value"],&typed)||!quality(e["quality"],&q)||!sourceTime(e["sourceTime"])||!instant(e["receivedTime"],&at))return fail(u"计算历史证据无效",error);evidence.insert(e["pointId"].toString());}
 result.calculated=o;*out=std::move(result);if(error)error->clear();return true;
}

bool HistorySampleCodec::encode(const HistorySample &sample, QByteArray *bytes,
                                QString *error)
{
    if(sample.calculated) {
        HistorySample checked;if(!bytes||!fromCalculated(*sample.calculated,&checked,error)||sample.identity.projectId!=checked.identity.projectId||sample.identity.configRevision!=checked.identity.configRevision||sample.point.pointId!=checked.point.pointId||sample.sequence!=checked.sequence||sample.point.receivedTime.seconds!=checked.point.receivedTime.seconds||sample.point.receivedTime.nanos!=checked.point.receivedTime.nanos||!sample.identity.nodeId.isEmpty()||!sample.identity.instanceId.isEmpty()||!sample.identity.streamId.isEmpty()||sample.sessionEpoch||!sample.point.bindingId.isEmpty()||!sample.point.channelId.isEmpty()||sample.point.sourceGeneration)return fail(u"计算历史不可包含采集身份",error);
        const auto body=QJsonDocument(*sample.calculated).toJson(QJsonDocument::Compact);*bytes=QByteArray("PCSHc001",8)+QCryptographicHash::hash(body,QCryptographicHash::Sha256)+body;return true;
    }
    if (!bytes || sample.sessionEpoch == 0) return fail(u"历史样本身份无效", error);
    realtime::PointPartitionSnapshot image;
    image.identity = sample.identity;
    image.snapshotId = sampleName(sample.sequence);
    image.sessionEpoch = sample.sessionEpoch;
    image.nextSequence = sample.sequence;
    image.availability = realtime::PartitionAvailability::Current;
    image.sourceGenerations.insert(sample.point.bindingId,
                                   sample.point.sourceGeneration);
    image.points.insert(sample.point.pointId, sample.point);
    QByteArray encoded;
    if (!realtime::PointPartitionCheckpointCodec::encode(image, &encoded, error)
        || encoded.size() > MaximumBytes)
        return fail(u"历史样本编码失败或超限", error);
    *bytes = std::move(encoded);
    if (error) error->clear();
    return true;
}

bool HistorySampleCodec::decode(QByteArrayView bytes, HistorySample *sample,
                                QString *error)
{
    if (!sample || bytes.isEmpty() || bytes.size() > MaximumBytes)
        return fail(u"历史样本载荷大小或输出无效", error);
    if(bytes.size()>40&&bytes.first(8)==QByteArrayView("PCSHc001",8)) {const auto body=bytes.sliced(40).toByteArray();if(bytes.sliced(8,32)!=QByteArrayView(QCryptographicHash::hash(body,QCryptographicHash::Sha256)))return fail(u"计算历史摘要不匹配",error);const auto doc=QJsonDocument::fromJson(body);return doc.isObject()&&fromCalculated(doc.object(),sample,error);}
    realtime::PointPartitionSnapshot image;
    if (!realtime::PointPartitionCheckpointCodec::decode(bytes, &image, error))
        return false;
    if (image.points.size() != 1 || image.sourceGenerations.size() != 1
        || image.snapshotId != sampleName(image.nextSequence)
        || image.sessionEpoch == 0 || image.sequenceExhausted)
        return fail(u"历史样本内容不是单条增量", error);
    HistorySample result;
    result.identity = std::move(image.identity);
    result.sessionEpoch = image.sessionEpoch;
    result.sequence = image.nextSequence;
    result.point = image.points.cbegin().value();
    *sample = std::move(result);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::history
