#include "powercommscada/persistence/mysql/MySqlIdentityMaintenance.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/identity/PermissionCatalog.h"
#include "powercommscada/identity/AuthorizationLeaseProof.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "MySqlDriverRegistration.h"
#include <QCryptographicHash>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTimeZone>
#include <QThread>
#include <QUuid>
#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
DbError failure(const char *code) { return {DbErrorCode::Unavailable,QStringLiteral("身份维护未完成"),QString::fromLatin1(code),false}; }
bool execute(QSqlDatabase &db,const QString &sql,const QVariantList &values = {}) {
    QSqlQuery q(db); q.prepare(sql); for (const auto &value : values) q.addBindValue(value); return q.exec();
}
identity::UserAccount administratorFromQuery(const QSqlQuery &row) {
    identity::UserAccount user;
    user.userId=row.value(0).toString();user.username=row.value(1).toString();
    user.normalizedUsername=row.value(2).toString();user.displayName=row.value(3).toString();
    user.enabled=row.value(4).toBool();user.passwordChangeRequired=row.value(5).toBool();
    user.authzVersion=row.value(6).toULongLong();user.rowVersion=row.value(7).toULongLong();
    user.createdAtUtc=row.value(8).toDateTime();user.createdAtUtc.setTimeZone(QTimeZone::UTC);
    user.updatedAtUtc=row.value(9).toDateTime();user.updatedAtUtc.setTimeZone(QTimeZone::UTC);
    return user;
}
}
class MySqlIdentityMaintenance::Impl {
public:
    ThreadBoundResource owner; QString name; QString lockName; bool leaseValid=true; QSqlDatabase database;
    ~Impl() { database.close(); database = {}; removeMySqlDatabase(name); }
};
MySqlIdentityMaintenance::MySqlIdentityMaintenance(std::unique_ptr<Impl> impl):m_impl(std::move(impl)) {}
MySqlIdentityMaintenance::~MySqlIdentityMaintenance() = default;
DbResult<std::unique_ptr<MySqlIdentityMaintenance>> MySqlIdentityMaintenance::acquire(const MySqlProbeConfig &config,QStringView password) {
    auto impl=std::make_unique<Impl>(); impl->name=QUuid::createUuid().toString(QUuid::WithoutBraces);
    impl->database=registerMySqlDatabase(impl->name);
    impl->database.setHostName(config.host);impl->database.setPort(config.port);impl->database.setDatabaseName(config.databaseName);
    // Reconnection changes the MySQL session and drops named locks/transactions.
    QStringList options;
    for(const auto &option:config.connectOptions.split(u';',Qt::SkipEmptyParts)) {
        const auto key=option.section(u'=',0,0).trimmed();
        if(key.compare(QStringLiteral("MYSQL_OPT_RECONNECT"),Qt::CaseInsensitive)!=0
            &&key.compare(QStringLiteral("MYSQL_OPT_READ_TIMEOUT"),Qt::CaseInsensitive)!=0)
            options.push_back(option);
    }
    options.push_back(QStringLiteral("MYSQL_OPT_RECONNECT=0"));
    options.push_back(QStringLiteral("MYSQL_OPT_READ_TIMEOUT=1"));
    impl->database.setConnectOptions(options.join(u';'));
    if (!impl->database.open(config.username,password.toString())) return DbResult<std::unique_ptr<MySqlIdentityMaintenance>>::failure(failure("IAM_MAINTENANCE_CONNECT_FAILED"));
    QSqlQuery identity(impl->database);
    if (!identity.exec(QStringLiteral("SELECT CONCAT(@@server_uuid,':',DATABASE())")) || !identity.next() || identity.value(0).toString().isEmpty())
        return DbResult<std::unique_ptr<MySqlIdentityMaintenance>>::failure(failure("IAM_MAINTENANCE_INSTANCE_FAILED"));
    impl->lockName=QStringLiteral("powercomm.iam.")+QString::fromLatin1(QCryptographicHash::hash(identity.value(0).toString().toUtf8(),QCryptographicHash::Sha256).toHex().left(40));
    QSqlQuery lease(impl->database);lease.prepare(QStringLiteral("SELECT GET_LOCK(?,0)"));lease.addBindValue(impl->lockName);
    if (!lease.exec() || !lease.next() || lease.value(0).toInt()!=1)
        return DbResult<std::unique_ptr<MySqlIdentityMaintenance>>::failure(failure("IAM_SERVICE_OR_RECOVERY_ALREADY_ACTIVE"));
    if (!execute(impl->database,QStringLiteral("SET time_zone='+00:00'")))
        return DbResult<std::unique_ptr<MySqlIdentityMaintenance>>::failure(failure("IAM_MAINTENANCE_TIMEZONE_FAILED"));
    // A previous owner can still hold short outbound proof after its SQL lock
    // connection is killed. Drain that entire proof lifetime before a new
    // running backend or offline maintenance may exercise the acquired lease.
    QThread::msleep(identity::AuthorizationLeaseProof::LifetimeMilliseconds);
    QSqlQuery retained(impl->database);retained.prepare(QStringLiteral("SELECT IS_USED_LOCK(?) = CONNECTION_ID()"));retained.addBindValue(impl->lockName);
    if(!retained.exec()||!retained.next()||retained.value(0).isNull()||retained.value(0).toInt()!=1)
        return DbResult<std::unique_ptr<MySqlIdentityMaintenance>>::failure(failure("IAM_MAINTENANCE_LEASE_LOST"));
    return DbResult<std::unique_ptr<MySqlIdentityMaintenance>>::success(std::unique_ptr<MySqlIdentityMaintenance>(new MySqlIdentityMaintenance(std::move(impl))));
}
DbResult<void> MySqlIdentityMaintenance::verifyLease() {
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("mysql-identity-maintenance"));if(!access)return access;
    if (m_impl->leaseValid && m_impl->database.isOpen()) {
        QSqlQuery lease(m_impl->database);lease.prepare(QStringLiteral("SELECT IS_USED_LOCK(?) = CONNECTION_ID()"));lease.addBindValue(m_impl->lockName);
        if(lease.exec() && lease.next() && !lease.value(0).isNull() && lease.value(0).toInt()==1)
            return DbResult<void>::success();
    }
    // A reconnected driver session must never silently regain maintenance authority.
    m_impl->leaseValid=false;m_impl->database.close();
    return DbResult<void>::failure(failure("IAM_MAINTENANCE_LEASE_LOST"));
}
DbResult<identity::UserAccount> MySqlIdentityMaintenance::inspectAdministrator() {
    const auto lease=verifyLease();if(!lease)return DbResult<identity::UserAccount>::failure(lease.error());
    QSqlQuery target(m_impl->database);
    if(!target.exec(QStringLiteral("SELECT user_id,username,username_normalized,display_name,enabled,password_change_required,authz_version,row_version,created_at,updated_at FROM iam_users WHERE username_normalized='admin'")))
        return DbResult<identity::UserAccount>::failure(failure("IAM_MAINTENANCE_INSPECT_FAILED"));
    if(!target.next())
        return DbResult<identity::UserAccount>::failure({DbErrorCode::NotFound,QStringLiteral("管理员账号不存在"),QStringLiteral("IAM_MAINTENANCE_ADMIN_NOT_FOUND"),false});
    auto user=administratorFromQuery(target);
    if(!identity::validateUserAccount(user))
        return DbResult<identity::UserAccount>::failure({DbErrorCode::InvalidData,QStringLiteral("管理员账号记录无效"),QStringLiteral("IAM_MAINTENANCE_ADMIN_INVALID"),false});
    const auto stillHeld=verifyLease();if(!stillHeld)return DbResult<identity::UserAccount>::failure(stillHeld.error());
    return DbResult<identity::UserAccount>::success(std::move(user));
}
DbResult<void> MySqlIdentityMaintenance::recoverAdministrator(quint64 expectedRowVersion,const identity::StoredPasswordHash &password,const QDateTime &nowUtc) {
    const auto lease=verifyLease();if(!lease)return lease;
    if (!expectedRowVersion || expectedRowVersion==std::numeric_limits<quint64>::max() || !nowUtc.isValid() || nowUtc.timeSpec()!=Qt::UTC || !identity::PasswordHasher{}.supports(password))
        return DbResult<void>::failure({DbErrorCode::InvalidData,QStringLiteral("恢复参数无效"),QStringLiteral("IAM_RECOVERY_INVALID"),false});
    auto &db=m_impl->database;
    if (!db.transaction()) return DbResult<void>::failure(failure("IAM_RECOVERY_BEGIN_FAILED"));
    const auto rollback=[&]{if(!db.rollback()){m_impl->leaseValid=false;db.close();}};
    const auto abort=[&](const char *code){rollback();return DbResult<void>::failure(failure(code));};
    QSqlQuery target(db);target.prepare(QStringLiteral("SELECT user_id,row_version,authz_version FROM iam_users WHERE username_normalized='admin' FOR UPDATE"));
    if (!target.exec()) return abort("IAM_RECOVERY_ADMIN_LOOKUP_FAILED");
    if (!target.next()) {rollback();return DbResult<void>::failure({DbErrorCode::NotFound,QStringLiteral("管理员账号不存在"),QStringLiteral("IAM_RECOVERY_ADMIN_NOT_FOUND"),false});}
    const QString userId=target.value(0).toString();
    if (target.value(1).toULongLong()!=expectedRowVersion) {
        rollback();return DbResult<void>::failure({DbErrorCode::Conflict,QStringLiteral("管理员版本已变化"),QStringLiteral("IAM_RECOVERY_VERSION_CONFLICT"),false});
    }
    if(!target.value(2).toULongLong() || target.value(2).toULongLong()==std::numeric_limits<quint64>::max())return abort("IAM_RECOVERY_VERSION_EXHAUSTED");
    QSqlQuery projects(db);projects.prepare(QStringLiteral("SELECT project_id FROM iam_project_users WHERE user_id=? LIMIT 129"));projects.addBindValue(userId);
    if (!projects.exec()) return abort("IAM_RECOVERY_SCOPE_FAILED");
    QStringList projectIds;while(projects.next())projectIds.push_back(projects.value(0).toString());
    if (projectIds.isEmpty() || projectIds.size()>128) return abort("IAM_RECOVERY_SCOPE_REQUIRED");
    const QString roleId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!execute(db,QStringLiteral("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) VALUES(?,'恢复身份管理员',1,1,?,?)"),{roleId,nowUtc,nowUtc})) return abort("IAM_RECOVERY_ROLE_FAILED");
    const QSet<QString> execution={QStringLiteral("workspace.engineering.enter"),QStringLiteral("workspace.diagnostics.enter"),QStringLiteral("project.read"),QStringLiteral("identity.password.change_self"),QStringLiteral("iam.user.read"),QStringLiteral("iam.user.manage"),QStringLiteral("iam.user.reset_password"),QStringLiteral("iam.member.manage"),QStringLiteral("iam.session.read"),QStringLiteral("iam.session.revoke"),QStringLiteral("iam.role.read"),QStringLiteral("iam.role.manage"),QStringLiteral("iam.system.read"),QStringLiteral("iam.system.manage"),QStringLiteral("audit.read"),QStringLiteral("audit.export")};
    for(const auto &key:execution)if(!execute(db,QStringLiteral("INSERT INTO iam_role_permissions(role_id,permission_key,created_at) VALUES(?,?,?)"),{roleId,key,nowUtc}))return abort("IAM_RECOVERY_PERMISSIONS_FAILED");
    for(const auto &key:identity::PermissionCatalog::knownPermissions())if(!execute(db,QStringLiteral("INSERT INTO iam_role_delegable_permissions(role_id,permission_key,created_at) VALUES(?,?,?)"),{roleId,key,nowUtc}))return abort("IAM_RECOVERY_DELEGATION_FAILED");
    if (!execute(db,QStringLiteral("UPDATE iam_subject_role_scope_bindings SET enabled=0,row_version=row_version+1,updated_at=? WHERE subject_type='human_user' AND subject_id=?"),{nowUtc,userId}))return abort("IAM_RECOVERY_OLD_GRANTS_FAILED");
    for(const auto &projectId:projectIds) {
        if(!execute(db,QStringLiteral("INSERT IGNORE INTO iam_project_users(project_id,user_id) VALUES(?,?)"),{projectId,userId})
            ||!execute(db,QStringLiteral("INSERT INTO iam_project_roles(project_id,role_id) VALUES(?,?)"),{projectId,roleId})
            ||!execute(db,QStringLiteral("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) VALUES(?,'human_user',?,?,?,'project',?,1,1,?,?)"),{QUuid::createUuid().toString(QUuid::WithoutBraces),userId,roleId,projectId,projectId,nowUtc,nowUtc}))return abort("IAM_RECOVERY_BINDING_FAILED");
    }
    if (!execute(db,QStringLiteral("INSERT INTO iam_password_credentials(user_id,algorithm,format_version,iterations,salt,derived_key,pepper_ref,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?) ON DUPLICATE KEY UPDATE algorithm=VALUES(algorithm),format_version=VALUES(format_version),iterations=VALUES(iterations),salt=VALUES(salt),derived_key=VALUES(derived_key),pepper_ref=VALUES(pepper_ref),updated_at=VALUES(updated_at)"),{userId,password.algorithm,password.formatVersion,password.iterations,password.salt,password.derivedKey,password.pepperRef,nowUtc,nowUtc}))return abort("IAM_RECOVERY_CREDENTIAL_FAILED");
    QSqlQuery updateUser(db);updateUser.prepare(QStringLiteral("UPDATE iam_users SET enabled=1,password_change_required=1,authz_version=authz_version+1,row_version=row_version+1,updated_at=? WHERE user_id=? AND row_version=?"));
    updateUser.addBindValue(nowUtc);updateUser.addBindValue(userId);updateUser.addBindValue(QVariant::fromValue(expectedRowVersion));
    if(!updateUser.exec())return abort("IAM_RECOVERY_ACCOUNT_FAILED");
    if(updateUser.numRowsAffected()!=1){rollback();return DbResult<void>::failure({DbErrorCode::Conflict,QStringLiteral("管理员版本已变化"),QStringLiteral("IAM_RECOVERY_VERSION_CONFLICT"),false});}
    if(!execute(db,QStringLiteral("UPDATE iam_sessions SET revoked_at=?,revoke_reason='offline_identity_recovery',row_version=row_version+1 WHERE user_id=? AND revoked_at IS NULL"),{nowUtc,userId}))return abort("IAM_RECOVERY_SESSIONS_FAILED");
    for(const auto &projectId:projectIds) {
        identity::audit::AuditEvent event;event.projectId=projectId;event.actorId=QStringLiteral("local-maintenance");event.action=QStringLiteral("identity.recovery");event.subjectType=QStringLiteral("human_user");event.subjectId=userId;event.outcome=QStringLiteral("success");event.occurredAtUtc=nowUtc;event.context.sourceId=QStringLiteral("local-cli");event.context.reasonCode=QStringLiteral("EMERGENCY_ACCOUNT_RECOVERY");event.details.insert(QStringLiteral("passwordChangeRequired"),true);
        auto saved=appendAuditWithinTransaction(db,event);if(!saved){rollback();return DbResult<void>::failure(saved.error());}
    }
    const auto stillHeld=verifyLease();if(!stillHeld)return stillHeld;
    if(!db.commit()) {
        // The server may have committed even when QMYSQL classifies a lost reply as
        // StatementError. Never invite an automatic replay of recovery.
        m_impl->leaseValid=false;db.close();
        return DbResult<void>::failure({DbErrorCode::CommitResultUnknown,
            QStringLiteral("恢复提交结果未知，请核验后再操作"),QStringLiteral("IAM_RECOVERY_COMMIT_UNKNOWN"),false});
    }
    return DbResult<void>::success();
}
}
