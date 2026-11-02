#include "powercommscada/persistence/mysql/MySqlPackageRecoveryIsolationRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "PackageJobPersistencePrivate.h"
#include "PackageIsolationPersistencePrivate.h"
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSqlError>
#include <QUuid>
#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
using namespace project;
struct Failure { DbError value; };
DbError error(QString code, DbErrorCode category = DbErrorCode::InvalidData) {
    return {category, QStringLiteral("隔离恢复存储未完成，请重新读取任务和隔离代状态"), std::move(code), false};
}
[[noreturn]] void fail(const char *code, DbErrorCode category = DbErrorCode::InvalidData) { throw Failure{error(QString::fromLatin1(code), category)}; }
void require(bool condition, const char *code, DbErrorCode category = DbErrorCode::InvalidData) { if (!condition) fail(code,category); }
DbError sqlError(const QSqlError &e) {
    const int native=e.nativeErrorCode().toInt();
    if(native==1062)return error(QStringLiteral("ISOLATION_UNIQUE_CONFLICT"),DbErrorCode::Conflict);
    if(native==1205||native==1213)return {DbErrorCode::Timeout,QStringLiteral("隔离恢复事务发生并发冲突"),QStringLiteral("ISOLATION_TRANSACTION_RETRY"),true};
    if(native==1044||native==1045||native==1142)return error(QStringLiteral("ISOLATION_DATABASE_PERMISSION_DENIED"),DbErrorCode::PermissionDenied);
    return error(QStringLiteral("ISOLATION_SQL_FAILED"),e.type()==QSqlError::ConnectionError?DbErrorCode::Unavailable:DbErrorCode::Internal);
}
void execute(QSqlQuery &q) { if(!q.exec())throw Failure{sqlError(q.lastError())}; }
QSqlQuery prepared(QSqlDatabase &db,const QString &sql,const QVariantList &args={}) {
    QSqlQuery q(db);q.setForwardOnly(true);
    // Fixed metadata/transaction statements have no client parameters. MySQL
    // rejects transaction controls through the server-side prepare protocol.
    if(args.isEmpty()){if(!q.exec(sql))throw Failure{sqlError(q.lastError())};return q;}
    if(!q.prepare(sql))throw Failure{sqlError(q.lastError())};
    for(const auto &v:args)q.addBindValue(v);execute(q);return q;
}
quint64 number(const QVariant &v) { bool ok=false;const auto n=v.toString().toULongLong(&ok);require(!v.isNull()&&ok,"ISOLATION_STORED_NUMBER_INVALID");return n; }
void gate(const PackageCaptureControl *c) {
    if(!c)return;QString reason;if(c->check(&reason))return;
    const auto code=reason.isEmpty()?QStringLiteral("ISOLATION_GATE_REJECTED"):reason;
    throw Failure{error(code,code.contains(QStringLiteral("TIMEOUT"))?DbErrorCode::Timeout:DbErrorCode::PermissionDenied)};
}
bool sameBinding(const PackageRecoveryTargetBinding&a,const PackageRecoveryTargetBinding&b) { return a.instanceId==b.instanceId&&a.deploymentId==b.deploymentId&&a.identityDomainId==b.identityDomainId; }
bool sameJobEvidence(const PackageJob&a,const PackageJob&b) {
    return a.jobId==b.jobId&&a.operationId==b.operationId&&a.actorId==b.actorId&&a.artifactId==b.artifactId&&a.artifactSha256==b.artifactSha256
        &&a.sourceIdentityDomainId==b.sourceIdentityDomainId&&a.manifestSha256==b.manifestSha256&&a.validationReportSha256==b.validationReportSha256
        &&a.stagingReportSha256==b.stagingReportSha256&&a.state==b.state&&a.rowVersion==b.rowVersion;
}
bool sourceMatches(const PackageRecoveryGeneration&g,const PackageJob&j) {
    return g.jobId==j.jobId&&g.ownerActorId==j.actorId&&g.source.encryptedSha256==j.artifactSha256&&g.source.identityDomainId==j.sourceIdentityDomainId
        &&g.source.manifestSha256==j.manifestSha256&&g.source.validationReportSha256==j.validationReportSha256&&g.source.stagingReportSha256==j.stagingReportSha256;
}
PackageJob loadJob(QSqlDatabase&db,const QString&id,const QString&actor,bool lock=true) {
    auto q=prepared(db,QStringLiteral("SELECT ")+package_job::columns()+QStringLiteral(" FROM package_jobs WHERE job_id=? AND actor_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString()),{id,actor});
    require(q.next(),"ISOLATION_JOB_NOT_FOUND",DbErrorCode::NotFound);PackageJob j;
    require(package_job::row(q,&j)&&j.jobId==id&&j.actorId==actor&&!q.next(),"ISOLATION_JOB_RECORD_INVALID");return j;
}
PackageRecoveryGeneration loadGeneration(QSqlDatabase&db,const QString&id,bool lock=true) {
    auto length=prepared(db,QStringLiteral("SELECT OCTET_LENGTH(immutable_header) FROM recovery_generations WHERE generation_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString()),{id});
    require(length.next(),"ISOLATION_GENERATION_NOT_FOUND",DbErrorCode::NotFound);
    require(number(length.value(0))<=16ULL*1024*1024,"ISOLATION_HEADER_LIMIT",DbErrorCode::CapacityExceeded);length.finish();
    auto q=prepared(db,QStringLiteral("SELECT ")+package_isolation::generationColumns()+QStringLiteral(" FROM recovery_generations WHERE generation_id=?"),{id});
    require(q.next(),"ISOLATION_GENERATION_NOT_FOUND",DbErrorCode::NotFound);PackageRecoveryGeneration g;
    require(package_isolation::generationRow(q,&g)&&g.generationId==id&&!q.next(),"ISOLATION_GENERATION_RECORD_INVALID");return g;
}
void writeGeneration(QSqlDatabase&db,const PackageRecoveryGeneration&g,quint64 before) {
    require(validatePackageRecoveryGeneration(g),"ISOLATION_GENERATION_INVALID");
    auto q=prepared(db,QStringLiteral("UPDATE recovery_generations SET generation_state=?,row_version=?,written_records=?,written_payload_bytes=?,written_chunks=?,stored_ciphertext_bytes=?,encrypted_chunks_sha256=?,rejection_code=?,updated_at_utc=? WHERE generation_id=? AND row_version=?"),
        {packageRecoveryGenerationStateName(g.state),QVariant::fromValue(g.rowVersion),QVariant::fromValue(g.writtenRecords),QVariant::fromValue(g.writtenPayloadBytes),QVariant::fromValue(g.writtenChunks),QVariant::fromValue(g.storedCiphertextBytes),g.encryptedChunksSha256.isEmpty()?QByteArray(""):g.encryptedChunksSha256,g.rejectionCode.isEmpty()?QStringLiteral(""):g.rejectionCode,g.updatedAtUtc,g.generationId,QVariant::fromValue(before)});
    require(q.numRowsAffected()==1,"ISOLATION_GENERATION_CAS_CONFLICT",DbErrorCode::Conflict);
}
PackageJob transitionJob(QSqlDatabase&db,const PackageJob&before,PackageJobState state,const QString&reason={}) {
    PackageJobTransition r;r.jobId=before.jobId;r.actorId=before.actorId;r.expectedRowVersion=before.rowVersion;r.expectedState=before.state;r.nextState=state;r.rejectionCode=reason;
    PackageJob after;QString failure;require(applyPackageJobTransition(before,r,&after,&failure),"ISOLATION_JOB_TRANSITION_CONFLICT",DbErrorCode::Conflict);
    auto q=prepared(db,QStringLiteral("UPDATE package_jobs SET job_state=?,row_version=?,rejection_code=?,updated_at_utc=? WHERE job_id=? AND actor_id=? AND row_version=? AND job_state=?"),
        {packageJobStateName(after.state),QVariant::fromValue(after.rowVersion),after.rejectionCode.isEmpty()?QStringLiteral(""):after.rejectionCode,after.updatedAtUtc,after.jobId,after.actorId,QVariant::fromValue(before.rowVersion),packageJobStateName(before.state)});
    require(q.numRowsAffected()==1,"ISOLATION_JOB_CAS_CONFLICT",DbErrorCode::Conflict);return after;
}
void audit(QSqlDatabase&db,const PackageJob&before,const PackageJob&after,const PackageRecoveryGeneration&g,QString action,identity::audit::AuditContext context={},bool system=false) {
    identity::audit::AuditEvent event;event.actorId=system?QStringLiteral("system.package_jobs"):after.actorId;event.moduleId=QStringLiteral("project");event.action=std::move(action);
    event.subjectType=QStringLiteral("package_job");event.subjectId=after.jobId;event.outcome=QStringLiteral("success");event.occurredAtUtc=QDateTime::currentDateTimeUtc();event.context=std::move(context);event.context.taskId=after.jobId;
    if(event.context.sourceId.isEmpty())event.context.sourceId=QStringLiteral("package.isolation.repository");
    if(event.context.reasonCode.isEmpty())event.context.reasonCode=system?QStringLiteral("WORKER_RESTARTED"):QStringLiteral("PACKAGE_ISOLATION_LIFECYCLE");
    event.details={{"operationId",after.operationId},{"fromState",packageJobStateName(before.state)},{"taskState",packageJobStateName(after.state)},{"rowVersion",QString::number(after.rowVersion)},
        {"beforeDigest",QString::fromLatin1(after.stagingReportSha256)},{"afterDigest",QString::fromLatin1(g.encryptedChunksSha256.isEmpty()?g.planSha256:g.encryptedChunksSha256)},{"changesDigest",QString::fromLatin1(g.source.manifestSha256)}};
    auto result=appendAuditWithinTransaction(db,event);if(!result)throw Failure{result.error()};
}
bool samePacket(const PackageRecoveryEncryptedChunk&a,const PackageRecoveryEncryptedChunk&b) { return PackageRecoveryGenerationPackageCodec::encodeChunk(a)==PackageRecoveryGenerationPackageCodec::encodeChunk(b); }
void precheckChunks(QSqlDatabase&db,const QString&id,quint64 max) {
    auto q=prepared(db,QStringLiteral("SELECT COUNT(*),COALESCE(MAX(OCTET_LENGTH(ciphertext)),0),COALESCE(MAX(OCTET_LENGTH(nonce)),0),COALESCE(MAX(OCTET_LENGTH(tag)),0) FROM recovery_chunks WHERE generation_id=?"),{id});
    require(q.next()&&number(q.value(0))<=max&&number(q.value(1))<=RecoveryChunkMaximumBytes&&number(q.value(2))== (number(q.value(0))?12:0)&&number(q.value(3))==(number(q.value(0))?16:0),"ISOLATION_STORED_CHUNK_LIMIT",DbErrorCode::CapacityExceeded);
}
void orderedPacket(const PackageRecoveryEncryptedChunk&c,const std::optional<PackageRecoveryEncryptedChunk>&last) {
    require(validatePackageRecoveryEncryptedChunk(c),"ISOLATION_CHUNK_INVALID");
    const auto count=quint32((c.recordBytes+RecoveryChunkMaximumBytes-1)/RecoveryChunkMaximumBytes);
    const auto bytes=std::min<quint64>(RecoveryChunkMaximumBytes,c.recordBytes-quint64(c.chunkIndex-1)*RecoveryChunkMaximumBytes);
    require(c.chunkCount==count&&quint64(c.ciphertext.size())==bytes,"ISOLATION_CHUNK_LENGTH_INVALID");
    if(!last)require(c.recordOrdinal==1&&c.chunkIndex==1,"ISOLATION_CHUNK_ORDER_CONFLICT",DbErrorCode::Conflict);
    else if(last->chunkIndex==last->chunkCount)require(c.recordOrdinal==last->recordOrdinal+1&&c.chunkIndex==1,"ISOLATION_CHUNK_ORDER_CONFLICT",DbErrorCode::Conflict);
    else require(c.recordOrdinal==last->recordOrdinal&&c.chunkIndex==last->chunkIndex+1&&c.participantId==last->participantId&&c.recordBytes==last->recordBytes&&c.recordSha256==last->recordSha256&&c.chunkCount==last->chunkCount,"ISOLATION_CHUNK_ORDER_CONFLICT",DbErrorCode::Conflict);
}
}

namespace package_isolation {
QString generationColumns(){return QStringLiteral("generation_id,job_id,owner_actor_id,immutable_header,generation_state,row_version,written_records,written_payload_bytes,written_chunks,stored_ciphertext_bytes,encrypted_chunks_sha256,rejection_code,created_at_utc,updated_at_utc");}
QString chunkColumns(){return QStringLiteral("generation_id,record_ordinal,participant_id,record_bytes,record_sha256,chunk_index,chunk_count,nonce,ciphertext,tag");}
bool generationRow(const QSqlQuery&q,project::PackageRecoveryGeneration*out) {
    try { PackageRecoveryGenerationArchive archive;
        if(!PackageRecoveryGenerationPackageCodec::decodeGeneration(q.value(3).toByteArray(),&archive))return false;
        auto g=std::move(archive.original);if(g.generationId!=q.value(0).toString()||g.jobId!=q.value(1).toString()||g.ownerActorId!=q.value(2).toString())return false;
        if(!parsePackageRecoveryGenerationState(q.value(4).toString(),&g.state))return false;
        g.rowVersion=number(q.value(5));g.writtenRecords=number(q.value(6));g.writtenPayloadBytes=number(q.value(7));g.writtenChunks=number(q.value(8));g.storedCiphertextBytes=number(q.value(9));g.encryptedChunksSha256=q.value(10).toByteArray();g.rejectionCode=q.value(11).toString();
        g.createdAtUtc=q.value(12).toDateTime();g.createdAtUtc.setTimeZone(QTimeZone::UTC);g.updatedAtUtc=q.value(13).toDateTime();g.updatedAtUtc.setTimeZone(QTimeZone::UTC);
        if(!validatePackageRecoveryGeneration(g))return false;*out=std::move(g);return true;
    } catch(const Failure&){return false;}
}
bool chunkRow(const QSqlQuery&q,project::PackageRecoveryEncryptedChunk*out) {
    try { PackageRecoveryEncryptedChunk c;c.generationId=q.value(0).toString();c.recordOrdinal=number(q.value(1));c.participantId=q.value(2).toString();c.recordBytes=number(q.value(3));c.recordSha256=q.value(4).toByteArray();
        const auto index=number(q.value(5)),count=number(q.value(6));if(index>RecoveryRecordMaximumChunks||count>RecoveryRecordMaximumChunks)return false;c.chunkIndex=quint32(index);c.chunkCount=quint32(count);c.nonce=q.value(7).toByteArray();c.ciphertext=q.value(8).toByteArray();c.tag=q.value(9).toByteArray();
        if(!validatePackageRecoveryEncryptedChunk(c))return false;*out=std::move(c);return true;
    } catch(const Failure&){return false;}
}
DbResult<std::optional<PackageRecoveryIsolationMutation>> readByJobWithinTransaction(
    QSqlDatabase &db,QStringView jobId,QStringView actor){
    using R=DbResult<std::optional<PackageRecoveryIsolationMutation>>;
    try{
        require(!jobId.isEmpty()&&jobId.size()<=64&&!actor.isEmpty()&&actor.size()<=64,"ISOLATION_QUERY_INVALID");
        auto q=prepared(db,QStringLiteral("SELECT generation_id FROM recovery_generations WHERE job_id=? AND owner_actor_id=?"),{jobId.toString(),actor.toString()});
        if(!q.next()){if(q.lastError().isValid())throw Failure{sqlError(q.lastError())};return R::success({});}
        const auto id=q.value(0).toString();require(!q.next(),"ISOLATION_DUPLICATE_GENERATION");q.finish();
        auto j=loadJob(db,jobId.toString(),actor.toString(),false);auto g=loadGeneration(db,id,false);
        require(sourceMatches(g,j),"ISOLATION_SOURCE_JOB_MISMATCH");
        return R::success(PackageRecoveryIsolationMutation{std::move(g),std::move(j)});
    }catch(const Failure &f){return R::failure(f.value);}
}
DbResult<quint64> visitChunksWithinTransaction(QSqlDatabase &db,QStringView id,QStringView actor,
    quint64 version,const PackageRecoveryTargetBinding &binding,const PackageCaptureControl &control,
    const PackageRecoveryChunkVisitor &visitor){
    using R=DbResult<quint64>;
    try{
        require(!id.isEmpty()&&id.size()<=64&&!actor.isEmpty()&&actor.size()<=64&&version&&bool(visitor),"ISOLATION_READBACK_INVALID");
        gate(&control);auto g=loadGeneration(db,id.toString(),false);
        require(g.ownerActorId==actor&&g.rowVersion==version&&sameBinding(g.target.binding,binding),"ISOLATION_READBACK_CAS_CONFLICT",DbErrorCode::Conflict);
        precheckChunks(db,g.generationId,PackageRecoveryIsolationLimits{}.maximumChunks);gate(&control);
        quint64 count=0;std::optional<PackageRecoveryEncryptedChunk> last;
        for(;;){
            gate(&control);std::optional<PackageRecoveryEncryptedChunk> packet;
            {
                // Keyset query keeps at most one encrypted 1 MiB packet alive
                // and releases the streaming cursor before SQL authorization.
                auto q=prepared(db,QStringLiteral("SELECT ")+chunkColumns()+QStringLiteral(" FROM recovery_chunks WHERE generation_id=? AND (record_ordinal>? OR (record_ordinal=? AND chunk_index>?)) ORDER BY record_ordinal,chunk_index LIMIT 1"),
                    {g.generationId,QVariant::fromValue(last?last->recordOrdinal:0),QVariant::fromValue(last?last->recordOrdinal:0),last?last->chunkIndex:0});
                if(q.next()){PackageRecoveryEncryptedChunk c;require(chunkRow(q,&c),"ISOLATION_READBACK_CHUNK_INVALID");packet=std::move(c);}
                else if(q.lastError().isValid())throw Failure{sqlError(q.lastError())};
                q.finish();
            }
            gate(&control);if(!packet)break;
            require(count<g.writtenChunks,"ISOLATION_READBACK_COUNT_MISMATCH");orderedPacket(*packet,last);
            QString reason;if(!visitor(*packet,&reason))throw Failure{error(reason.isEmpty()?QStringLiteral("ISOLATION_READBACK_VISITOR_REJECTED"):reason)};
            gate(&control);last=std::move(packet);++count;
        }
        require(count==g.writtenChunks,"ISOLATION_READBACK_COUNT_MISMATCH");return R::success(count);
    }catch(const Failure &f){return R::failure(f.value);}
}
DbResult<void> interruptForJobWithinTransaction(QSqlDatabase&db,const project::PackageJob&job) {
    try {if(job.state!=PackageJobState::Isolating)return DbResult<void>::success();
        auto q=prepared(db,QStringLiteral("SELECT generation_id FROM recovery_generations WHERE job_id=? FOR UPDATE"),{job.jobId});require(q.next(),"ISOLATION_RUNNING_GENERATION_MISSING");const auto id=q.value(0).toString();q.finish();auto g=loadGeneration(db,id);
        require(g.state==PackageRecoveryGenerationState::Writing&&sourceMatches(g,job),"ISOLATION_RUNNING_GENERATION_MISMATCH");const auto before=g.rowVersion;require(before<std::numeric_limits<quint64>::max(),"ISOLATION_VERSION_EXHAUSTED");
        g.state=PackageRecoveryGenerationState::Interrupted;g.rejectionCode=QStringLiteral("WORKER_RESTARTED");++g.rowVersion;g.updatedAtUtc=std::max(g.updatedAtUtc,QDateTime::currentDateTimeUtc());writeGeneration(db,g,before);return DbResult<void>::success();
    }catch(const Failure&f){return DbResult<void>::failure(f.value);}
}
}

class MySqlPackageRecoveryIsolationRepository::Impl {
public:
    ThreadBoundResource owner;QString name;QSqlDatabase db;PackageRecoveryTargetBinding binding;PackageRecoveryIsolationLimits limits;
    ~Impl(){db.close();db={};removeMySqlDatabase(name);}
    void start(const PackageCaptureControl*c=nullptr){const auto access=owner.verifyAccess(u"mysql-package-recovery-isolation");if(!access)throw Failure{access.error()};gate(c);if(!db.transaction())throw Failure{sqlError(db.lastError())};}
    void rollbackIfOwned(){ if(owner.verifyAccess(u"mysql-package-recovery-isolation")) db.rollback(); }
    void finish(const PackageCaptureControl*c=nullptr){gate(c);if(!db.commit())fail("ISOLATION_COMMIT_RESULT_UNKNOWN",DbErrorCode::CommitResultUnknown);}
    quint64 quota(bool inserting=false){auto q=prepared(db,QStringLiteral("SELECT generation_id,stored_ciphertext_bytes FROM recovery_generations ORDER BY generation_id FOR UPDATE"));quint64 total=0;quint32 count=0;while(q.next()){require(++count<=limits.maximumGenerations,"ISOLATION_GENERATION_QUOTA_EXCEEDED",DbErrorCode::CapacityExceeded);auto n=number(q.value(1));require(n<=limits.maximumStoredCiphertextBytes-total,"ISOLATION_CIPHERTEXT_QUOTA_EXCEEDED",DbErrorCode::CapacityExceeded);total+=n;}if(q.lastError().isValid())throw Failure{sqlError(q.lastError())};if(inserting)require(count<limits.maximumGenerations,"ISOLATION_GENERATION_QUOTA_EXCEEDED",DbErrorCode::CapacityExceeded);return total;}
    void verify(const PackageRecoveryGeneration&g,const PackageJob&j){require(sameBinding(g.target.binding,binding)&&g.target.schemaVersion>=32&&g.target.schemaVersion<=36&&sourceMatches(g,j),"ISOLATION_TARGET_OR_SOURCE_MISMATCH");}
};
MySqlPackageRecoveryIsolationRepository::MySqlPackageRecoveryIsolationRepository(std::unique_ptr<Impl>p):m_impl(std::move(p)){}
MySqlPackageRecoveryIsolationRepository::~MySqlPackageRecoveryIsolationRepository()=default;
DbResult<std::unique_ptr<MySqlPackageRecoveryIsolationRepository>> MySqlPackageRecoveryIsolationRepository::connect(const MySqlProbeConfig&config,QStringView password,const PackageRecoveryTargetBinding&binding,const PackageRecoveryIsolationLimits&limits){
    using R=DbResult<std::unique_ptr<MySqlPackageRecoveryIsolationRepository>>;try{
        require(validatePackageRecoveryTargetBinding(binding)&&validatePackageRecoveryIsolationLimits(limits),"ISOLATION_CONFIG_INVALID");require(!config.host.trimmed().isEmpty()&&config.port&&!config.databaseName.trimmed().isEmpty()&&!config.username.trimmed().isEmpty(),"ISOLATION_CONNECTION_CONFIG_INVALID");
        require(MySqlConnectionProbe::isDriverAvailable(),"QMYSQL_DRIVER_MISSING",DbErrorCode::Unavailable);auto p=std::make_unique<Impl>();p->binding=binding;p->limits=limits;p->name=QStringLiteral("powercommscada-package-isolation-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        p->db=registerMySqlDatabase(p->name);p->db.setHostName(config.host);p->db.setPort(config.port);p->db.setDatabaseName(config.databaseName);p->db.setConnectOptions(config.connectOptions);if(!p->db.open(config.username,password.toString()))throw Failure{sqlError(p->db.lastError())};
        prepared(p->db,QStringLiteral("SET time_zone='+00:00'"));prepared(p->db,QStringLiteral("SET SESSION innodb_lock_wait_timeout=5"));return R::success(std::unique_ptr<MySqlPackageRecoveryIsolationRepository>(new MySqlPackageRecoveryIsolationRepository(std::move(p))));
    }catch(const Failure&f){return R::failure(f.value);}}

DbResult<PackageRecoveryIsolationMutation> MySqlPackageRecoveryIsolationRepository::begin(const PackageRecoveryIsolationBegin&r,const PackageCaptureControl&control){using R=DbResult<PackageRecoveryIsolationMutation>;try{
    QString detail;require(validatePackageRecoveryGeneration(r.generation,&detail)&&r.generation.rowVersion==0&&r.generation.state==PackageRecoveryGenerationState::Writing&&validatePackageJob(r.expectedJob)&&r.expectedJob.state==PackageJobState::Staged,"ISOLATION_BEGIN_INVALID");
    m_impl->start(&control);auto j=loadJob(m_impl->db,r.expectedJob.jobId,r.expectedJob.actorId);require(sameJobEvidence(j,r.expectedJob),"ISOLATION_JOB_CAS_CONFLICT",DbErrorCode::Conflict);m_impl->verify(r.generation,j);m_impl->quota(true);gate(&control);
    auto g=r.generation;require(g.expectedPayloadBytes<=m_impl->limits.maximumGenerationPayloadBytes&&g.expectedRecords<=m_impl->limits.maximumChunks,"ISOLATION_SOURCE_QUOTA_EXCEEDED",DbErrorCode::CapacityExceeded);g.rowVersion=1;g.createdAtUtc=g.updatedAtUtc=QDateTime::currentDateTimeUtc();const auto encoded=PackageRecoveryGenerationPackageCodec::encodeGeneration(g);require(!encoded.isEmpty()&&encoded.size()<=16*1024*1024,"ISOLATION_HEADER_INVALID");
    prepared(m_impl->db,QStringLiteral("INSERT INTO recovery_generations (generation_id,job_id,owner_actor_id,immutable_header,generation_state,row_version,written_records,written_payload_bytes,written_chunks,stored_ciphertext_bytes,encrypted_chunks_sha256,rejection_code,created_at_utc,updated_at_utc) VALUES (?,?,?,?,'writing',1,0,0,0,0,'','',?,?)"),{g.generationId,g.jobId,g.ownerActorId,encoded,g.createdAtUtc,g.updatedAtUtc});auto after=transitionJob(m_impl->db,j,PackageJobState::Isolating);audit(m_impl->db,j,after,g,QStringLiteral("package.isolation.started"),r.auditContext);m_impl->finish(&control);return R::success({std::move(g),std::move(after)});
    }catch(const Failure&f){m_impl->rollbackIfOwned();return R::failure(f.value);}
    catch(...){m_impl->rollbackIfOwned();return R::failure(error(QStringLiteral("ISOLATION_CALLBACK_FAILED"),DbErrorCode::Internal));}}

DbResult<PackageRecoveryGeneration> MySqlPackageRecoveryIsolationRepository::append(const PackageRecoveryIsolationAppend&r,const PackageCaptureControl&control){using R=DbResult<PackageRecoveryGeneration>;try{
    require(r.generationId==r.chunk.generationId&&validatePackageRecoveryEncryptedChunk(r.chunk)&&r.expectedGenerationRowVersion&&r.expectedJobRowVersion,"ISOLATION_APPEND_INVALID");m_impl->start(&control);
    auto id=prepared(m_impl->db,QStringLiteral("SELECT job_id FROM recovery_generations WHERE generation_id=?"),{r.generationId});require(id.next(),"ISOLATION_GENERATION_NOT_FOUND",DbErrorCode::NotFound);const auto jobId=id.value(0).toString();id.finish();auto j=loadJob(m_impl->db,jobId,r.actorId);const auto total=m_impl->quota();auto g=loadGeneration(m_impl->db,r.generationId);m_impl->verify(g,j);
    require(j.state==PackageJobState::Isolating&&j.rowVersion==r.expectedJobRowVersion&&g.state==PackageRecoveryGenerationState::Writing,"ISOLATION_APPEND_CAS_CONFLICT",DbErrorCode::Conflict);gate(&control);precheckChunks(m_impl->db,g.generationId,m_impl->limits.maximumChunks);
    auto existing=prepared(m_impl->db,QStringLiteral("SELECT ")+package_isolation::chunkColumns()+QStringLiteral(" FROM recovery_chunks WHERE generation_id=? AND record_ordinal=? AND chunk_index=?"),{g.generationId,QVariant::fromValue(r.chunk.recordOrdinal),r.chunk.chunkIndex});
    if(existing.next()){PackageRecoveryEncryptedChunk packet;require(package_isolation::chunkRow(existing,&packet)&&samePacket(packet,r.chunk),"ISOLATION_PACKET_REPLAY_CONFLICT",DbErrorCode::Conflict);existing.finish();m_impl->finish(&control);return R::success(std::move(g));}existing.finish();
    require(g.rowVersion==r.expectedGenerationRowVersion&&g.rowVersion<std::numeric_limits<quint64>::max(),"ISOLATION_GENERATION_CAS_CONFLICT",DbErrorCode::Conflict);
    auto lastQuery=prepared(m_impl->db,QStringLiteral("SELECT ")+package_isolation::chunkColumns()+QStringLiteral(" FROM recovery_chunks WHERE generation_id=? ORDER BY record_ordinal DESC,chunk_index DESC LIMIT 1"),{g.generationId});std::optional<PackageRecoveryEncryptedChunk>last;if(lastQuery.next()){PackageRecoveryEncryptedChunk c;require(package_isolation::chunkRow(lastQuery,&c),"ISOLATION_LAST_CHUNK_INVALID");last=std::move(c);}lastQuery.finish();orderedPacket(r.chunk,last);
    const quint64 size=quint64(r.chunk.ciphertext.size());require(g.writtenChunks<m_impl->limits.maximumChunks&&r.chunk.recordOrdinal<=g.expectedRecords&&size<=g.expectedPayloadBytes-g.writtenPayloadBytes&&size+28<=m_impl->limits.maximumStoredCiphertextBytes-total,"ISOLATION_CHUNK_QUOTA_EXCEEDED",DbErrorCode::CapacityExceeded);
    prepared(m_impl->db,QStringLiteral("INSERT INTO recovery_chunks (")+package_isolation::chunkColumns()+QStringLiteral(") VALUES (?,?,?,?,?,?,?,?,?,?)"),{g.generationId,QVariant::fromValue(r.chunk.recordOrdinal),r.chunk.participantId,QVariant::fromValue(r.chunk.recordBytes),r.chunk.recordSha256,r.chunk.chunkIndex,r.chunk.chunkCount,r.chunk.nonce,r.chunk.ciphertext,r.chunk.tag});const auto before=g.rowVersion;++g.rowVersion;++g.writtenChunks;g.writtenPayloadBytes+=size;g.storedCiphertextBytes+=size+28;if(r.chunk.chunkIndex==r.chunk.chunkCount)++g.writtenRecords;g.updatedAtUtc=std::max(g.updatedAtUtc,QDateTime::currentDateTimeUtc());writeGeneration(m_impl->db,g,before);m_impl->finish(&control);return R::success(std::move(g));
    }catch(const Failure&f){m_impl->rollbackIfOwned();return R::failure(f.value);}
    catch(...){m_impl->rollbackIfOwned();return R::failure(error(QStringLiteral("ISOLATION_CALLBACK_FAILED"),DbErrorCode::Internal));}}

DbResult<PackageRecoveryIsolationMutation> MySqlPackageRecoveryIsolationRepository::seal(const PackageRecoveryIsolationSeal&r,const PackageCaptureControl&control){using R=DbResult<PackageRecoveryIsolationMutation>;try{
    m_impl->start(&control);auto id=prepared(m_impl->db,QStringLiteral("SELECT job_id FROM recovery_generations WHERE generation_id=?"),{r.generationId});require(id.next(),"ISOLATION_GENERATION_NOT_FOUND",DbErrorCode::NotFound);const auto jobId=id.value(0).toString();id.finish();auto j=loadJob(m_impl->db,jobId,r.actorId);auto g=loadGeneration(m_impl->db,r.generationId);m_impl->verify(g,j);
    require(j.state==PackageJobState::Isolating&&j.rowVersion==r.expectedJobRowVersion&&g.state==PackageRecoveryGenerationState::Writing&&g.rowVersion==r.expectedGenerationRowVersion&&g.rowVersion<std::numeric_limits<quint64>::max(),"ISOLATION_SEAL_CAS_CONFLICT",DbErrorCode::Conflict);gate(&control);
    precheckChunks(m_impl->db,g.generationId,m_impl->limits.maximumChunks);auto q=prepared(m_impl->db,QStringLiteral("SELECT ")+package_isolation::chunkColumns()+QStringLiteral(" FROM recovery_chunks WHERE generation_id=? ORDER BY record_ordinal,chunk_index"),{g.generationId});QCryptographicHash hash(QCryptographicHash::Sha256);std::optional<PackageRecoveryEncryptedChunk>last;quint64 records=0,bytes=0,chunks=0;
    while(q.next()){gate(&control);PackageRecoveryEncryptedChunk c;require(package_isolation::chunkRow(q,&c),"ISOLATION_SEAL_CHUNK_INVALID");orderedPacket(c,last);hash.addData(PackageRecoveryGenerationPackageCodec::encodeChunk(c));hash.addData(QByteArrayView("\n",1));++chunks;bytes+=quint64(c.ciphertext.size());if(c.chunkIndex==c.chunkCount)++records;last=std::move(c);}if(q.lastError().isValid())throw Failure{sqlError(q.lastError())};q.finish();
    require(records==g.expectedRecords&&bytes==g.expectedPayloadBytes&&chunks==g.writtenChunks&&records==g.writtenRecords&&bytes==g.writtenPayloadBytes&&r.encryptedChunksSha256==hash.result().toHex(),"ISOLATION_SEAL_EVIDENCE_MISMATCH");const auto before=g.rowVersion;++g.rowVersion;g.state=PackageRecoveryGenerationState::Sealed;g.encryptedChunksSha256=r.encryptedChunksSha256;g.updatedAtUtc=std::max(g.updatedAtUtc,QDateTime::currentDateTimeUtc());writeGeneration(m_impl->db,g,before);auto after=transitionJob(m_impl->db,j,PackageJobState::Isolated);audit(m_impl->db,j,after,g,QStringLiteral("package.isolation.sealed"),r.auditContext);m_impl->finish(&control);return R::success({std::move(g),std::move(after)});
    }catch(const Failure&f){m_impl->rollbackIfOwned();return R::failure(f.value);}
    catch(...){m_impl->rollbackIfOwned();return R::failure(error(QStringLiteral("ISOLATION_CALLBACK_FAILED"),DbErrorCode::Internal));}}

DbResult<PackageRecoveryIsolationMutation> MySqlPackageRecoveryIsolationRepository::abort(const PackageRecoveryIsolationAbort&r,const PackageCaptureControl*control){using R=DbResult<PackageRecoveryIsolationMutation>;try{
    m_impl->start(control);auto id=prepared(m_impl->db,QStringLiteral("SELECT job_id FROM recovery_generations WHERE generation_id=?"),{r.generationId});require(id.next(),"ISOLATION_GENERATION_NOT_FOUND",DbErrorCode::NotFound);const auto jobId=id.value(0).toString();id.finish();auto j=loadJob(m_impl->db,jobId,r.actorId);auto g=loadGeneration(m_impl->db,r.generationId);m_impl->verify(g,j);
    require(j.rowVersion==r.expectedJobRowVersion&&g.rowVersion==r.expectedGenerationRowVersion&&g.rowVersion<std::numeric_limits<quint64>::max()&&((j.state==PackageJobState::Isolating&&g.state==PackageRecoveryGenerationState::Writing)||(r.cancelled&&j.state==PackageJobState::Isolated&&g.state==PackageRecoveryGenerationState::Sealed)),"ISOLATION_ABORT_CAS_CONFLICT",DbErrorCode::Conflict);gate(control);
    const auto before=g.rowVersion;g.state=r.cancelled?PackageRecoveryGenerationState::Cancelled:PackageRecoveryGenerationState::Interrupted;g.rejectionCode=r.reasonCode;++g.rowVersion;g.updatedAtUtc=std::max(g.updatedAtUtc,QDateTime::currentDateTimeUtc());require(validatePackageRecoveryGeneration(g),"ISOLATION_ABORT_REASON_INVALID");writeGeneration(m_impl->db,g,before);auto after=transitionJob(m_impl->db,j,r.cancelled?PackageJobState::Cancelled:PackageJobState::Interrupted,r.reasonCode);audit(m_impl->db,j,after,g,r.cancelled?QStringLiteral("package.isolation.cancelled"):QStringLiteral("package.isolation.interrupted"),r.auditContext);m_impl->finish(control);return R::success({std::move(g),std::move(after)});
    }catch(const Failure&f){m_impl->rollbackIfOwned();return R::failure(f.value);}
    catch(...){m_impl->rollbackIfOwned();return R::failure(error(QStringLiteral("ISOLATION_CALLBACK_FAILED"),DbErrorCode::Internal));}}

DbResult<std::optional<PackageRecoveryIsolationMutation>> MySqlPackageRecoveryIsolationRepository::findByJob(QStringView jobId,QStringView actor){using R=DbResult<std::optional<PackageRecoveryIsolationMutation>>;try{
    require(!jobId.isEmpty()&&jobId.size()<=64&&!actor.isEmpty()&&actor.size()<=64,"ISOLATION_QUERY_INVALID");m_impl->start();auto q=prepared(m_impl->db,QStringLiteral("SELECT generation_id FROM recovery_generations WHERE job_id=? AND owner_actor_id=?"),{jobId.toString(),actor.toString()});if(!q.next()){q.finish();m_impl->finish();return R::success({});}const auto id=q.value(0).toString();q.finish();auto j=loadJob(m_impl->db,jobId.toString(),actor.toString());auto g=loadGeneration(m_impl->db,id);m_impl->verify(g,j);m_impl->finish();return R::success(PackageRecoveryIsolationMutation{std::move(g),std::move(j)});
    }catch(const Failure&f){m_impl->rollbackIfOwned();return R::failure(f.value);}
    catch(...){m_impl->rollbackIfOwned();return R::failure(error(QStringLiteral("ISOLATION_CALLBACK_FAILED"),DbErrorCode::Internal));}}

DbResult<quint64> MySqlPackageRecoveryIsolationRepository::visitChunks(QStringView id,QStringView actor,quint64 version,const PackageCaptureControl&control,const PackageRecoveryChunkVisitor&visitor){using R=DbResult<quint64>;try{
    require(!id.isEmpty()&&id.size()<=64&&!actor.isEmpty()&&actor.size()<=64&&version&&bool(visitor),"ISOLATION_READBACK_INVALID");const auto access=m_impl->owner.verifyAccess(u"mysql-package-recovery-isolation");if(!access)throw Failure{access.error()};gate(&control);prepared(m_impl->db,QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"));prepared(m_impl->db,QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY"));auto g=loadGeneration(m_impl->db,id.toString(),false);require(g.ownerActorId==actor&&g.rowVersion==version&&sameBinding(g.target.binding,m_impl->binding),"ISOLATION_READBACK_CAS_CONFLICT",DbErrorCode::Conflict);precheckChunks(m_impl->db,g.generationId,m_impl->limits.maximumChunks);
    auto q=prepared(m_impl->db,QStringLiteral("SELECT ")+package_isolation::chunkColumns()+QStringLiteral(" FROM recovery_chunks WHERE generation_id=? ORDER BY record_ordinal,chunk_index"),{g.generationId});quint64 count=0;std::optional<PackageRecoveryEncryptedChunk>last;while(q.next()){gate(&control);PackageRecoveryEncryptedChunk c;require(package_isolation::chunkRow(q,&c),"ISOLATION_READBACK_CHUNK_INVALID");orderedPacket(c,last);QString reason;if(!visitor(c,&reason))throw Failure{error(reason.isEmpty()?QStringLiteral("ISOLATION_READBACK_VISITOR_REJECTED"):reason)};gate(&control);last=c;++count;}if(q.lastError().isValid())throw Failure{sqlError(q.lastError())};q.finish();require(count==g.writtenChunks,"ISOLATION_READBACK_COUNT_MISMATCH");m_impl->finish(&control);return R::success(count);
    }catch(const Failure&f){m_impl->rollbackIfOwned();return R::failure(f.value);}
    catch(...){m_impl->rollbackIfOwned();return R::failure(error(QStringLiteral("ISOLATION_CALLBACK_FAILED"),DbErrorCode::Internal));}}

DbResult<quint64> MySqlPackageRecoveryIsolationRepository::reconcileInterrupted(){using R=DbResult<quint64>;try{
    m_impl->start();auto q=prepared(m_impl->db,QStringLiteral("SELECT ")+package_job::columns()+QStringLiteral(" FROM package_jobs WHERE job_state='isolating' ORDER BY job_id LIMIT %1 FOR UPDATE").arg(quint64(m_impl->limits.maximumGenerations)+1));QVector<PackageJob>jobs;while(q.next()){require(quint32(jobs.size())<m_impl->limits.maximumGenerations,"ISOLATION_RECOVERY_LIMIT",DbErrorCode::CapacityExceeded);PackageJob j;require(package_job::row(q,&j),"ISOLATION_RECOVERY_JOB_INVALID");jobs.append(std::move(j));}if(q.lastError().isValid())throw Failure{sqlError(q.lastError())};q.finish();for(const auto&j:jobs){auto result=package_isolation::interruptForJobWithinTransaction(m_impl->db,j);if(!result)throw Failure{result.error()};auto after=transitionJob(m_impl->db,j,PackageJobState::Interrupted,QStringLiteral("WORKER_RESTARTED"));auto ids=prepared(m_impl->db,QStringLiteral("SELECT generation_id FROM recovery_generations WHERE job_id=?"),{j.jobId});require(ids.next(),"ISOLATION_RUNNING_GENERATION_MISSING");const auto id=ids.value(0).toString();ids.finish();auto g=loadGeneration(m_impl->db,id);audit(m_impl->db,j,after,g,QStringLiteral("package.isolation.interrupted"),{},true);}m_impl->finish();return R::success(quint64(jobs.size()));
    }catch(const Failure&f){m_impl->rollbackIfOwned();return R::failure(f.value);}
    catch(...){m_impl->rollbackIfOwned();return R::failure(error(QStringLiteral("ISOLATION_CALLBACK_FAILED"),DbErrorCode::Internal));}}
} // namespace powercommscada::persistence::mysql
