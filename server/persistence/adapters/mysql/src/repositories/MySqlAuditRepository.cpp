#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QJsonDocument>
#include <QTimeZone>
#include <QUuid>
namespace powercommscada::persistence::mysql {
namespace {
DbError error(const char *code){return {DbErrorCode::Unavailable,QStringLiteral("审计仓储操作失败"),QString::fromLatin1(code),false};}
QDateTime utc(const QVariant &value){auto date=value.toDateTime();date.setTimeZone(QTimeZone::UTC);return date;}
}
class MySqlAuditRepository::Impl {
public:
    QString name;QSqlDatabase database;ThreadBoundResource owner;
    ~Impl(){database.close();database={};removeMySqlDatabase(name);}
};
MySqlAuditRepository::MySqlAuditRepository(std::unique_ptr<Impl> impl):m_impl(std::move(impl)){}
MySqlAuditRepository::~MySqlAuditRepository()=default;
DbResult<std::unique_ptr<MySqlAuditRepository>> MySqlAuditRepository::connect(const MySqlProbeConfig &config,QStringView password){
    auto impl=std::make_unique<Impl>();impl->name=QStringLiteral("powercommscada-audit-")+QUuid::createUuid().toString(QUuid::WithoutBraces);
    impl->database=registerMySqlDatabase(impl->name);impl->database.setHostName(config.host);impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);impl->database.setConnectOptions(config.connectOptions);
    if(!impl->database.open(config.username,password.toString()))return DbResult<std::unique_ptr<MySqlAuditRepository>>::failure(error("AUDIT_CONNECT_FAILED"));
    QSqlQuery zone(impl->database);if(!zone.exec(QStringLiteral("SET time_zone='+00:00'")))return DbResult<std::unique_ptr<MySqlAuditRepository>>::failure(error("AUDIT_TIMEZONE_FAILED"));
    return DbResult<std::unique_ptr<MySqlAuditRepository>>::success(std::unique_ptr<MySqlAuditRepository>(new MySqlAuditRepository(std::move(impl))));
}
DbResult<quint64> MySqlAuditRepository::append(const identity::audit::AuditEvent &event){
    const auto owner=m_impl->owner.verifyAccess(QStringLiteral("mysql-shared-audit"));if(!owner)return DbResult<quint64>::failure(owner.error());
    if(!m_impl->database.transaction())return DbResult<quint64>::failure(error("AUDIT_BEGIN_FAILED"));
    auto result=appendAuditWithinTransaction(m_impl->database,event);
    if(!result){m_impl->database.rollback();return result;}
    if(!m_impl->database.commit()){m_impl->database.rollback();auto e=error("AUDIT_COMMIT_UNKNOWN");e.code=DbErrorCode::CommitResultUnknown;return DbResult<quint64>::failure(e);}
    return result;
}
DbResult<AuditPage> MySqlAuditRepository::readPage(const AuditPageRequest &request){
    const auto owner=m_impl->owner.verifyAccess(QStringLiteral("mysql-shared-audit"));if(!owner)return DbResult<AuditPage>::failure(owner.error());
    if(request.limit<1||request.limit>1000||(!request.projectId.isEmpty()&&request.projectId.size()>64)
        ||(request.throughSequence&&request.afterSequence>request.throughSequence))
        return DbResult<AuditPage>::failure({DbErrorCode::InvalidData,QStringLiteral("审计分页范围无效"),QStringLiteral("AUDIT_PAGE_INVALID"),false});
    AuditPage page;page.throughSequence=request.throughSequence;
    if(!page.throughSequence){
        QSqlQuery high(m_impl->database);high.prepare(QStringLiteral("SELECT COALESCE(MAX(audit_sequence),0) FROM iam_administration_audit")
            +(request.projectId.isEmpty()?QString():QStringLiteral(" WHERE project_id=?")));
        if(!request.projectId.isEmpty())high.addBindValue(request.projectId);
        if(!high.exec()||!high.next())return DbResult<AuditPage>::failure(error("AUDIT_HIGH_WATER_FAILED"));page.throughSequence=high.value(0).toULongLong();
    }
    QSqlQuery query(m_impl->database);query.prepare(QStringLiteral("SELECT audit_sequence,audit_id,project_id,actor_id,action,subject_type,subject_id,outcome,occurred_at,detail_json,module_id,request_id,session_id,source_id,reason_code,task_id,command_id,config_revision,authz_version,payload_sha256 FROM iam_administration_audit WHERE audit_sequence>? AND audit_sequence<=?")
        +(request.projectId.isEmpty()?QString():QStringLiteral(" AND project_id=?"))+QStringLiteral(" ORDER BY audit_sequence LIMIT ?"));
    query.addBindValue(QVariant::fromValue(request.afterSequence));query.addBindValue(QVariant::fromValue(page.throughSequence));
    if(!request.projectId.isEmpty())query.addBindValue(request.projectId);query.addBindValue(request.limit+1);
    if(!query.exec())return DbResult<AuditPage>::failure(error("AUDIT_PAGE_READ_FAILED"));
    while(query.next()){
        identity::audit::StoredAuditEvent r;r.sequence=query.value(0).toULongLong();auto &p=r.record;auto &e=p.event;auto &c=e.context;
        p.stableId=query.value(1).toString();e.projectId=query.value(2).toString();e.actorId=query.value(3).toString();e.action=query.value(4).toString();
        e.subjectType=query.value(5).toString();e.subjectId=query.value(6).toString();e.outcome=query.value(7).toString();e.occurredAtUtc=utc(query.value(8));
        QJsonParseError parse;const auto details=QJsonDocument::fromJson(query.value(9).toByteArray(),&parse);
        if(parse.error!=QJsonParseError::NoError||!details.isObject())return DbResult<AuditPage>::failure(error("AUDIT_DETAILS_INVALID"));e.details=details.object();
        e.moduleId=query.value(10).toString();c.requestId=query.value(11).toString();c.sessionId=query.value(12).toString();c.sourceId=query.value(13).toString();
        c.reasonCode=query.value(14).toString();c.taskId=query.value(15).toString();c.commandId=query.value(16).toString();c.configRevision=query.value(17).toString();c.authzVersion=query.value(18).toULongLong();
        p.payloadSha256=query.value(19).toByteArray();r.legacyUnverified=p.payloadSha256.isEmpty();
        if(!r.sequence||!identity::audit::validateAuditEvent(e)||(!r.legacyUnverified&&!identity::audit::AuditWriter::verify(p)))
            return DbResult<AuditPage>::failure({DbErrorCode::InvalidData,QStringLiteral("审计记录或摘要损坏"),QStringLiteral("AUDIT_INTEGRITY_FAILED"),false});
        page.records.push_back(std::move(r));
    }
    if(page.records.size()>request.limit){page.records.resize(request.limit);page.hasMore=true;}
    return DbResult<AuditPage>::success(std::move(page));
}
} // namespace powercommscada::persistence::mysql
