#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/MySqlIdentityConnectionRecovery.h"
#include "../infrastructure/MySqlScopeBindingValidation.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"

#include "powercommscada/identity/PermissionCatalog.h"
#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace {

DbError sqlError(const QString &message, const QSqlError &error,
                 QString fallbackCode)
{
    const QString nativeCode = error.nativeErrorCode().trimmed();
    bool ok = false;
    const int number = nativeCode.toInt(&ok);
    DbErrorCode code = DbErrorCode::Internal;
    bool retryable = false;
    if (ok && number == 1062) {
        code = DbErrorCode::Conflict;
    } else if (ok && number == 1452) {
        code = DbErrorCode::NotFound;
    } else if (ok && number == 3819) {
        code = DbErrorCode::InvalidData;
    } else if (ok && (number == 1044 || number == 1045 || number == 1142)) {
        code = DbErrorCode::PermissionDenied;
    } else if (ok && (number == 1205 || number == 1213)) {
        code = DbErrorCode::Timeout;
        retryable = true;
    } else if (isIdentityConnectionLost(error)) {
        code = DbErrorCode::Unavailable;
        retryable = true;
    }
    return DbError{
        code,
        message,
        nativeCode.isEmpty() ? std::move(fallbackCode)
                             : QStringLiteral("QMYSQL:%1").arg(nativeCode),
        retryable,
    };
}

DbError fixedError(DbErrorCode code, QString message, QString diagnostic)
{
    return DbError{code, std::move(message), std::move(diagnostic), false};
}

QDateTime optionalUtcDateTime(const QVariant &value)
{
    if (value.isNull())
        return {};
    QDateTime result = value.toDateTime();
    result.setTimeZone(QTimeZone::UTC);
    return result;
}

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}

DbError commitError(const QSqlError &error, QString operation)
{
    const bool unknown = isIdentityConnectionLost(error);
    return DbError{
        unknown ? DbErrorCode::CommitResultUnknown : DbErrorCode::Internal,
        unknown ? QStringLiteral("%1提交结果未知，必须按稳定 ID 查证").arg(operation)
                : QStringLiteral("无法提交%1事务").arg(operation),
        error.nativeErrorCode().isEmpty()
            ? QStringLiteral("MYSQL_AUTHORIZATION_COMMIT_FAILED")
            : QStringLiteral("QMYSQL:%1").arg(error.nativeErrorCode()),
        false,
    };
}

}  // namespace

class MySqlAuthorizationRepository::Impl
{
public:
    explicit Impl(QString connectionName)
        : connectionName(std::move(connectionName))
    {
    }

    ~Impl()
    {
        database.close();
        database = QSqlDatabase();
        removeMySqlDatabase(connectionName);
    }

    DbResult<void> prepareConnection()
    {
        const auto access = owner.verifyAccess(QStringLiteral("mysql-authorization-repository"));
        return access ? recovery.prepare(database) : access;
    }

    MySqlIdentityConnectionRecovery recovery;
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
};

MySqlAuthorizationRepository::MySqlAuthorizationRepository(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

MySqlAuthorizationRepository::~MySqlAuthorizationRepository() = default;

DbResult<void> MySqlAuthorizationRepository::enableConnectionRecovery(
    std::function<std::optional<QString>()> resolvePassword)
{
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-authorization-repository"));
    return access ? m_impl->recovery.enable(m_impl->database, std::move(resolvePassword)) : access;
}


DbResult<std::unique_ptr<MySqlAuthorizationRepository>>
MySqlAuthorizationRepository::connect(const MySqlProbeConfig &config,
                                      QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        return DbResult<std::unique_ptr<MySqlAuthorizationRepository>>::failure(
            fixedError(DbErrorCode::Unavailable, QStringLiteral("Qt QMYSQL 驱动不可用"),
                       QStringLiteral("QMYSQL_DRIVER_MISSING")));
    }
    if (config.host.trimmed().isEmpty() || config.port == 0
        || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty()) {
        return DbResult<std::unique_ptr<MySqlAuthorizationRepository>>::failure(
            fixedError(DbErrorCode::InvalidData,
                       QStringLiteral("MySQL 授权仓储连接参数不完整"),
                       QStringLiteral("MYSQL_AUTHORIZATION_CONFIG_INCOMPLETE")));
    }

    const QString connectionName =
        QStringLiteral("powercommscada-authorization-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto impl = std::make_unique<Impl>(connectionName);
    impl->database = registerMySqlDatabase(connectionName);
    impl->database.setHostName(config.host);
    impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName);
    impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString())) {
        return DbResult<std::unique_ptr<MySqlAuthorizationRepository>>::failure(sqlError(
            QStringLiteral("无法连接 MySQL 授权仓储"), impl->database.lastError(),
            QStringLiteral("MYSQL_AUTHORIZATION_CONNECT_FAILED")));
    }
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'"))) {
        return DbResult<std::unique_ptr<MySqlAuthorizationRepository>>::failure(sqlError(
            QStringLiteral("无法把 MySQL 授权仓储会话设置为 UTC"), timezone.lastError(),
            QStringLiteral("MYSQL_AUTHORIZATION_TIMEZONE_FAILED")));
    }
    return DbResult<std::unique_ptr<MySqlAuthorizationRepository>>::success(
        std::unique_ptr<MySqlAuthorizationRepository>(
            new MySqlAuthorizationRepository(std::move(impl))));
}

