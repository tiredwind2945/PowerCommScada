#include "powercommscada/identity/audit/AuditRetention.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <cmath>
namespace powercommscada::identity::audit {
namespace {
QByteArray hash(QByteArrayView bytes) { return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex(); }
bool hex(const QByteArray &value) {
    static const QRegularExpression p(QStringLiteral("^[a-f0-9]{64}$"));
    return value.size()==64 && p.match(QString::fromLatin1(value)).hasMatch();
}
bool keys(const QJsonObject &o, QStringList wanted) { auto actual=o.keys(); actual.sort(); wanted.sort(); return actual==wanted; }
bool uint64(const QJsonValue &v, quint64 *n) {
    if(!v.isString())return false; bool ok=false;*n=v.toString().toULongLong(&ok);
    return ok && QString::number(*n)==v.toString();
}
bool bounded(const QJsonValue &v, qint64 minimum, qint64 maximum) {
    const auto d=v.toDouble(-1);return v.isDouble()&&std::isfinite(d)&&std::floor(d)==d&&d>=minimum&&d<=maximum;
}
QByteArray json(const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
}
bool AuditRetention::decodePolicy(const QJsonObject &o, AuditRetentionPolicy *out) {
    if(!out || !keys(o,{"schemaVersion","cleanupEnabled","categoryDays","batchLimit","minimumArchiveFreeBytes"})
        ||o["schemaVersion"]!=1||!o["cleanupEnabled"].isBool()||!o["categoryDays"].isObject()
        ||!bounded(o["batchLimit"],1,1000)||!bounded(o["minimumArchiveFreeBytes"],0,1099511627776LL))return false;
    const auto days=o["categoryDays"].toObject();
    if(!keys(days,{"operation","event","security","performance","network","system"}))return false;
    AuditRetentionPolicy p;p.cleanupEnabled=o["cleanupEnabled"].toBool();p.batchLimit=o["batchLimit"].toInt();
    p.minimumArchiveFreeBytes=qint64(o["minimumArchiveFreeBytes"].toDouble());
    for(auto it=days.begin();it!=days.end();++it){if(!bounded(it.value(),0,36500))return false;p.categoryDays[it.key()]=it.value().toInt();}
    *out=std::move(p);return true;
}
QJsonObject AuditRetention::encodePolicy(const AuditRetentionPolicy &p) {
    QJsonObject days;for(auto it=p.categoryDays.begin();it!=p.categoryDays.end();++it)days[it.key()]=it.value();
    return {{"schemaVersion",1},{"cleanupEnabled",p.cleanupEnabled},{"categoryDays",days},
        {"batchLimit",p.batchLimit},{"minimumArchiveFreeBytes",double(p.minimumArchiveFreeBytes)}};
}
QByteArray AuditRetention::policyDigest(const AuditRetentionPolicy &p) { return hash(json(encodePolicy(p))); }
bool AuditRetention::eligible(const StoredAuditEvent &r,const AuditRetentionPolicy &p,const QDateTime &at) {
    AuditRetentionPolicy checked;
    if(!decodePolicy(encodePolicy(p),&checked)||r.legacyUnverified||!r.sequence||!AuditWriter::verify(r.record)
        ||!at.isValid()||r.record.event.action.startsWith(u"audit.retention."))return false;
    int days=0;for(const auto &category:auditCategories(r.record.event.action)){
        const int n=p.categoryDays.value(category,0);if(!n)return false;days=qMax(days,n);
    }
    return days>0 && r.record.event.occurredAtUtc < at.addDays(-days);
}
QByteArray AuditRetention::encode(const AuditRetentionArchive &a) {
    QJsonArray rows;for(const auto &r:a.records)rows.append(QJsonObject{{"sequence",QString::number(r.sequence)},
        {"event",QJsonDocument::fromJson(AuditWriter::canonicalPayload(r.record.stableId,r.record.event)).object()},
        {"payloadSha256",QString::fromLatin1(r.record.payloadSha256)}});
    auto bytes=json({{"schemaVersion",1},{"recordType","auditRetentionArchive"},{"archiveId",a.archiveId},
        {"targetSha256",QString::fromLatin1(a.targetSha256)},{"capturedAt",a.capturedAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {"policy",encodePolicy(a.policy)},{"afterSequence",QString::number(a.afterSequence)},
        {"scannedThrough",QString::number(a.scannedThrough)},{"hasMore",a.hasMore},{"records",rows}});
    AuditRetentionArchive checked;return decode(bytes,&checked)?bytes:QByteArray{};
}
bool AuditRetention::decode(QByteArrayView bytes,AuditRetentionArchive *out) {
    if(!out||bytes.empty()||bytes.size()>MaximumArchiveBytes)return false;
    QJsonParseError error;const auto doc=QJsonDocument::fromJson(bytes.toByteArray(),&error);
    if(error.error!=QJsonParseError::NoError||!doc.isObject())return false;
    const auto o=doc.object();AuditRetentionArchive a;
    if(!keys(o,{"schemaVersion","recordType","archiveId","targetSha256","capturedAt","policy","afterSequence","scannedThrough","hasMore","records"})
        ||o["schemaVersion"]!=1||o["recordType"]!="auditRetentionArchive"||!o["records"].isArray()||!o["hasMore"].isBool()
        ||!decodePolicy(o["policy"].toObject(),&a.policy)||!uint64(o["afterSequence"],&a.afterSequence)
        ||!uint64(o["scannedThrough"],&a.scannedThrough)||a.scannedThrough<a.afterSequence)return false;
    a.archiveId=o["archiveId"].toString();a.targetSha256=o["targetSha256"].toString().toLatin1();
    if(QUuid(a.archiveId).isNull()||QUuid(a.archiveId).toString(QUuid::WithoutBraces)!=a.archiveId||!hex(a.targetSha256))return false;
    a.capturedAtUtc=QDateTime::fromString(o["capturedAt"].toString(),Qt::ISODateWithMs);
    if(!a.capturedAtUtc.isValid()||a.capturedAtUtc.toUTC().toString(Qt::ISODateWithMs)!=o["capturedAt"].toString())return false;
    a.hasMore=o["hasMore"].toBool();auto previous=a.afterSequence;QSet<QString> ids;
    for(const auto &value:o["records"].toArray()){
        if(a.records.size()>=a.policy.batchLimit||!value.isObject())return false;
        const auto row=value.toObject();StoredAuditEvent r;
        if(!keys(row,{"sequence","event","payloadSha256"})||!uint64(row["sequence"],&r.sequence)
            ||r.sequence<=previous||r.sequence>a.scannedThrough||!row["event"].isObject()||!row["payloadSha256"].isString())return false;
        // decodeCanonical re-encodes and compares the safe canonical audit payload.
        if(!AuditWriter::decodeCanonical(json(row["event"].toObject()),row["payloadSha256"].toString().toLatin1(),&r.record)
            ||ids.contains(r.record.stableId)||!eligible(r,a.policy,a.capturedAtUtc))return false;
        previous=r.sequence;ids.insert(r.record.stableId);a.records.push_back(std::move(r));
    }
    // Reject duplicate keys, alternate number spellings, trailing data and noncanonical payloads.
    if(json(o)!=bytes.toByteArray())return false;
    *out=std::move(a);return true;
}
QString AuditRetention::receiptId(QStringView originalId) {
    return QString::fromLatin1(hash(QByteArray("powercomm.audit.retired.v1:")+originalId.toUtf8()));
}
PreparedAuditEvent AuditRetention::receipt(const StoredAuditEvent &r,const QByteArray &archive,
    const AuditRetentionPolicy &p,QString actor,QDateTime now) {
    AuditEvent e;e.projectId=r.record.event.projectId;e.actorId=std::move(actor);e.moduleId="audit.retention";
    e.action="audit.retention.record";e.subjectType="audit";e.subjectId=r.record.stableId;e.outcome="success";e.occurredAtUtc=now;
    e.details={{"retiredSequence",QString::number(r.sequence)},{"retiredPayloadSha256",QString::fromLatin1(r.record.payloadSha256)},
        {"archiveSha256",QString::fromLatin1(archive)},{"retentionPolicySha256",QString::fromLatin1(policyDigest(p))}};
    PreparedAuditEvent result;if(!hex(archive)||!AuditWriter::prepare(e,&result,nullptr,receiptId(r.record.stableId)))return {};
    return result;
}
bool AuditRetention::matchesReceipt(const StoredAuditEvent &r,const PreparedAuditEvent &original,quint64 *sequence) {
    const auto &e=r.record.event;quint64 n=0;
    const bool ok=!r.legacyUnverified&&AuditWriter::verify(r.record)&&r.record.stableId==receiptId(original.stableId)
        &&e.action==u"audit.retention.record"&&e.moduleId==u"audit.retention"&&e.outcome==u"success"
        &&e.subjectType==u"audit"&&e.subjectId==original.stableId&&e.projectId==original.event.projectId
        &&e.details["retiredPayloadSha256"].toString().toLatin1()==original.payloadSha256
        &&uint64(e.details["retiredSequence"],&n)&&n>0&&n<r.sequence
        &&hex(e.details["archiveSha256"].toString().toLatin1())&&hex(e.details["retentionPolicySha256"].toString().toLatin1());
    if(ok&&sequence)*sequence=n;return ok;
}
}
