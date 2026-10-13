#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/identity/audit/AuditWriter.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString message, QString *error) {
    if (error) *error = std::move(message);
    return false;
}
bool identifier(const QString &id) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$"));
    return pattern.match(id).hasMatch();
}
QString utcText(const QDateTime &date) { return date.toUTC().toString(Qt::ISODateWithMs); }
bool readUtc(const QJsonValue &value, QDateTime *date) {
    if (!value.isString() || !value.toString().endsWith(QLatin1Char('Z'))) return false;
    *date = QDateTime::fromString(value.toString(), Qt::ISODateWithMs).toUTC();
    return date->isValid();
}
bool number(const QJsonValue &value, quint64 *out) {
    if (!value.isString()) return false;
    bool ok = false; *out = value.toString().toULongLong(&ok);
    return ok && *out && QString::number(*out) == value.toString();
}
bool object(QByteArrayView bytes, const QString &type, int size, QJsonObject *out, QString *error) {
    if (bytes.isEmpty() || bytes.size() > 16 * 1024 * 1024) return fail(QStringLiteral("身份记录载荷为空或超过限制"), error);
    QJsonParseError parse; const auto document = QJsonDocument::fromJson(bytes.toByteArray(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) return fail(QStringLiteral("身份记录不是有效 JSON 对象"), error);
    *out = document.object();
    if (out->size() != size || (*out)["recordType"] != type || (*out)["schemaVersion"] != 1)
        return fail(QStringLiteral("身份记录类型、版本或字段集合不受支持"), error);
    return true;
}
bool persistentTimes(const QDateTime &created, const QDateTime &updated) {
    return created.isValid() && updated.isValid() && updated >= created;
}
bool mapId(const ReferenceRewriteMap &rewrites, const QString &kind, QString *id, QString *error) {
    const auto mapped = rewrites.rewrite(kind, *id);
    if (!identifier(mapped)) return fail(QStringLiteral("身份记录缺少有效的 %1 引用重写").arg(kind), error);
    *id = mapped; return true;
}
bool validDirectory(const IdentityDirectoryPackageRecord &record) {
    if (!identifier(record.projectId) || record.userIds.size() > 100000 || record.roleIds.size() > 100000) return false;
    for (const auto &ids : {record.userIds, record.roleIds}) {
        QSet<QString> seen;
        for (const auto &id : ids) {
            if (!identifier(id) || seen.contains(id)) return false;
            seen.insert(id);
        }
    }
    return true;
}
QJsonArray strings(const QStringList &values) { QJsonArray out; for (const auto &value : values) out.append(value); return out; }
}

PackageParticipantDescriptor SystemSubjectPackageCodec::descriptor() {
    return {QStringLiteral("identity.systemSubjects"), QStringLiteral("identity"), SchemaVersion,
        {QStringLiteral("project.metadata")}, {PackageCoverage::FullProject, PackageCoverage::FullBackup}};
}
QByteArray SystemSubjectPackageCodec::encode(const identity::SystemSubject &r, QString *error) {
    QString validation;
    if (!identity::validateSystemSubject(r, &validation) || !persistentTimes(r.createdAtUtc, r.updatedAtUtc)) {
        fail(QStringLiteral("系统主体记录校验失败：%1").arg(validation), error); return {};
    }
    return QJsonDocument(QJsonObject{{"recordType", "systemSubject"}, {"schemaVersion", 1},
        {"systemId", r.systemId}, {"projectId", r.projectId}, {"displayName", r.displayName},
        {"nodeId", r.nodeId}, {"channelId", r.channelId}, {"peerIdentity", r.peerIdentity},
        {"trustMode", r.trustMode}, {"enabled", r.enabled}, {"authzVersion", QString::number(r.authzVersion)},
        {"rowVersion", QString::number(r.rowVersion)}, {"createdAt", utcText(r.createdAtUtc)},
        {"updatedAt", utcText(r.updatedAtUtc)}}).toJson(QJsonDocument::Compact);
}
bool SystemSubjectPackageCodec::decode(QByteArrayView bytes, SystemSubjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites, identity::SystemSubject *record, QString *error) {
    if (!record) return fail(QStringLiteral("系统主体解码输出不能为空"), error);
    QJsonObject o; if (!object(bytes, QStringLiteral("systemSubject"), 14, &o, error)) return false;
    for (const auto &field : {"systemId", "projectId", "displayName", "nodeId", "channelId", "peerIdentity", "trustMode"})
        if (!o[field].isString()) return fail(QStringLiteral("系统主体文本字段类型无效"), error);
    identity::SystemSubject r;
    r.systemId=o["systemId"].toString(); r.projectId=o["projectId"].toString(); r.displayName=o["displayName"].toString();
    r.nodeId=o["nodeId"].toString(); r.channelId=o["channelId"].toString(); r.peerIdentity=o["peerIdentity"].toString();
    r.trustMode=o["trustMode"].toString(); r.enabled=o["enabled"].toBool();
    if (!o["enabled"].isBool() || !number(o["authzVersion"], &r.authzVersion) || !number(o["rowVersion"], &r.rowVersion)
        || !readUtc(o["createdAt"], &r.createdAtUtc) || !readUtc(o["updatedAt"], &r.updatedAtUtc)
        || !persistentTimes(r.createdAtUtc, r.updatedAtUtc)) return fail(QStringLiteral("系统主体版本、启用状态或时间无效"), error);
    QString validation;
    if (!identity::validateSystemSubject(r, &validation)) return fail(validation, error);
    if (mode == SystemSubjectPackageImportMode::Clone || mode == SystemSubjectPackageImportMode::CrossDomainImport) {
        if (!mapId(rewrites, QStringLiteral("systemSubject"), &r.systemId, error)
            || !mapId(rewrites, QStringLiteral("project"), &r.projectId, error)
            || (!r.nodeId.isEmpty() && !mapId(rewrites, QStringLiteral("node"), &r.nodeId, error))
            || (!r.channelId.isEmpty() && !mapId(rewrites, QStringLiteral("channel"), &r.channelId, error))) return false;
    }
    if (mode != SystemSubjectPackageImportMode::SameIdentityDomainBackupRestore) {
        r.enabled=false; r.trustMode=QStringLiteral("unverified"); r.peerIdentity.clear(); r.authzVersion=1; r.rowVersion=1;
    }
    if (!identity::validateSystemSubject(r, &validation)) return fail(validation, error);
    *record=std::move(r); if (error) error->clear(); return true;
}