DbResult<identity::RoleDefinition> MySqlAuthorizationRepository::createRole(
    const identity::RoleDefinition &candidate)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<identity::RoleDefinition>::failure(thread.error());

    identity::RoleDefinition role = candidate;
    role.name = role.name.trimmed();
    role.rowVersion = 1;
    role.createdAtUtc = {};
    role.updatedAtUtc = {};
    QString validation;
    if (!identity::validateRoleDefinition(role, &validation)) {
        return DbResult<identity::RoleDefinition>::failure(fixedError(
            DbErrorCode::InvalidData, validation, QStringLiteral("ROLE_CREATE_INVALID")));
    }

    if (!m_impl->database.transaction()) {
        return DbResult<identity::RoleDefinition>::failure(sqlError(
            QStringLiteral("无法开始创建角色事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_ROLE_TRANSACTION_BEGIN_FAILED")));
    }

    QSqlQuery insertRole(m_impl->database);
    insertRole.prepare(QStringLiteral(
        "INSERT INTO iam_roles "
        "(role_id, role_name, enabled, row_version, created_at, updated_at) "
        "VALUES (?, ?, ?, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6))"));
    insertRole.addBindValue(role.roleId);
    insertRole.addBindValue(role.name);
    insertRole.addBindValue(role.enabled ? 1 : 0);
    if (!insertRole.exec()) {
        const DbError error = sqlError(QStringLiteral("无法创建角色"),
                                       insertRole.lastError(),
                                       QStringLiteral("MYSQL_ROLE_CREATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<identity::RoleDefinition>::failure(error);
    }

    QStringList permissions = role.permissions.values();
    std::sort(permissions.begin(), permissions.end());
    for (const QString &permission : permissions) {
        QSqlQuery insertPermission(m_impl->database);
        insertPermission.prepare(QStringLiteral(
            "INSERT INTO iam_role_permissions "
            "(role_id, permission_key, created_at) VALUES (?, ?, UTC_TIMESTAMP(6))"));
        insertPermission.addBindValue(role.roleId);
        insertPermission.addBindValue(permission);
        if (!insertPermission.exec()) {
            const DbError error = sqlError(
                QStringLiteral("无法创建角色权限"), insertPermission.lastError(),
                QStringLiteral("MYSQL_ROLE_PERMISSION_CREATE_FAILED"));
            m_impl->database.rollback();
            return DbResult<identity::RoleDefinition>::failure(error);
        }
    }
    for (const QString &permission : role.delegablePermissions) {
        QSqlQuery delegated(m_impl->database);
        delegated.prepare(QStringLiteral("INSERT INTO iam_role_delegable_permissions (role_id,permission_key,created_at) VALUES(?,?,UTC_TIMESTAMP(6))"));
        delegated.addBindValue(role.roleId); delegated.addBindValue(permission);
        if (!delegated.exec()) {
            auto error = sqlError(QStringLiteral("无法创建角色委派上限"),delegated.lastError(),QStringLiteral("MYSQL_ROLE_DELEGABLE_CREATE_FAILED"));
            m_impl->database.rollback(); return DbResult<identity::RoleDefinition>::failure(error);
        }
    }

    if (!m_impl->database.commit()) {
        const QSqlError error = m_impl->database.lastError();
        if (!isIdentityConnectionLost(error))
            m_impl->database.rollback();
        return DbResult<identity::RoleDefinition>::failure(
            commitError(error, QStringLiteral("角色")));
    }
    return findRole(role.roleId);
}

DbResult<identity::SubjectRoleScopeBinding>
MySqlAuthorizationRepository::createBinding(
    const identity::SubjectRoleScopeBinding &candidate)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<identity::SubjectRoleScopeBinding>::failure(thread.error());

    identity::SubjectRoleScopeBinding binding = candidate;
    binding.rowVersion = 1;
    binding.createdAtUtc = {};
    binding.updatedAtUtc = {};
    QString validation;
    if (!identity::validateSubjectRoleScopeBinding(binding, &validation)) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::InvalidData, validation,
            QStringLiteral("AUTHORIZATION_BINDING_CREATE_INVALID")));
    }
    if (binding.scopeMatchPolicy != identity::ScopeMatchPolicy::ExactV1)
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::PermissionDenied, QStringLiteral("继承授权须通过当前会话与委派核验入口"),
            QStringLiteral("AUTHORIZATION_INHERITED_GRANT_REQUIRES_IAM")));
    if (binding.subjectType != identity::SubjectType::HumanUser) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::InvalidData,
            QStringLiteral("系统主体仓储尚未交付，不能创建系统主体授权绑定"),
            QStringLiteral("SYSTEM_SUBJECT_NOT_IMPLEMENTED")));
    }

    if (!m_impl->database.transaction()) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(sqlError(
            QStringLiteral("无法开始创建授权绑定事务"), m_impl->database.lastError(),
            QStringLiteral("MYSQL_BINDING_TRANSACTION_BEGIN_FAILED")));
    }

    QSqlQuery lockProject(m_impl->database);
    lockProject.prepare(QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"));
    lockProject.addBindValue(binding.projectId);
    if (!lockProject.exec() || !lockProject.next()) {
        m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(DbErrorCode::Conflict,
            QStringLiteral("授权工程不存在或不可锁定"),QStringLiteral("AUTHORIZATION_PROJECT_UNAVAILABLE")));
    }
    lockProject.finish();
    QSqlQuery lockUser(m_impl->database);
    lockUser.prepare(QStringLiteral(
        "SELECT authz_version FROM iam_users WHERE user_id=? FOR UPDATE"));
    lockUser.addBindValue(binding.subjectId);
    if (!lockUser.exec()) {
        const DbError error = sqlError(QStringLiteral("无法锁定授权用户"),
                                       lockUser.lastError(),
                                       QStringLiteral("MYSQL_BINDING_USER_LOCK_FAILED"));
        m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(error);
    }
    if (!lockUser.next()) {
        m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::NotFound, QStringLiteral("授权用户不存在"),
            QStringLiteral("AUTHORIZATION_USER_NOT_FOUND")));
    }

    auto targetValid = validateScopeBindingTargetInTransaction(m_impl->database,binding,
        binding.scopeMatchPolicy == identity::ScopeMatchPolicy::DescendantReadV1);
    if (!targetValid) {
        m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(targetValid.error());
    }
    auto advanced = MySqlEquipmentScopeRepository::advanceIamVersionInTransaction(m_impl->database,binding.projectId);
    if (!advanced) {
        m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(advanced.error());
    }
    QSqlQuery insert(m_impl->database);
    insert.prepare(QStringLiteral(
        "INSERT INTO iam_subject_role_scope_bindings "
        "(binding_id, subject_type, subject_id, role_id, project_id, scope_type, "
        "scope_id, valid_from, valid_until, enabled, row_version, created_at, updated_at, scope_match_policy) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1, UTC_TIMESTAMP(6), UTC_TIMESTAMP(6), ?)"));
    insert.addBindValue(binding.bindingId);
    insert.addBindValue(identity::subjectTypeName(binding.subjectType));
    insert.addBindValue(binding.subjectId);
    insert.addBindValue(binding.roleId);
    insert.addBindValue(binding.projectId);
    insert.addBindValue(identity::scopeTypeName(binding.scopeType));
    insert.addBindValue(binding.scopeId);
    insert.addBindValue(binding.validFromUtc.isValid()
                            ? QVariant(binding.validFromUtc)
                            : QVariant(QMetaType::fromType<QDateTime>()));
    insert.addBindValue(binding.validUntilUtc.isValid()
                            ? QVariant(binding.validUntilUtc)
                            : QVariant(QMetaType::fromType<QDateTime>()));
    insert.addBindValue(binding.enabled ? 1 : 0);
    insert.addBindValue(identity::scopeMatchPolicyName(binding.scopeMatchPolicy));
    if (!insert.exec()) {
        const DbError error = sqlError(QStringLiteral("无法创建授权绑定"),
                                       insert.lastError(),
                                       QStringLiteral("MYSQL_BINDING_CREATE_FAILED"));
        m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(error);
    }

    QSqlQuery membership(m_impl->database);
    membership.prepare(QStringLiteral("INSERT IGNORE INTO iam_project_users(project_id,user_id) VALUES(?,?)"));
    membership.addBindValue(binding.projectId); membership.addBindValue(binding.subjectId);
    QSqlQuery ownership(m_impl->database);
    ownership.prepare(QStringLiteral("INSERT IGNORE INTO iam_project_roles(project_id,role_id) VALUES(?,?)"));
    ownership.addBindValue(binding.projectId); ownership.addBindValue(binding.roleId);
    if (!membership.exec() || !ownership.exec()) {
        auto error = sqlError(QStringLiteral("无法登记工程身份目录"),membership.lastError().isValid() ? membership.lastError() : ownership.lastError(),QStringLiteral("MYSQL_BINDING_DIRECTORY_FAILED"));
        m_impl->database.rollback(); return DbResult<identity::SubjectRoleScopeBinding>::failure(error);
    }

    QSqlQuery bumpVersion(m_impl->database);
    bumpVersion.prepare(QStringLiteral(
        "UPDATE iam_users SET authz_version=authz_version+1, "
        "row_version=row_version+1, updated_at=UTC_TIMESTAMP(6) WHERE user_id=?"));
    bumpVersion.addBindValue(binding.subjectId);
    if (!bumpVersion.exec() || bumpVersion.numRowsAffected() != 1) {
        const DbError error = sqlError(QStringLiteral("无法递增用户授权版本"),
                                       bumpVersion.lastError(),
                                       QStringLiteral("MYSQL_AUTHZ_VERSION_BUMP_FAILED"));
        m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(error);
    }

    if (!m_impl->database.commit()) {
        const QSqlError error = m_impl->database.lastError();
        if (!isIdentityConnectionLost(error))
            m_impl->database.rollback();
        return DbResult<identity::SubjectRoleScopeBinding>::failure(
            commitError(error, QStringLiteral("授权绑定")));
    }
    return findBinding(binding.bindingId);
}

