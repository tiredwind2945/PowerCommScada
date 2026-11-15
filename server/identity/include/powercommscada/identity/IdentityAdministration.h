#pragma once

#include "powercommscada/identity/AuthorizationModels.h"
#include "powercommscada/identity/IdentityAccount.h"
#include "powercommscada/identity/PasswordVerificationExecutor.h"
#include "powercommscada/identity/PasswordPolicy.h"
#include "powercommscada/identity/SessionService.h"
#include "powercommscada/identity/audit/AuditContext.h"
#include "powercommscada/identity/audit/ArchivedAuditEvidence.h"
#include <QJsonObject>
#include <functional>

namespace powercommscada::identity {

struct SystemSubject {
    QString systemId;
    QString projectId;
    QString displayName;
    QString nodeId;
    QString channelId;
    QString peerIdentity;
    QString trustMode;
    bool enabled = false;
    quint64 authzVersion = 1;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
};

struct IdentityAuditRecord {
    QString auditId;
    QString projectId;
    QString actorId;
    QString action;
    QString subjectType;
    QString subjectId;
    QString outcome;
    QDateTime occurredAtUtc;
    QJsonObject details;
    QString moduleId = QStringLiteral("identity");
    audit::AuditContext auditContext;
    QByteArray payloadSha256;
    QString stableId;
};

struct ManagedSession {
    QString sessionId;
    QString userId;
    QDateTime issuedAtUtc;
    QDateTime lastActivityAtUtc;
    QDateTime idleExpiresAtUtc;
    QDateTime absoluteExpiresAtUtc;
    QDateTime revokedAtUtc;
    quint64 rowVersion = 1;
    bool currentSession = false;
};

struct EffectiveAccess {
    SubjectRoleScopeBinding binding;
    RoleDefinition role;
    QString state;
};

enum class AdministrationOperation {
    ListUsers, ListRoles, ListBindings, ListSystems, ListAudit, ListPermissions,
    ListSessions, GetEffectiveAccess, ListMemberCandidate, ListCapabilities,
    PrepareArchivedAudit, CompleteArchivedAudit,
    CreateUser, UpdateUser, CreateRole, UpdateRole, CreateBinding, UpdateBinding,
    CreateSystem, UpdateSystem, ResetPassword, RevokeSession,
    AddProjectMember, RemoveProjectMember
};

struct AdministrationRequest {
    QString rawToken;
    QDateTime nowUtc;
    QString projectId;
    AdministrationOperation operation = AdministrationOperation::ListUsers;
    int limit = 50;
    QString after;
    QString throughAuditId;
    bool auditDescending = false;
    QDateTime fromUtc;
    QDateTime untilUtc;
    QString actorId;
    QString action;
    QString outcome;
    QString subjectId;
    bool exportAudit = false;
    quint64 expectedRowVersion = 0;
    UserAccount user;
    QString password;
    RoleDefinition role;
    SubjectRoleScopeBinding binding;
    SystemSubject system;
    QString targetUserId;
    QString sessionId;
    QString search;
    QString userStatus = QStringLiteral("all");
    audit::AuditContext auditContext;
    QString lookupUsername;
    QString auditModuleId;
    QString auditRequestId;
    QString auditTaskId;
    QString auditCommandId;
    QString auditReasonCode;
    QString auditSourceId;
    QString auditConfigRevision;
    QString relatedUserId;
    QString auditScope = QStringLiteral("project");
    QString auditCategory,auditLevel;
    QString receiptAuditId;
    audit::ArchiveLookupStatus archiveLookupStatus=audit::ArchiveLookupStatus::Unavailable;
    std::optional<audit::ArchivedAuditEvidence> archivedEvidence;
};

enum class AdministrationOutcome {
    Success, InvalidRequest, InvalidSession, Forbidden, NotFound, Conflict,
    ServiceUnavailable
};

struct AdministrationResult {
    AdministrationOutcome outcome = AdministrationOutcome::ServiceUnavailable;
    QVector<UserAccount> users;
    QVector<RoleDefinition> roles;
    QVector<SubjectRoleScopeBinding> bindings;
    QVector<SystemSubject> systems;
    QVector<IdentityAuditRecord> audit;
    QStringList permissions;
    QString nextAfter;
    QString throughAuditId;
    QString diagnosticCode;
    QVector<ManagedSession> sessions;
    QVector<EffectiveAccess> effectiveAccess;
    QStringList availableActions;
    int minimumPasswordCharacters = 15;
    std::optional<audit::ArchivedAuditEvidence> archivedEvidence;
    bool succeeded() const { return outcome == AdministrationOutcome::Success; }
};

struct AdministrationContext {
    QString projectId;
    QString actorUserId;
    quint64 actorAuthzVersion = 0;
    QString sessionId;
    QDateTime nowUtc;
    QVector<RoleBinding> actorBindings;
    audit::AuditContext auditContext;
};

class IIdentityAdministrationRepository {
public:
    virtual ~IIdentityAdministrationRepository() = default;
    virtual persistence::DbResult<AdministrationResult> read(
        const AdministrationContext &context, const AdministrationRequest &request) = 0;
    virtual persistence::DbResult<AdministrationResult> mutate(
        const AdministrationContext &context, const AdministrationRequest &request,
        const std::optional<StoredPasswordHash> &password) = 0;
    /// Internal preflight: verifies reset authority in every current membership before hashing.
    virtual persistence::DbResult<UserAccount> preparePasswordReset(
        const AdministrationContext &context, QStringView userId)
    { Q_UNUSED(context); Q_UNUSED(userId); return persistence::DbResult<UserAccount>::failure({
        persistence::DbErrorCode::Unavailable,QStringLiteral("仓储不支持密码恢复预检"),QStringLiteral("IAM_RESET_PREFLIGHT_UNSUPPORTED"),false}); }
    virtual persistence::DbResult<void> appendAuthenticationAudit(
        QStringView action, QStringView userId, QStringView outcome,
        const QDateTime &nowUtc) = 0;
    virtual persistence::DbResult<void> appendAuthenticationAuditWithContext(
        QStringView action, QStringView userId, QStringView outcome,
        const QDateTime &nowUtc, const audit::AuditContext &context)
    { Q_UNUSED(context); return appendAuthenticationAudit(action,userId,outcome,nowUtc); }
    virtual persistence::DbResult<void> appendAdministrationAudit(
        const AdministrationContext &context, const AdministrationRequest &request,
        QStringView outcome) = 0;
};

class IdentityAdministrationService final {
public:
    IdentityAdministrationService(IIdentityAdministrationRepository &repository,
        SessionService &sessions, IPasswordVerificationExecutor &passwords,
        std::function<QDateTime()> now = [] { return QDateTime::currentDateTimeUtc(); },
        PasswordPolicy passwordPolicy = {});
    AdministrationResult execute(AdministrationRequest request);
    void setAuthorizationMutationFence(AuthorizationMutationFence fence) { m_mutationFence = std::move(fence); }
    void setAuthorizationLeaseVerifier(std::function<bool()> verifier) { m_leaseVerifier = std::move(verifier); }
private:
    IIdentityAdministrationRepository &m_repository;
    SessionService &m_sessions;
    IPasswordVerificationExecutor &m_passwords;
    AuthorizationEvaluator m_evaluator;
    std::function<QDateTime()> m_now;
    PasswordPolicy m_passwordPolicy;
    AuthorizationMutationFence m_mutationFence;
    std::function<bool()> m_leaseVerifier;
};

bool validateSystemSubject(const SystemSubject &subject, QString *error = nullptr);
bool validateIdentityAuditRecord(const IdentityAuditRecord &record, QString *error = nullptr);
/// Each delegated action and its scope/validity must be covered by one actor binding
/// containing iam.role.manage and the action in its explicit delegable set.
bool canDelegatePermissions(const AdministrationContext &context,
    const QSet<QString> &permissions, const SubjectRoleScopeBinding &target);
bool canAssignExecutionPermissions(const AdministrationContext &context,
    const QSet<QString> &permissions, const SubjectRoleScopeBinding &target);
const QSet<QString> &minimumIdentityAdministratorPermissions();
bool isRecoverableIdentityAdministrator(const RoleDefinition &role);
QString administrationActionName(AdministrationOperation operation);

} // namespace powercommscada::identity