PackageParticipantDescriptor IdentityDirectoryPackageCodec::descriptor() {
    return {QStringLiteral("identity.projectDirectory"), QStringLiteral("identity"), SchemaVersion,
        {QStringLiteral("project.metadata"), QStringLiteral("identity.accounts"), QStringLiteral("identity.authorization")},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup}};
}
QByteArray IdentityDirectoryPackageCodec::encode(const IdentityDirectoryPackageRecord &r, QString *error) {
    if (!validDirectory(r)) { fail(QStringLiteral("身份工程归属包含无效或重复引用"), error); return {}; }
    return QJsonDocument(QJsonObject{{"recordType", "identityProjectDirectory"}, {"schemaVersion", 1},
        {"projectId", r.projectId}, {"userIds", strings(r.userIds)}, {"roleIds", strings(r.roleIds)}}).toJson(QJsonDocument::Compact);
}
bool IdentityDirectoryPackageCodec::decode(QByteArrayView bytes, bool rewriteReferences,
    const ReferenceRewriteMap &rewrites, IdentityDirectoryPackageRecord *record, QString *error) {
    if (!record) return fail(QStringLiteral("身份工程归属输出不能为空"), error);
    QJsonObject o; if (!object(bytes, QStringLiteral("identityProjectDirectory"), 5, &o, error)) return false;
    IdentityDirectoryPackageRecord r; r.projectId=o["projectId"].toString();
    if (!o["userIds"].isArray() || !o["roleIds"].isArray()) return fail(QStringLiteral("身份归属引用集合无效"), error);
    for (const auto &pair : {qMakePair(QStringLiteral("userIds"), &r.userIds), qMakePair(QStringLiteral("roleIds"), &r.roleIds)}) {
        for (const auto &value : o[pair.first].toArray()) {
            if (!value.isString()) return fail(QStringLiteral("身份归属引用必须是字符串"), error);
            pair.second->push_back(value.toString());
        }
    }
    if (!validDirectory(r)) return fail(QStringLiteral("身份工程归属包含无效或重复引用"), error);
    if (rewriteReferences) {
        if (!mapId(rewrites, QStringLiteral("project"), &r.projectId, error)) return false;
        for (auto &id : r.userIds) if (!mapId(rewrites, QStringLiteral("user"), &id, error)) return false;
        for (auto &id : r.roleIds) if (!mapId(rewrites, QStringLiteral("role"), &id, error)) return false;
    }
    if (!validDirectory(r)) return fail(QStringLiteral("身份工程归属重写后产生重复引用"), error);
    *record=std::move(r); if (error) error->clear(); return true;
}

