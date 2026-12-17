#include "powercommscada/identity/audit/AuditClassification.h"
#include "powercommscada/identity/IdentityAdministration.h"
#include "PasswordFutureWait.h"
#include "powercommscada/identity/PermissionCatalog.h"
#include "powercommscada/identity/audit/AuditEvent.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <chrono>
#include <algorithm>

namespace powercommscada::identity {
namespace {
bool stableId(QStringView value, int maximum = 64)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]*$"));
    return !value.isEmpty() && value.size() <= maximum && pattern.match(value).hasMatch();
}
bool fail(QString message, QString *error) { if (error) *error = std::move(message); return false; }
void wipe(QString &value) { value.detach(); for (QChar &c : value) c = QChar{}; value.clear(); }
bool mutation(AdministrationOperation operation)
{ return operation >= AdministrationOperation::CreateUser; }
QString requiredPermission(AdministrationOperation operation, bool exportAudit, bool instanceAudit = false)
{
    switch (operation) {
    case AdministrationOperation::ListUsers: return QStringLiteral("iam.user.read");
    case AdministrationOperation::CreateUser:
    case AdministrationOperation::UpdateUser: return QStringLiteral("iam.user.manage");
    case AdministrationOperation::ResetPassword: return QStringLiteral("iam.user.reset_password");
    case AdministrationOperation::AddProjectMember:
    case AdministrationOperation::RemoveProjectMember: return QStringLiteral("iam.member.manage");
    case AdministrationOperation::ListSessions: return QStringLiteral("iam.session.read");
    case AdministrationOperation::RevokeSession: return QStringLiteral("iam.session.revoke");
    case AdministrationOperation::GetEffectiveAccess: return QStringLiteral("iam.user.read");
    case AdministrationOperation::ListMemberCandidate: return QStringLiteral("iam.member.manage");
    case AdministrationOperation::ListCapabilities: return {};
    case AdministrationOperation::ListRoles:
    case AdministrationOperation::ListBindings:
    case AdministrationOperation::ListPermissions: return QStringLiteral("iam.role.read");
    case AdministrationOperation::CreateRole:
    case AdministrationOperation::UpdateRole:
    case AdministrationOperation::CreateBinding:
    case AdministrationOperation::UpdateBinding: return QStringLiteral("iam.role.manage");
    case AdministrationOperation::ListSystems: return QStringLiteral("iam.system.read");
    case AdministrationOperation::CreateSystem:
    case AdministrationOperation::UpdateSystem: return QStringLiteral("iam.system.manage");
    case AdministrationOperation::PrepareArchivedAudit:
    case AdministrationOperation::CompleteArchivedAudit:
    case AdministrationOperation::ListAudit:
        if(instanceAudit)return exportAudit ? QStringLiteral("audit.instance.export") : QStringLiteral("audit.instance.read");
        return exportAudit ? QStringLiteral("audit.export") : QStringLiteral("audit.read");
    }
    return {};
}
AdministrationResult fromError(const persistence::DbError &error)
{
    AdministrationResult result;
    result.diagnosticCode = error.diagnosticCode;
    switch (error.code) {
    case persistence::DbErrorCode::Conflict: result.outcome = AdministrationOutcome::Conflict; break;
    case persistence::DbErrorCode::NotFound: result.outcome = AdministrationOutcome::NotFound; break;
    case persistence::DbErrorCode::PermissionDenied: result.outcome = AdministrationOutcome::Forbidden; break;
    case persistence::DbErrorCode::InvalidData: result.outcome = AdministrationOutcome::InvalidRequest; break;
    default: result.outcome = AdministrationOutcome::ServiceUnavailable; break;
    }
    return result;
}
}