DbResult<identity::AuthorizationSnapshot>
MySqlAuthorizationRepository::loadForHumanUser(QStringView userId)
{
    const auto thread = m_impl->owner.verifyAccess(QStringLiteral("mysql-authorization-repository"));
    if (!thread)
        return DbResult<identity::AuthorizationSnapshot>::failure(thread.error());
    if (!stableId(userId)) {
        return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("userId 无效"),
            QStringLiteral("AUTHORIZATION_USER_ID_INVALID")));
    }

    // One row per binding. Both permission lists use their role-first primary
    // keys, avoiding a union of every role in the instance on each refresh.
    const auto readError = [](const QSqlError &error) {
        return sqlError(QStringLiteral("无法读取用户授权绑定"), error,
                        QStringLiteral("MYSQL_AUTHORIZATION_READ_FAILED"));
    };
    auto selected = m_impl->recovery.select(m_impl->database, QStringLiteral(
        "SELECT u.authz_version, b.binding_id, b.subject_id, b.role_id, b.project_id, b.scope_type, "
        "b.scope_id, b.valid_from, b.valid_until, b.enabled, b.row_version, "
        "b.created_at, b.updated_at, r.enabled, "
        "(SELECT CAST(JSON_ARRAYAGG(p.permission_key) AS BINARY) FROM iam_role_permissions p "
        "WHERE p.role_id=r.role_id), "
        "(SELECT CAST(JSON_ARRAYAGG(d.permission_key) AS BINARY) FROM iam_role_delegable_permissions d "
        "WHERE d.role_id=r.role_id), b.scope_match_policy "
        "FROM iam_users u "
        "LEFT JOIN iam_subject_role_scope_bindings b "
        "ON b.subject_type='human_user' AND b.subject_id=u.user_id "
        "AND EXISTS(SELECT 1 FROM iam_project_users m WHERE m.user_id=u.user_id AND m.project_id=b.project_id) "
        "LEFT JOIN iam_roles r ON r.role_id=b.role_id "
        "WHERE u.user_id=? ORDER BY b.binding_id"), userId.toString(), readError);
    if (!selected)
        return DbResult<identity::AuthorizationSnapshot>::failure(selected.error());
    auto query = selected.takeValue();
    if (!query.next()) {
        if (query.lastError().isValid())
            return DbResult<identity::AuthorizationSnapshot>::failure(readError(query.lastError()));
        return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
            DbErrorCode::NotFound, QStringLiteral("授权用户不存在"),
            QStringLiteral("AUTHORIZATION_USER_NOT_FOUND")));
    }

    identity::AuthorizationSnapshot snapshot;
    do {
        const quint64 rowAuthzVersion = query.value(0).toULongLong();
        if (rowAuthzVersion == 0) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("用户授权版本无效"),
                QStringLiteral("AUTHORIZATION_VERSION_INVALID")));
        }
        if (snapshot.authzVersion == 0)
            snapshot.authzVersion = rowAuthzVersion;
        else if (snapshot.authzVersion != rowAuthzVersion) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("用户授权快照版本不一致"),
                QStringLiteral("AUTHORIZATION_SNAPSHOT_INCONSISTENT")));
        }

        if (query.value(1).isNull())
            continue;
        identity::SubjectRoleScopeBinding persistent;
        persistent.bindingId = query.value(1).toString();
        persistent.subjectType = identity::SubjectType::HumanUser;
        persistent.subjectId = query.value(2).toString();
        persistent.roleId = query.value(3).toString();
        persistent.projectId = query.value(4).toString();
        if (!identity::parseScopeType(query.value(5).toString(),
                                      &persistent.scopeType)) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("数据库包含未知授权范围类型"),
                QStringLiteral("MYSQL_AUTHORIZATION_SCOPE_UNKNOWN")));
        }
        persistent.scopeId = query.value(6).toString();
        persistent.validFromUtc = optionalUtcDateTime(query.value(7));
        persistent.validUntilUtc = optionalUtcDateTime(query.value(8));
        persistent.enabled = query.value(9).toInt() == 1;
        persistent.rowVersion = query.value(10).toULongLong();
        persistent.createdAtUtc = optionalUtcDateTime(query.value(11));
        persistent.updatedAtUtc = optionalUtcDateTime(query.value(12));
        if (!identity::parseScopeMatchPolicy(query.value(16).toString(), &persistent.scopeMatchPolicy))
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(DbErrorCode::InvalidData,
                QStringLiteral("数据库授权匹配策略无效"), QStringLiteral("AUTHORIZATION_SCOPE_POLICY_INVALID")));
        QString validation;
        if (!identity::validateSubjectRoleScopeBinding(persistent, &validation)) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData,
                QStringLiteral("数据库授权绑定校验失败：%1").arg(validation),
                QStringLiteral("MYSQL_AUTHORIZATION_BINDING_INVALID")));
        }

        identity::RoleBinding projected;
        projected.subjectId = persistent.subjectId;
        projected.roleId = persistent.roleId;
        projected.projectId = persistent.projectId;
        projected.scopeType = persistent.scopeType;
        projected.scopeId = persistent.scopeId;
        projected.scopeMatchPolicy = persistent.scopeMatchPolicy;
        projected.validFrom = persistent.validFromUtc;
        projected.validUntil = persistent.validUntilUtc;
        projected.enabled = persistent.enabled && query.value(13).toInt() == 1;

        const auto permissions = [](const QVariant &encoded, QSet<QString> &output) {
            if (encoded.isNull()) return true; // No rows for this role.
            const auto document = QJsonDocument::fromJson(encoded.toByteArray());
            if (!document.isArray()) return false;
            const auto entries = document.array();
            for (const auto &entry : entries) {
                const auto permission = entry.toString();
                if (!identity::PermissionCatalog::contains(permission)) return false;
                output.insert(permission);
            }
            return true;
        };
        if (!permissions(query.value(14), projected.permissions)
            || !permissions(query.value(15), projected.delegablePermissions)) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("数据库角色包含未知权限"),
                QStringLiteral("MYSQL_AUTHORIZATION_PERMISSION_UNKNOWN")));
        }
        if (projected.permissions.isEmpty()) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("数据库角色没有权限记录"),
                QStringLiteral("MYSQL_AUTHORIZATION_ROLE_EMPTY")));
        }
        snapshot.bindings.push_back(std::move(projected));
    } while (query.next());
    if (query.lastError().isValid())
        return DbResult<identity::AuthorizationSnapshot>::failure(readError(query.lastError()));

    return DbResult<identity::AuthorizationSnapshot>::success(std::move(snapshot));
}

