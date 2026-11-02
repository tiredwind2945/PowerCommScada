#include "PackageRecoveryTransactionPrivate.h"
#include "InstanceStoragePrivate.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
struct Failure { DbError error; };
[[noreturn]] void fail(const char *code,DbErrorCode kind=DbErrorCode::InvalidData) {
    throw Failure{{kind,QStringLiteral("恢复排他存储事务未完成"),QString::fromLatin1(code),kind==DbErrorCode::Timeout}};
}
void require(bool valid,const char *code,DbErrorCode kind=DbErrorCode::InvalidData){if(!valid)fail(code,kind);}
void command(QSqlDatabase &db,const QString &sql,const char *code) {
    QSqlQuery q(db);if(q.exec(sql))return;
    const auto native=q.lastError().nativeErrorCode();
    fail(code,(native==u"1205"||native==u"1213")?DbErrorCode::Timeout:DbErrorCode::Unavailable);
}
}
class ExclusiveTransaction::Impl {
public:
    ThreadBoundResource owner;
    QString name,lockName,identityLockName;QSqlDatabase db;QDeadlineTimer deadline;
    quint64 connectionId=0;bool held=false;
    SqlAuthorization sqlAuthorization;project::PackageCaptureControl originalControl;
    void close() { held=false;db.close(); }
    ~Impl(){close();db={};removeMySqlDatabase(name);}
    void checkProgress(const project::PackageCaptureControl &control){
        if(deadline.hasExpired()||originalControl.deadline.hasExpired()||control.deadline.hasExpired())
            fail("RECOVERY_STORAGE_DEADLINE",DbErrorCode::Timeout);
        if((originalControl.isCancelled&&originalControl.isCancelled())||(control.isCancelled&&control.isCancelled()))
            fail("RECOVERY_STORAGE_CANCELLED",DbErrorCode::Conflict);
    }
    void guard(const project::PackageCaptureControl &control) {
        checkProgress(control);
        QString error;
        bool allowed=false;try{
            auto checked=control;
            if(sqlAuthorization){
                checked.authorize=[&](QString *why){return sqlAuthorization(db,why);};
            }
            allowed=checked.check(&error);
        }catch(const Failure&){throw;}catch(...){fail("RECOVERY_STORAGE_GATE_FAILED",DbErrorCode::PermissionDenied);}
        require(allowed,"RECOVERY_STORAGE_AUTHORIZATION_OR_CANCELLED",DbErrorCode::PermissionDenied);
        checkProgress(control);
        require(db.isOpen(),"RECOVERY_STORAGE_CONNECTION_CLOSED",DbErrorCode::Unavailable);
    }
    void inventory(const project::PackageCaptureControl &control) {
        guard(control);QSet<QString> found;const auto &tables=instanceStorageTables();
        const QSet<QString> expected(tables.begin(),tables.end());
        QSqlQuery q(db);
        require(q.exec(QStringLiteral("SELECT TABLE_NAME,TABLE_TYPE,ENGINE FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE()")),"RECOVERY_STORAGE_INVENTORY_FAILED",DbErrorCode::Unavailable);
        while(q.next()){
            guard(control);const auto name=q.value(0).toString();
            require(expected.contains(name)&&q.value(1).toString()==u"BASE TABLE","RECOVERY_STORAGE_UNKNOWN_OBJECT");
            require(q.value(2).toString().compare(u"InnoDB",Qt::CaseInsensitive)==0,"RECOVERY_STORAGE_NON_TRANSACTIONAL_TABLE");found.insert(name);
        }
        require(!q.lastError().isValid(),"RECOVERY_STORAGE_INVENTORY_FAILED",DbErrorCode::Unavailable);
        require(found==expected,"RECOVERY_STORAGE_SCHEMA_INCOMPLETE");q.finish();
        // I_S.TRIGGERS hides rows without TRIGGER privilege. Absence is only
        // evidence with an explicit schema/global privilege (roles fail closed).
        require(q.exec(QStringLiteral("SELECT COUNT(*) FROM (SELECT GRANTEE FROM information_schema.USER_PRIVILEGES WHERE PRIVILEGE_TYPE='TRIGGER' UNION ALL SELECT GRANTEE FROM information_schema.SCHEMA_PRIVILEGES WHERE PRIVILEGE_TYPE='TRIGGER' AND TABLE_SCHEMA=DATABASE()) p WHERE GRANTEE=CONCAT(QUOTE(LEFT(CURRENT_USER(),CHAR_LENGTH(CURRENT_USER())-CHAR_LENGTH(SUBSTRING_INDEX(CURRENT_USER(),'@',-1))-1)),'@',QUOTE(SUBSTRING_INDEX(CURRENT_USER(),'@',-1)))"))&&q.next(),"RECOVERY_STORAGE_PRIVILEGE_CHECK_FAILED",DbErrorCode::Unavailable);
        require(q.value(0).toULongLong()>0,"RECOVERY_STORAGE_TRIGGER_VISIBILITY_REQUIRED",DbErrorCode::PermissionDenied);q.finish();
        require(q.exec(QStringLiteral("SELECT COUNT(*) FROM information_schema.TRIGGERS WHERE TRIGGER_SCHEMA=DATABASE()"))&&q.next(),"RECOVERY_STORAGE_TRIGGER_CHECK_FAILED",DbErrorCode::Unavailable);
        require(q.value(0).toULongLong()==0,"RECOVERY_STORAGE_UNSUPPORTED_TRIGGER");
    }
    void schema(const project::PackageCaptureControl &control) {
        const auto migrations=loadMySqlMigrations();require(bool(migrations),"RECOVERY_STORAGE_MIGRATION_RESOURCES_INVALID");
        qsizetype index=0;QSqlQuery q(db);
        require(q.exec(QStringLiteral("SELECT logical_version,migration_id,checksum,phase FROM powercommscada_schema_migrations ORDER BY logical_version")),"RECOVERY_STORAGE_MIGRATIONS_FAILED",DbErrorCode::Unavailable);
        while(q.next()){
            guard(control);require(index<migrations.value().size(),"RECOVERY_STORAGE_SCHEMA_UNSUPPORTED");const auto &m=migrations.value()[index++];
            require(q.value(0).toULongLong()==m.logicalVersion&&q.value(1).toString()==m.migrationId
                &&q.value(2).toByteArray()==m.checksum()&&q.value(3).toString()==migrationPhaseName(m.phase),"RECOVERY_STORAGE_SCHEMA_UNSUPPORTED");
        }
        require(!q.lastError().isValid(),"RECOVERY_STORAGE_MIGRATIONS_FAILED",DbErrorCode::Unavailable);
        require(index==migrations.value().size()&&index>0&&migrations.value().last().logicalVersion==36,"RECOVERY_STORAGE_MIGRATIONS_INCOMPLETE");
    }
    void identity(const project::PackageCaptureControl &control) {
        guard(control);QSqlQuery q(db);q.prepare(QStringLiteral("SELECT CONNECTION_ID(),@@autocommit,IS_USED_LOCK(?)"));q.addBindValue(lockName);
        require(q.exec()&&q.next()&&q.value(0).toULongLong()==connectionId&&q.value(1).toInt()==0
            &&!q.value(2).isNull()&&q.value(2).toULongLong()==connectionId,"RECOVERY_STORAGE_BOUNDARY_LOST",DbErrorCode::Unavailable);
        q.finish();
        if(!identityLockName.isEmpty()){
            q.prepare(QStringLiteral("SELECT IS_USED_LOCK(?)"));q.addBindValue(identityLockName);
            require(q.exec()&&q.next()&&!q.value(0).isNull()&&q.value(0).toULongLong()==connectionId,
                "RECOVERY_STORAGE_IDENTITY_LEASE_LOST",DbErrorCode::Unavailable);q.finish();
        }
        guard(control);
    }
};
ExclusiveTransaction::ExclusiveTransaction(std::unique_ptr<Impl> p):m_impl(std::move(p)){}
ExclusiveTransaction::~ExclusiveTransaction()=default;
QSqlDatabase &ExclusiveTransaction::database(){return m_impl->db;}
DbResult<project::PackageRecoveryTargetSnapshot> ExclusiveTransaction::captureTarget(
    const project::PackageRecoveryTargetBinding &binding,const project::PackageCaptureControl &control,
    const project::PackageRecoveryCatalogLimits &limits){
    using R=DbResult<project::PackageRecoveryTargetSnapshot>;
    const auto access=m_impl->owner.verifyAccess(u"mysql-recovery-storage");if(!access)return R::failure(access.error());
    try{
        require(m_impl->held,"RECOVERY_STORAGE_CLOSED",DbErrorCode::Conflict);
        require(project::validatePackageRecoveryTargetBinding(binding),"RECOVERY_TARGET_BINDING_INVALID");
        require(project::validatePackageRecoveryCatalogLimits(limits),"RECOVERY_CATALOG_LIMITS_INVALID");
        m_impl->identity(control);project::PackageParticipantRegistry registry;
        require(project::registerProductionPackageParticipants(&registry),"RECOVERY_STORAGE_REGISTRY_INVALID");
        project::PackageRecoveryCatalogProjector projector(registry,limits);
        PackageSnapshotOptions options;options.timeoutMilliseconds=int(std::min<qint64>(m_impl->deadline.remainingTime(),30000));
        const auto captured=package_snapshot::captureCurrentStorage(m_impl->db,
            [&](QStringView participant,QByteArrayView payload,QString*){
                // A forward-only result owns this connection until finish.
                // No SQL authorization query may be nested in this visitor.
                m_impl->checkProgress(control);QString error;
                if(!projector.appendValidatedRecord(participant,payload,&error))
                    throw Failure{{DbErrorCode::InvalidData,QStringLiteral("恢复目标目录未完成"),error,false}};
                m_impl->checkProgress(control);return true;
            },options,[&]{m_impl->guard(control);});
        m_impl->identity(control);project::PackageRecoveryTargetSnapshot result;result.binding=binding;result.capturedAtUtc=captured.boundaryUtc;
        QString error;require(projector.finish(quint32(captured.sourceSchemaVersion),false,&result.catalog,&error),"RECOVERY_STORAGE_TARGET_PROJECTION_FAILED");
        require(project::sealPackageRecoveryTargetSnapshot(&result,&error),"RECOVERY_STORAGE_TARGET_SEAL_FAILED");
        m_impl->identity(control);return R::success(std::move(result));
    }catch(const Failure &f){m_impl->close();return R::failure(f.error);}
    catch(const package_snapshot::Failure &f){m_impl->close();return R::failure(f.error);}
    catch(...){m_impl->close();return R::failure({DbErrorCode::Internal,QStringLiteral("恢复目标盘点已中止"),QStringLiteral("RECOVERY_STORAGE_INTERNAL_FAILURE"),false});}
}
DbResult<std::unique_ptr<ExclusiveTransaction>> ExclusiveTransaction::acquire(
    const MySqlProbeConfig &config,QStringView password,const project::PackageCaptureControl &control,const StorageTransactionOptions &options,SqlAuthorization authorization) {
    using R=DbResult<std::unique_ptr<ExclusiveTransaction>>;
    auto p=std::make_unique<Impl>();p->name=QStringLiteral("powercommscada-recovery-storage-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    p->deadline=QDeadlineTimer(options.timeoutMilliseconds);
    p->sqlAuthorization=std::move(authorization);p->originalControl=control;
    try{
        require(options.lockWaitSeconds>=1&&options.lockWaitSeconds<=5&&options.timeoutMilliseconds>=1000&&options.timeoutMilliseconds<=30000,
            "RECOVERY_STORAGE_OPTIONS_INVALID");
        require(!config.host.trimmed().isEmpty()&&config.port&&!config.databaseName.trimmed().isEmpty()&&!config.username.trimmed().isEmpty(),"RECOVERY_STORAGE_CONFIG_INVALID");
        // Check authorization before opening a connection, including providers
        // that throw. No missing callback or caller receipt grants access.
        QString error;require(control.check(&error),"RECOVERY_STORAGE_AUTHORIZATION_OR_CANCELLED",DbErrorCode::PermissionDenied);
        p->db=registerMySqlDatabase(p->name);p->db.setHostName(config.host);p->db.setPort(config.port);p->db.setDatabaseName(config.databaseName);
        p->db.setConnectOptions(config.connectOptions+QStringLiteral(";MYSQL_OPT_RECONNECT=0;MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=%1;MYSQL_OPT_WRITE_TIMEOUT=3").arg(options.lockWaitSeconds+1));
        require(p->db.open(config.username,password.toString()),"RECOVERY_STORAGE_CONNECT_FAILED",DbErrorCode::Unavailable);
        p->guard(control);QSqlQuery q(p->db);
        require(q.exec(QStringLiteral("SELECT VERSION(),CONNECTION_ID(),CONCAT(@@server_uuid,':',DATABASE())"))&&q.next(),"RECOVERY_STORAGE_SERVER_CHECK_FAILED",DbErrorCode::Unavailable);
        require(q.value(0).toString().startsWith(u"8.")&&!q.value(0).toString().contains(u"MariaDB",Qt::CaseInsensitive),"RECOVERY_STORAGE_SERVER_UNSUPPORTED");
        p->connectionId=q.value(1).toULongLong();
        if(options.requireIdentityExclusion)p->identityLockName=instanceIdentityLockName(q.value(2).toString());
        q.finish();p->lockName=instanceMigrationLockName(config.databaseName);
        if(!p->identityLockName.isEmpty()){
            q.prepare(QStringLiteral("SELECT GET_LOCK(?,0)"));q.addBindValue(p->identityLockName);
            require(q.exec()&&q.next()&&!q.value(0).isNull()&&q.value(0).toInt()==1,
                "RECOVERY_STORAGE_IDENTITY_LEASE_BUSY",DbErrorCode::Conflict);q.finish();
        }
        q.prepare(QStringLiteral("SELECT GET_LOCK(?,?)"));q.addBindValue(p->lockName);q.addBindValue(options.lockWaitSeconds);
        require(q.exec()&&q.next()&&!q.value(0).isNull()&&q.value(0).toInt()==1,"RECOVERY_STORAGE_MIGRATION_LOCK_BUSY",DbErrorCode::Timeout);q.finish();
        p->inventory(control);
        command(p->db,QStringLiteral("SET time_zone='+00:00'"),"RECOVERY_STORAGE_SESSION_FAILED");
        command(p->db,QStringLiteral("SET SESSION lock_wait_timeout=%1").arg(options.lockWaitSeconds),"RECOVERY_STORAGE_SESSION_FAILED");
        command(p->db,QStringLiteral("SET SESSION innodb_lock_wait_timeout=%1").arg(options.lockWaitSeconds),"RECOVERY_STORAGE_SESSION_FAILED");
        command(p->db,QStringLiteral("SET SESSION innodb_table_locks=1"),"RECOVERY_STORAGE_SESSION_FAILED");
        command(p->db,QStringLiteral("SET autocommit=0"),"RECOVERY_STORAGE_SESSION_FAILED");
        QStringList locks;auto tables=instanceStorageTables();tables.sort();
        for(const auto &table:tables)locks.append(QStringLiteral("`%1` WRITE").arg(table));
        for(const auto &[table,alias]:instanceStorageQueryAliases())locks.append(QStringLiteral("`%1` AS `%2` WRITE").arg(table,alias));
        p->guard(control);command(p->db,QStringLiteral("LOCK TABLES ")+locks.join(u','),"RECOVERY_STORAGE_LOCK_FAILED");
        p->held=true;p->identity(control);p->inventory(control);p->schema(control);p->identity(control);
        return R::success(std::unique_ptr<ExclusiveTransaction>(new ExclusiveTransaction(std::move(p))));
    }catch(const Failure &f){return R::failure(f.error);}catch(...){return R::failure({DbErrorCode::Internal,QStringLiteral("恢复存储事务已中止"),QStringLiteral("RECOVERY_STORAGE_INTERNAL_FAILURE"),false});}
}
DbResult<void> ExclusiveTransaction::check(const project::PackageCaptureControl &control){
    const auto access=m_impl->owner.verifyAccess(u"mysql-recovery-storage");if(!access)return access;
    try{require(m_impl->held,"RECOVERY_STORAGE_CLOSED",DbErrorCode::Conflict);m_impl->identity(control);return DbResult<void>::success();}
    catch(const Failure &f){m_impl->close();return DbResult<void>::failure(f.error);}catch(...){m_impl->close();return DbResult<void>::failure({DbErrorCode::Internal,QStringLiteral("恢复存储校验已中止"),QStringLiteral("RECOVERY_STORAGE_INTERNAL_FAILURE"),false});}
}
DbResult<void> ExclusiveTransaction::checkBoundAuthorization(const project::PackageCaptureControl &control){
    const auto access=m_impl->owner.verifyAccess(u"mysql-recovery-storage");if(!access)return access;
    if(!m_impl->sqlAuthorization){m_impl->close();return DbResult<void>::failure({DbErrorCode::PermissionDenied,
        QStringLiteral("恢复事务缺少当前SQL授权"),QStringLiteral("RECOVERY_STORAGE_BOUND_AUTHORIZATION_REQUIRED"),false});}
    return check(control);
}
DbResult<void> ExclusiveTransaction::rollback(){
    const auto access=m_impl->owner.verifyAccess(u"mysql-recovery-storage");if(!access)return access;
    const bool active=m_impl->held;m_impl->close();
    return active?DbResult<void>::success():DbResult<void>::failure({DbErrorCode::Conflict,QStringLiteral("恢复事务已关闭"),QStringLiteral("RECOVERY_STORAGE_CLOSED"),false});
}
DbResult<CommitState> ExclusiveTransaction::commit(const project::PackageCaptureControl &control,const FinalGate &gate){
    using R=DbResult<CommitState>;const auto access=m_impl->owner.verifyAccess(u"mysql-recovery-storage");if(!access)return R::failure(access.error());
    bool submitted=false;
    try{
        require(m_impl->held,"RECOVERY_STORAGE_CLOSED",DbErrorCode::Conflict);m_impl->identity(control);
        require(bool(gate),"RECOVERY_STORAGE_FINAL_GATE_REQUIRED",DbErrorCode::PermissionDenied);
        QString error;require(gate(m_impl->db,&error),"RECOVERY_STORAGE_FINAL_GATE_REJECTED",DbErrorCode::PermissionDenied);
        m_impl->inventory(control);m_impl->schema(control);m_impl->identity(control);
        submitted=true;
        if(!m_impl->db.commit()){m_impl->close();return R::success(CommitState::Unknown);}
        // MySQL table locks remain held until this connection closes. Never
        // UNLOCK (which could commit) as compensation for a failed gate.
        m_impl->identity(control);m_impl->close();return R::success(CommitState::Committed);
    }catch(const Failure &f){m_impl->close();return submitted?R::success(CommitState::Unknown):R::failure(f.error);}
    catch(...){m_impl->close();return submitted?R::success(CommitState::Unknown):R::failure({DbErrorCode::Internal,QStringLiteral("恢复存储提交已中止"),QStringLiteral("RECOVERY_STORAGE_INTERNAL_FAILURE"),false});}
}
}
