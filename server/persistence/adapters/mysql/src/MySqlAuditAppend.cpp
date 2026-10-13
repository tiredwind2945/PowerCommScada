#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
namespace powercommscada::persistence::mysql {
namespace {
QString text(const QString &s){return s.isNull()?QStringLiteral(""):s;}
DbError invalid(){return {DbErrorCode::InvalidData,QStringLiteral("审计事件未通过安全校验"),QStringLiteral("AUDIT_EVENT_INVALID"),false};}
}
DbResult<quint64> appendAuditWithinTransaction(QSqlDatabase &database,const identity::audit::AuditEvent &event){
    identity::audit::PreparedAuditEvent prepared;
    if(!identity::audit::AuditWriter::prepare(event,&prepared))return DbResult<quint64>::failure(invalid());
    return appendPreparedAuditWithinTransaction(database,prepared);
}
DbResult<quint64> appendPreparedAuditWithinTransaction(QSqlDatabase &database,const identity::audit::PreparedAuditEvent &record){
    if(!identity::audit::AuditWriter::verify(record))return DbResult<quint64>::failure(invalid());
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
