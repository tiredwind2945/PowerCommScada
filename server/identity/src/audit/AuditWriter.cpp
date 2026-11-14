#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/identity/PermissionCatalog.h"
#include "AuditSchema.h"
#include <cmath>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <algorithm>

namespace powercommscada::identity::audit {
namespace {
bool fail(QString message, QString *error) { if(error)*error=std::move(message);return false; }
bool id(const QString &value,int maximum=64,bool optional=false) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.:-]*$"));
    return (optional&&value.isEmpty())||(!value.isEmpty()&&value.size()<=maximum&&pattern.match(value).capturedLength()==value.size());
}
bool hex(const QJsonValue &value) {
    static const QRegularExpression hash(QStringLiteral("^[a-f0-9]{64}$"));
    return value.isString()&&hash.match(value.toString()).hasMatch();
}
// Deliberately limited to the audit contract's scalar/array detail vocabulary.
// No arbitrary object payload, path or credential key can pass this boundary.
bool detailValueValid(const QJsonValue &value, const QJsonObject &rule) {
    if (rule.contains("anyOf")) {
        for (const auto &candidate : rule["anyOf"].toArray())
            if (detailValueValid(value, candidate.toObject())) return true;
        return false;
    }
    if (rule.contains("const") && value != rule["const"]) return false;
    if (rule.contains("enum") && !rule["enum"].toArray().contains(value)) return false;
    const auto type = rule["type"].toString();
    if (type == u"string") {
        if (!value.isString()) return false;
        const auto text = value.toString();
        const auto length = text.toUcs4().size();
        if (length < rule["minLength"].toInt(0) || length > rule["maxLength"].toInt(256)) return false;
        if (rule.contains("pattern")) {
            auto patternText=rule["pattern"].toString();
            // JSON Schema uses ECMAScript Unicode escapes; PCRE2 uses \x{...}.
            for(auto pos=patternText.indexOf(QStringLiteral("\\u"));pos>=0;pos=patternText.indexOf(QStringLiteral("\\u")))
                patternText.replace(pos,6,QStringLiteral("\\x{")+patternText.mid(pos+2,4)+'}');
            const QRegularExpression pattern(patternText);
            const auto match = pattern.match(text);
            if (!pattern.isValid() || !match.hasMatch()
                || (patternText.startsWith('^')&&patternText.endsWith('$')&&match.capturedEnd()!=text.size())) return false;
        }
        if (rule["x-nonblank"].toBool() && text.trimmed().isEmpty()) return false;
        if (rule["x-uint64"].toBool()) {
            bool ok = false; const auto n = text.toULongLong(&ok);
            if (!ok || QString::number(n) != text) return false;
        }
        if (rule["format"].toString() == u"date-time") {
            const auto time = QDateTime::fromString(text, Qt::ISODateWithMs);
            if (!text.endsWith('Z') || !time.isValid() || time.timeSpec() != Qt::UTC) return false;
        }
        return true;
    }
    if (type == u"boolean") return value.isBool();
    if (type == u"integer") {
        const auto n = value.toDouble();
        return value.isDouble() && std::isfinite(n) && std::floor(n) == n
            && n >= rule["minimum"].toDouble(0) && n <= rule["maximum"].toDouble(1000000);
    }
    if (type == u"array") {
        if (!value.isArray() || value.toArray().size() > rule["maxItems"].toInt(100)) return false;
        QSet<QString> seen;
        for (const auto &item : value.toArray()) {
            if (!item.isString() || !detailValueValid(item,rule["items"].toObject())
                || (rule["uniqueItems"].toBool() && seen.contains(item.toString()))) return false;
            seen.insert(item.toString());
        }
        return true;
    }
    return type.isEmpty() && (rule.contains("enum") || rule.contains("const"));
}
bool detailsValid(const QJsonObject &object,QString *error) {
    if (QJsonDocument(object).toJson(QJsonDocument::Compact).size() > AuditWriter::MaximumDetailsBytes)
        return fail(QStringLiteral("审计安全元数据超过容量"),error);
    static const auto properties = QJsonDocument::fromJson(PowerCommAuditSchema).object()
        ["properties"].toObject()["details"].toObject()["properties"].toObject();
    if (properties.isEmpty()) return fail(QStringLiteral("审计字段契约不可用"),error);
    for (auto it=object.begin();it!=object.end();++it)
        if (!properties.contains(it.key()) || !detailValueValid(it.value(),properties[it.key()].toObject()))
            return fail(QStringLiteral("审计安全元数据不符合字段契约"),error);
    return true;
}
QJsonObject normalizedDetails(QJsonObject details) {
    for(auto it=details.begin();it!=details.end();++it)if(it.value().isArray()) {
        QStringList sorted;for(const auto &item:it.value().toArray())sorted.push_back(item.toString());
        std::sort(sorted.begin(),sorted.end());QJsonArray array;for(const auto &item:sorted)array.append(item);it.value()=array;
    }
    return details;
}
}
bool validateAuditContext(const AuditContext &c,QString *error) {
    if(!id(c.requestId,128,true)||!id(c.sourceId,128,true)||!id(c.reasonCode,128,true)
        ||!id(c.taskId,64,true)||!id(c.commandId,64,true)||!id(c.configRevision,64,true))
        return fail(QStringLiteral("审计关联标识无效"),error);
    if(!c.sessionId.isEmpty()) {
        static const QRegularExpression uuid(QStringLiteral("^[a-fA-F0-9]{8}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{12}$"));
        if(uuid.match(c.sessionId).capturedLength()!=c.sessionId.size())return fail(QStringLiteral("审计会话必须是稳定UUID，不能使用令牌"),error);
    }
    return true;
}
bool validateAuditEvent(const AuditEvent &e,QString *error) {
    static const QSet<QString> subjects={"human_user","system","role","binding","project","session","membership","equipment","alarm","publication_task","package_job","point","node","channel","audit"};
    if(!id(e.projectId,64,true)||!id(e.actorId)||!id(e.action,128)||!id(e.subjectId)||!subjects.contains(e.subjectType)
        ||!id(e.moduleId)||!QSet<QString>{"success","denied","failed","conflict"}.contains(e.outcome)
        ||!e.occurredAtUtc.isValid()||e.occurredAtUtc.timeSpec()!=Qt::UTC)
        return fail(QStringLiteral("共享审计事件字段无效"),error);
    return validateAuditContext(e.context,error)&&detailsValid(e.details,error);
}
QJsonObject encodeAuditContext(const AuditContext &c) {
    return {{"requestId",c.requestId},{"sessionId",c.sessionId},{"sourceId",c.sourceId},{"reasonCode",c.reasonCode},
        {"taskId",c.taskId},{"commandId",c.commandId},{"configRevision",c.configRevision},{"authzVersion",QString::number(c.authzVersion)}};
}
bool decodeAuditContext(const QJsonObject &o,AuditContext *c,QString *error) {
    if(!c||o.size()!=8)return fail(QStringLiteral("审计关联字段集合无效"),error);
    for(const auto &key:{"requestId","sessionId","sourceId","reasonCode","taskId","commandId","configRevision","authzVersion"})
        if(!o[key].isString())return fail(QStringLiteral("审计关联字段类型无效"),error);
    AuditContext result;result.requestId=o["requestId"].toString();result.sessionId=o["sessionId"].toString();result.sourceId=o["sourceId"].toString();
    result.reasonCode=o["reasonCode"].toString();result.taskId=o["taskId"].toString();result.commandId=o["commandId"].toString();result.configRevision=o["configRevision"].toString();
    bool ok=false;result.authzVersion=o["authzVersion"].toString().toULongLong(&ok);
    if(!ok||QString::number(result.authzVersion)!=o["authzVersion"].toString()||!validateAuditContext(result,error))return false;
    *c=std::move(result);return true;
}
QByteArray AuditWriter::canonicalPayload(const QString &stableId,const AuditEvent &e,QString *error) {
    if(!id(stableId)||!validateAuditEvent(e,error))return {};
    const auto payload=QJsonDocument(QJsonObject{{"recordType","auditEvent"},{"schemaVersion",1},{"stableId",stableId},
        {"moduleId",e.moduleId},{"projectId",e.projectId},{"actorId",e.actorId},{"action",e.action},{"subjectType",e.subjectType},
        {"subjectId",e.subjectId},{"outcome",e.outcome},{"occurredAt",e.occurredAtUtc.toString(Qt::ISODateWithMs)},
        {"context",encodeAuditContext(e.context)},{"details",normalizedDetails(e.details)}}).toJson(QJsonDocument::Compact);
    if(payload.size()>MaximumRecordBytes){fail(QStringLiteral("审计事件超过容量"),error);return {};}
    return payload;
}
bool AuditWriter::prepare(AuditEvent event,PreparedAuditEvent *out,QString *error,QString stableId) {
    if(!out)return fail(QStringLiteral("审计输出不能为空"),error);
    if(stableId.isEmpty())stableId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    event.details=normalizedDetails(event.details);
    const auto bytes=canonicalPayload(stableId,event,error);if(bytes.isEmpty())return false;
    *out={std::move(stableId),std::move(event),QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()};return true;
}
bool AuditWriter::verify(const PreparedAuditEvent &r,QString *error) {
    const auto bytes=canonicalPayload(r.stableId,r.event,error);
    if(bytes.isEmpty()||!hex(QString::fromLatin1(r.payloadSha256))||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=r.payloadSha256)
        return fail(QStringLiteral("审计摘要不匹配"),error);
    return true;
}
bool AuditWriter::decodeCanonical(QByteArrayView bytes,QByteArray digest,PreparedAuditEvent *out,QString *error) {
    if(!out||bytes.size()>MaximumRecordBytes)return fail(QStringLiteral("审计缓冲记录无效"),error);
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes.toByteArray(),&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject())return fail(QStringLiteral("审计缓冲记录无效"),error);
    const auto o=document.object();PreparedAuditEvent r;auto &e=r.event;
    r.stableId=o["stableId"].toString();r.payloadSha256=std::move(digest);
    e.moduleId=o["moduleId"].toString();e.projectId=o["projectId"].toString();e.actorId=o["actorId"].toString();
    e.action=o["action"].toString();e.subjectType=o["subjectType"].toString();e.subjectId=o["subjectId"].toString();
    e.outcome=o["outcome"].toString();e.occurredAtUtc=QDateTime::fromString(o["occurredAt"].toString(),Qt::ISODateWithMs);
    e.details=o["details"].toObject();
    if(!decodeAuditContext(o["context"].toObject(),&e.context,error)||!verify(r,error)
        ||canonicalPayload(r.stableId,e)!=bytes)return fail(QStringLiteral("审计缓冲记录非规范或摘要不符"),error);
    *out=std::move(r);return true;
}
QByteArray AuditWriter::safeProjectionDigest(const QJsonObject &projection,QString *error) {
    if(!detailsValid(projection,error))return {};
    return QCryptographicHash::hash(QJsonDocument(normalizedDetails(projection)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
} // namespace powercommscada::identity::audit
