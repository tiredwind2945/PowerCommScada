#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/identity/PermissionCatalog.h"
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
    return (optional&&value.isEmpty())||(!value.isEmpty()&&value.size()<=maximum&&pattern.match(value).hasMatch());
}
bool safeText(const QString &value,int maximum) {
    if(value.size()>maximum)return false;
    for(const auto character:value)if(character.category()==QChar::Other_Control)return false;
    return true;
}
bool hex(const QJsonValue &value) {
    static const QRegularExpression hash(QStringLiteral("^[a-f0-9]{64}$"));
    return value.isString()&&hash.match(value.toString()).hasMatch();
}
const QSet<QString> permissionFields={"permissions","previousPermissions","delegablePermissions","previousDelegablePermissions"};
const QSet<QString> textFields={"currentDisplayName","previousDisplayName","currentRoleName","previousRoleName"};
const QSet<QString> idFields={"scopeId","previousScopeId","roleId","previousRoleId","subjectId","previousSubjectId",
    "targetUserId","operationId","revisionId","nodeId","channelId","equipmentId","alarmId","transitionId","ruleId","pointId"};
const QSet<QString> scalarFields={"enabled","previousEnabled","passwordChangeRequired","export","rowVersion","previousRowVersion",
    "expectedRowVersion","authzVersion","permissionCount","resultCount","count","scopeType","previousScopeType","scopeMatchPolicy","previousScopeMatchPolicy","subjectType",
    "previousSubjectType","validFrom","validUntil","previousValidFrom","previousValidUntil","trustMode","phase","taskState",
    "fromState","toState","ruleRevision","availability","beforeDigest","afterDigest","changesDigest"};
const QSet<QString> changeFields={"displayName","name","enabled","permissions","delegablePermissions","scopeType","scopeId","scopeMatchPolicy",
    "subjectType","subjectId","roleId","validFrom","validUntil","nodeId","channelId","trustMode","peerIdentity",
    "passwordChangeRequired","directory","rules","revision","state","acknowledgement"};
bool detailsValid(const QJsonObject &object,QString *error) {
    if(QJsonDocument(object).toJson(QJsonDocument::Compact).size()>AuditWriter::MaximumDetailsBytes)
        return fail(QStringLiteral("审计安全元数据超过容量"),error);
    for(auto it=object.begin();it!=object.end();++it) {
        const auto key=it.key();const auto value=it.value();
        if(permissionFields.contains(key)||key=="changedFields") {
            if(!value.isArray()||value.toArray().size()>100)return fail(QStringLiteral("审计集合字段无效"),error);
            QSet<QString> seen;
            for(const auto &item:value.toArray()) {
                if(!item.isString()||seen.contains(item.toString())
                    ||(key=="changedFields"?!changeFields.contains(item.toString()):!PermissionCatalog::contains(item.toString())))
                    return fail(QStringLiteral("审计集合含未知或重复字段"),error);
                seen.insert(item.toString());
            }
        } else if(key=="shelvingScope") {
            if(value!=QJsonValue("rule")&&value!=QJsonValue("occurrence"))return fail(QStringLiteral("搁置范围无效"),error);
        } else if(key=="shelvingReason") {
            if(!value.isString()||value.toString().trimmed().isEmpty()||value.toString().size()>512)return fail(QStringLiteral("搁置原因无效"),error);
            for(auto c:value.toString())if(c.unicode()<32&&c!=QChar('\n')&&c!=QChar('\r')&&c!=QChar('\t'))return fail(QStringLiteral("搁置原因包含控制字符"),error);
        } else if(textFields.contains(key)) {
            if(!value.isString()||!safeText(value.toString(),256))return fail(QStringLiteral("审计名称字段无效"),error);
        } else if(idFields.contains(key)) {
            if(!value.isString()||!id(value.toString(),key.endsWith("ScopeId")||key=="scopeId"?128:64))return fail(QStringLiteral("审计引用字段无效"),error);
        } else if(scalarFields.contains(key)) {
            if(key.endsWith("Digest")) {if(!hex(value))return fail(QStringLiteral("审计安全摘要无效"),error);}
            else if(key=="enabled"||key=="previousEnabled"||key=="passwordChangeRequired"||key=="export") {
                if(!value.isBool())return fail(QStringLiteral("审计开关字段无效"),error);
            } else if(key.endsWith("Version")||key=="ruleRevision") {
                bool ok=false;const auto number=value.toString().toULongLong(&ok);
                if(!value.isString()||!ok||QString::number(number)!=value.toString())return fail(QStringLiteral("审计版本字段无效"),error);
            } else if(key.endsWith("Count")||key=="count") {
                if(!value.isDouble()||value.toDouble()<0||value.toDouble()>1000000||value.toDouble()!=value.toInt())return fail(QStringLiteral("审计计数字段无效"),error);
            } else if(key.endsWith("From")||key.endsWith("Until")) {
                if(!value.isString())return fail(QStringLiteral("审计时限字段无效"),error);
                if(!value.toString().isEmpty()) {const auto date=QDateTime::fromString(value.toString(),Qt::ISODateWithMs);
                    if(!date.isValid()||date.timeSpec()!=Qt::UTC)return fail(QStringLiteral("审计时限必须UTC"),error);}
            } else if(!value.isString()||!id(value.toString(),128))return fail(QStringLiteral("审计状态字段无效"),error);
        } else return fail(QStringLiteral("审计元数据含未允许字段"),error);
    }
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
        if(!uuid.match(c.sessionId).hasMatch())return fail(QStringLiteral("审计会话必须是稳定UUID，不能使用令牌"),error);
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
QByteArray AuditWriter::safeProjectionDigest(const QJsonObject &projection,QString *error) {
    if(!detailsValid(projection,error))return {};
    return QCryptographicHash::hash(QJsonDocument(normalizedDetails(projection)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
} // namespace powercommscada::identity::audit