DbResult<identity::AuthorizationSnapshot>
MySqlAuthorizationRepository::loadForInternalSystem(QStringView userId, QStringView projectId)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<identity::AuthorizationSnapshot>::failure(thread.error());
    if (!stableId(userId) || !stableId(projectId)) {
        return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("userId 无效"),
            QStringLiteral("AUTHORIZATION_USER_ID_INVALID")));
    }

    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT u.authz_version, b.binding_id, b.subject_id, b.role_id, b.project_id, b.scope_type, "
        "b.scope_id, b.valid_from, b.valid_until, b.enabled, b.row_version, "
        "b.created_at, b.updated_at, r.enabled, p.permission_key, p.is_delegable, b.scope_match_policy "
        "FROM iam_system_subjects u "
        "LEFT JOIN iam_subject_role_scope_bindings b "
        "ON b.subject_type='system' AND b.subject_id=u.system_id AND b.project_id=u.project_id "
        "LEFT JOIN iam_roles r ON r.role_id=b.role_id "
        "LEFT JOIN (SELECT role_id,permission_key,0 AS is_delegable FROM iam_role_permissions "
        "UNION ALL SELECT role_id,permission_key,1 AS is_delegable FROM iam_role_delegable_permissions) p ON p.role_id=r.role_id "
        "WHERE u.system_id=? AND u.project_id=? AND u.enabled=1 AND u.trust_mode='internal_rules' AND u.peer_identity='scada.rules' AND u.node_id='' AND u.channel_id='' "
        "ORDER BY b.binding_id, p.permission_key"));
    query.addBindValue(userId.toString());
    query.addBindValue(projectId.toString());
    if (!query.exec()) {
        return DbResult<identity::AuthorizationSnapshot>::failure(sqlError(
            QStringLiteral("无法读取用户授权绑定"), query.lastError(),
            QStringLiteral("MYSQL_AUTHORIZATION_READ_FAILED")));
    }
    if (!query.next()) {
        return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
            DbErrorCode::NotFound, QStringLiteral("授权用户不存在"),
            QStringLiteral("AUTHORIZATION_USER_NOT_FOUND")));
    }

    identity::AuthorizationSnapshot snapshot;
    QString currentBindingId;
    do {
        const quint64 rowAuthzVersion = query.value(0).toULongLong();
        if (rowAuthzVersion == 0) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("用户授权版本无效"),
                QStringLiteral("AUTHORIZATION_VERSION_INVALID")));
        }
        if (snapshot.authzVersion == 0)
            snapshot.authzVersion = rowAuthzVersion;
        else if (snapshot.authzVersion != rowAuthzVersion) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("用户授权快照版本不一致"),
                QStringLiteral("AUTHORIZATION_SNAPSHOT_INCONSISTENT")));
        }

        if (query.value(1).isNull())
            continue;
        const QString bindingId = query.value(1).toString();
        if (bindingId != currentBindingId) {
            identity::SubjectRoleScopeBinding persistent;
            persistent.bindingId = bindingId;
            persistent.subjectType = identity::SubjectType::System;
            persistent.subjectId = query.value(2).toString();
            persistent.roleId = query.value(3).toString();
            persistent.projectId = query.value(4).toString();
            if (!identity::parseScopeType(query.value(5).toString(),
                                          &persistent.scopeType)) {
                return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                    DbErrorCode::InvalidData, QStringLiteral("数据库包含未知授权范围类型"),
                    QStringLiteral("MYSQL_AUTHORIZATION_SCOPE_UNKNOWN")));
            }
            persistent.scopeId = query.value(6).toString();
            persistent.validFromUtc = optionalUtcDateTime(query.value(7));
            persistent.validUntilUtc = optionalUtcDateTime(query.value(8));
            persistent.enabled = query.value(9).toInt() == 1;
            persistent.rowVersion = query.value(10).toULongLong();
            persistent.createdAtUtc = optionalUtcDateTime(query.value(11));
            persistent.updatedAtUtc = optionalUtcDateTime(query.value(12));
            if (!identity::parseScopeMatchPolicy(query.value(16).toString(), &persistent.scopeMatchPolicy))
                return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(DbErrorCode::InvalidData,
                    QStringLiteral("数据库授权匹配策略无效"), QStringLiteral("AUTHORIZATION_SCOPE_POLICY_INVALID")));
            QString validation;
            if (!identity::validateSubjectRoleScopeBinding(persistent, &validation)) {
                return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                    DbErrorCode::InvalidData,
                    QStringLiteral("数据库授权绑定校验失败：%1").arg(validation),
                    QStringLiteral("MYSQL_AUTHORIZATION_BINDING_INVALID")));
            }

            identity::RoleBinding projected;
            projected.subjectId = persistent.subjectId;
            projected.roleId = persistent.roleId;
            projected.projectId = persistent.projectId;
            projected.scopeType = persistent.scopeType;
            projected.scopeId = persistent.scopeId;
            projected.scopeMatchPolicy = persistent.scopeMatchPolicy;
            projected.validFrom = persistent.validFromUtc;
            projected.validUntil = persistent.validUntilUtc;
            projected.enabled = persistent.enabled && query.value(13).toInt() == 1;
            snapshot.bindings.push_back(std::move(projected));
            currentBindingId = bindingId;
        }

        if (query.value(14).isNull()) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("数据库角色没有权限记录"),
                QStringLiteral("MYSQL_AUTHORIZATION_ROLE_EMPTY")));
        }
        const QString permission = query.value(14).toString();
        if (!identity::PermissionCatalog::contains(permission)) {
            return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
                DbErrorCode::InvalidData, QStringLiteral("数据库角色包含未知权限"),
                QStringLiteral("MYSQL_AUTHORIZATION_PERMISSION_UNKNOWN")));
        }
        if (query.value(15).toBool()) snapshot.bindings.back().delegablePermissions.insert(permission);
        else snapshot.bindings.back().permissions.insert(permission);
    } while (query.next());

    for (const auto &binding : snapshot.bindings)
        if (binding.permissions.isEmpty()) return DbResult<identity::AuthorizationSnapshot>::failure(fixedError(
            DbErrorCode::InvalidData,QStringLiteral("角色没有执行权限"),QStringLiteral("MYSQL_AUTHORIZATION_ROLE_EMPTY")));

    return DbResult<identity::AuthorizationSnapshot>::success(std::move(snapshot));
}

