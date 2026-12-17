#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/MySqlIdentityConnectionRecovery.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include "../infrastructure/MySqlScopeBindingValidation.h"
#include "powercommscada/persistence/mysql/MySqlIdentityAdministrationRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/identity/PermissionCatalog.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>
#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace {
using namespace identity;
struct Failure { DbError error; };
[[noreturn]] void fail(DbErrorCode code, const char *diagnostic)
{ throw Failure{{code, QStringLiteral("身份管理操作未完成"), QString::fromLatin1(diagnostic), false}}; }
DbError sqlError(const QSqlError &error)
{
    bool ok = false; int native = error.nativeErrorCode().toInt(&ok);
    DbErrorCode code = DbErrorCode::Internal;
    if (ok && native == 1062) code = DbErrorCode::Conflict;
    else if (ok && (native == 1205 || native == 1213)) code = DbErrorCode::Timeout;
    else if (isIdentityConnectionLost(error)) code = DbErrorCode::Unavailable;
    return {code, QStringLiteral("身份管理数据库操作失败"),
        ok ? QStringLiteral("QMYSQL:%1").arg(native) : QStringLiteral("MYSQL_IAM_QUERY_FAILED"),
        code == DbErrorCode::Timeout};
}
QSqlQuery query(QSqlDatabase &database, const QString &sql, const QVariantList &values = {})
{
    QSqlQuery result(database); result.prepare(sql);
    for (const auto &value : values) result.addBindValue(value);
    if (!result.exec()) throw Failure{sqlError(result.lastError())};
    return result;
}
QString categoryPredicate(const QString &category,QVariantList *values) {
    auto clause=[&](const identity::audit::AuditCategoryRule &rule){
        QStringList terms;
        for(auto prefix:rule.actionPrefixes){
            prefix.replace("!","!!").replace("%","!%").replace("_","!_");
            terms.push_back(QStringLiteral("action LIKE ? ESCAPE '!'"));values->push_back(prefix+'%');
        }
        for(const auto &action:rule.actions){terms.push_back(QStringLiteral("action=?"));values->push_back(action);}
        return terms.isEmpty()?QStringLiteral("0=1"):'('+terms.join(QStringLiteral(" OR "))+')';
    };
    QString selected;for(const auto &rule:identity::audit::auditCategoryRules())if(rule.id==category)selected=clause(rule);
    if(selected.isEmpty())fail(DbErrorCode::InvalidData,"IAM_AUDIT_CATEGORY_INVALID");
    if(category==u"system"){
        QStringList all;for(const auto &rule:identity::audit::auditCategoryRules())all.push_back(clause(rule));
        selected='('+selected+QStringLiteral(" OR NOT (")+all.join(QStringLiteral(" OR "))+"))";
    }
    return selected;
}
QString levelPredicate(const QString &level,QVariantList *values){
    if(!identity::audit::validOnlineAuditLevelFilter(level))fail(DbErrorCode::InvalidData,"IAM_AUDIT_LEVEL_INVALID");
    QStringList marks;
    for(const auto &action:identity::audit::auditWarningActions()){marks.push_back("?");values->push_back(action);}
    const auto warnings=QStringLiteral("action IN (")+marks.join(',')+')';
    // Same ordered rules as auditLevel(); only catalog-owned parameters enter SQL.
    const auto classified=QStringLiteral("(CASE WHEN outcome='conflict' OR (outcome='failed' AND action<>'task.queue.rejected') THEN 'error' WHEN outcome='denied' OR ")
        +warnings+QStringLiteral(" THEN 'warning' ELSE 'info' END)");
    if (level==u"abnormal") return '('+classified+QStringLiteral("<>'info' OR (action='forward.connection.observed' AND "
        "JSON_UNQUOTE(JSON_EXTRACT(detail_json,'$.phase'))='disconnected'))");
    values->push_back(level);
    return classified+QStringLiteral("=?");
}
QDateTime utc(const QVariant &value)
{ if (value.isNull()) return {}; auto time = value.toDateTime(); time.setTimeZone(QTimeZone::UTC); return time; }
QVariant timeValue(const QDateTime &value)
{ return value.isValid() ? QVariant(value) : QVariant(QMetaType::fromType<QDateTime>()); }
QVariant version(quint64 value) { return QVariant::fromValue(value); }
QVariant nonNullText(const QString &value)
{ return value.isNull() ? QVariant(QStringLiteral("")) : QVariant(value); }
QDateTime currentTime(const AdministrationContext &context)
{ return std::max(context.nowUtc,QDateTime::currentDateTimeUtc()); }
QJsonArray permissionArray(const QSet<QString> &permissions)
{
    QStringList sorted = permissions.values(); std::sort(sorted.begin(),sorted.end()); QJsonArray result;
    for (const auto &key : sorted) if (PermissionCatalog::contains(key)) result.append(key);
    return result;
}
QJsonObject safeSystemProjection(const SystemSubject &system)
{
    QJsonObject result{{QStringLiteral("currentDisplayName"),system.displayName},{QStringLiteral("enabled"),system.enabled},
        {QStringLiteral("trustMode"),system.trustMode},{QStringLiteral("changesDigest"),QString::fromLatin1(QCryptographicHash::hash(system.peerIdentity.toUtf8(),QCryptographicHash::Sha256).toHex())}};
    if (!system.nodeId.isEmpty()) result.insert(QStringLiteral("nodeId"),system.nodeId);
    if (!system.channelId.isEmpty()) result.insert(QStringLiteral("channelId"),system.channelId);
    return result;
}
bool safeName(const QString &value)
{
    if (value.size()>256) return false;
    for (const auto c : value) if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format || c.category() == QChar::Other_Surrogate) return false;
    return true;
}
void requireChanged(const QSqlQuery &result)
{ if (result.numRowsAffected() != 1) fail(DbErrorCode::Conflict, "IAM_ROW_VERSION_CONFLICT"); }
UserAccount userRow(const QSqlQuery &row)
{
    UserAccount user{row.value(0).toString(), row.value(1).toString(), row.value(2).toString(),
        row.value(3).toString(), row.value(4).toBool(), row.value(5).toBool(),
        row.value(6).toULongLong(), row.value(7).toULongLong(), utc(row.value(8)), utc(row.value(9))};
    if (!validateUserAccount(user)) fail(DbErrorCode::InvalidData, "IAM_USER_RECORD_INVALID");
    return user;
}
const QString userColumns = QStringLiteral("u.user_id,u.username,u.username_normalized,u.display_name,u.enabled,u.password_change_required,u.authz_version,u.row_version,u.created_at,u.updated_at");
const QString bindingColumns = QStringLiteral("binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,valid_from,valid_until,enabled,row_version,created_at,updated_at,scope_match_policy");
SubjectRoleScopeBinding bindingRow(const QSqlQuery &row)
{
    SubjectRoleScopeBinding binding; binding.bindingId = row.value(0).toString();
    if (!parseSubjectType(row.value(1).toString(), &binding.subjectType)
        || !parseScopeType(row.value(5).toString(), &binding.scopeType))
        fail(DbErrorCode::InvalidData, "IAM_BINDING_RECORD_INVALID");
    binding.subjectId = row.value(2).toString(); binding.roleId = row.value(3).toString();
    binding.projectId = row.value(4).toString(); binding.scopeId = row.value(6).toString();
    binding.validFromUtc = utc(row.value(7)); binding.validUntilUtc = utc(row.value(8));
    binding.enabled = row.value(9).toBool(); binding.rowVersion = row.value(10).toULongLong();
    binding.createdAtUtc = utc(row.value(11)); binding.updatedAtUtc = utc(row.value(12));
    if (!parseScopeMatchPolicy(row.value(13).toString(), &binding.scopeMatchPolicy)) fail(DbErrorCode::InvalidData,"IAM_SCOPE_POLICY_INVALID");
    if (!validateSubjectRoleScopeBinding(binding)) fail(DbErrorCode::InvalidData, "IAM_BINDING_RECORD_INVALID");
    return binding;
}
const QString systemColumns = QStringLiteral("system_id,project_id,display_name,node_id,channel_id,peer_identity,trust_mode,enabled,authz_version,row_version,created_at,updated_at");
SystemSubject systemRow(const QSqlQuery &row)
{
    SystemSubject result{row.value(0).toString(), row.value(1).toString(), row.value(2).toString(),
        row.value(3).toString(), row.value(4).toString(), row.value(5).toString(), row.value(6).toString(),
        row.value(7).toBool(), row.value(8).toULongLong(), row.value(9).toULongLong(), utc(row.value(10)), utc(row.value(11))};
    if (!validateSystemSubject(result)) fail(DbErrorCode::InvalidData, "IAM_SYSTEM_RECORD_INVALID");
    return result;
}
QString readPermission(AdministrationOperation operation, bool exportAudit, bool instanceAudit = false)
{
    if (operation == AdministrationOperation::ListUsers) return QStringLiteral("iam.user.read");
    if (operation == AdministrationOperation::ListCapabilities) return {};
    if (operation == AdministrationOperation::ListMemberCandidate) return QStringLiteral("iam.member.manage");
    if (operation == AdministrationOperation::ListSessions) return QStringLiteral("iam.session.read");
    if (operation == AdministrationOperation::GetEffectiveAccess) return QStringLiteral("iam.user.read");
    if (operation == AdministrationOperation::ListAudit || operation == AdministrationOperation::PrepareArchivedAudit || operation == AdministrationOperation::CompleteArchivedAudit) {
        if(instanceAudit)return exportAudit ? QStringLiteral("audit.instance.export") : QStringLiteral("audit.instance.read");
        return exportAudit ? QStringLiteral("audit.export") : QStringLiteral("audit.read");
    }
    if (operation == AdministrationOperation::ListSystems) return QStringLiteral("iam.system.read");
    return QStringLiteral("iam.role.read");
}
QString mutationPermission(AdministrationOperation operation)
{
    if (operation == AdministrationOperation::CreateUser || operation == AdministrationOperation::UpdateUser) return QStringLiteral("iam.user.manage");
    if (operation == AdministrationOperation::CreateSystem || operation == AdministrationOperation::UpdateSystem) return QStringLiteral("iam.system.manage");
    if (operation == AdministrationOperation::ResetPassword) return QStringLiteral("iam.user.reset_password");
    if (operation == AdministrationOperation::RevokeSession) return QStringLiteral("iam.session.revoke");
    if (operation == AdministrationOperation::AddProjectMember || operation == AdministrationOperation::RemoveProjectMember) return QStringLiteral("iam.member.manage");
    return QStringLiteral("iam.role.manage");
}
}

