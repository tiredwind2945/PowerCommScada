#include "powercommscada/identity/audit/AuditArchiveQuery.h"
#include "powercommscada/identity/audit/AuditArchiveSetQuery.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include "powercommscada/identity/audit/AuditRetention.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
namespace powercommscada::identity::audit {
namespace {
QByteArray json(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QByteArray hash(QByteArrayView bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
QByteArray fail(QString *error,QString code){if(error)*error=std::move(code);return {};}
bool hex(const QByteArray &v){
    static const QRegularExpression p(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    return v.size()==64&&p.match(QString::fromLatin1(v)).hasMatch();
}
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
bool cursorSequence(const QString &encoded,const QByteArray &pin,QStringView pinKey,const QByteArray &filter,quint64 *sequence){
    if(encoded.size()>768||encoded.isEmpty())return false;
    const auto encodedBytes=encoded.toLatin1();
    const auto raw=QByteArray::fromBase64(encodedBytes,QByteArray::Base64UrlEncoding|QByteArray::AbortOnBase64DecodingErrors);
    if(raw.isEmpty()||raw.size()>512||raw.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals)!=encodedBytes)return false;
    QJsonParseError error;const auto doc=QJsonDocument::fromJson(raw,&error);
    if(error.error!=QJsonParseError::NoError||!doc.isObject())return false;
    const auto o=doc.object();bool ok=false;
    *sequence=o["lastSequence"].toString().toULongLong(&ok);
    return o.size()==4&&o["schemaVersion"]==QJsonValue(1)&&o[pinKey.toString()]==QJsonValue(QString::fromLatin1(pin))
        &&o["filterSha256"]==QJsonValue(QString::fromLatin1(filter))&&ok&&*sequence>0
        &&QString::number(*sequence)==o["lastSequence"].toString()&&json(o)==raw;
}
QString nextCursor(const QByteArray &pin,QStringView pinKey,const QByteArray &filter,quint64 sequence){
    return QString::fromLatin1(json({{"schemaVersion",1},{pinKey.toString(),QString::fromLatin1(pin)},
        {"filterSha256",QString::fromLatin1(filter)},{"lastSequence",QString::number(sequence)}})
        .toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals));
}
// Both adapters reach this selector only after verifying their complete inputs.
QByteArray page(QVector<const StoredAuditEvent *> rows,const AuditArchiveFilter &f,const QByteArray &pin,
    QStringView pinKey,const QString &cursor,QJsonObject metadata,const QMap<quint64,QStringList> &provenance,QString *error){
    if(!QStringList{"project","instance","all"}.contains(f.scope)||f.limit<1||f.limit>100
        ||!QStringList{"asc","desc"}.contains(f.order)||!identifier(f.projectId,64)
        ||(f.scope==u"project"?f.projectId.isEmpty():!f.projectId.isEmpty())
        ||(!f.category.isEmpty()&&!validAuditCategory(f.category))||(!f.level.isEmpty()&&!validAuditLevel(f.level))
        ||(!f.outcome.isEmpty()&&!QStringList{"success","denied","failed","conflict"}.contains(f.outcome)))return fail(error,"QUERY_FILTER_INVALID");
    for(const auto &v:{f.action,f.moduleId,f.actorId,f.subjectId,f.stableId,f.requestId,f.taskId,f.commandId,f.reasonCode,f.sourceId,f.configRevision})
        if(!identifier(v))return fail(error,"QUERY_IDENTIFIER_INVALID");
    for(const auto &v:{f.moduleId,f.actorId,f.subjectId,f.stableId,f.taskId,f.commandId,f.configRevision})
        if(!identifier(v,64))return fail(error,"QUERY_IDENTIFIER_INVALID");
    QDateTime from,until;
    if(!time(f.fromUtc,&from)||!time(f.untilUtc,&until)||(from.isValid()&&until.isValid()&&from>=until))return fail(error,"QUERY_TIME_INVALID");
    const auto filter=hash(json(filterObject(f)));quint64 after=0;
    if(!cursor.isEmpty()&&!cursorSequence(cursor,pin,pinKey,filter,&after))return fail(error,"QUERY_CURSOR_MISMATCH");
    rows.erase(std::remove_if(rows.begin(),rows.end(),[&](auto r){return !matches(*r,f,from,until);}),rows.end());
    // Inputs are already in original sequence order, including the merged QMap.
    if(f.order==u"desc")std::reverse(rows.begin(),rows.end());
    qsizetype start=0;
    if(!cursor.isEmpty()){
        const auto previous=std::find_if(rows.cbegin(),rows.cend(),[&](auto r){return r->sequence==after;});
        if(previous==rows.cend())return fail(error,"QUERY_CURSOR_ROW_MISSING");
        start=std::distance(rows.cbegin(),previous)+1;
    }
    QJsonArray records;const auto end=qMin(start+f.limit,rows.size());
    for(auto i=start;i<end;++i){const auto &r=*rows[i];const auto &e=r.record.event;
        QJsonObject row{{"sequence",QString::number(r.sequence)},
            {"event",QJsonDocument::fromJson(AuditWriter::canonicalPayload(r.record.stableId,e)).object()},
            {"payloadSha256",QString::fromLatin1(r.record.payloadSha256)},
            {"categories",QJsonArray::fromStringList(auditCategories(e.action))},{"level",auditLevel(e.action,e.outcome)}};
        if(!provenance.isEmpty())row["archiveSha256s"]=QJsonArray::fromStringList(provenance.value(r.sequence));
        records.push_back(row);
    }
    const bool hasMore=end<rows.size();
    metadata.insert("schemaVersion",1);metadata.insert(pinKey.toString(),QString::fromLatin1(pin));
    metadata.insert("classificationSha256",QString::fromLatin1(auditClassificationDigest()));
    metadata.insert("filterSha256",QString::fromLatin1(filter));metadata.insert("scope",f.scope);metadata.insert("projectId",f.projectId);
    metadata.insert("order",f.order);metadata.insert("limit",f.limit);metadata.insert("returnedCount",records.size());
    metadata.insert("hasMore",hasMore);metadata.insert("nextCursor",hasMore?nextCursor(pin,pinKey,filter,rows[end-1]->sequence):QString{});
    metadata.insert("records",records);const auto result=json(metadata);
    return result.size()<=AuditArchiveQuery::MaximumResponseBytes?result:fail(error,"QUERY_RESPONSE_LIMIT");
}
}
QByteArray AuditArchiveQuery::read(QByteArrayView bytes,QByteArray pin,const AuditArchiveFilter &f,QString cursor,QString *error){
    if(error)error->clear();
    AuditRetentionArchive archive;
    if(bytes.empty()||bytes.size()>AuditRetention::MaximumArchiveBytes||pin.size()!=64||hash(bytes)!=pin
        ||!AuditRetention::decode(bytes,&archive))return fail(error,"ARCHIVE_PIN_OR_CONTENT_INVALID");
    QVector<const StoredAuditEvent *> rows;for(const auto &r:archive.records)rows.push_back(&r);
    return page(rows,f,pin,u"archiveSha256",cursor,{{"recordType","auditRetentionQuery"},{"archiveId",archive.archiveId},
        {"targetSha256",QString::fromLatin1(archive.targetSha256)}},{},error);
}
QByteArray AuditArchiveSetQuery::read(QByteArrayView bytes,QByteArray pin,const Loader &loader,
    const AuditArchiveFilter &f,QString cursor,QString *error){
    if(error)error->clear();
    if(bytes.empty()||bytes.size()>MaximumManifestBytes||!hex(pin)||hash(bytes)!=pin||!loader)return fail(error,"SET_PIN_OR_CONTENT_INVALID");
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes.toByteArray(),&parse);
    if(parse.error!=QJsonParseError::NoError||!doc.isObject())return fail(error,"SET_MANIFEST_INVALID");
    const auto o=doc.object();const auto target=o["targetSha256"].toString().toLatin1();
    const auto entries=o["archives"].toArray();
    if(o.size()!=4||o["schemaVersion"]!=QJsonValue(1)||o["recordType"]!="auditRetentionSet"
        ||!hex(target)||!o["archives"].isArray()||entries.isEmpty()||entries.size()>MaximumArchives
        ||json(o)!=bytes.toByteArray())return fail(error,"SET_MANIFEST_INVALID");
    static const QRegularExpression basename(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.-]*\\.json\\z"));
    QString previous;QSet<QByteArray> pins;
    // Validate the whole manifest before calling the host file loader.
    for(const auto &value:entries){const auto entry=value.toObject();const auto name=entry["archiveFile"].toString();
        const auto entryPin=entry["archiveSha256"].toString().toLatin1();
        if(!value.isObject()||entry.size()!=2||name.size()>128||!basename.match(name).hasMatch()
            ||name<=previous||!hex(entryPin)||pins.contains(entryPin))return fail(error,"SET_ENTRY_INVALID");
        previous=name;pins.insert(entryPin);
    }
    QMap<quint64,StoredAuditEvent> unique;QMap<quint64,QStringList> provenance;QMap<QString,quint64> stable;
    QSet<QString> ids;QJsonArray sources;qsizetype total=0;
    for(const auto &value:entries){const auto entry=value.toObject();const auto entryPin=entry["archiveSha256"].toString().toLatin1();
        const auto allowance=qMin(AuditRetention::MaximumArchiveBytes,MaximumTotalBytes-total);
        if(allowance<=0)return fail(error,"SET_BYTE_LIMIT");
        const auto content=loader(entry["archiveFile"].toString(),allowance);
        if(content.size()>allowance)return fail(error,"SET_BYTE_LIMIT");
        total+=content.size();AuditRetentionArchive archive;
        if(content.isEmpty()||hash(content)!=entryPin||!AuditRetention::decode(content,&archive))return fail(error,"SET_ARCHIVE_PIN_OR_CONTENT_INVALID");
        if(archive.targetSha256!=target||ids.contains(archive.archiveId))return fail(error,"SET_ARCHIVE_IDENTITY_MISMATCH");
        ids.insert(archive.archiveId);sources.append(QJsonObject{{"archiveId",archive.archiveId},{"archiveSha256",QString::fromLatin1(entryPin)}});
        for(auto &r:archive.records){
            const auto old=unique.constFind(r.sequence);const auto stableOld=stable.constFind(r.record.stableId);
            if((old!=unique.cend()&&(old->record.payloadSha256!=r.record.payloadSha256||old->record.stableId!=r.record.stableId))
                ||(stableOld!=stable.cend()&&stableOld.value()!=r.sequence))return fail(error,"SET_RECORD_CONFLICT");
            stable.insert(r.record.stableId,r.sequence);provenance[r.sequence].append(QString::fromLatin1(entryPin));
            if(old==unique.cend())unique.insert(r.sequence,std::move(r));
        }
    }
    QVector<const StoredAuditEvent *> rows;for(auto it=unique.cbegin();it!=unique.cend();++it)rows.push_back(&it.value());
    for(auto it=provenance.begin();it!=provenance.end();++it)it.value().sort();
    return page(rows,f,pin,u"archiveSetSha256",cursor,{{"recordType","auditRetentionSetQuery"},
        {"targetSha256",QString::fromLatin1(target)},{"coverage","listedArchivesOnly"},{"archives",sources}},provenance,error);
}
}