DbResult<QVector<identity::UserAccount>>
MySqlAuthorizationRepository::listUsersForProject(
    QStringView projectId, QStringView afterUserId, int maximumRows,
    const QDateTime &nowUtc)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread)
        return DbResult<QVector<identity::UserAccount>>::failure(thread.error());
    if (!stableId(projectId) || (!afterUserId.isEmpty() && !stableId(afterUserId))
        || maximumRows < 1 || maximumRows > 101 || !nowUtc.isValid()
        || nowUtc.timeSpec() != Qt::UTC) {
        return DbResult<QVector<identity::UserAccount>>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("用户目录参数无效"),
            QStringLiteral("AUTHORIZATION_USER_DIRECTORY_INVALID")));
    }

    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT DISTINCT u.user_id, u.username, u.username_normalized, "
        "u.display_name, u.enabled, u.password_change_required, "
        "u.authz_version, u.row_version, u.created_at, u.updated_at "
        "FROM iam_users u "
        "JOIN iam_subject_role_scope_bindings b "
        "ON b.subject_type='human_user' AND b.subject_id=u.user_id "
        "JOIN iam_roles r ON r.role_id=b.role_id "
        "WHERE b.project_id=? AND b.enabled=1 AND r.enabled=1 "
        "AND (b.valid_from IS NULL OR b.valid_from<=?) "
        "AND (b.valid_until IS NULL OR b.valid_until>?) "
        "AND u.user_id>? ORDER BY u.user_id LIMIT ?"));
    query.addBindValue(projectId.toString());
    query.addBindValue(nowUtc);
    query.addBindValue(nowUtc);
    query.addBindValue(afterUserId.isEmpty() ? QStringLiteral("")
                                         : afterUserId.toString());
    query.addBindValue(maximumRows);
    if (!query.exec()) {
        return DbResult<QVector<identity::UserAccount>>::failure(sqlError(
            QStringLiteral("无法读取工程用户目录"), query.lastError(),
            QStringLiteral("MYSQL_USER_DIRECTORY_READ_FAILED")));
    }

    QVector<identity::UserAccount> users;
    while (query.next()) {
        identity::UserAccount user;
        user.userId = query.value(0).toString();
        user.username = query.value(1).toString();
        user.normalizedUsername = query.value(2).toString();
        user.displayName = query.value(3).toString();
        user.enabled = query.value(4).toInt() == 1;
        user.passwordChangeRequired = query.value(5).toInt() == 1;
        user.authzVersion = query.value(6).toULongLong();
        user.rowVersion = query.value(7).toULongLong();
        user.createdAtUtc = optionalUtcDateTime(query.value(8));
        user.updatedAtUtc = optionalUtcDateTime(query.value(9));
        users.push_back(std::move(user));
    }
    return DbResult<QVector<identity::UserAccount>>::success(std::move(users));
}