class MySqlIdentityAdministrationRepository::Impl {
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl() { database.close(); database = {}; removeMySqlDatabase(connectionName); }
    DbResult<void> prepareConnection() {
        const auto access = owner.verifyAccess(QStringLiteral("mysql-identity-administration"));
        return access ? recovery.prepare(database) : access;
    }
    void begin() {
        const auto access = prepareConnection();
        if (!access) throw Failure{access.error()};
        if (!database.transaction()) throw Failure{sqlError(database.lastError())};
        transactionActive = true;
        previousDetails = {};
    }
    void rollback() {
        if (transactionActive && !database.rollback())
            database.close();
        transactionActive = false;
    }
    void commit() {
        if (!database.commit()) {
            auto error = sqlError(database.lastError());
            if (error.code == DbErrorCode::Unavailable) error.code = DbErrorCode::CommitResultUnknown;
            throw Failure{error};
        }
        transactionActive = false;
    }
    void guard(const AdministrationContext &context, bool mutation = false) {
        if (context.actorUserId.isEmpty() || context.sessionId.isEmpty() || !context.actorAuthzVersion
            || !context.nowUtc.isValid() || context.nowUtc.timeSpec() != Qt::UTC)
            fail(DbErrorCode::InvalidData, "IAM_CONTEXT_INVALID");
        if (mutation) {
            auto project = query(database, QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"), {context.projectId});
            if (!project.next()) fail(DbErrorCode::NotFound, "IAM_PROJECT_NOT_FOUND");
        }
        auto actor = query(database, QStringLiteral("SELECT enabled,authz_version FROM iam_users WHERE user_id=? FOR UPDATE"), {context.actorUserId});
        if (!actor.next() || !actor.value(0).toBool() || actor.value(1).toULongLong() != context.actorAuthzVersion)
            fail(DbErrorCode::PermissionDenied, "IAM_AUTHORIZATION_CHANGED");
        auto session = query(database, QStringLiteral("SELECT user_id,authz_version_at_issue,revoked_at,idle_expires_at,absolute_expires_at FROM iam_sessions WHERE session_id=? FOR UPDATE"), {context.sessionId});
        if (!session.next() || session.value(0).toString() != context.actorUserId
            || session.value(1).toULongLong() != context.actorAuthzVersion || !session.value(2).isNull()
            || utc(session.value(3)) <= currentTime(context) || utc(session.value(4)) <= currentTime(context))
            fail(DbErrorCode::PermissionDenied, "IAM_SESSION_CHANGED");
        if (mutation) {
            auto head = MySqlEquipmentScopeRepository::lockHeadInTransaction(database,context.projectId);
            if (!head) throw Failure{head.error()};
        }
    }
    void requirePermission(const AdministrationContext &context, const QString &permission, bool readOnly = false) {
        ResourceContext resource; resource.projectId = context.projectId;
        const auto checkedAt = currentTime(context); AuthorizationEvaluator evaluator;
        const bool engineering = evaluator.allows(context.actorUserId,context.actorBindings,
            u"workspace.engineering.enter",resource,checkedAt);
        const bool auditWithDiagnostics = (readOnly || permission == u"audit.read" || permission == u"audit.export")
            && evaluator.allows(context.actorUserId,context.actorBindings,
                u"workspace.diagnostics.enter",resource,checkedAt);
        if (!engineering && !auditWithDiagnostics)
            fail(DbErrorCode::PermissionDenied,"IAM_WORKSPACE_ENTRY_REQUIRED");
        if (!permission.isEmpty() && !AuthorizationEvaluator{}.allows(context.actorUserId, context.actorBindings, permission, resource, currentTime(context)))
            fail(DbErrorCode::PermissionDenied, "IAM_PERMISSION_DENIED");
    }
    bool member(const QString &projectId, const QString &userId) {
        auto result = query(database, QStringLiteral("SELECT user_id FROM iam_project_users WHERE project_id=? AND user_id=?"), {projectId,userId});
        return result.next();
    }
    RoleDefinition role(const QString &projectId, const QString &roleId, bool lock = false) {
        auto ownership = query(database, QStringLiteral("SELECT role_id FROM iam_project_roles WHERE project_id=? AND role_id=? UNION SELECT role_id FROM iam_subject_role_scope_bindings WHERE project_id=? AND role_id=? LIMIT 1"), {projectId,roleId,projectId,roleId});
        if (!ownership.next()) fail(DbErrorCode::NotFound, "IAM_ROLE_NOT_FOUND");
        auto row = query(database, QStringLiteral("SELECT role_id,role_name,enabled,row_version,created_at,updated_at FROM iam_roles WHERE role_id=?") + (lock ? QStringLiteral(" FOR UPDATE") : QString{}), {roleId});
        if (!row.next()) fail(DbErrorCode::NotFound, "IAM_ROLE_NOT_FOUND");
        RoleDefinition result; result.roleId = row.value(0).toString(); result.name = row.value(1).toString();
        result.enabled = row.value(2).toBool(); result.rowVersion = row.value(3).toULongLong();
        result.createdAtUtc = utc(row.value(4)); result.updatedAtUtc = utc(row.value(5));
        auto permissions = query(database, QStringLiteral("SELECT permission_key FROM iam_role_permissions WHERE role_id=? ORDER BY permission_key")
            + (lock ? QStringLiteral(" FOR UPDATE") : QString{}), {roleId});
        while (permissions.next()) result.permissions.insert(permissions.value(0).toString());
        auto delegated = query(database,QStringLiteral("SELECT permission_key FROM iam_role_delegable_permissions WHERE role_id=?")
            + (lock ? QStringLiteral(" FOR UPDATE") : QString{}),{roleId});
        while (delegated.next()) result.delegablePermissions.insert(delegated.value(0).toString());
        if (!validateRoleDefinition(result)) fail(DbErrorCode::InvalidData, "IAM_ROLE_RECORD_INVALID");
        return result;
    }
    void audit(const AdministrationContext &context, const AdministrationRequest &request, QStringView outcome) {
        QString subjectId = context.projectId; QString subjectType = QStringLiteral("project"); QJsonObject details = previousDetails;
        if(request.operation==AdministrationOperation::ListAudit){
            details.insert(QStringLiteral("auditScope"),request.auditScope);
            if(!request.auditCategory.isEmpty())details.insert(QStringLiteral("logCategory"),request.auditCategory);
            // A shortcut spans multiple severities; the immutable audit's logLevel is a single severity.
            if(identity::audit::validAuditLevel(request.auditLevel))
                details.insert(QStringLiteral("logLevel"),request.auditLevel);
        }
        if (request.operation >= AdministrationOperation::CreateUser)
            details.insert(QStringLiteral("expectedRowVersion"),QString::number(request.expectedRowVersion));
        switch (request.operation) {
        case AdministrationOperation::PrepareArchivedAudit:
        case AdministrationOperation::CompleteArchivedAudit:
            subjectId=request.receiptAuditId;subjectType=QStringLiteral("audit");details={{"auditScope",request.auditScope}};
            if(request.archivedEvidence&&outcome==u"success"){
                details.insert("retiredSequence",QString::number(request.archivedEvidence->original.sequence));
                details.insert("retiredPayloadSha256",QString::fromLatin1(request.archivedEvidence->original.record.payloadSha256));
            }
            break;
        case AdministrationOperation::CreateUser: case AdministrationOperation::UpdateUser:
            subjectId = request.user.userId; subjectType = QStringLiteral("human_user"); details.insert(QStringLiteral("enabled"), request.user.enabled);
            if (safeName(request.user.displayName)) details.insert(QStringLiteral("currentDisplayName"),request.user.displayName);
            break;
        case AdministrationOperation::CreateRole: case AdministrationOperation::UpdateRole:
            subjectId = request.role.roleId; subjectType = QStringLiteral("role");
            details.insert(QStringLiteral("permissions"),permissionArray(request.role.permissions));
            details.insert(QStringLiteral("delegablePermissions"),permissionArray(request.role.delegablePermissions));
            if (safeName(request.role.name)) details.insert(QStringLiteral("currentRoleName"),request.role.name);
            details.insert(QStringLiteral("enabled"),request.role.enabled); break;
        case AdministrationOperation::CreateBinding: case AdministrationOperation::UpdateBinding:
            subjectId = request.binding.bindingId; subjectType = QStringLiteral("binding");
            details.insert(QStringLiteral("scopeType"), scopeTypeName(request.binding.scopeType));
            if (!scopeMatchPolicyName(request.binding.scopeMatchPolicy).isEmpty())
                details.insert(QStringLiteral("scopeMatchPolicy"), scopeMatchPolicyName(request.binding.scopeMatchPolicy));
            if (validateSubjectRoleScopeBinding(request.binding)) {
                details.insert(QStringLiteral("scopeId"), request.binding.scopeId);
                details.insert(QStringLiteral("subjectId"),request.binding.subjectId);
                details.insert(QStringLiteral("subjectType"),subjectTypeName(request.binding.subjectType));
                details.insert(QStringLiteral("roleId"),request.binding.roleId);
                details.insert(QStringLiteral("validFrom"),request.binding.validFromUtc.isValid() ? request.binding.validFromUtc.toString(Qt::ISODateWithMs) : QString{});
                details.insert(QStringLiteral("validUntil"),request.binding.validUntilUtc.isValid() ? request.binding.validUntilUtc.toString(Qt::ISODateWithMs) : QString{});
                details.insert(QStringLiteral("enabled"),request.binding.enabled);
            }
            break;
        case AdministrationOperation::CreateSystem: case AdministrationOperation::UpdateSystem:
            subjectId = request.system.systemId; subjectType = QStringLiteral("system");
            details.insert(QStringLiteral("enabled"),request.operation == AdministrationOperation::CreateSystem ? false : request.system.enabled);
            if (request.system.trustMode == u"unverified" || request.system.trustMode == u"certificate_fingerprint" || request.system.trustMode == u"internal_rules")
                details.insert(QStringLiteral("trustMode"), request.system.trustMode);
            if (validateSystemSubject(request.system)) {
                auto effective = request.system;
                if (request.operation == AdministrationOperation::CreateSystem) effective.enabled = false;
                details.insert(QStringLiteral("afterDigest"),QString::fromLatin1(identity::audit::AuditWriter::safeProjectionDigest(safeSystemProjection(effective))));
                details.insert(QStringLiteral("currentDisplayName"),request.system.displayName);
            }
            break;
        case AdministrationOperation::ResetPassword:
            subjectId = request.targetUserId; subjectType = QStringLiteral("human_user");
            details.insert(QStringLiteral("passwordChangeRequired"),false); break;
        case AdministrationOperation::AddProjectMember: case AdministrationOperation::RemoveProjectMember:
        case AdministrationOperation::ListSessions: case AdministrationOperation::GetEffectiveAccess:
            subjectId = request.targetUserId; subjectType = QStringLiteral("human_user"); break;
        case AdministrationOperation::RevokeSession:
            subjectId = request.sessionId; subjectType = QStringLiteral("session"); details.insert(QStringLiteral("targetUserId"),request.targetUserId); break;
        default: details.insert(QStringLiteral("export"), request.exportAudit); break;
        }
        // Invalid/rejected payloads are never copied into the immutable audit stream.
        static const QRegularExpression identifier(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
        if (!identifier.match(subjectId).hasMatch()) { subjectId = context.projectId; subjectType = QStringLiteral("project"); details = {}; }
        identity::audit::AuditEvent event{(request.operation==AdministrationOperation::PrepareArchivedAudit||request.operation==AdministrationOperation::CompleteArchivedAudit)&&request.auditScope==u"instance"?QString{}:context.projectId,context.actorUserId,
            request.exportAudit && request.operation == AdministrationOperation::ListAudit ? QStringLiteral("audit.export") : administrationActionName(request.operation),
            subjectType,subjectId,outcome.toString(),currentTime(context),details,QStringLiteral("identity"),context.auditContext};
        auto appended = appendAuditWithinTransaction(database,std::move(event));
        if (!appended) throw Failure{appended.error()};
    }
    void bumpSubject(SubjectType type, const QString &subjectId, const QDateTime &now) {
        if (type == SubjectType::HumanUser) {
            query(database, QStringLiteral("UPDATE iam_users SET authz_version=authz_version+1,row_version=row_version+1,updated_at=? WHERE user_id=?"), {now,subjectId});
            query(database, QStringLiteral("UPDATE iam_sessions SET revoked_at=?,revoke_reason='identity_administration',row_version=row_version+1 WHERE user_id=? AND revoked_at IS NULL"), {now,subjectId});
        } else query(database, QStringLiteral("UPDATE iam_system_subjects SET authz_version=authz_version+1,row_version=row_version+1,updated_at=? WHERE system_id=?"), {now,subjectId});
    }
    void requireAdministrator(const AdministrationContext &context) {
        const auto checkedAt = currentTime(context);
        QStringList keys = minimumIdentityAdministratorPermissions().values(); std::sort(keys.begin(),keys.end());
        QVariantList values; for (const auto &key : keys) values << key; for (const auto &key : keys) values << key;
        values << context.projectId << context.projectId << checkedAt << checkedAt;
        auto result = query(database,QStringLiteral("SELECT b.binding_id FROM iam_subject_role_scope_bindings b JOIN iam_users u ON b.subject_type='human_user' AND u.user_id=b.subject_id JOIN iam_project_users m ON m.user_id=u.user_id AND m.project_id=b.project_id JOIN iam_roles r ON r.role_id=b.role_id JOIN iam_role_permissions p ON p.role_id=r.role_id AND p.permission_key IN (?,?,?,?,?) JOIN iam_role_delegable_permissions d ON d.role_id=r.role_id AND d.permission_key IN (?,?,?,?,?) WHERE b.project_id=? AND b.scope_type='project' AND b.scope_id=? AND u.enabled=1 AND b.enabled=1 AND r.enabled=1 AND (b.valid_from IS NULL OR b.valid_from<=?) AND (b.valid_until IS NULL OR b.valid_until>?) GROUP BY b.binding_id HAVING COUNT(DISTINCT p.permission_key)=5 AND COUNT(DISTINCT d.permission_key)=5 LIMIT 1"),values);
        if (!result.next()) fail(DbErrorCode::PermissionDenied,"IAM_LAST_ADMINISTRATOR_PROTECTED");
    }
    UserAccount targetUser(const AdministrationContext &context, const QString &userId, bool mustBeMember = true) {
        if (mustBeMember && !member(context.projectId,userId)) fail(DbErrorCode::NotFound,"IAM_USER_NOT_FOUND");
        auto row = query(database,QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.user_id=? FOR UPDATE"),{userId});
        if (!row.next()) fail(DbErrorCode::NotFound,"IAM_USER_NOT_FOUND"); return userRow(row);
    }
    QStringList affectedProjects(const QString &userId) {
        QSet<QString> ids;
        auto members = query(database,QStringLiteral("SELECT project_id FROM iam_project_users WHERE user_id=? FOR UPDATE"),{userId});
        while (members.next()) ids.insert(members.value(0).toString());
        auto sorted = ids.values(); std::sort(sorted.begin(),sorted.end()); return sorted;
    }
    QStringList authorizeGlobalAccount(const AdministrationContext &context, const QString &userId, const QString &permission, bool readOnly = false) {
        auto projects = affectedProjects(userId);
        if (!projects.contains(context.projectId)) fail(DbErrorCode::NotFound,"IAM_USER_NOT_FOUND");
        for (const auto &projectId : projects) {
            auto row = query(database,QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"),{projectId});
            if (!row.next()) fail(DbErrorCode::NotFound,"IAM_PROJECT_NOT_FOUND");
            auto scope = context; scope.projectId = projectId; requirePermission(scope,permission,readOnly);
        }
        return projects;
    }
    void preventSelfGrant(const AdministrationContext &context,const SubjectRoleScopeBinding &target,const QSet<QString> &permissions) {
        auto fresh = context; fresh.nowUtc = currentTime(context);
        if (!canAssignExecutionPermissions(fresh,permissions,target)) fail(DbErrorCode::PermissionDenied,"IAM_SELF_ESCALATION_REJECTED");
    }
    MySqlIdentityConnectionRecovery recovery;
    bool transactionActive = false;
    ThreadBoundResource owner; QString connectionName; QSqlDatabase database; QJsonObject previousDetails;
};

MySqlIdentityAdministrationRepository::MySqlIdentityAdministrationRepository(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlIdentityAdministrationRepository::~MySqlIdentityAdministrationRepository() = default;

DbResult<void> MySqlIdentityAdministrationRepository::enableConnectionRecovery(
    std::function<std::optional<QString>()> resolvePassword)
{
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-identity-administration"));
    return access ? m_impl->recovery.enable(m_impl->database, std::move(resolvePassword)) : access;
}


DbResult<std::unique_ptr<MySqlIdentityAdministrationRepository>> MySqlIdentityAdministrationRepository::connect(const MySqlProbeConfig &config, QStringView password)
{
    if (!MySqlConnectionProbe::isDriverAvailable()) return DbResult<std::unique_ptr<MySqlIdentityAdministrationRepository>>::failure({DbErrorCode::Unavailable,QStringLiteral("Qt QMYSQL 驱动不可用"),QStringLiteral("QMYSQL_DRIVER_MISSING"),false});
    auto impl = std::make_unique<Impl>(QStringLiteral("powercommscada-iam-administration-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    impl->database = registerMySqlDatabase(impl->connectionName); impl->database.setHostName(config.host);
    impl->database.setPort(config.port); impl->database.setDatabaseName(config.databaseName); impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString())) return DbResult<std::unique_ptr<MySqlIdentityAdministrationRepository>>::failure(sqlError(impl->database.lastError()));
    try { query(impl->database, QStringLiteral("SET time_zone='+00:00'")); }
    catch (const Failure &error) { return DbResult<std::unique_ptr<MySqlIdentityAdministrationRepository>>::failure(error.error); }
    return DbResult<std::unique_ptr<MySqlIdentityAdministrationRepository>>::success(std::unique_ptr<MySqlIdentityAdministrationRepository>(new MySqlIdentityAdministrationRepository(std::move(impl))));
}

DbResult<AdministrationResult> MySqlIdentityAdministrationRepository::read(const AdministrationContext &originalContext, const AdministrationRequest &request)
{
    AdministrationContext context = originalContext;
    const bool archiveRead=request.operation==AdministrationOperation::PrepareArchivedAudit||request.operation==AdministrationOperation::CompleteArchivedAudit;
    try {
        if ((request.auditScope!=u"project"&&request.auditScope!=u"instance")
            ||(request.auditScope==u"instance"&&request.operation!=AdministrationOperation::ListAudit&&!archiveRead))
            fail(DbErrorCode::InvalidData,"IAM_AUDIT_SCOPE_INVALID");
        m_impl->begin(); m_impl->guard(context); m_impl->requirePermission(context, readPermission(request.operation,request.exportAudit,request.auditScope==u"instance"),request.operation != AdministrationOperation::ListMemberCandidate);
        context.nowUtc = currentTime(context);
        if (request.operation == AdministrationOperation::ListAudit && request.exportAudit)
            m_impl->requirePermission(context,readPermission(AdministrationOperation::ListAudit,false,request.auditScope==u"instance"),true);
        auto &db = m_impl->database; AdministrationResult result; result.outcome = AdministrationOutcome::Success;
        switch (request.operation) {
        case AdministrationOperation::ListUsers: {
            QString sql = QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.user_id>? AND EXISTS(SELECT 1 FROM iam_project_users m WHERE m.project_id=? AND m.user_id=u.user_id)");
            QVariantList values{nonNullText(request.after),context.projectId};
            if (!request.search.isEmpty()) { sql += QStringLiteral(" AND (LOCATE(?,u.username_normalized)>0 OR LOCATE(?,u.display_name)>0)"); values << normalizeUsername(request.search) << request.search.trimmed(); }
            if (request.userStatus == u"enabled") sql += QStringLiteral(" AND u.enabled=1");
            else if (request.userStatus == u"disabled") sql += QStringLiteral(" AND u.enabled=0");
            else if (request.userStatus == u"unassigned") {
                sql += QStringLiteral(" AND NOT EXISTS(SELECT 1 FROM iam_subject_role_scope_bindings b JOIN iam_roles r ON r.role_id=b.role_id WHERE b.project_id=? AND b.subject_type='human_user' AND b.subject_id=u.user_id AND b.enabled=1 AND r.enabled=1 AND (b.valid_from IS NULL OR b.valid_from<=?) AND (b.valid_until IS NULL OR b.valid_until>?))");
                values << context.projectId << context.nowUtc << context.nowUtc;
            }
            sql += QStringLiteral(" ORDER BY u.user_id LIMIT ?"); values << request.limit+1;
            auto rows = query(db,sql,values);
            while (rows.next()) result.users.push_back(userRow(rows));
            if (result.users.size() > request.limit) { result.users.resize(request.limit); result.nextAfter = result.users.constLast().userId; } break;
        }
        case AdministrationOperation::ListRoles: {
            auto rows = query(db, QStringLiteral("SELECT r.role_id FROM iam_roles r WHERE r.role_id>? AND (EXISTS(SELECT 1 FROM iam_project_roles m WHERE m.project_id=? AND m.role_id=r.role_id) OR EXISTS(SELECT 1 FROM iam_subject_role_scope_bindings b WHERE b.project_id=? AND b.role_id=r.role_id)) ORDER BY r.role_id LIMIT ?"), {nonNullText(request.after),context.projectId,context.projectId,request.limit+1});
            QStringList ids; while(rows.next()) ids.push_back(rows.value(0).toString());
            for (const QString &id : ids) result.roles.push_back(m_impl->role(context.projectId,id));
            if (result.roles.size() > request.limit) { result.roles.resize(request.limit); result.nextAfter = result.roles.constLast().roleId; } break;
        }
        case AdministrationOperation::ListBindings: {
            QString sql = QStringLiteral("SELECT ")+bindingColumns+QStringLiteral(" FROM iam_subject_role_scope_bindings WHERE project_id=? AND binding_id>?");
            QVariantList values{context.projectId,nonNullText(request.after)};
            if (!request.targetUserId.isEmpty()) { sql += QStringLiteral(" AND subject_type='human_user' AND subject_id=?"); values << request.targetUserId; }
            sql += QStringLiteral(" ORDER BY binding_id LIMIT ?"); values << request.limit+1;
            auto rows = query(db,sql,values);
            while(rows.next()) result.bindings.push_back(bindingRow(rows));
            if (result.bindings.size() > request.limit) { result.bindings.resize(request.limit); result.nextAfter = result.bindings.constLast().bindingId; } break;
        }
        case AdministrationOperation::ListSystems: {
            auto rows = query(db, QStringLiteral("SELECT ")+systemColumns+QStringLiteral(" FROM iam_system_subjects WHERE project_id=? AND system_id>? ORDER BY system_id LIMIT ?"), {context.projectId,nonNullText(request.after),request.limit+1});
            while(rows.next()) result.systems.push_back(systemRow(rows));
            if (result.systems.size() > request.limit) { result.systems.resize(request.limit); result.nextAfter = result.systems.constLast().systemId; } break;
        }
        case AdministrationOperation::ListPermissions:
            result.permissions = PermissionCatalog::knownPermissions().values(); std::sort(result.permissions.begin(),result.permissions.end()); break;
        case AdministrationOperation::ListCapabilities: break;
        case AdministrationOperation::ListMemberCandidate: {
            auto rows = query(db,QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.username_normalized=?"),{normalizeUsername(request.lookupUsername)});
            if (rows.next()) result.users.push_back(userRow(rows));
            m_impl->audit(context,request,u"success"); break;
        }
        case AdministrationOperation::ListSessions: {
            m_impl->targetUser(context,request.targetUserId);
            const auto projects = m_impl->authorizeGlobalAccount(context,request.targetUserId,QStringLiteral("iam.session.read"),true);
            auto rows = query(db,QStringLiteral("SELECT session_id,user_id,created_at,last_activity_at,idle_expires_at,absolute_expires_at,revoked_at,row_version FROM iam_sessions WHERE user_id=? AND session_id>? ORDER BY session_id LIMIT ? FOR UPDATE"),{request.targetUserId,nonNullText(request.after),request.limit+1});
            while(rows.next()) result.sessions.push_back({rows.value(0).toString(),rows.value(1).toString(),utc(rows.value(2)),utc(rows.value(3)),utc(rows.value(4)),utc(rows.value(5)),utc(rows.value(6)),rows.value(7).toULongLong(),rows.value(0).toString() == context.sessionId});
            if (result.sessions.size()>request.limit) { result.sessions.resize(request.limit); result.nextAfter = result.sessions.constLast().sessionId; }
            for (const auto &projectId : projects) {
                auto scope = context; scope.projectId = projectId; m_impl->audit(scope,request,u"success");
            }
            break;
        }
        case AdministrationOperation::GetEffectiveAccess: {
            m_impl->requirePermission(context,QStringLiteral("iam.role.read"),true);
            const auto user = m_impl->targetUser(context,request.targetUserId);
            auto rows = query(db,QStringLiteral("SELECT ")+bindingColumns+QStringLiteral(" FROM iam_subject_role_scope_bindings WHERE project_id=? AND subject_type='human_user' AND subject_id=? AND binding_id>? ORDER BY binding_id LIMIT ? FOR UPDATE"),{context.projectId,request.targetUserId,nonNullText(request.after),request.limit+1});
            QVector<SubjectRoleScopeBinding> bindings; while(rows.next()) bindings.push_back(bindingRow(rows));
            for (const auto &binding : bindings) {
                auto role = m_impl->role(context.projectId,binding.roleId,true); QString state = QStringLiteral("effective");
                if (!user.enabled || !binding.enabled || !role.enabled) state = QStringLiteral("disabled");
                else if (binding.validFromUtc.isValid() && context.nowUtc < binding.validFromUtc) state = QStringLiteral("not_yet_valid");
                else if (binding.validUntilUtc.isValid() && context.nowUtc >= binding.validUntilUtc) state = QStringLiteral("expired");
                result.effectiveAccess.push_back({binding,role,state});
            }
            if (result.effectiveAccess.size()>request.limit) { result.effectiveAccess.resize(request.limit); result.nextAfter = result.effectiveAccess.constLast().binding.bindingId; } break;
        }
        case AdministrationOperation::PrepareArchivedAudit:
        case AdministrationOperation::CompleteArchivedAudit:
        case AdministrationOperation::ListAudit: {
            bool cursorOk = request.after.isEmpty(); quint64 cursor = 0;
            if (!request.after.isEmpty()) cursor = request.after.toULongLong(&cursorOk);
            if (!cursorOk || (!request.after.isEmpty() && QString::number(cursor) != request.after)
                || (!request.after.isEmpty() && request.throughAuditId.isEmpty()))
                fail(DbErrorCode::InvalidData,"IAM_AUDIT_CURSOR_INVALID");
            const bool instance = request.auditScope==u"instance";
            const auto scopeSql=instance ? QStringLiteral("project_id IS NULL")
                : archiveRead?QStringLiteral("project_id=?"):QStringLiteral("(project_id=? OR (project_id IS NULL AND actor_id='anonymous' AND module_id='identity'))");
            const QVariantList scopeValues=instance ? QVariantList{} : QVariantList{context.projectId};
            // MAX over the project/anonymous disjunction can scan the entire
            // journal before the first page. Stop at the newest permitted row.
            auto highWater = query(db,QStringLiteral("SELECT audit_sequence FROM iam_administration_audit ")
                + (instance || archiveRead ? QString{} : QStringLiteral("FORCE INDEX (PRIMARY) "))
                + QStringLiteral("WHERE ") + scopeSql + QStringLiteral(" ORDER BY audit_sequence DESC LIMIT 1"),scopeValues);
            quint64 through = highWater.next() ? highWater.value(0).toULongLong() : 0;
            if (!request.throughAuditId.isEmpty()) {
                bool throughOk = false; const quint64 requested = request.throughAuditId.toULongLong(&throughOk);
                if (!throughOk || QString::number(requested) != request.throughAuditId || requested > through)
                    fail(DbErrorCode::InvalidData,"IAM_AUDIT_WATERMARK_INVALID");
                through = requested;
            }
            if (cursor > through) fail(DbErrorCode::InvalidData,"IAM_AUDIT_CURSOR_INVALID");
            result.throughAuditId = QString::number(through);
            QString sql = QStringLiteral("SELECT audit_sequence,project_id,actor_id,action,subject_type,subject_id,outcome,occurred_at,detail_json,module_id,request_id,session_id,source_id,reason_code,task_id,command_id,config_revision,authz_version,payload_sha256,audit_id FROM iam_administration_audit WHERE ")+scopeSql+QStringLiteral(" AND audit_sequence<=?");
            QVariantList values=scopeValues;values.push_back(version(through));
            if(archiveRead){
                bool ok=false;const auto sequence=request.receiptAuditId.toULongLong(&ok);
                if(!ok||!sequence||QString::number(sequence)!=request.receiptAuditId)fail(DbErrorCode::InvalidData,"IAM_AUDIT_RECEIPT_INVALID");
                sql+=QStringLiteral(" AND audit_sequence=? AND action='audit.retention.record' AND module_id='audit.retention'");values.push_back(version(sequence));
            }
            if (!request.after.isEmpty()) {
                sql += request.auditDescending ? QStringLiteral(" AND audit_sequence<?") : QStringLiteral(" AND audit_sequence>?");
                values.push_back(version(cursor));
            }
            if (request.fromUtc.isValid()) { sql += QStringLiteral(" AND occurred_at>=?"); values.push_back(request.fromUtc); }
            if (request.untilUtc.isValid()) { sql += QStringLiteral(" AND occurred_at<?"); values.push_back(request.untilUtc); }
            const auto add = [&](const QString &column, const QString &value) { if (!value.isEmpty()) { sql += QStringLiteral(" AND ")+column+QStringLiteral("=?"); values.push_back(value); } };
            add(QStringLiteral("actor_id"),request.actorId); add(QStringLiteral("action"),request.action); add(QStringLiteral("outcome"),request.outcome); add(QStringLiteral("subject_id"),request.subjectId);
            add(QStringLiteral("module_id"),request.auditModuleId); add(QStringLiteral("request_id"),request.auditRequestId);
            add(QStringLiteral("task_id"),request.auditTaskId); add(QStringLiteral("command_id"),request.auditCommandId); add(QStringLiteral("reason_code"),request.auditReasonCode);
            add(QStringLiteral("source_id"),request.auditSourceId);add(QStringLiteral("config_revision"),request.auditConfigRevision);
            if(!request.auditCategory.isEmpty())sql+=QStringLiteral(" AND ")+categoryPredicate(request.auditCategory,&values);
            if(!request.auditLevel.isEmpty())sql+=QStringLiteral(" AND ")+levelPredicate(request.auditLevel,&values);
            if (!request.relatedUserId.isEmpty()) {
                sql += QStringLiteral(" AND (actor_id=? OR (subject_type='human_user' AND subject_id=?) OR JSON_UNQUOTE(JSON_EXTRACT(detail_json,'$.subjectId'))=? OR JSON_UNQUOTE(JSON_EXTRACT(detail_json,'$.targetUserId'))=?)");
                values << request.relatedUserId << request.relatedUserId << request.relatedUserId << request.relatedUserId;
            }
            sql += request.auditDescending ? QStringLiteral(" ORDER BY audit_sequence DESC LIMIT ?") : QStringLiteral(" ORDER BY audit_sequence ASC LIMIT ?"); values.push_back(request.limit+1);
            auto rows = query(db,sql,values); while(rows.next()) {
                IdentityAuditRecord record{rows.value(0).toString(),rows.value(1).toString(),rows.value(2).toString(),rows.value(3).toString(),rows.value(4).toString(),rows.value(5).toString(),rows.value(6).toString(),utc(rows.value(7)),QJsonDocument::fromJson(rows.value(8).toByteArray()).object()};
                record.moduleId = rows.value(9).toString();
                record.auditContext = {rows.value(10).toString(),rows.value(11).toString(),rows.value(12).toString(),rows.value(13).toString(),rows.value(14).toString(),rows.value(15).toString(),rows.value(16).toString(),rows.value(17).toULongLong()};
                record.payloadSha256 = rows.value(18).toByteArray();
                record.stableId = rows.value(19).toString();
                if (!validateIdentityAuditRecord(record)) fail(DbErrorCode::InvalidData,"IAM_AUDIT_RECORD_INVALID");
                if (!record.payloadSha256.isEmpty()) {
                    identity::audit::AuditEvent event{record.projectId,record.actorId,record.action,record.subjectType,record.subjectId,record.outcome,record.occurredAtUtc,record.details,record.moduleId,record.auditContext};
                    if (!identity::audit::AuditWriter::verify({rows.value(19).toString(),event,record.payloadSha256}))
                        fail(DbErrorCode::InvalidData,"IAM_AUDIT_INTEGRITY_FAILED");
                }
                result.audit.push_back(std::move(record));
            }
            if (result.audit.size() > request.limit) { result.audit.resize(request.limit); result.nextAfter = result.audit.constLast().auditId; }
            if(archiveRead){
                if(result.audit.size()!=1||result.audit[0].payloadSha256.isEmpty())fail(DbErrorCode::NotFound,"AUDIT_RECEIPT_NOT_FOUND");
                if(request.operation==AdministrationOperation::CompleteArchivedAudit){
                    const auto &r=result.audit[0];bool ok=false;identity::audit::StoredAuditEvent receipt;
                    receipt.sequence=r.auditId.toULongLong(&ok);receipt.record={r.stableId,{r.projectId,r.actorId,r.action,r.subjectType,r.subjectId,r.outcome,r.occurredAtUtc,r.details,r.moduleId,r.auditContext},r.payloadSha256};
                    if(request.archiveLookupStatus==identity::audit::ArchiveLookupStatus::Success){
                        if(!request.archivedEvidence||!ok||!identity::audit::matchesArchivedReceipt(receipt,*request.archivedEvidence))fail(DbErrorCode::InvalidData,"AUDIT_ARCHIVE_EVIDENCE_MISMATCH");
                        result.archivedEvidence=request.archivedEvidence;
                    }else {result.outcome=request.archiveLookupStatus==identity::audit::ArchiveLookupStatus::Missing?AdministrationOutcome::NotFound:AdministrationOutcome::ServiceUnavailable;result.diagnosticCode="AUDIT_ARCHIVE_UNAVAILABLE";}
                    m_impl->audit(context,request,result.succeeded()?u"success":u"failed");result.audit.clear();
                }
            }else m_impl->audit(context,request,u"success"); break;
        }
        default: fail(DbErrorCode::InvalidData,"IAM_READ_OPERATION_INVALID");
        }
        m_impl->guard(context); m_impl->requirePermission(context,readPermission(request.operation,request.exportAudit,request.auditScope==u"instance"),request.operation != AdministrationOperation::ListMemberCandidate);
        if (request.operation == AdministrationOperation::ListSessions)
            m_impl->authorizeGlobalAccount(context,request.targetUserId,QStringLiteral("iam.session.read"),true);
        if (request.operation == AdministrationOperation::GetEffectiveAccess)
            m_impl->requirePermission(context,QStringLiteral("iam.role.read"),true);
        if (request.operation == AdministrationOperation::ListAudit && request.exportAudit)
            m_impl->requirePermission(context,readPermission(AdministrationOperation::ListAudit,false,request.auditScope==u"instance"),true);
        m_impl->commit(); return DbResult<AdministrationResult>::success(std::move(result));
    } catch (const Failure &error) { m_impl->rollback(); return DbResult<AdministrationResult>::failure(error.error); }
}

DbResult<UserAccount> MySqlIdentityAdministrationRepository::preparePasswordReset(const AdministrationContext &context,QStringView userId)
{
    try {
        m_impl->begin(); m_impl->guard(context,true);
        m_impl->requirePermission(context,QStringLiteral("iam.user.reset_password"));
        const auto user = m_impl->targetUser(context,userId.toString());
        if (user.userId == context.actorUserId) fail(DbErrorCode::PermissionDenied,"IAM_SELF_RESET_USE_PASSWORD_CHANGE");
        m_impl->authorizeGlobalAccount(context,user.userId,QStringLiteral("iam.user.reset_password"));
        m_impl->guard(context); m_impl->commit(); return DbResult<UserAccount>::success(user);
    } catch (const Failure &error) { m_impl->rollback(); return DbResult<UserAccount>::failure(error.error); }
}

DbResult<AdministrationResult> MySqlIdentityAdministrationRepository::mutate(const AdministrationContext &originalContext,
    const AdministrationRequest &request, const std::optional<StoredPasswordHash> &password)
{
    AdministrationContext context = originalContext;
    try {
        m_impl->begin(); m_impl->guard(context,true); m_impl->requirePermission(context,mutationPermission(request.operation));
        context.nowUtc = currentTime(context);
        auto &db = m_impl->database; AdministrationResult result; result.outcome = AdministrationOutcome::Success;
        QStringList auditProjects{context.projectId};
        QVector<QPair<QSet<QString>,SubjectRoleScopeBinding>> delegatedGrants;
        switch (request.operation) {
        case AdministrationOperation::CreateUser: {
            if (!password || !validateLoginIdentityRecord({request.user,*password})) fail(DbErrorCode::InvalidData,"IAM_USER_CREATE_INVALID");
            const auto &u = request.user; const auto &p = *password;
            query(db,QStringLiteral("INSERT INTO iam_users(user_id,username,username_normalized,display_name,enabled,password_change_required,authz_version,row_version,created_at,updated_at) VALUES(?,?,?,?,?,0,1,1,?,?)"), {u.userId,u.username,u.normalizedUsername,u.displayName,u.enabled,context.nowUtc,context.nowUtc});
            query(db,QStringLiteral("INSERT INTO iam_password_credentials(user_id,algorithm,format_version,iterations,salt,derived_key,pepper_ref,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?)"), {u.userId,p.algorithm,p.formatVersion,p.iterations,p.salt,p.derivedKey,p.pepperRef,context.nowUtc,context.nowUtc});
            query(db,QStringLiteral("INSERT INTO iam_project_users(project_id,user_id) VALUES(?,?)"), {context.projectId,u.userId});
            auto rows = query(db,QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.user_id=?"), {u.userId}); rows.next(); result.users.push_back(userRow(rows)); break;
        }
        case AdministrationOperation::UpdateUser: {
            const auto &u = request.user;
            if (!m_impl->member(context.projectId,u.userId)) fail(DbErrorCode::NotFound,"IAM_USER_NOT_FOUND");
            auto rows = query(db,QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.user_id=? FOR UPDATE"), {u.userId});
            if (!rows.next()) fail(DbErrorCode::NotFound,"IAM_USER_NOT_FOUND");
            const auto old = userRow(rows);
            m_impl->previousDetails.insert(QStringLiteral("previousRowVersion"),QString::number(old.rowVersion));
            m_impl->previousDetails.insert(QStringLiteral("previousEnabled"),old.enabled);
            m_impl->previousDetails.insert(QStringLiteral("previousDisplayName"),old.displayName);
            m_impl->previousDetails.insert(QStringLiteral("currentDisplayName"),u.displayName.trimmed());
            if (old.rowVersion != request.expectedRowVersion) fail(DbErrorCode::Conflict,"IAM_ROW_VERSION_CONFLICT");
            if (!u.username.isEmpty() && u.username != old.username) fail(DbErrorCode::InvalidData,"IAM_USERNAME_IMMUTABLE");
            if (!u.enabled && u.userId == context.actorUserId) fail(DbErrorCode::PermissionDenied,"IAM_SELF_DISABLE_REJECTED");
            QStringList affectedProjects;
            {
                QSet<QString> projects;
                // Current locking reads after the target user lock avoid an old repeatable-read
                // snapshot omitting a binding committed before that lock was obtained.
                auto memberships = query(db,QStringLiteral("SELECT project_id FROM iam_project_users WHERE user_id=? FOR UPDATE"),{u.userId});
                while(memberships.next()) projects.insert(memberships.value(0).toString());
                affectedProjects = projects.values();
            }
            std::sort(affectedProjects.begin(),affectedProjects.end());
            for (const QString &projectId : affectedProjects) {
                auto project = query(db,QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"),{projectId});
                if (!project.next()) fail(DbErrorCode::NotFound,"IAM_PROJECT_NOT_FOUND");
            }
            m_impl->guard(context); context.nowUtc = currentTime(context);
            for (const QString &projectId : affectedProjects) {
                auto scopedContext = context; scopedContext.projectId = projectId;
                m_impl->requirePermission(scopedContext,QStringLiteral("iam.user.manage"));
            }
            auditProjects = affectedProjects;
            const bool securityChanged = old.enabled != u.enabled;
            requireChanged(query(db,QStringLiteral("UPDATE iam_users SET display_name=?,enabled=?,")
                + (securityChanged ? QStringLiteral("authz_version=authz_version+1,") : QString{})
                + QStringLiteral("row_version=row_version+1,updated_at=? WHERE user_id=? AND row_version=?"), {u.displayName.trimmed(),u.enabled,context.nowUtc,u.userId,version(request.expectedRowVersion)}));
            if (securityChanged) query(db,QStringLiteral("UPDATE iam_sessions SET revoked_at=?,revoke_reason='identity_administration',row_version=row_version+1 WHERE user_id=? AND revoked_at IS NULL"), {context.nowUtc,u.userId});
            if (old.enabled && !u.enabled) for (const QString &projectId : affectedProjects) {
                auto affectedContext = context; affectedContext.projectId = projectId;
                m_impl->requireAdministrator(affectedContext);
            }
            rows = query(db,QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.user_id=?"), {u.userId}); rows.next(); result.users.push_back(userRow(rows)); break;
        }
        case AdministrationOperation::ResetPassword: {
            const auto target = m_impl->targetUser(context,request.targetUserId);
            if (target.userId == context.actorUserId) fail(DbErrorCode::PermissionDenied,"IAM_SELF_RESET_USE_PASSWORD_CHANGE");
            if (!password || !PasswordHasher{}.supports(*password)) fail(DbErrorCode::InvalidData,"IAM_PASSWORD_RESET_INVALID");
            if (target.rowVersion != request.expectedRowVersion) fail(DbErrorCode::Conflict,"IAM_ROW_VERSION_CONFLICT");
            auditProjects = m_impl->authorizeGlobalAccount(context,target.userId,QStringLiteral("iam.user.reset_password"));
            m_impl->previousDetails.insert(QStringLiteral("previousRowVersion"),QString::number(target.rowVersion));
            requireChanged(query(db,QStringLiteral("UPDATE iam_users SET password_change_required=0,authz_version=authz_version+1,row_version=row_version+1,updated_at=? WHERE user_id=? AND row_version=?"),{context.nowUtc,target.userId,version(request.expectedRowVersion)}));
            const auto &p = *password;
            requireChanged(query(db,QStringLiteral("UPDATE iam_password_credentials SET algorithm=?,format_version=?,iterations=?,salt=?,derived_key=?,pepper_ref=?,updated_at=? WHERE user_id=?"),{p.algorithm,p.formatVersion,p.iterations,p.salt,p.derivedKey,p.pepperRef,context.nowUtc,target.userId}));
            query(db,QStringLiteral("UPDATE iam_sessions SET revoked_at=?,revoke_reason='password_reset',row_version=row_version+1 WHERE user_id=? AND revoked_at IS NULL"),{context.nowUtc,target.userId});
            auto row = query(db,QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.user_id=?"),{target.userId}); row.next(); result.users.push_back(userRow(row)); break;
        }
        case AdministrationOperation::RevokeSession: {
            m_impl->targetUser(context,request.targetUserId);
            auditProjects = m_impl->authorizeGlobalAccount(context,request.targetUserId,QStringLiteral("iam.session.revoke"));
            if (request.sessionId == context.sessionId) fail(DbErrorCode::PermissionDenied,"IAM_CURRENT_SESSION_USE_LOGOUT");
            auto row = query(db,QStringLiteral("SELECT row_version FROM iam_sessions WHERE session_id=? AND user_id=? FOR UPDATE"),{request.sessionId,request.targetUserId});
            if (!row.next()) fail(DbErrorCode::NotFound,"IAM_SESSION_NOT_FOUND");
            if (row.value(0).toULongLong() != request.expectedRowVersion) fail(DbErrorCode::Conflict,"IAM_ROW_VERSION_CONFLICT");
            requireChanged(query(db,QStringLiteral("UPDATE iam_sessions SET revoked_at=COALESCE(revoked_at,?),revoke_reason=COALESCE(revoke_reason,'administrator_revoked'),row_version=row_version+1 WHERE session_id=? AND user_id=? AND row_version=?"),{context.nowUtc,request.sessionId,request.targetUserId,version(request.expectedRowVersion)}));
            auto saved = query(db,QStringLiteral("SELECT session_id,user_id,created_at,last_activity_at,idle_expires_at,absolute_expires_at,revoked_at,row_version FROM iam_sessions WHERE session_id=?"),{request.sessionId}); saved.next();
            result.sessions.push_back({saved.value(0).toString(),saved.value(1).toString(),utc(saved.value(2)),utc(saved.value(3)),utc(saved.value(4)),utc(saved.value(5)),utc(saved.value(6)),saved.value(7).toULongLong(),false}); break;
        }
        case AdministrationOperation::AddProjectMember:
        case AdministrationOperation::RemoveProjectMember: {
            const auto target = m_impl->targetUser(context,request.targetUserId,request.operation == AdministrationOperation::RemoveProjectMember);
            if (target.rowVersion != request.expectedRowVersion) fail(DbErrorCode::Conflict,"IAM_ROW_VERSION_CONFLICT");
            m_impl->previousDetails.insert(QStringLiteral("previousRowVersion"),QString::number(target.rowVersion));
            if (request.operation == AdministrationOperation::AddProjectMember) {
                if (m_impl->member(context.projectId,target.userId)) fail(DbErrorCode::Conflict,"IAM_MEMBER_ALREADY_EXISTS");
                query(db,QStringLiteral("INSERT INTO iam_project_users(project_id,user_id) VALUES(?,?)"),{context.projectId,target.userId});
                requireChanged(query(db,QStringLiteral("UPDATE iam_users SET row_version=row_version+1,updated_at=? WHERE user_id=? AND row_version=?"),{context.nowUtc,target.userId,version(request.expectedRowVersion)}));
            } else {
                query(db,QStringLiteral("UPDATE iam_subject_role_scope_bindings SET enabled=0,row_version=row_version+1,updated_at=? WHERE project_id=? AND subject_type='human_user' AND subject_id=? AND enabled=1"),{context.nowUtc,context.projectId,target.userId});
                query(db,QStringLiteral("DELETE FROM iam_project_users WHERE project_id=? AND user_id=?"),{context.projectId,target.userId});
                m_impl->bumpSubject(SubjectType::HumanUser,target.userId,context.nowUtc);
                m_impl->requireAdministrator(context);
            }
            auto row = query(db,QStringLiteral("SELECT ")+userColumns+QStringLiteral(" FROM iam_users u WHERE u.user_id=?"),{target.userId}); row.next(); result.users.push_back(userRow(row)); break;
        }
        case AdministrationOperation::CreateRole:
        case AdministrationOperation::UpdateRole: {
            const auto &r = request.role;
            if (!validateRoleDefinition(r)) fail(DbErrorCode::InvalidData,"IAM_ROLE_INVALID");
            SubjectRoleScopeBinding scope; scope.scopeType = ScopeType::Project; scope.scopeId = context.projectId;
            scope.validFromUtc = context.nowUtc; scope.validUntilUtc = context.nowUtc.addMSecs(1);
            bool securityChanged = true;
            if (request.operation == AdministrationOperation::CreateRole) {
                if (!canDelegatePermissions(context,r.permissions | r.delegablePermissions,scope)) fail(DbErrorCode::PermissionDenied,"IAM_DELEGATION_DENIED");
                delegatedGrants.push_back({r.permissions | r.delegablePermissions,scope});
                query(db,QStringLiteral("INSERT INTO iam_roles(role_id,role_name,enabled,row_version,created_at,updated_at) VALUES(?,?,?,1,?,?)"),{r.roleId,r.name,r.enabled,context.nowUtc,context.nowUtc});
                query(db,QStringLiteral("INSERT INTO iam_project_roles(project_id,role_id) VALUES(?,?)"),{context.projectId,r.roleId});
            } else {
                const auto old = m_impl->role(context.projectId,r.roleId,true);
                m_impl->previousDetails.insert(QStringLiteral("previousPermissions"),permissionArray(old.permissions));
                m_impl->previousDetails.insert(QStringLiteral("previousDelegablePermissions"),permissionArray(old.delegablePermissions));
                m_impl->previousDetails.insert(QStringLiteral("previousRoleName"),old.name);
                m_impl->previousDetails.insert(QStringLiteral("previousRowVersion"),QString::number(old.rowVersion));
                m_impl->previousDetails.insert(QStringLiteral("previousEnabled"),old.enabled);
                auto outsideOwnership = query(db,QStringLiteral("SELECT project_id FROM iam_project_roles WHERE role_id=? AND project_id<>? LIMIT 1 FOR UPDATE"),{r.roleId,context.projectId});
                auto outsideBinding = query(db,QStringLiteral("SELECT project_id FROM iam_subject_role_scope_bindings WHERE role_id=? AND project_id<>? LIMIT 1 FOR UPDATE"),{r.roleId,context.projectId});
                if (outsideOwnership.next() || outsideBinding.next()) fail(DbErrorCode::PermissionDenied,"IAM_SHARED_ROLE_PROTECTED");
                securityChanged = old.permissions != r.permissions || old.delegablePermissions != r.delegablePermissions || old.enabled != r.enabled;
                if (securityChanged && !canDelegatePermissions(context,r.permissions | r.delegablePermissions,scope)) fail(DbErrorCode::PermissionDenied,"IAM_DELEGATION_DENIED");
                if (securityChanged) delegatedGrants.push_back({r.permissions | r.delegablePermissions,scope});
                auto targets = query(db,QStringLiteral("SELECT ")+bindingColumns+QStringLiteral(" FROM iam_subject_role_scope_bindings WHERE role_id=? AND project_id=? FOR UPDATE"),{r.roleId,context.projectId});
                while (targets.next()) {
                    const auto target = bindingRow(targets);
                    if (securityChanged && !canDelegatePermissions(context,r.permissions | r.delegablePermissions,target))
                        fail(DbErrorCode::PermissionDenied,"IAM_ROLE_BINDING_DELEGATION_DENIED");
                    if (securityChanged) {
                        if (r.enabled && target.enabled && target.scopeMatchPolicy == ScopeMatchPolicy::DescendantReadV1
                            && (!old.enabled || !(r.permissions - old.permissions).isEmpty())) {
                            auto valid = validateScopeBindingTargetInTransaction(db,target,true);
                            if (!valid) throw Failure{valid.error()};
                        }
                        delegatedGrants.push_back({r.permissions | r.delegablePermissions,target});
                        if (r.enabled) m_impl->preventSelfGrant(context,target,r.permissions);
                    }
                }
                requireChanged(query(db,QStringLiteral("UPDATE iam_roles SET role_name=?,enabled=?,row_version=row_version+1,updated_at=? WHERE role_id=? AND row_version=?"),{r.name,r.enabled,context.nowUtc,r.roleId,version(request.expectedRowVersion)}));
                if (securityChanged) {
                    query(db,QStringLiteral("DELETE FROM iam_role_permissions WHERE role_id=?"),{r.roleId});
                    query(db,QStringLiteral("DELETE FROM iam_role_delegable_permissions WHERE role_id=?"),{r.roleId});
                }
            }
            QStringList permissions = r.permissions.values(); std::sort(permissions.begin(),permissions.end());
            if (securityChanged) {
                for (const QString &permission : permissions) query(db,QStringLiteral("INSERT INTO iam_role_permissions(role_id,permission_key,created_at) VALUES(?,?,?)"),{r.roleId,permission,context.nowUtc});
                for (const QString &permission : r.delegablePermissions) query(db,QStringLiteral("INSERT INTO iam_role_delegable_permissions(role_id,permission_key,created_at) VALUES(?,?,?)"),{r.roleId,permission,context.nowUtc});
            }
            if (request.operation == AdministrationOperation::UpdateRole && securityChanged) {
                auto subjects = query(db,QStringLiteral("SELECT DISTINCT subject_type,subject_id FROM iam_subject_role_scope_bindings WHERE role_id=? ORDER BY subject_type,subject_id"),{r.roleId});
                QVector<QPair<SubjectType,QString>> ids;
                while(subjects.next()) { SubjectType type; if (!parseSubjectType(subjects.value(0).toString(),&type)) fail(DbErrorCode::InvalidData,"IAM_SUBJECT_TYPE_INVALID"); ids.push_back({type,subjects.value(1).toString()}); }
                for (const auto &id : ids) m_impl->bumpSubject(id.first,id.second,context.nowUtc);
                m_impl->requireAdministrator(context);
            }
            result.roles.push_back(m_impl->role(context.projectId,r.roleId)); break;
        }
        case AdministrationOperation::CreateBinding:
        case AdministrationOperation::UpdateBinding: {
            const auto &b = request.binding;
            if (b.projectId != context.projectId || !validateSubjectRoleScopeBinding(b)) fail(DbErrorCode::InvalidData,"IAM_BINDING_INVALID");
            if (request.operation == AdministrationOperation::CreateBinding || b.enabled) {
                auto targetValid = validateScopeBindingTargetInTransaction(db,b,
                    b.scopeMatchPolicy == ScopeMatchPolicy::DescendantReadV1);
                if (!targetValid) throw Failure{targetValid.error()};
            }
            auto role = m_impl->role(context.projectId,b.roleId,true);
            if (!canDelegatePermissions(context,role.permissions | role.delegablePermissions,b)) fail(DbErrorCode::PermissionDenied,"IAM_DELEGATION_DENIED");
            delegatedGrants.push_back({role.permissions | role.delegablePermissions,b});
            m_impl->preventSelfGrant(context,b,role.permissions);
            if (b.subjectType == SubjectType::HumanUser) {
                if (!m_impl->member(context.projectId,b.subjectId)) fail(DbErrorCode::NotFound,"IAM_BINDING_SUBJECT_NOT_FOUND");
                auto subject = query(db,QStringLiteral("SELECT user_id FROM iam_users WHERE user_id=? FOR UPDATE"),{b.subjectId});
                if (!subject.next()) fail(DbErrorCode::NotFound,"IAM_BINDING_SUBJECT_NOT_FOUND");
            } else {
                auto subject = query(db,QStringLiteral("SELECT system_id FROM iam_system_subjects WHERE system_id=? AND project_id=? FOR UPDATE"),{b.subjectId,context.projectId});
                if (!subject.next()) fail(DbErrorCode::NotFound,"IAM_BINDING_SUBJECT_NOT_FOUND");
            }
            std::optional<SubjectRoleScopeBinding> old;
            if (request.operation == AdministrationOperation::UpdateBinding) {
                auto row = query(db,QStringLiteral("SELECT ")+bindingColumns+QStringLiteral(" FROM iam_subject_role_scope_bindings WHERE binding_id=? AND project_id=? FOR UPDATE"),{b.bindingId,context.projectId});
                if (!row.next()) fail(DbErrorCode::NotFound,"IAM_BINDING_NOT_FOUND"); old = bindingRow(row);
                m_impl->previousDetails.insert(QStringLiteral("previousRowVersion"),QString::number(old->rowVersion));
                m_impl->previousDetails.insert(QStringLiteral("previousEnabled"),old->enabled);
                m_impl->previousDetails.insert(QStringLiteral("previousRoleId"),old->roleId);
                m_impl->previousDetails.insert(QStringLiteral("previousSubjectId"),old->subjectId);
                m_impl->previousDetails.insert(QStringLiteral("previousSubjectType"),subjectTypeName(old->subjectType));
                m_impl->previousDetails.insert(QStringLiteral("previousScopeType"),scopeTypeName(old->scopeType));
                m_impl->previousDetails.insert(QStringLiteral("previousScopeId"),old->scopeId);
                m_impl->previousDetails.insert(QStringLiteral("previousScopeMatchPolicy"),scopeMatchPolicyName(old->scopeMatchPolicy));
                m_impl->previousDetails.insert(QStringLiteral("previousValidFrom"),old->validFromUtc.isValid() ? old->validFromUtc.toString(Qt::ISODateWithMs) : QString{});
                m_impl->previousDetails.insert(QStringLiteral("previousValidUntil"),old->validUntilUtc.isValid() ? old->validUntilUtc.toString(Qt::ISODateWithMs) : QString{});
                requireChanged(query(db,QStringLiteral("UPDATE iam_subject_role_scope_bindings SET subject_type=?,subject_id=?,role_id=?,scope_type=?,scope_id=?,valid_from=?,valid_until=?,enabled=?,scope_match_policy=?,row_version=row_version+1,updated_at=? WHERE binding_id=? AND project_id=? AND row_version=?"),{subjectTypeName(b.subjectType),b.subjectId,b.roleId,scopeTypeName(b.scopeType),b.scopeId,timeValue(b.validFromUtc),timeValue(b.validUntilUtc),b.enabled,scopeMatchPolicyName(b.scopeMatchPolicy),context.nowUtc,b.bindingId,context.projectId,version(request.expectedRowVersion)}));
            } else query(db,QStringLiteral("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,valid_from,valid_until,enabled,row_version,created_at,updated_at,scope_match_policy) VALUES(?,?,?,?,?,?,?,?,?,?,1,?,?,?)"),{b.bindingId,subjectTypeName(b.subjectType),b.subjectId,b.roleId,b.projectId,scopeTypeName(b.scopeType),b.scopeId,timeValue(b.validFromUtc),timeValue(b.validUntilUtc),b.enabled,context.nowUtc,context.nowUtc,scopeMatchPolicyName(b.scopeMatchPolicy)});
            m_impl->bumpSubject(b.subjectType,b.subjectId,context.nowUtc);
            if (old && (old->subjectType != b.subjectType || old->subjectId != b.subjectId)) m_impl->bumpSubject(old->subjectType,old->subjectId,context.nowUtc);
            if (old) m_impl->requireAdministrator(context);
            auto row = query(db,QStringLiteral("SELECT ")+bindingColumns+QStringLiteral(" FROM iam_subject_role_scope_bindings WHERE binding_id=?"),{b.bindingId}); row.next(); result.bindings.push_back(bindingRow(row)); break;
        }
        case AdministrationOperation::CreateSystem:
        case AdministrationOperation::UpdateSystem: {
            const auto &s = request.system;
            if (s.projectId != context.projectId || !validateSystemSubject(s)) fail(DbErrorCode::InvalidData,"IAM_SYSTEM_INVALID");
            if (request.operation == AdministrationOperation::CreateSystem)
                query(db,QStringLiteral("INSERT INTO iam_system_subjects(system_id,project_id,display_name,node_id,channel_id,peer_identity,trust_mode,enabled,authz_version,row_version,created_at,updated_at) VALUES(?,?,?,?,?,?,?, ?,1,1,?,?)"),{s.systemId,s.projectId,s.displayName,nonNullText(s.nodeId),nonNullText(s.channelId),nonNullText(s.peerIdentity),s.trustMode,false,context.nowUtc,context.nowUtc});
            else {
                auto row = query(db,QStringLiteral("SELECT ")+systemColumns+QStringLiteral(" FROM iam_system_subjects WHERE system_id=? AND project_id=? FOR UPDATE"),{s.systemId,context.projectId});
                if (!row.next()) fail(DbErrorCode::NotFound,"IAM_SYSTEM_NOT_FOUND");
                const auto old = systemRow(row);
                m_impl->previousDetails.insert(QStringLiteral("previousRowVersion"),QString::number(old.rowVersion));
                m_impl->previousDetails.insert(QStringLiteral("previousEnabled"),old.enabled);
                m_impl->previousDetails.insert(QStringLiteral("previousDisplayName"),old.displayName);
                m_impl->previousDetails.insert(QStringLiteral("beforeDigest"),QString::fromLatin1(identity::audit::AuditWriter::safeProjectionDigest(safeSystemProjection(old))));
                QJsonArray changed;
                if (old.displayName != s.displayName) changed.append(QStringLiteral("displayName"));
                if (old.nodeId != s.nodeId) changed.append(QStringLiteral("nodeId"));
                if (old.channelId != s.channelId) changed.append(QStringLiteral("channelId"));
                if (old.peerIdentity != s.peerIdentity) changed.append(QStringLiteral("peerIdentity"));
                if (old.trustMode != s.trustMode) changed.append(QStringLiteral("trustMode"));
                if (old.enabled != s.enabled) changed.append(QStringLiteral("enabled"));
                m_impl->previousDetails.insert(QStringLiteral("changedFields"),changed);
                requireChanged(query(db,QStringLiteral("UPDATE iam_system_subjects SET display_name=?,node_id=?,channel_id=?,peer_identity=?,trust_mode=?,enabled=?,authz_version=authz_version+1,row_version=row_version+1,updated_at=? WHERE system_id=? AND project_id=? AND row_version=?"),{s.displayName,nonNullText(s.nodeId),nonNullText(s.channelId),nonNullText(s.peerIdentity),s.trustMode,s.enabled,context.nowUtc,s.systemId,context.projectId,version(request.expectedRowVersion)}));
            }
            auto row = query(db,QStringLiteral("SELECT ")+systemColumns+QStringLiteral(" FROM iam_system_subjects WHERE system_id=?"),{s.systemId}); row.next(); result.systems.push_back(systemRow(row)); break;
        }
        default: fail(DbErrorCode::InvalidData,"IAM_MUTATION_OPERATION_INVALID");
        }
        // The transaction locks prevent concurrent revocation, while wall-clock expiry
        // can still advance during SQL work and must be checked before committing.
        auto finalContext = context; finalContext.nowUtc = currentTime(context);
        for (const auto &grant : delegatedGrants)
            if (!canDelegatePermissions(finalContext,grant.first,grant.second))
                fail(DbErrorCode::PermissionDenied,"IAM_DELEGATION_EXPIRED");
        for (const QString &projectId : auditProjects) {
            auto advanced = MySqlEquipmentScopeRepository::advanceIamVersionInTransaction(db,projectId);
            if (!advanced) throw Failure{advanced.error()};
            auto scopedContext = finalContext; scopedContext.projectId = projectId;
            m_impl->requirePermission(scopedContext,mutationPermission(request.operation));
            auto auditContext = context; auditContext.projectId = projectId;
            m_impl->audit(auditContext,request,u"success");
        }
        m_impl->commit();
        return DbResult<AdministrationResult>::success(std::move(result));
    } catch (const Failure &error) {
        m_impl->rollback();
        // A refused transaction leaves a separate immutable failure record. Audit failures
        // themselves are never retried as a successful mutation.
        if (error.error.code == DbErrorCode::PermissionDenied || error.error.code == DbErrorCode::Conflict
            || error.error.code == DbErrorCode::NotFound || error.error.code == DbErrorCode::InvalidData) {
            auto failureContext = context; failureContext.auditContext.reasonCode = error.error.diagnosticCode;
            auto audited = appendAdministrationAudit(failureContext,request,
                error.error.code == DbErrorCode::PermissionDenied ? u"denied" : error.error.code == DbErrorCode::Conflict ? u"conflict" : u"failed");
            if (!audited) return DbResult<AdministrationResult>::failure(audited.error());
        }
        return DbResult<AdministrationResult>::failure(error.error);
    }
}

DbResult<void> MySqlIdentityAdministrationRepository::appendAdministrationAudit(const AdministrationContext &context,
    const AdministrationRequest &request, QStringView outcome)
{
    try { m_impl->begin(); m_impl->guard(context); m_impl->audit(context,request,outcome); m_impl->commit(); return DbResult<void>::success(); }
    catch (const Failure &error) { m_impl->rollback(); return DbResult<void>::failure(error.error); }
}

DbResult<void> MySqlIdentityAdministrationRepository::appendAuthenticationAudit(QStringView action,
    QStringView userId, QStringView outcome, const QDateTime &nowUtc)
{ return appendAuthenticationAuditWithContext(action,userId,outcome,nowUtc,{}); }

DbResult<void> MySqlIdentityAdministrationRepository::appendAuthenticationAuditWithContext(QStringView action,
    QStringView userId, QStringView outcome, const QDateTime &nowUtc, const identity::audit::AuditContext &context)
{
    if ((action != u"identity.login" && action != u"identity.logout" && action != u"identity.password.change")
        || (outcome != u"success" && outcome != u"failed" && outcome != u"denied")
        || !nowUtc.isValid() || nowUtc.timeSpec() != Qt::UTC)
        return DbResult<void>::failure({DbErrorCode::InvalidData,QStringLiteral("认证审计参数无效"),QStringLiteral("IAM_AUTHENTICATION_AUDIT_INVALID"),false});
    try {
        m_impl->begin(); QString actor = userId.isEmpty() ? QStringLiteral("anonymous") : userId.toString();
        auto projects = query(m_impl->database,QStringLiteral("SELECT project_id FROM iam_project_users WHERE user_id=?"),{actor});
        QStringList ids; while(projects.next()) ids.push_back(projects.value(0).toString());
        if (ids.isEmpty()) ids.push_back({});
        for (const QString &projectId : ids) {
            identity::audit::AuditEvent event{projectId,actor,action.toString(),QStringLiteral("human_user"),actor,outcome.toString(),nowUtc,{},QStringLiteral("identity"),context};
            auto appended = appendAuditWithinTransaction(m_impl->database,event);
            if (!appended) throw Failure{appended.error()};
        }
        m_impl->commit(); return DbResult<void>::success();
    } catch (const Failure &error) { m_impl->rollback(); return DbResult<void>::failure(error.error); }
}
} // namespace powercommscada::persistence::mysql