PackageParticipantDescriptor IdentityAuditPackageCodec::descriptor() {
    return {QStringLiteral("identity.administrationAudit"), QStringLiteral("identity"), SchemaVersion,
        {}, {PackageCoverage::FullBackup}};
}
QByteArray IdentityAuditPackageCodec::encode(const IdentityAuditPackageRecord &r, QString *error) {
    QString validation; quint64 sequence=0;
    if (!identifier(r.stableId) || !number(QJsonValue(r.record.auditId), &sequence)
        || !identity::validateIdentityAuditRecord(r.record, &validation)) {
        fail(QStringLiteral("审计备份记录校验失败：%1").arg(validation), error); return {};
    }
    const auto &a=r.record;
    identity::audit::AuditEvent safeEvent{a.projectId,a.actorId,a.action,a.subjectType,a.subjectId,a.outcome,a.occurredAtUtc,a.details,a.moduleId,a.auditContext};
    if(!identity::audit::validateAuditEvent(safeEvent,error)
        ||(!a.payloadSha256.isEmpty()&&!identity::audit::AuditWriter::verify({r.stableId,safeEvent,a.payloadSha256},error)))return {};
    return QJsonDocument(QJsonObject{{"recordType", "identityAdministrationAudit"}, {"schemaVersion", 2},
        {"stableId", r.stableId}, {"auditSequence", a.auditId}, {"projectId", a.projectId}, {"actorId", a.actorId},
        {"action", a.action}, {"subjectType", a.subjectType}, {"subjectId", a.subjectId}, {"outcome", a.outcome},
        {"occurredAt", utcText(a.occurredAtUtc)}, {"details", a.details}, {"moduleId",a.moduleId},
        {"context",identity::audit::encodeAuditContext(a.auditContext)},
        {"payloadSha256",QString::fromLatin1(a.payloadSha256)}}).toJson(QJsonDocument::Compact);
}
bool IdentityAuditPackageCodec::decode(QByteArrayView bytes, ProjectPackageImportMode mode,
    std::optional<IdentityAuditPackageRecord> *record, QString *error) {
    if (!record) return fail(QStringLiteral("审计备份输出不能为空"), error);
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes.toByteArray(),&parse);
    if(bytes.isEmpty()||bytes.size()>identity::audit::AuditWriter::MaximumRecordBytes||parse.error!=QJsonParseError::NoError||!document.isObject())
        return fail(QStringLiteral("审计备份载荷无效或超过限制"),error);
    const QJsonObject o=document.object();const bool legacy=o["schemaVersion"]==QJsonValue(1);
    if(o["recordType"]!="identityAdministrationAudit"||(!legacy&&o["schemaVersion"]!=QJsonValue(2))||o.size()!=(legacy?12:15))
        return fail(QStringLiteral("审计备份类型、版本或字段无效"),error);
    IdentityAuditPackageRecord r; r.stableId=o["stableId"].toString(); auto &a=r.record;
    a.auditId=o["auditSequence"].toString(); a.projectId=o["projectId"].toString(); a.actorId=o["actorId"].toString();
    a.action=o["action"].toString(); a.subjectType=o["subjectType"].toString(); a.subjectId=o["subjectId"].toString();
    a.outcome=o["outcome"].toString(); a.details=o["details"].toObject();
    if(!legacy){
        if(!o["moduleId"].isString()||!o["context"].isObject()||!o["payloadSha256"].isString()
            ||!identity::audit::decodeAuditContext(o["context"].toObject(),&a.auditContext,error))return false;
        a.moduleId=o["moduleId"].toString();a.payloadSha256=o["payloadSha256"].toString().toLatin1();
    }
    quint64 sequence=0; QString validation;
    if (!identifier(r.stableId) || !number(o["auditSequence"], &sequence) || !o["details"].isObject()
        || !readUtc(o["occurredAt"], &a.occurredAtUtc) || !identity::validateIdentityAuditRecord(a, &validation))
        return fail(QStringLiteral("审计备份字段或脱敏校验失败：%1").arg(validation), error);
    if(!a.payloadSha256.isEmpty()){
        identity::audit::AuditEvent e{a.projectId,a.actorId,a.action,a.subjectType,a.subjectId,a.outcome,a.occurredAtUtc,a.details,a.moduleId,a.auditContext};
        if(!identity::audit::AuditWriter::verify({r.stableId,e,a.payloadSha256},error))return false;
    }
    if (mode == ProjectPackageImportMode::BackupRestore) *record=std::move(r); else record->reset();
    if (error) error->clear(); return true;
}
} // namespace powercommscada::project
