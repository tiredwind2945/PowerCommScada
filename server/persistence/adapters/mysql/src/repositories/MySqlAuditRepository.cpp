#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "../infrastructure/MySqlAuditAppendPrivate.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QTimeZone>
#include <QUuid>
namespace powercommscada::persistence::mysql {
namespace {
DbError error(const char *code){return {DbErrorCode::Unavailable,QStringLiteral("审计仓储操作失败"),QString::fromLatin1(code),false};}
QDateTime utc(const QVariant &value){auto date=value.toDateTime();date.setTimeZone(QTimeZone::UTC);return date;}
}
class MySqlAuditRepository::Impl {
public:
    QString name;QByteArray targetSha256;QSqlDatabase database;ThreadBoundResource owner;
    ~Impl(){database.close();database={};removeMySqlDatabase(name);}
};
MySqlAuditRepository::MySqlAuditRepository(std::unique_ptr<Impl> impl):m_impl(std::move(impl)){}
MySqlAuditRepository::~MySqlAuditRepository()=default;
QByteArray MySqlAuditRepository::targetDigest(const MySqlProbeConfig &config){
    return QCryptographicHash::hash(QJsonDocument(QJsonArray{"mysql",config.host.toLower(),int(config.port),config.databaseName}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
DbResult<std::unique_ptr<MySqlAuditRepository>> MySqlAuditRepository::connect(const MySqlProbeConfig &config,QStringView password){
    auto impl=std::make_unique<Impl>();impl->targetSha256=targetDigest(config);impl->name=QStringLiteral("powercommscada-audit-")+QUuid::createUuid().toString(QUuid::WithoutBraces);
    impl->database=registerMySqlDatabase(impl->name);impl->database.setHostName(config.host);impl->database.setPort(config.port);
    // A silent reconnect drops the transaction, row locks and UTC session.
    // Only the delivery worker may retry against a fresh connection.
    QStringList options;
    for(const auto &option:config.connectOptions.split(u';',Qt::SkipEmptyParts))
        if(option.section(u'=',0,0).trimmed().compare(QStringLiteral("MYSQL_OPT_RECONNECT"),Qt::CaseInsensitive)!=0)
            options.append(option);
    options.append(QStringLiteral("MYSQL_OPT_RECONNECT=0"));
    impl->database.setDatabaseName(config.databaseName);impl->database.setConnectOptions(options.join(u';'));
    if(!impl->database.open(config.username,password.toString()))return DbResult<std::unique_ptr<MySqlAuditRepository>>::failure(error("AUDIT_CONNECT_FAILED"));
    QSqlQuery zone(impl->database);if(!zone.exec(QStringLiteral("SET time_zone='+00:00'")))return DbResult<std::unique_ptr<MySqlAuditRepository>>::failure(error("AUDIT_TIMEZONE_FAILED"));
    return DbResult<std::unique_ptr<MySqlAuditRepository>>::success(std::unique_ptr<MySqlAuditRepository>(new MySqlAuditRepository(std::move(impl))));
}
DbResult<quint64> MySqlAuditRepository::append(const identity::audit::AuditEvent &event){
    identity::audit::PreparedAuditEvent record;
    if(!identity::audit::AuditWriter::prepare(event,&record))return DbResult<quint64>::failure({DbErrorCode::InvalidData,QStringLiteral("审计事件无效"),QStringLiteral("AUDIT_EVENT_INVALID"),false});
    return appendPrepared(record);
}
DbResult<quint64> MySqlAuditRepository::appendPrepared(const identity::audit::PreparedAuditEvent &record){
    const auto owner=m_impl->owner.verifyAccess(QStringLiteral("mysql-shared-audit"));if(!owner)return DbResult<quint64>::failure(owner.error());
    if(!identity::audit::AuditWriter::verify(record))return DbResult<quint64>::failure({DbErrorCode::InvalidData,QStringLiteral("审计事件无效"),QStringLiteral("AUDIT_EVENT_INVALID"),false});
    using Result = DbResult<quint64>;
    auto &db = m_impl->database;

    // Probe both possible identities without taking gap locks. The four
    // observation writers can otherwise all lock the same empty index range
    // at startup and deadlock as soon as they try to insert distinct IDs.
    // This probe never establishes delivery; all evidence is rechecked below.
    QSqlQuery probe(db);
    probe.prepare(QStringLiteral("SELECT 1 FROM iam_administration_audit WHERE audit_id IN (?,?) LIMIT 1"));
    probe.addBindValue(record.stableId);
    probe.addBindValue(identity::audit::AuditRetention::receiptId(record.stableId));
    if (!probe.exec()) return Result::failure(error("AUDIT_PROBE_FAILED"));
    const bool known = probe.next();
    if (probe.lastError().isValid()) return Result::failure(error("AUDIT_PROBE_FAILED"));
    probe.finish();

    if (!db.transaction()) return Result::failure(error("AUDIT_BEGIN_FAILED"));
    const auto rollback = [&](Result result) {
        if (db.rollback()) return result;
        db.close();
        return Result::failure(error("AUDIT_ROLLBACK_FAILED"));
    };
    if (!known) {
        // An INSERT reserves the unique original ID. Retirement locks that
        // same row before adding its permanent receipt and deleting the body.
        const auto inserted = audit_storage::insertVerifiedRow(db,record);
        if (inserted) {
            const auto retired = retiredAuditSequence(db,record);
            if (!retired) return rollback(Result::failure(retired.error()));
            if (retired.value()) return rollback(Result::success(*retired.value()));
            if (!db.commit()) {
                db.close();
                auto failure = error("AUDIT_COMMIT_UNKNOWN");
                failure.code = DbErrorCode::CommitResultUnknown;
                return Result::failure(failure);
            }
            return inserted;
        }
        // A concurrent writer may have won the same ID after our probe.
        if (inserted.error().diagnosticCode != u"QMYSQL:1062") return rollback(inserted);
    }

    QSqlQuery existing(db);
    existing.prepare(QStringLiteral("SELECT audit_sequence FROM iam_administration_audit WHERE audit_id=? FOR SHARE"));
    existing.addBindValue(record.stableId);
    if (!existing.exec()) return rollback(Result::failure(error("AUDIT_RECONCILE_FAILED")));
    if (!existing.next()) {
        if (existing.lastError().isValid()) return rollback(Result::failure(error("AUDIT_RECONCILE_FAILED")));
        existing.finish();
        const auto retired = retiredAuditSequence(db,record);
        if (!retired) return rollback(Result::failure(retired.error()));
        if (retired.value()) return rollback(Result::success(*retired.value()));
        return rollback(Result::failure({DbErrorCode::Conflict,QStringLiteral("审计重放凭据缺失"),
                                         QStringLiteral("AUDIT_REPLAY_EVIDENCE_MISSING"),false}));
    }
    const auto sequence = existing.value(0).toULongLong();
    existing.finish();
    const auto page = readPage({{},sequence?sequence-1:0,sequence,1});
    if (!page) return rollback(Result::failure(page.error()));
    if (!sequence || page.value().records.size()!=1 || page.value().records[0].legacyUnverified
        || page.value().records[0].record.stableId!=record.stableId
        || page.value().records[0].record.payloadSha256!=record.payloadSha256
        || identity::audit::AuditWriter::canonicalPayload(record.stableId,page.value().records[0].record.event)
            !=identity::audit::AuditWriter::canonicalPayload(record.stableId,record.event))
        return rollback(Result::failure({DbErrorCode::Conflict,QStringLiteral("审计稳定标识内容冲突"),
                                         QStringLiteral("AUDIT_ID_CONTENT_CONFLICT"),false}));
    // A live original and a permanent receipt must never coexist, even
    // when each is separately authentic. Lock original before receipt.
    const auto retired = retiredAuditSequence(db,record);
    if (!retired) return rollback(Result::failure(retired.error()));
    if (retired.value())
        return rollback(Result::failure({DbErrorCode::Conflict,QStringLiteral("归档记录与去重回执冲突"),
                                         QStringLiteral("AUDIT_RETENTION_RECEIPT_CONFLICT"),false}));
    return rollback(Result::success(sequence));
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
        +(request.retentionCandidates?QStringLiteral(" AND action NOT LIKE 'audit.retention.%' AND payload_sha256 IS NOT NULL AND payload_sha256<>''"):QString())
        +(request.projectId.isEmpty()?QString():QStringLiteral(" AND project_id=?"))+QStringLiteral(" ORDER BY audit_sequence LIMIT ?"));
    query.addBindValue(QVariant::fromValue(request.afterSequence));query.addBindValue(QVariant::fromValue(page.throughSequence));
    if(!request.projectId.isEmpty())query.addBindValue(request.projectId);query.addBindValue(request.limit+1);
    if(!query.exec())return DbResult<AuditPage>::failure(error("AUDIT_PAGE_READ_FAILED"));
    while(query.next()){
        identity::audit::StoredAuditEvent r;r.sequence=query.value(0).toULongLong();auto &p=r.record;auto &e=p.event;auto &c=e.context;
        p.stableId=query.value(1).toString();e.projectId=query.value(2).toString();e.actorId=query.value(3).toString();e.action=query.value(4).toString();
        e.subjectType=query.value(5).toString();e.subjectId=query.value(6).toString();e.outcome=query.value(7).toString();e.occurredAtUtc=utc(query.value(8));
        QJsonParseError parse;const auto details=QJsonDocument::fromJson(query.value(9).toByteArray(),&parse);
        if(parse.error!=QJsonParseError::NoError||!details.isObject())return DbResult<AuditPage>::failure({DbErrorCode::InvalidData,QStringLiteral("审计安全详情损坏"),QStringLiteral("AUDIT_DETAILS_INVALID"),false});e.details=details.object();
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
DbResult<int> MySqlAuditRepository::retireArchived(const identity::audit::AuditRetentionArchive &archive,
    const QByteArray &archiveSha256,QString actorId){
    using namespace identity::audit;
    const auto owner=m_impl->owner.verifyAccess(QStringLiteral("mysql-audit-retention"));if(!owner)return DbResult<int>::failure(owner.error());
    const auto bytes=AuditRetention::encode(archive);
    if(bytes.isEmpty()||!archive.policy.cleanupEnabled||archive.targetSha256!=m_impl->targetSha256
        ||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=archiveSha256
        ||archive.capturedAtUtc>QDateTime::currentDateTimeUtc())
        return DbResult<int>::failure({DbErrorCode::InvalidData,QStringLiteral("归档、目标或清理策略无效"),QStringLiteral("AUDIT_RETENTION_ARCHIVE_INVALID"),false});
    const auto now=QDateTime::currentDateTimeUtc();
    for(const auto &r:archive.records)if(!AuditRetention::eligible(r,archive.policy,now)
        ||!AuditWriter::verify(AuditRetention::receipt(r,archiveSha256,archive.policy,actorId,now)))
        return DbResult<int>::failure({DbErrorCode::InvalidData,QStringLiteral("归档记录不满足清理策略"),QStringLiteral("AUDIT_RETENTION_RECORD_INVALID"),false});
    if(!m_impl->database.transaction())return DbResult<int>::failure(error("AUDIT_RETENTION_BEGIN_FAILED"));
    auto refuse=[&](DbError e){m_impl->database.rollback();return DbResult<int>::failure(std::move(e));};
    int retiredCount=0;
    for(const auto &r:archive.records){
        // Lock the exact identity first; no DELETE by watermark or time predicate.
        QSqlQuery lock(m_impl->database);lock.prepare(QStringLiteral("SELECT audit_sequence FROM iam_administration_audit WHERE audit_id=? FOR UPDATE"));lock.addBindValue(r.record.stableId);
        if(!lock.exec())return refuse(error("AUDIT_RETENTION_LOCK_FAILED"));
        const bool present=lock.next();const auto sequence=present?lock.value(0).toULongLong():0;lock.finish();
        const auto retired=retiredAuditSequence(m_impl->database,r.record);
        if(!retired)return refuse(retired.error());
        if(retired.value()){
            if(present||*retired.value()!=r.sequence)return refuse({DbErrorCode::Conflict,QStringLiteral("归档记录与去重回执冲突"),QStringLiteral("AUDIT_RETENTION_RECEIPT_CONFLICT"),false});
            continue;
        }
        if(!present||sequence!=r.sequence)return refuse({DbErrorCode::Conflict,QStringLiteral("待清理记录已变化或缺失"),QStringLiteral("AUDIT_RETENTION_SOURCE_CHANGED"),false});
        const auto current=readPage({{},r.sequence-1,r.sequence,1});
        if(!current)return refuse(current.error());
        if(current.value().records.size()!=1||current.value().records[0].record.stableId!=r.record.stableId
            ||current.value().records[0].record.payloadSha256!=r.record.payloadSha256
            ||AuditWriter::canonicalPayload(r.record.stableId,current.value().records[0].record.event)
                !=AuditWriter::canonicalPayload(r.record.stableId,r.record.event))
            return refuse({DbErrorCode::Conflict,QStringLiteral("待清理记录内容已变化"),QStringLiteral("AUDIT_RETENTION_SOURCE_CHANGED"),false});
        const auto receipt=appendPreparedAuditWithinTransaction(m_impl->database,AuditRetention::receipt(r,archiveSha256,archive.policy,actorId,now));
        if(!receipt)return refuse(receipt.error());
        QSqlQuery remove(m_impl->database);remove.prepare(QStringLiteral("DELETE FROM iam_administration_audit WHERE audit_sequence=? AND audit_id=? AND payload_sha256=?"));
        remove.addBindValue(QVariant::fromValue(r.sequence));remove.addBindValue(r.record.stableId);remove.addBindValue(QString::fromLatin1(r.record.payloadSha256));
        if(!remove.exec()||remove.numRowsAffected()!=1)return refuse(error("AUDIT_RETENTION_DELETE_FAILED"));
        ++retiredCount;
    }
    if(!m_impl->database.commit()){m_impl->database.rollback();auto e=error("AUDIT_RETENTION_COMMIT_UNKNOWN");e.code=DbErrorCode::CommitResultUnknown;return DbResult<int>::failure(e);}
    return DbResult<int>::success(retiredCount);
}
} // namespace powercommscada::persistence::mysql