QString administrationActionName(AdministrationOperation operation)
{
    switch (operation) {
    case AdministrationOperation::ListUsers: return QStringLiteral("iam.user.list");
    case AdministrationOperation::ListRoles: return QStringLiteral("iam.role.list");
    case AdministrationOperation::ListBindings: return QStringLiteral("iam.binding.list");
    case AdministrationOperation::ListSystems: return QStringLiteral("iam.system.list");
    case AdministrationOperation::ListAudit: return QStringLiteral("audit.query");
    case AdministrationOperation::PrepareArchivedAudit:
    case AdministrationOperation::CompleteArchivedAudit: return QStringLiteral("audit.archive.read");
    case AdministrationOperation::ListPermissions: return QStringLiteral("iam.permission.list");
    case AdministrationOperation::CreateUser: return QStringLiteral("iam.user.create");
    case AdministrationOperation::UpdateUser: return QStringLiteral("iam.user.update");
    case AdministrationOperation::CreateRole: return QStringLiteral("iam.role.create");
    case AdministrationOperation::UpdateRole: return QStringLiteral("iam.role.update");
    case AdministrationOperation::CreateBinding: return QStringLiteral("iam.binding.create");
    case AdministrationOperation::UpdateBinding: return QStringLiteral("iam.binding.update");
    case AdministrationOperation::CreateSystem: return QStringLiteral("iam.system.create");
    case AdministrationOperation::UpdateSystem: return QStringLiteral("iam.system.update");
    case AdministrationOperation::ListSessions: return QStringLiteral("iam.session.list");
    case AdministrationOperation::GetEffectiveAccess: return QStringLiteral("iam.access.read");
    case AdministrationOperation::ListMemberCandidate: return QStringLiteral("iam.member.lookup");
    case AdministrationOperation::ListCapabilities: return QStringLiteral("iam.capabilities.read");
    case AdministrationOperation::ResetPassword: return QStringLiteral("iam.user.reset_password");
    case AdministrationOperation::RevokeSession: return QStringLiteral("iam.session.revoke");
    case AdministrationOperation::AddProjectMember: return QStringLiteral("iam.member.add");
    case AdministrationOperation::RemoveProjectMember: return QStringLiteral("iam.member.remove");
    }
    return {};
}

bool validateSystemSubject(const SystemSubject &subject, QString *error)
{
    if (!stableId(subject.systemId) || !stableId(subject.projectId)
        || (!subject.nodeId.isEmpty() && !stableId(subject.nodeId))
        || (!subject.channelId.isEmpty() && !stableId(subject.channelId)))
        return fail(QStringLiteral("系统主体、工程、节点或通道标识无效"), error);
    if (subject.displayName.trimmed().isEmpty() || subject.displayName.size() > 256
        || subject.peerIdentity.size() > 512 || subject.peerIdentity.contains(QChar::Null)
        || subject.peerIdentity.contains('\n') || subject.peerIdentity.contains('\r'))
        return fail(QStringLiteral("系统主体名称或对端身份无效"), error);
    for (const auto character : subject.displayName)
        if (character.category() == QChar::Other_Control || character.category() == QChar::Other_Format || character.category() == QChar::Other_Surrogate)
            return fail(QStringLiteral("系统主体名称不能包含控制字符"),error);
    if (subject.trustMode != QStringLiteral("unverified")
        && subject.trustMode != QStringLiteral("certificate_fingerprint")
        && subject.trustMode != QStringLiteral("internal_rules"))
        return fail(QStringLiteral("系统主体信任模式无效"), error);
    if(subject.trustMode==u"internal_rules"&&(!subject.nodeId.isEmpty()||!subject.channelId.isEmpty()||subject.peerIdentity!=u"scada.rules"))return fail(QStringLiteral("内部规则主体必须绑定 scada.rules 且不关联外部节点或通道"),error);
    if (subject.trustMode == QStringLiteral("certificate_fingerprint")) {
        static const QRegularExpression fingerprint(QStringLiteral("^[A-Fa-f0-9]{64}$"));
        if (!fingerprint.match(subject.peerIdentity).hasMatch())
            return fail(QStringLiteral("证书指纹须为 SHA-256 十六进制值"), error);
    }
    if (!subject.authzVersion || !subject.rowVersion)
        return fail(QStringLiteral("系统主体版本无效"), error);
    if (subject.createdAtUtc.isValid() != subject.updatedAtUtc.isValid()
        || (subject.createdAtUtc.isValid()
            && (subject.createdAtUtc.timeSpec() != Qt::UTC || subject.updatedAtUtc.timeSpec() != Qt::UTC
                || subject.updatedAtUtc < subject.createdAtUtc)))
        return fail(QStringLiteral("系统主体时间无效"), error);
    return true;
}

