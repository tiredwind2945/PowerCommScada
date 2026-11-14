#include "powercommscada/identity/audit/AuditArchiveQuery.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include "powercommscada/identity/audit/AuditRetention.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>
namespace powercommscada::identity::audit {
namespace {
QByteArray json(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QByteArray hash(QByteArrayView bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
bool identifier(const QString &v,int maximum=128){
    static const QRegularExpression p(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]*\\z"));
    return v.isEmpty()||(v.size()<=maximum&&p.match(v).hasMatch());
}
bool time(const QString &value,QDateTime *out){
    if(value.isEmpty())return true;
    if(value.size()!=24)return false;
    *out=QDateTime::fromString(value,Qt::ISODateWithMs);
    return out->isValid()&&out->toUTC().toString(Qt::ISODateWithMs)==value;
}
QJsonObject filterObject(const AuditArchiveFilter &f){
    return {{"scope",f.scope},{"projectId",f.projectId},{"category",f.category},{"level",f.level},
        {"action",f.action},{"moduleId",f.moduleId},{"actorId",f.actorId},{"subjectId",f.subjectId},
        {"stableId",f.stableId},{"outcome",f.outcome},{"requestId",f.requestId},{"taskId",f.taskId},
        {"commandId",f.commandId},{"reasonCode",f.reasonCode},{"sourceId",f.sourceId},
        {"configRevision",f.configRevision},{"fromUtc",f.fromUtc},{"untilUtc",f.untilUtc},
        {"order",f.order},{"limit",f.limit},{"classificationSha256",QString::fromLatin1(auditClassificationDigest())}};
}
bool matches(const StoredAuditEvent &r,const AuditArchiveFilter &f,const QDateTime &from,const QDateTime &until){
    const auto &e=r.record.event;const auto &c=e.context;
    if((f.scope==u"project"&&e.projectId!=f.projectId)||(f.scope==u"instance"&&!e.projectId.isEmpty())
        ||(from.isValid()&&e.occurredAtUtc<from)||(until.isValid()&&e.occurredAtUtc>=until))return false;
    for(const auto &pair:QList<QPair<QString,QString>>{{f.action,e.action},{f.moduleId,e.moduleId},{f.actorId,e.actorId},
        {f.subjectId,e.subjectId},{f.stableId,r.record.stableId},{f.outcome,e.outcome},{f.requestId,c.requestId},
        {f.taskId,c.taskId},{f.commandId,c.commandId},{f.reasonCode,c.reasonCode},{f.sourceId,c.sourceId},{f.configRevision,c.configRevision}})
        if(!pair.first.isEmpty()&&pair.first!=pair.second)return false;
    return (f.category.isEmpty()||auditCategories(e.action).contains(f.category))
        &&(f.level.isEmpty()||auditLevel(e.action,e.outcome)==f.level);
}
bool cursorSequence(const QString &encoded,const QByteArray &pin,const QByteArray &filter,quint64 *sequence){
    if(encoded.size()>768||encoded.isEmpty())return false;
    const auto encodedBytes=encoded.toLatin1();
    const auto raw=QByteArray::fromBase64(encodedBytes,QByteArray::Base64UrlEncoding|QByteArray::AbortOnBase64DecodingErrors);
    if(raw.isEmpty()||raw.size()>512||raw.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals)!=encodedBytes)return false;
    QJsonParseError error;const auto doc=QJsonDocument::fromJson(raw,&error);
    if(error.error!=QJsonParseError::NoError||!doc.isObject())return false;
    const auto o=doc.object();bool ok=false;
    *sequence=o["lastSequence"].toString().toULongLong(&ok);
    return o.size()==4&&o["schemaVersion"]==QJsonValue(1)&&o["archiveSha256"]==QJsonValue(QString::fromLatin1(pin))
        &&o["filterSha256"]==QJsonValue(QString::fromLatin1(filter))&&ok&&*sequence>0
        &&QString::number(*sequence)==o["lastSequence"].toString()&&json(o)==raw;
}
QString nextCursor(const QByteArray &pin,const QByteArray &filter,quint64 sequence){
    return QString::fromLatin1(json({{"schemaVersion",1},{"archiveSha256",QString::fromLatin1(pin)},
        {"filterSha256",QString::fromLatin1(filter)},{"lastSequence",QString::number(sequence)}})
        .toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals));
}
}
QByteArray AuditArchiveQuery::read(QByteArrayView bytes,QByteArray pin,const AuditArchiveFilter &f,QString cursor,QString *error){
    const auto fail=[&](QString code){if(error)*error=std::move(code);return QByteArray{};};
    if(error)error->clear();
    // The original decoder verifies every row, policy, ordering and canonical byte.
    AuditRetentionArchive archive;
    if(bytes.empty()||bytes.size()>AuditRetention::MaximumArchiveBytes||pin.size()!=64||hash(bytes)!=pin
        ||!AuditRetention::decode(bytes,&archive))return fail("ARCHIVE_PIN_OR_CONTENT_INVALID");
    if(!QStringList{"project","instance","all"}.contains(f.scope)||f.limit<1||f.limit>100
        ||!QStringList{"asc","desc"}.contains(f.order)||!identifier(f.projectId,64)
        ||(f.scope==u"project"?f.projectId.isEmpty():!f.projectId.isEmpty())
        ||(!f.category.isEmpty()&&!validAuditCategory(f.category))||(!f.level.isEmpty()&&!validAuditLevel(f.level))
        ||(!f.outcome.isEmpty()&&!QStringList{"success","denied","failed","conflict"}.contains(f.outcome)))return fail("QUERY_FILTER_INVALID");
    for(const auto &v:{f.action,f.moduleId,f.actorId,f.subjectId,f.stableId,f.requestId,f.taskId,f.commandId,f.reasonCode,f.sourceId,f.configRevision})
        if(!identifier(v))return fail("QUERY_IDENTIFIER_INVALID");
    for(const auto &v:{f.moduleId,f.actorId,f.subjectId,f.stableId,f.taskId,f.commandId,f.configRevision})
        if(!identifier(v,64))return fail("QUERY_IDENTIFIER_INVALID");
    QDateTime from,until;
    if(!time(f.fromUtc,&from)||!time(f.untilUtc,&until)||(from.isValid()&&until.isValid()&&from>=until))return fail("QUERY_TIME_INVALID");
    const auto filter=hash(json(filterObject(f)));quint64 after=0;
    if(!cursor.isEmpty()&&!cursorSequence(cursor,pin,filter,&after))return fail("QUERY_CURSOR_MISMATCH");
    QVector<const StoredAuditEvent *> selected;
    for(const auto &r:archive.records)if(matches(r,f,from,until))selected.push_back(&r);
    if(f.order==u"desc")std::reverse(selected.begin(),selected.end());
    qsizetype start=0;
    if(!cursor.isEmpty()){
        const auto previous=std::find_if(selected.cbegin(),selected.cend(),[&](auto r){return r->sequence==after;});
        if(previous==selected.cend())return fail("QUERY_CURSOR_ROW_MISSING");
        start=std::distance(selected.cbegin(),previous)+1;
    }
    QJsonArray records;const auto end=qMin(start+f.limit,selected.size());
    for(auto i=start;i<end;++i){const auto &r=*selected[i];const auto &e=r.record.event;
        records.push_back(QJsonObject{{"sequence",QString::number(r.sequence)},
            {"event",QJsonDocument::fromJson(AuditWriter::canonicalPayload(r.record.stableId,e)).object()},
            {"payloadSha256",QString::fromLatin1(r.record.payloadSha256)},
            {"categories",QJsonArray::fromStringList(auditCategories(e.action))},{"level",auditLevel(e.action,e.outcome)}});
    }
    const bool hasMore=end<selected.size();
    const auto result=json({{"schemaVersion",1},{"recordType","auditRetentionQuery"},{"archiveId",archive.archiveId},
        {"archiveSha256",QString::fromLatin1(pin)},{"targetSha256",QString::fromLatin1(archive.targetSha256)},
        {"classificationSha256",QString::fromLatin1(auditClassificationDigest())},{"filterSha256",QString::fromLatin1(filter)},
        {"scope",f.scope},{"projectId",f.projectId},{"order",f.order},{"limit",f.limit},
        {"returnedCount",records.size()},{"hasMore",hasMore},{"nextCursor",hasMore?nextCursor(pin,filter,selected[end-1]->sequence):QString{}},{"records",records}});
    return result.size()<=MaximumResponseBytes?result:fail("QUERY_RESPONSE_LIMIT");
}
}
