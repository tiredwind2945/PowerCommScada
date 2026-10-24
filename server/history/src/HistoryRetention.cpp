#include "powercommscada/history/HistoryRetention.h"
#include <QJsonDocument>
#include <QDateTime>
#include <QRegularExpression>
#include <QSet>
namespace powercommscada::history {
namespace {
bool id(QStringView value) { static const QRegularExpression p(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));return p.matchView(value).hasMatch(); }
bool uintString(const QJsonValue &v,bool nonzero=false) { bool ok=false;const auto n=v.toString().toULongLong(&ok);return v.isString()&&ok&&QString::number(n)==v.toString()&&(!nonzero||n); }
bool instant(const QJsonValue &v) {
    if(!v.isObject())return false;const auto o=v.toObject();bool ok=false;const auto n=o["seconds"].toString().toLongLong(&ok);
    return o.size()==2&&ok&&QString::number(n)==o["seconds"].toString()&&o["nanos"].isDouble()&&o["nanos"].toDouble()==o["nanos"].toInt()&&o["nanos"].toInt()>=0&&o["nanos"].toInt()<1000000000;
}
bool exact(const QJsonObject &o,const QSet<QString> &keys) { const auto names=o.keys();return QSet<QString>(names.begin(),names.end())==keys; }
}
bool validateHistoryRetentionKey(const HistoryRetentionKey &key) { return id(key.projectId)&&id(key.pointId)&&(key.kind==u"history"||key.kind==u"soe"); }
QJsonObject historyRetentionHeadJson(const HistoryRetentionHead &h) {
    return {{"enabled",h.enabled},{"retentionDays",int(h.retentionDays)},{"rowVersion",QString::number(h.rowVersion)},
        {"retainedFrom",h.retainedFrom?QJsonValue(QJsonObject{{"seconds",QString::number(h.retainedFrom->seconds)},{"nanos",int(h.retainedFrom->nanos)}}):QJsonValue(QJsonValue::Null)}};
}
bool validateHistoryRetentionRecord(const HistoryRetentionRecord &r) {
    if(!QSet<QString>{"head","pin","operation","baseline"}.contains(r.tableKind)
        ||QJsonDocument(r.payload).toJson(QJsonDocument::Compact).size()>256*1024)return false;
    const bool guard=r.tableKind==u"head"&&r.projectId.isEmpty()&&r.pointId.isEmpty()&&r.kind==u"guard"&&r.recordId.isEmpty();
    const bool pin=r.tableKind==u"pin";
    if(!guard&&!pin&&!validateHistoryRetentionKey({r.projectId,r.pointId,r.kind}))return false;
    const auto &p=r.payload;
    if(r.tableKind==u"head")return r.recordId.isEmpty()&&exact(p,{"enabled","retentionDays","rowVersion","retainedFrom"})
        &&p["enabled"].isBool()&&(!guard||!p["enabled"].toBool())&&p["retentionDays"].toDouble()==p["retentionDays"].toInt()
        &&p["retentionDays"].toInt()>=1&&p["retentionDays"].toInt()<=36500&&uintString(p["rowVersion"],true)
        &&(p["retainedFrom"].isNull()||instant(p["retainedFrom"]));
    if(pin)return (r.projectId.isEmpty()||id(r.projectId))&&r.pointId.isEmpty()&&r.kind==u"all"&&id(r.recordId)
        &&exact(p,{"ownerId","ownerKind","createdAt","state"})&&id(p["ownerId"].toString())
        &&QSet<QString>{"backup","export","recovery"}.contains(p["ownerKind"].toString())
        &&QDateTime::fromString(p["createdAt"].toString(),Qt::ISODateWithMs).isValid()
        &&QSet<QString>{"active","released","archived"}.contains(p["state"].toString());
    if(r.tableKind==u"baseline")return r.recordId.isEmpty()&&exact(p,{"retainedFrom","sampleBase64","sampleSha256"})&&instant(p["retainedFrom"])
        &&!QByteArray::fromBase64(p["sampleBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors).isEmpty()
        &&QRegularExpression(QStringLiteral("\\A[a-f0-9]{64}\\z")).match(p["sampleSha256"].toString()).hasMatch();
    return id(r.recordId)&&exact(p,{"actorId","headVersion","cutoff","candidateCount","candidateSha256","state","createdAt","expiresAt","deletedCount"})
        &&id(p["actorId"].toString())&&uintString(p["headVersion"],true)&&instant(p["cutoff"])
        &&uintString(p["candidateCount"])&&p["candidateCount"].toString().toULongLong()<=1000
        &&uintString(p["deletedCount"])&&p["deletedCount"].toString().toULongLong()<=1000
        &&QSet<QString>{"planned","completed","archived"}.contains(p["state"].toString())
        &&QRegularExpression(QStringLiteral("\\A[a-f0-9]{64}\\z")).match(p["candidateSha256"].toString()).hasMatch()
        &&QDateTime::fromString(p["createdAt"].toString(),Qt::ISODateWithMs).isValid()
        &&QDateTime::fromString(p["expiresAt"].toString(),Qt::ISODateWithMs).isValid();
}
QByteArray encodeHistoryRetentionRecord(const HistoryRetentionRecord &r) {
    if(!validateHistoryRetentionRecord(r))return {};
    return QJsonDocument(QJsonObject{{"recordType","historyRetention"},{"schemaVersion",1},{"tableKind",r.tableKind},
        {"projectId",r.projectId},{"pointId",r.pointId},{"kind",r.kind},{"recordId",r.recordId},{"payload",r.payload}}).toJson(QJsonDocument::Compact);
}
bool decodeHistoryRetentionRecord(QByteArrayView bytes,HistoryRetentionRecord *out) {
    if(!out||bytes.size()>384*1024)return false;const auto d=QJsonDocument::fromJson(bytes.toByteArray());
    if(!d.isObject())return false;const auto o=d.object();
    if(!exact(o,{"recordType","schemaVersion","tableKind","projectId","pointId","kind","recordId","payload"})||o["recordType"]!=QJsonValue("historyRetention")||o["schemaVersion"]!=QJsonValue(1)||!o["payload"].isObject())return false;
    for(const auto *field:{"tableKind","projectId","pointId","kind","recordId"})if(!o[QLatin1String(field)].isString())return false;
    HistoryRetentionRecord r{o["tableKind"].toString(),o["projectId"].toString(),o["pointId"].toString(),o["kind"].toString(),o["recordId"].toString(),o["payload"].toObject()};
    if(!validateHistoryRetentionRecord(r))return false;*out=std::move(r);return true;
}
}
