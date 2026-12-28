#include "MySqlAuditAppendPrivate.h"
#include "powercommscada/identity/audit/AuditRetention.h"
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
namespace powercommscada::persistence::mysql {
namespace {
QString text(const QString &s){return s.isNull()?QStringLiteral(""):s;}
DbError invalid(){return {DbErrorCode::InvalidData,QStringLiteral("审计事件未通过安全校验"),QStringLiteral("AUDIT_EVENT_INVALID"),false};}
}
DbResult<std::optional<quint64>> retiredAuditSequence(QSqlDatabase &database,const identity::audit::PreparedAuditEvent &record){
    using Result=DbResult<std::optional<quint64>>;
    QSqlQuery q(database);
    // Receipts are immutable. Keep a current locking read without requiring
    // UPDATE, DELETE or LOCK TABLES on the append-only runtime account.
    q.prepare(QStringLiteral("SELECT audit_sequence,audit_id,project_id,actor_id,action,subject_type,subject_id,outcome,occurred_at,detail_json,module_id,request_id,session_id,source_id,reason_code,task_id,command_id,config_revision,authz_version,payload_sha256 FROM iam_administration_audit WHERE audit_id=? FOR SHARE"));
    q.addBindValue(identity::audit::AuditRetention::receiptId(record.stableId));
    if(!q.exec())return Result::failure({DbErrorCode::Unavailable,QStringLiteral("归档去重核验失败"),QStringLiteral("AUDIT_RETIREMENT_LOOKUP_FAILED"),false});
    if(!q.next()){
        if(q.lastError().isValid())return Result::failure({DbErrorCode::Unavailable,QStringLiteral("归档去重核验失败"),QStringLiteral("AUDIT_RETIREMENT_LOOKUP_FAILED"),false});
        return Result::success(std::nullopt);
    }
    identity::audit::StoredAuditEvent r;r.sequence=q.value(0).toULongLong();auto &p=r.record;auto &e=p.event;auto &c=e.context;
    p.stableId=q.value(1).toString();e.projectId=q.value(2).toString();e.actorId=q.value(3).toString();e.action=q.value(4).toString();
    e.subjectType=q.value(5).toString();e.subjectId=q.value(6).toString();e.outcome=q.value(7).toString();e.occurredAtUtc=q.value(8).toDateTime();e.occurredAtUtc.setTimeZone(QTimeZone::UTC);
    QJsonParseError parse;const auto details=QJsonDocument::fromJson(q.value(9).toByteArray(),&parse);
    e.details=details.object();e.moduleId=q.value(10).toString();c.requestId=q.value(11).toString();c.sessionId=q.value(12).toString();
    c.sourceId=q.value(13).toString();c.reasonCode=q.value(14).toString();c.taskId=q.value(15).toString();c.commandId=q.value(16).toString();
    c.configRevision=q.value(17).toString();c.authzVersion=q.value(18).toULongLong();p.payloadSha256=q.value(19).toByteArray();
    quint64 original=0;
    if(parse.error!=QJsonParseError::NoError||!details.isObject()||!identity::audit::AuditRetention::matchesReceipt(r,record,&original))
        return Result::failure({DbErrorCode::Conflict,QStringLiteral("归档去重证据内容不匹配"),QStringLiteral("AUDIT_RETIRED_CONTENT_CONFLICT"),false});
    return Result::success(original);
}
DbResult<quint64> appendAuditWithinTransaction(QSqlDatabase &database,const identity::audit::AuditEvent &event){
    identity::audit::PreparedAuditEvent prepared;
    if(!identity::audit::AuditWriter::prepare(event,&prepared))return DbResult<quint64>::failure(invalid());
    return appendPreparedAuditWithinTransaction(database,prepared);
}
DbResult<quint64> appendPreparedAuditWithinTransaction(QSqlDatabase &database,const identity::audit::PreparedAuditEvent &record){
    if(!identity::audit::AuditWriter::verify(record))return DbResult<quint64>::failure(invalid());
    const auto retired=retiredAuditSequence(database,record);
    if(!retired)return DbResult<quint64>::failure(retired.error());
    // Transactional business mutations must retain duplicate-ID failure semantics.
    // Only MySqlAuditRepository::appendPrepared (observation delivery) may ACK a replay.
    if(retired.value())return DbResult<quint64>::failure({DbErrorCode::Conflict,
        QStringLiteral("审计标识已归档，不得重复提交业务修改"),QStringLiteral("AUDIT_ALREADY_RETIRED"),false});
    return audit_storage::insertVerifiedRow(database,record);
}
DbResult<quint64> audit_storage::insertVerifiedRow(QSqlDatabase &database,
                                                  const identity::audit::PreparedAuditEvent &record){
    const auto &e=record.event;const auto &c=e.context;
    QSqlQuery query(database);
    query.prepare(QStringLiteral("INSERT INTO iam_administration_audit(audit_id,project_id,actor_id,action,subject_type,subject_id,outcome,occurred_at,detail_json,module_id,request_id,session_id,source_id,reason_code,task_id,command_id,config_revision,authz_version,payload_sha256) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    const QVariantList values={record.stableId,e.projectId.isEmpty()?QVariant(QMetaType::fromType<QString>()):QVariant(e.projectId),
        e.actorId,e.action,e.subjectType,e.subjectId,e.outcome,e.occurredAtUtc,QString::fromUtf8(QJsonDocument(e.details).toJson(QJsonDocument::Compact)),
        e.moduleId,text(c.requestId),text(c.sessionId),text(c.sourceId),text(c.reasonCode),text(c.taskId),text(c.commandId),text(c.configRevision),
        QVariant::fromValue(c.authzVersion),QString::fromLatin1(record.payloadSha256)};
    for(const auto &value:values)query.addBindValue(value);
    if(!query.exec()){
        bool ok=false;const auto native=query.lastError().nativeErrorCode().toInt(&ok);
        return DbResult<quint64>::failure({ok&&native==1062?DbErrorCode::Conflict:DbErrorCode::Unavailable,
            QStringLiteral("审计持久化失败，操作不能提交"),ok?QStringLiteral("QMYSQL:%1").arg(native):QStringLiteral("AUDIT_APPEND_FAILED"),false});
    }
    bool ok=false;const auto sequence=query.lastInsertId().toULongLong(&ok);
    if(!ok||!sequence)return DbResult<quint64>::failure({DbErrorCode::Internal,QStringLiteral("审计序号无效"),QStringLiteral("AUDIT_SEQUENCE_INVALID"),false});
    return DbResult<quint64>::success(sequence);
}
} // namespace powercommscada::persistence::mysql