DbResult<QVector<identity::AuthorizedProjectSummary>>
MySqlAuthorizationRepository::listProjectsForUser(
    QStringView userId, QStringView afterProjectId, int maximumRows,
    const QDateTime &nowUtc)
{
    const auto thread = m_impl->prepareConnection();
    if (!thread) {
        return DbResult<QVector<identity::AuthorizedProjectSummary>>::failure(
            thread.error());
    }
    if (!stableId(userId)
        || (!afterProjectId.isEmpty() && !stableId(afterProjectId))
        || maximumRows < 1 || maximumRows > 101 || !nowUtc.isValid()
        || nowUtc.timeSpec() != Qt::UTC) {
        return DbResult<QVector<identity::AuthorizedProjectSummary>>::failure(
            fixedError(DbErrorCode::InvalidData,
                       QStringLiteral("工程目录参数无效"),
                       QStringLiteral("AUTHORIZATION_PROJECT_DIRECTORY_INVALID")));
    }

    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT DISTINCT p.project_id, p.name, p.project_status, "
        "p.active_revision_id, p.row_version "
        "FROM projects p "
        "JOIN iam_subject_role_scope_bindings b "
        "ON b.project_id=p.project_id AND b.subject_type='human_user' "
        "JOIN iam_roles r ON r.role_id=b.role_id "
        "JOIN iam_role_permissions rp ON rp.role_id=r.role_id "
        "WHERE b.subject_id=? AND b.enabled=1 AND r.enabled=1 "
        "AND b.scope_type='project' AND b.scope_id=p.project_id "
        "AND rp.permission_key='project.read' "
        "AND (b.valid_from IS NULL OR b.valid_from<=?) "
        "AND (b.valid_until IS NULL OR b.valid_until>?) "
        "AND p.project_id>? ORDER BY p.project_id LIMIT ?"));
    query.addBindValue(userId.toString());
    query.addBindValue(nowUtc);
    query.addBindValue(nowUtc);
    query.addBindValue(afterProjectId.isEmpty() ? QStringLiteral("")
                                             : afterProjectId.toString());
    query.addBindValue(maximumRows);
    if (!query.exec()) {
        return DbResult<QVector<identity::AuthorizedProjectSummary>>::failure(
            sqlError(QStringLiteral("无法读取授权工程目录"), query.lastError(),
                     QStringLiteral("MYSQL_PROJECT_DIRECTORY_READ_FAILED")));
    }

    QVector<identity::AuthorizedProjectSummary> projects;
    while (query.next()) {
        identity::AuthorizedProjectSummary entry;
        entry.projectId = query.value(0).toString();
        entry.name = query.value(1).toString();
        entry.status = query.value(2).toString();
        entry.activeRevisionId = query.value(3).toString();
        entry.rowVersion = query.value(4).toULongLong();
        if (!stableId(entry.projectId) || entry.name.trimmed().isEmpty()
            || (entry.status != QStringLiteral("pending_activation")
                && entry.status != QStringLiteral("active")
                && entry.status != QStringLiteral("disabled"))
            || entry.rowVersion == 0) {
            return DbResult<QVector<identity::AuthorizedProjectSummary>>::failure(
                fixedError(DbErrorCode::InvalidData,
                           QStringLiteral("工程目录记录无效"),
                           QStringLiteral("MYSQL_PROJECT_DIRECTORY_RECORD_INVALID")));
        }
        projects.push_back(std::move(entry));
    }
    return DbResult<QVector<identity::AuthorizedProjectSummary>>::success(
        std::move(projects));
}