bool validateIdentityAuditRecord(const IdentityAuditRecord &record, QString *error)
{
    bool ok = false; const quint64 sequence = record.auditId.toULongLong(&ok);
    if (!ok || !sequence || QString::number(sequence) != record.auditId)
        return fail(QStringLiteral("审计序号无效"),error);
    audit::AuditEvent event{record.projectId,record.actorId,record.action,record.subjectType,
        record.subjectId,record.outcome,record.occurredAtUtc,record.details,record.moduleId,record.auditContext};
    return audit::validateAuditEvent(event,error);
}

bool canDelegatePermissions(const AdministrationContext &context,
    const QSet<QString> &permissions, const SubjectRoleScopeBinding &target)
{
    ResourceContext resource; resource.projectId = context.projectId;
    resource.scopeIds.insert(target.scopeType, target.scopeId);
    AuthorizationEvaluator evaluator;
    for (const auto &permission : permissions) {
        bool covered = false;
        for (const RoleBinding &binding : context.actorBindings) {
            if (!binding.permissions.contains(QStringLiteral("iam.role.manage"))
                || !binding.delegablePermissions.contains(permission)) continue;
            if (binding.validFrom.isValid()
                && (!target.validFromUtc.isValid() || target.validFromUtc < binding.validFrom)) continue;
            if (binding.validUntil.isValid()
                && (!target.validUntilUtc.isValid() || target.validUntilUtc > binding.validUntil)) continue;
            if (evaluator.allows(context.actorUserId, {binding}, u"iam.role.manage", resource, context.nowUtc)) {
                covered = true; break;
            }
        }
        if (!covered) return false;
    }
    return !permissions.isEmpty();
}

bool canAssignExecutionPermissions(const AdministrationContext &context,
    const QSet<QString> &permissions, const SubjectRoleScopeBinding &target)
{
    if (target.subjectType != SubjectType::HumanUser || target.subjectId != context.actorUserId) return true;
    ResourceContext resource; resource.projectId = target.projectId; resource.scopeIds.insert(target.scopeType,target.scopeId);
    AuthorizationEvaluator evaluator;
    for (const auto &permission : permissions)
        if (!evaluator.allows(context.actorUserId,context.actorBindings,permission,resource,context.nowUtc)) return false;
    return true;
}

const QSet<QString> &minimumIdentityAdministratorPermissions()
{
    static const QSet<QString> keys{QStringLiteral("workspace.engineering.enter"),QStringLiteral("iam.user.read"),
        QStringLiteral("iam.user.manage"),QStringLiteral("iam.role.read"),QStringLiteral("iam.role.manage")};
    return keys;
}

bool isRecoverableIdentityAdministrator(const RoleDefinition &role)
{
    return role.enabled && (minimumIdentityAdministratorPermissions() - role.permissions).isEmpty()
        && (minimumIdentityAdministratorPermissions() - role.delegablePermissions).isEmpty();
}

IdentityAdministrationService::IdentityAdministrationService(
    IIdentityAdministrationRepository &repository, SessionService &sessions,
    IPasswordVerificationExecutor &passwords, std::function<QDateTime()> now, PasswordPolicy passwordPolicy)
    : m_repository(repository), m_sessions(sessions), m_passwords(passwords), m_now(std::move(now)), m_passwordPolicy(std::move(passwordPolicy)) {}