DbResult<identity::RoleDefinition>
MySqlAuthorizationRepository::findRole(QStringView roleId)
{
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT r.role_id, r.role_name, r.enabled, r.row_version, r.created_at, "
        "r.updated_at, p.permission_key FROM iam_roles r "
        "LEFT JOIN iam_role_permissions p ON p.role_id=r.role_id "
        "WHERE r.role_id=? ORDER BY p.permission_key"));
    query.addBindValue(roleId.toString());
    if (!query.exec()) {
        return DbResult<identity::RoleDefinition>::failure(sqlError(
            QStringLiteral("无法读取角色"), query.lastError(),
            QStringLiteral("MYSQL_ROLE_READ_FAILED")));
    }
    if (!query.next()) {
        return DbResult<identity::RoleDefinition>::failure(fixedError(
            DbErrorCode::NotFound, QStringLiteral("角色不存在"),
            QStringLiteral("ROLE_NOT_FOUND")));
    }

    identity::RoleDefinition role;
    role.roleId = query.value(0).toString();
    role.name = query.value(1).toString();
    role.enabled = query.value(2).toInt() == 1;
    role.rowVersion = query.value(3).toULongLong();
    role.createdAtUtc = optionalUtcDateTime(query.value(4));
    role.updatedAtUtc = optionalUtcDateTime(query.value(5));
    do {
        if (!query.value(6).isNull())
            role.permissions.insert(query.value(6).toString());
    } while (query.next());

    QSqlQuery delegable(m_impl->database);
    delegable.prepare(QStringLiteral("SELECT permission_key FROM iam_role_delegable_permissions WHERE role_id=?"));
    delegable.addBindValue(roleId.toString());
    if (!delegable.exec()) return DbResult<identity::RoleDefinition>::failure(sqlError(
        QStringLiteral("无法读取角色委派上限"),delegable.lastError(),QStringLiteral("MYSQL_ROLE_DELEGABLE_READ_FAILED")));
    while (delegable.next()) role.delegablePermissions.insert(delegable.value(0).toString());

    QString validation;
    if (!identity::validateRoleDefinition(role, &validation)) {
        return DbResult<identity::RoleDefinition>::failure(fixedError(
            DbErrorCode::InvalidData,
            QStringLiteral("数据库角色校验失败：%1").arg(validation),
            QStringLiteral("MYSQL_ROLE_RECORD_INVALID")));
    }
    return DbResult<identity::RoleDefinition>::success(std::move(role));
}