AdministrationResult IdentityAdministrationService::execute(AdministrationRequest request)
{
    struct Cleanup { AdministrationRequest &r; ~Cleanup() { wipe(r.rawToken); wipe(r.password); } } cleanup{request};
    const bool archiveRead=request.operation==AdministrationOperation::PrepareArchivedAudit||request.operation==AdministrationOperation::CompleteArchivedAudit;
    bool receiptOk=false;const auto receiptSequence=request.receiptAuditId.toULongLong(&receiptOk);
    if(archiveRead?(!receiptOk||!receiptSequence||QString::number(receiptSequence)!=request.receiptAuditId
        ||request.exportAudit||!request.after.isEmpty()||!request.throughAuditId.isEmpty()
        ||(request.operation==AdministrationOperation::PrepareArchivedAudit&&request.archivedEvidence.has_value()))
        :(!request.receiptAuditId.isEmpty()||request.archivedEvidence.has_value()))return {AdministrationOutcome::InvalidRequest};
    if ((!request.auditCategory.isEmpty()&&!audit::validAuditCategory(request.auditCategory))
        ||(!request.auditLevel.isEmpty()&&!audit::validOnlineAuditLevelFilter(request.auditLevel))
        ||(request.operation!=AdministrationOperation::ListAudit&&(!request.auditCategory.isEmpty()||!request.auditLevel.isEmpty())))
        return {AdministrationOutcome::InvalidRequest};
    if(request.operation!=AdministrationOperation::ListAudit&&(!request.auditSourceId.isEmpty()||!request.auditConfigRevision.isEmpty()))return {AdministrationOutcome::InvalidRequest};
    if ((request.auditScope != u"project" && request.auditScope != u"instance")
        || (request.auditScope == u"instance" && request.operation != AdministrationOperation::ListAudit && !archiveRead)
        || !stableId(request.projectId) || !request.nowUtc.isValid() || request.nowUtc.timeSpec() != Qt::UTC
        || request.limit < 1 || request.limit > 100 || request.search.size() > 128
        || (!request.targetUserId.isEmpty() && !stableId(request.targetUserId))
        || (!request.sessionId.isEmpty() && !stableId(request.sessionId))
        || (!request.auditModuleId.isEmpty() && !stableId(request.auditModuleId))
        || (!request.auditRequestId.isEmpty() && !stableId(request.auditRequestId,128))
        || (!request.auditTaskId.isEmpty() && !stableId(request.auditTaskId))
        || (!request.auditCommandId.isEmpty() && !stableId(request.auditCommandId))
        || (!request.auditSourceId.isEmpty() && !stableId(request.auditSourceId,128))
        || (!request.auditConfigRevision.isEmpty() && !stableId(request.auditConfigRevision))
        || (!request.auditReasonCode.isEmpty() && !stableId(request.auditReasonCode,128))
        || (!request.relatedUserId.isEmpty() && !stableId(request.relatedUserId))
        || (request.userStatus != u"all" && request.userStatus != u"enabled" && request.userStatus != u"disabled" && request.userStatus != u"unassigned")
        || (!request.after.isEmpty() && !stableId(request.after))
        || (request.fromUtc.isValid() && request.fromUtc.timeSpec() != Qt::UTC)
        || (request.untilUtc.isValid() && request.untilUtc.timeSpec() != Qt::UTC)
        || (request.fromUtc.isValid() && request.untilUtc.isValid() && request.untilUtc <= request.fromUtc)
        || (!request.actorId.isEmpty() && !stableId(request.actorId))
        || (!request.subjectId.isEmpty() && !stableId(request.subjectId))
        || (!request.action.isEmpty() && !stableId(request.action, 128))
        || (!request.outcome.isEmpty() && request.outcome != QStringLiteral("success")
            && request.outcome != QStringLiteral("denied") && request.outcome != QStringLiteral("failed")
            && request.outcome != QStringLiteral("conflict")))
        return {AdministrationOutcome::InvalidRequest};
    auto current = m_sessions.currentSession({request.rawToken, request.nowUtc, true});
    if (current.outcome == CurrentSessionOutcome::InvalidSession) return {AdministrationOutcome::InvalidSession};
    if (!current.succeeded()) return {AdministrationOutcome::ServiceUnavailable};
    AdministrationContext context{request.projectId, current.success->user.userId,
        current.success->authorization.authzVersion, current.success->session.sessionId,
        request.nowUtc, current.success->authorization.bindings};
    context.auditContext = request.auditContext;
    context.auditContext.sessionId = context.sessionId;
    context.auditContext.authzVersion = context.actorAuthzVersion;
    auto reject = [&](AdministrationOutcome outcome, QStringView auditOutcome) {
        context.auditContext.reasonCode = outcome == AdministrationOutcome::Forbidden
            ? QStringLiteral("IAM_ACCESS_DENIED") : outcome == AdministrationOutcome::Conflict
                ? QStringLiteral("IAM_ROW_VERSION_CONFLICT") : QStringLiteral("IAM_REQUEST_INVALID");
        auto saved = m_repository.appendAdministrationAudit(context, request, auditOutcome);
        return saved ? AdministrationResult{outcome} : fromError(saved.error());
    };
    ResourceContext resource; resource.projectId = request.projectId;
    const auto canEnterWorkspace = [&] {
        const bool engineering = m_evaluator.allows(context.actorUserId,context.actorBindings,
            u"workspace.engineering.enter",resource,request.nowUtc);
        return engineering || (!mutation(request.operation) && request.operation != AdministrationOperation::ListMemberCandidate
            && m_evaluator.allows(context.actorUserId,context.actorBindings,
                u"workspace.diagnostics.enter",resource,request.nowUtc));
    };
    if (!canEnterWorkspace()) return reject(AdministrationOutcome::Forbidden,u"denied");
    if (request.operation != AdministrationOperation::ListCapabilities && !m_evaluator.allows(context.actorUserId, context.actorBindings,
        requiredPermission(request.operation, request.exportAudit,request.auditScope==u"instance"), resource, request.nowUtc))
        return reject(AdministrationOutcome::Forbidden, u"denied");
    if (request.operation == AdministrationOperation::ListAudit && request.exportAudit
        && !m_evaluator.allows(context.actorUserId, context.actorBindings,
            requiredPermission(AdministrationOperation::ListAudit,false,request.auditScope==u"instance"), resource, request.nowUtc))
        return reject(AdministrationOutcome::Forbidden, u"denied");
    if (request.operation == AdministrationOperation::GetEffectiveAccess
        && !m_evaluator.allows(context.actorUserId,context.actorBindings,u"iam.role.read",resource,request.nowUtc))
        return reject(AdministrationOutcome::Forbidden,u"denied");
    std::optional<StoredPasswordHash> password;
    QString validation;
    switch (request.operation) {
    case AdministrationOperation::CreateUser:
    case AdministrationOperation::ResetPassword: {
        if (request.operation == AdministrationOperation::CreateUser) {
        request.user.username = request.user.username.trimmed();
        request.user.normalizedUsername = normalizeUsername(request.user.username);
        request.user.displayName = request.user.displayName.trimmed();
        request.user.authzVersion = request.user.rowVersion = 1;
        request.user.createdAtUtc = request.user.updatedAtUtc = {};
        request.user.passwordChangeRequired = false;
        if (!validateUserAccount(request.user, &validation))
            return reject(AdministrationOutcome::InvalidRequest, u"failed");
        } else if (!stableId(request.targetUserId) || !request.expectedRowVersion)
            return reject(AdministrationOutcome::InvalidRequest,u"failed");
        if (request.operation == AdministrationOperation::ResetPassword && request.targetUserId == context.actorUserId)
            return reject(AdministrationOutcome::Forbidden,u"denied");
        QString passwordUsername = request.user.username;
        if (request.operation == AdministrationOperation::ResetPassword) {
            auto target = m_repository.preparePasswordReset(context,request.targetUserId);
            if (!target) {
                context.auditContext.reasonCode = target.error().diagnosticCode;
                auto logged = m_repository.appendAdministrationAudit(context,request,target.error().code == persistence::DbErrorCode::PermissionDenied ? u"denied" : u"failed");
                return logged ? fromError(target.error()) : fromError(logged.error());
            }
            if (target.value().rowVersion != request.expectedRowVersion)
                return reject(AdministrationOutcome::Conflict,u"conflict");
            passwordUsername = target.value().username;
        }
        if (!m_passwordPolicy.accepts(request.password,passwordUsername))
            return reject(AdministrationOutcome::InvalidRequest,u"failed");
        auto submission = m_passwords.submitCreate(std::move(request.password));
        if (!submission.accepted()
            || detail::waitForPasswordFuture(submission.result, std::chrono::seconds(20),
                m_leaseVerifier) != detail::PasswordFutureWaitResult::Ready)
            return {AdministrationOutcome::ServiceUnavailable};
        try { auto created = submission.result.get(); if (!created.succeeded()) return {AdministrationOutcome::ServiceUnavailable}; password = *created.record; }
        catch (...) { return {AdministrationOutcome::ServiceUnavailable}; }
        // Hashing runs in a bounded pool and can outlast authorization or session validity.
        const QDateTime freshNow = m_now();
        if (!freshNow.isValid() || freshNow.timeSpec() != Qt::UTC) return {AdministrationOutcome::ServiceUnavailable};
        request.nowUtc = std::max(request.nowUtc,freshNow);
        auto fresh = m_sessions.currentSession({request.rawToken,request.nowUtc,false});
        if (fresh.outcome == CurrentSessionOutcome::InvalidSession) return {AdministrationOutcome::InvalidSession};
        if (!fresh.succeeded()) return {AdministrationOutcome::ServiceUnavailable};
        context = {request.projectId,fresh.success->user.userId,fresh.success->authorization.authzVersion,
            fresh.success->session.sessionId,request.nowUtc,fresh.success->authorization.bindings};
        context.auditContext = request.auditContext;
        context.auditContext.sessionId = context.sessionId; context.auditContext.authzVersion = context.actorAuthzVersion;
        if (!canEnterWorkspace()
            || !m_evaluator.allows(context.actorUserId,context.actorBindings,requiredPermission(request.operation,false),resource,request.nowUtc))
            return reject(AdministrationOutcome::Forbidden,u"denied");
        break;
    }
    case AdministrationOperation::UpdateUser:
        request.user.displayName = request.user.displayName.trimmed();
        if (!stableId(request.user.userId) || request.user.displayName.trimmed().isEmpty()
            || request.user.displayName.size() > 256 || !request.expectedRowVersion)
            return reject(AdministrationOutcome::InvalidRequest, u"failed");
        if (request.user.userId == context.actorUserId && !request.user.enabled)
            return reject(AdministrationOutcome::Forbidden, u"denied");
        break;
    case AdministrationOperation::CreateRole:
    case AdministrationOperation::UpdateRole: {
        request.role.name = request.role.name.trimmed();
        request.role.rowVersion = 1; request.role.createdAtUtc = request.role.updatedAtUtc = {};
        if (!validateRoleDefinition(request.role, &validation)
            || (request.operation == AdministrationOperation::UpdateRole && !request.expectedRowVersion))
            return reject(AdministrationOutcome::InvalidRequest, u"failed");
        SubjectRoleScopeBinding scope; scope.scopeType = ScopeType::Project; scope.scopeId = request.projectId;
        // Role definitions are unbound templates. Scope/time is enforced again at each binding grant.
        scope.validFromUtc = request.nowUtc; scope.validUntilUtc = request.nowUtc.addMSecs(1);
        if (request.operation == AdministrationOperation::CreateRole
            && !canDelegatePermissions(context, request.role.permissions | request.role.delegablePermissions, scope))
            return reject(AdministrationOutcome::Forbidden, u"denied");
        break;
    }
    case AdministrationOperation::ListSessions:
    case AdministrationOperation::GetEffectiveAccess:
        if (!stableId(request.targetUserId)) return reject(AdministrationOutcome::InvalidRequest,u"failed");
        break;
    case AdministrationOperation::ListMemberCandidate:
        if (normalizeUsername(request.lookupUsername).isEmpty() || request.lookupUsername.size() > 128)
            return reject(AdministrationOutcome::InvalidRequest,u"failed");
        break;
    case AdministrationOperation::AddProjectMember:
    case AdministrationOperation::RemoveProjectMember:
    case AdministrationOperation::RevokeSession:
        if (!stableId(request.targetUserId) || !request.expectedRowVersion
            || (request.operation == AdministrationOperation::RevokeSession && !stableId(request.sessionId)))
            return reject(AdministrationOutcome::InvalidRequest,u"failed");
        break;
    case AdministrationOperation::CreateBinding:
    case AdministrationOperation::UpdateBinding:
        request.binding.projectId = request.projectId;
        request.binding.rowVersion = 1; request.binding.createdAtUtc = request.binding.updatedAtUtc = {};
        if (!validateSubjectRoleScopeBinding(request.binding, &validation)
            || (request.operation == AdministrationOperation::UpdateBinding && !request.expectedRowVersion))
            return reject(AdministrationOutcome::InvalidRequest, u"failed");
        break; // The repository loads and locks the current role before verifying delegation.
    case AdministrationOperation::CreateSystem:
    case AdministrationOperation::UpdateSystem:
        request.system.projectId = request.projectId;
        request.system.displayName = request.system.displayName.trimmed();
        request.system.rowVersion = request.system.authzVersion = 1;
        request.system.createdAtUtc = request.system.updatedAtUtc = {};
        if (request.system.trustMode.isEmpty()) request.system.trustMode = QStringLiteral("unverified");
        if (!validateSystemSubject(request.system, &validation)
            || (request.operation == AdministrationOperation::UpdateSystem && !request.expectedRowVersion))
            return reject(AdministrationOutcome::InvalidRequest, u"failed");
        break;
    default: break;
    }
    auto mutationLease = mutation(request.operation) && m_mutationFence ? m_mutationFence() : std::shared_ptr<void>{};
    if (mutation(request.operation) && m_mutationFence && !mutationLease) return {AdministrationOutcome::ServiceUnavailable};
    auto result = mutation(request.operation) ? m_repository.mutate(context, request, password)
        : m_repository.read(context, request);
    if (!result) {
        if(archiveRead){context.auditContext.reasonCode=result.error().diagnosticCode;
            auto logged=m_repository.appendAdministrationAudit(context,request,result.error().code==persistence::DbErrorCode::PermissionDenied?u"denied":u"failed");
            if(!logged)return fromError(logged.error());}
        return fromError(result.error());
    }
    auto response = result.takeValue();
    response.minimumPasswordCharacters = m_passwordPolicy.minimumCharacters;
    const QVector<QPair<AdministrationOperation,QString>> operations = {
        {AdministrationOperation::ListUsers,QStringLiteral("listUsers")},{AdministrationOperation::ListRoles,QStringLiteral("listRoles")},
        {AdministrationOperation::ListBindings,QStringLiteral("listBindings")},{AdministrationOperation::ListSystems,QStringLiteral("listSystems")},
        {AdministrationOperation::ListAudit,QStringLiteral("listAudit")},{AdministrationOperation::ListPermissions,QStringLiteral("listPermissions")},
        {AdministrationOperation::ListSessions,QStringLiteral("listSessions")},{AdministrationOperation::GetEffectiveAccess,QStringLiteral("viewAccess")},
        {AdministrationOperation::ListMemberCandidate,QStringLiteral("lookupMemberCandidate")},
        {AdministrationOperation::CreateUser,QStringLiteral("createUser")},{AdministrationOperation::UpdateUser,QStringLiteral("updateUser")},
        {AdministrationOperation::CreateRole,QStringLiteral("createRole")},{AdministrationOperation::UpdateRole,QStringLiteral("updateRole")},
        {AdministrationOperation::CreateBinding,QStringLiteral("createBinding")},{AdministrationOperation::UpdateBinding,QStringLiteral("updateBinding")},
        {AdministrationOperation::CreateSystem,QStringLiteral("createSystem")},{AdministrationOperation::UpdateSystem,QStringLiteral("updateSystem")},
        {AdministrationOperation::ResetPassword,QStringLiteral("resetPassword")},{AdministrationOperation::RevokeSession,QStringLiteral("revokeSession")},
        {AdministrationOperation::AddProjectMember,QStringLiteral("addProjectMember")},{AdministrationOperation::RemoveProjectMember,QStringLiteral("removeProjectMember")}};
    for (const auto &operation : operations) {
        const bool engineering = m_evaluator.allows(context.actorUserId,context.actorBindings,u"workspace.engineering.enter",resource,context.nowUtc);
        const bool diagnostics = !mutation(operation.first) && operation.first != AdministrationOperation::ListMemberCandidate
            && m_evaluator.allows(context.actorUserId,context.actorBindings,u"workspace.diagnostics.enter",resource,context.nowUtc);
        if ((engineering || diagnostics) && m_evaluator.allows(context.actorUserId,context.actorBindings,requiredPermission(operation.first,false),resource,context.nowUtc)
            && (operation.first != AdministrationOperation::GetEffectiveAccess
                || m_evaluator.allows(context.actorUserId,context.actorBindings,u"iam.role.read",resource,context.nowUtc)))
            response.availableActions.push_back(operation.second);
    }
    if (response.availableActions.contains(QStringLiteral("listAudit"))
        && m_evaluator.allows(context.actorUserId,context.actorBindings,u"audit.export",resource,context.nowUtc))
        response.availableActions.push_back(QStringLiteral("exportAudit"));
    const bool auditWorkspace = m_evaluator.allows(context.actorUserId,context.actorBindings,u"workspace.engineering.enter",resource,context.nowUtc)
        || m_evaluator.allows(context.actorUserId,context.actorBindings,u"workspace.diagnostics.enter",resource,context.nowUtc);
    if (auditWorkspace && m_evaluator.allows(context.actorUserId,context.actorBindings,u"audit.instance.read",resource,context.nowUtc)) {
        response.availableActions.push_back(QStringLiteral("listInstanceAudit"));
        if (m_evaluator.allows(context.actorUserId,context.actorBindings,u"audit.instance.export",resource,context.nowUtc))
            response.availableActions.push_back(QStringLiteral("exportInstanceAudit"));
    }
    return response;
}
} // namespace powercommscada::identity