DbResult<identity::SubjectRoleScopeBinding>
MySqlAuthorizationRepository::findBinding(QStringView bindingId)
{
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral(
        "SELECT binding_id, subject_type, subject_id, role_id, project_id, "
        "scope_type, scope_id, valid_from, valid_until, enabled, row_version, "
        "created_at, updated_at, scope_match_policy FROM iam_subject_role_scope_bindings "
        "WHERE binding_id=?"));
    query.addBindValue(bindingId.toString());
    if (!query.exec()) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(sqlError(
            QStringLiteral("无法读取授权绑定"), query.lastError(),
            QStringLiteral("MYSQL_BINDING_READ_FAILED")));
    }
    if (!query.next()) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::NotFound, QStringLiteral("授权绑定不存在"),
            QStringLiteral("AUTHORIZATION_BINDING_NOT_FOUND")));
    }

    identity::SubjectRoleScopeBinding binding;
    binding.bindingId = query.value(0).toString();
    if (!identity::parseSubjectType(query.value(1).toString(), &binding.subjectType)) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("数据库包含未知主体类型"),
            QStringLiteral("MYSQL_AUTHORIZATION_SUBJECT_UNKNOWN")));
    }
    binding.subjectId = query.value(2).toString();
    binding.roleId = query.value(3).toString();
    binding.projectId = query.value(4).toString();
    if (!identity::parseScopeType(query.value(5).toString(), &binding.scopeType)) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::InvalidData, QStringLiteral("数据库包含未知授权范围类型"),
            QStringLiteral("MYSQL_AUTHORIZATION_SCOPE_UNKNOWN")));
    }
    binding.scopeId = query.value(6).toString();
    binding.validFromUtc = optionalUtcDateTime(query.value(7));
    binding.validUntilUtc = optionalUtcDateTime(query.value(8));
    binding.enabled = query.value(9).toInt() == 1;
    binding.rowVersion = query.value(10).toULongLong();
    binding.createdAtUtc = optionalUtcDateTime(query.value(11));
    binding.updatedAtUtc = optionalUtcDateTime(query.value(12));
    if (!identity::parseScopeMatchPolicy(query.value(13).toString(), &binding.scopeMatchPolicy))
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(DbErrorCode::InvalidData,
            QStringLiteral("数据库授权匹配策略无效"), QStringLiteral("AUTHORIZATION_SCOPE_POLICY_INVALID")));
    QString validation;
    if (!identity::validateSubjectRoleScopeBinding(binding, &validation)) {
        return DbResult<identity::SubjectRoleScopeBinding>::failure(fixedError(
            DbErrorCode::InvalidData,
            QStringLiteral("数据库授权绑定校验失败：%1").arg(validation),
            QStringLiteral("MYSQL_AUTHORIZATION_BINDING_INVALID")));
    }
    return DbResult<identity::SubjectRoleScopeBinding>::success(std::move(binding));
}

}  // namespace powercommscada::persistence::mysql
