#include "powercommscada/identity/IdentityAdministration.h"
#include "powercommscada/identity/UserLookupService.h"
#include <QJsonArray>
#include <QTest>
#include <stdexcept>
using namespace powercommscada;
using namespace powercommscada::identity;
using persistence::DbResult;
namespace {
const auto now = QDateTime::fromString(QStringLiteral("2026-10-13T02:00:00.000Z"),Qt::ISODateWithMs);
RoleBinding grant(QSet<QString> permissions)
{
    RoleBinding binding; binding.subjectId = QStringLiteral("admin"); binding.roleId = QStringLiteral("admin-role");
    binding.projectId = binding.scopeId = QStringLiteral("project"); binding.permissions = std::move(permissions);
    binding.delegablePermissions = binding.permissions;
    return binding;
}
class Identities final : public IIdentityRepository {
public:
    LoginIdentityRecord identity;
    Identities() { identity.user = {QStringLiteral("admin"),QStringLiteral("admin"),QStringLiteral("admin"),QStringLiteral("Admin"),true,false,1,1,now.addDays(-1),now.addSecs(-1)}; }
    DbResult<LoginIdentityRecord> create(const LoginIdentityRecord &record) override { return DbResult<LoginIdentityRecord>::success(record); }
    DbResult<std::optional<LoginIdentityRecord>> findForLogin(QStringView) override { return DbResult<std::optional<LoginIdentityRecord>>::success(identity); }
    DbResult<std::optional<LoginIdentityRecord>> findById(QStringView) override { return DbResult<std::optional<LoginIdentityRecord>>::success(identity); }
};
class Authorizations final : public IAuthorizationRepository {
public:
    int directoryReads = 0;
    AuthorizationSnapshot snapshot{1,{grant({QStringLiteral("iam.user.manage"),QStringLiteral("iam.user.read"),QStringLiteral("iam.role.manage"),QStringLiteral("iam.role.read"),QStringLiteral("iam.system.read"),QStringLiteral("iam.user.reset_password"),QStringLiteral("iam.member.manage"),QStringLiteral("iam.session.read"),QStringLiteral("iam.session.revoke"),QStringLiteral("audit.read"),QStringLiteral("audit.export"),QStringLiteral("workspace.engineering.enter"),QStringLiteral("point.read")})}};
    DbResult<RoleDefinition> createRole(const RoleDefinition &r) override { return DbResult<RoleDefinition>::success(r); }
    DbResult<SubjectRoleScopeBinding> createBinding(const SubjectRoleScopeBinding &b) override { return DbResult<SubjectRoleScopeBinding>::success(b); }
    DbResult<AuthorizationSnapshot> loadForHumanUser(QStringView) override { return DbResult<AuthorizationSnapshot>::success(snapshot); }
    DbResult<QVector<UserAccount>> listUsersForProject(QStringView,QStringView,int,const QDateTime &) override {
        ++directoryReads;
        return DbResult<QVector<UserAccount>>::success({UserAccount{QStringLiteral("admin"),QStringLiteral("admin"),
            QStringLiteral("admin"),QStringLiteral("Admin"),true,false,1,1,now.addDays(-1),now.addSecs(-1)}});
    }
};
class Sessions final : public ISessionRepository {
public:
    SessionRecord session;
    DbResult<SessionRecord> create(const SessionRecord &s) override { session = s; return DbResult<SessionRecord>::success(s); }
    DbResult<std::optional<SessionRecord>> findByTokenHash(QByteArrayView) override { return DbResult<std::optional<SessionRecord>>::success(session); }
    DbResult<SessionRecord> recordActivity(QStringView,quint64,const QDateTime &at,const QDateTime &until) override {
        session.lastActivityAtUtc = at; session.idleExpiresAtUtc = until; ++session.rowVersion; return DbResult<SessionRecord>::success(session);
    }
    DbResult<SessionRecord> revokeByTokenHash(QByteArrayView,const QDateTime &,QStringView) override { return DbResult<SessionRecord>::success(session); }
    DbResult<quint64> revokeAllForUser(QStringView,const QDateTime &,QStringView) override { return DbResult<quint64>::success(0); }
};
class Passwords final : public IPasswordVerificationExecutor {
public:
    int submissions = 0; std::function<void()> afterHash;
    PasswordVerificationSubmission submit(QString,StoredPasswordHash) override { return {}; }
    PasswordHashSubmission submitCreate(QString password) override {
        ++submissions; Q_ASSERT(password.size() >= 12);
        if (afterHash) afterHash();
        std::promise<PasswordHashCreation> promise; auto future = promise.get_future();
        StoredPasswordHash hash{PasswordHasher::algorithmId(),1,600000,QByteArray(16,'s'),QByteArray(32,'h'),QStringLiteral("pepper")};
        promise.set_value({PasswordHashError::None,hash});
        return {PasswordVerificationSubmitStatus::Accepted,std::move(future)};
    }
};
class Repository final : public IIdentityAdministrationRepository {
public:
    int reads = 0,mutations = 0,rejections = 0; std::optional<persistence::DbError> error;
    std::function<void()> beforeMutate;
    bool failAudit = false; bool denyResetPreflight = false; AdministrationContext captured; AdministrationRequest saved;
    DbResult<UserAccount> preparePasswordReset(const AdministrationContext &,QStringView userId) override {
        if (denyResetPreflight) return DbResult<UserAccount>::failure({persistence::DbErrorCode::PermissionDenied,{},QStringLiteral("OTHER_PROJECT_RESET_DENIED"),false});
        UserAccount user; user.userId = userId.toString(); user.username = QStringLiteral("operator-username"); user.rowVersion = 2;
        return DbResult<UserAccount>::success(user);
    }
    DbResult<AdministrationResult> read(const AdministrationContext &c,const AdministrationRequest &r) override {
        ++reads; captured = c; saved = r; return DbResult<AdministrationResult>::success({AdministrationOutcome::Success});
    }
    DbResult<AdministrationResult> mutate(const AdministrationContext &c,const AdministrationRequest &r,const std::optional<StoredPasswordHash> &) override {
        ++mutations; captured = c; saved = r; if (beforeMutate) beforeMutate();
        if (error) return DbResult<AdministrationResult>::failure(*error);
        return DbResult<AdministrationResult>::success({AdministrationOutcome::Success});
    }
    DbResult<void> appendAuthenticationAudit(QStringView,QStringView,QStringView,const QDateTime &) override { return DbResult<void>::success(); }
    DbResult<void> appendAdministrationAudit(const AdministrationContext &,const AdministrationRequest &,QStringView) override {
        ++rejections; if (failAudit) return DbResult<void>::failure({persistence::DbErrorCode::Unavailable,{},QStringLiteral("audit-failed"),false}); return DbResult<void>::success();
    }
};
struct Fixture {
    Identities identities; Authorizations authorizations; Sessions sessions; Passwords passwords; Repository repository;
    SessionService sessionService{identities,authorizations,sessions,{}};
    IdentityAdministrationService service{repository,sessionService,passwords,[] { return now; }};
    IssuedSession issued;
    Fixture() { issued = *SessionTokenService{}.issue(identities.identity.user,now.addSecs(-60)); sessions.session = issued.record; }
    AdministrationRequest request(AdministrationOperation operation) {
        AdministrationRequest r; r.rawToken = issued.rawToken; r.projectId = QStringLiteral("project"); r.nowUtc = now; r.operation = operation; return r;
    }
    AdministrationRequest createUser() {
        auto r = request(AdministrationOperation::CreateUser); r.user.userId = QStringLiteral("new-user");
        r.user.username = QStringLiteral("newuser"); r.user.displayName = QStringLiteral("New User");
        r.password = QStringLiteral("Secure-Password-123"); return r;
    }
};
}
class TestIdentityAdministration final : public QObject {
    Q_OBJECT
private slots:
    void delegationUsesOneBindingPerAction();
    void delegationCannotExpandScopeOrValidity();
    void explicitDelegationDoesNotGrantExecutionOrSelfEscalation();
    void recoveryAndMembershipUseIndependentPermissions();
    void capabilitiesPermitNoIamActions();
    void minimumAdministratorRequiresExecutionAndDelegation();
    void rejectedActionsAreAuditedBeforeHashing();
    void rechecksSessionAfterHashing();
    void forwardsFreshContextAndMapsConflict();
    void exportRequiresReadAndExportPermissions();
    void instanceAuditRequiresSeparateScopedPermissions();
    void workspaceEntryIsAnAdditionalScopedRequirement();
    void legacyUserDirectoryRequiresEntryInTheSameProject();
    void rejectsUnsafeAuditAndInvalidSystems();
    void mutationFenceStartsAfterAuthorizationAndSpansRepositoryOutcome();
    void lostLeaseAtPasswordCreationCannotMutate_data();
    void lostLeaseAtPasswordCreationCannotMutate();
};
void TestIdentityAdministration::delegationUsesOneBindingPerAction()
{
    AdministrationContext context; context.actorUserId = QStringLiteral("admin"); context.projectId = QStringLiteral("project"); context.nowUtc = now;
    context.actorBindings = {grant({QStringLiteral("iam.role.manage")}),grant({QStringLiteral("point.read")})};
    SubjectRoleScopeBinding target; target.scopeId = context.projectId;
    QVERIFY(!canDelegatePermissions(context,{QStringLiteral("point.read")},target));
    context.actorBindings[0].permissions.insert(QStringLiteral("point.read"));
    context.actorBindings[0].delegablePermissions.insert(QStringLiteral("point.read"));
    QVERIFY(canDelegatePermissions(context,{QStringLiteral("point.read")},target));
    context.actorBindings[0].enabled = false;
    QVERIFY(!canDelegatePermissions(context,{QStringLiteral("point.read")},target));
}
void TestIdentityAdministration::delegationCannotExpandScopeOrValidity()
{
    AdministrationContext context; context.actorUserId = QStringLiteral("admin"); context.projectId = QStringLiteral("project"); context.nowUtc = now;
    auto binding = grant({QStringLiteral("iam.role.manage"),QStringLiteral("point.read")});
    binding.scopeType = ScopeType::Station; binding.scopeId = QStringLiteral("station-a");
    binding.validFrom = now.addSecs(-60); binding.validUntil = now.addSecs(60); context.actorBindings = {binding};
    SubjectRoleScopeBinding target; target.scopeType = ScopeType::Station; target.scopeId = QStringLiteral("station-a");
    target.validFromUtc = now; target.validUntilUtc = now.addSecs(30);
    QVERIFY(canDelegatePermissions(context,{QStringLiteral("point.read")},target));
    target.scopeId = QStringLiteral("station-b"); QVERIFY(!canDelegatePermissions(context,{QStringLiteral("point.read")},target));
    target.scopeId = QStringLiteral("station-a"); target.validUntilUtc = {};
    QVERIFY(!canDelegatePermissions(context,{QStringLiteral("point.read")},target));
    target.validUntilUtc = now.addSecs(30); target.validFromUtc = now.addSecs(-61);
    QVERIFY(!canDelegatePermissions(context,{QStringLiteral("point.read")},target));
}
void TestIdentityAdministration::explicitDelegationDoesNotGrantExecutionOrSelfEscalation()
{
    AdministrationContext context; context.actorUserId = QStringLiteral("admin"); context.projectId = QStringLiteral("project"); context.nowUtc = now;
    auto actor = grant({QStringLiteral("iam.role.manage")}); actor.delegablePermissions = {QStringLiteral("control.request")}; context.actorBindings = {actor};
    SubjectRoleScopeBinding target; target.projectId = target.scopeId = context.projectId; target.subjectId = QStringLiteral("operator");
    QVERIFY(canDelegatePermissions(context,{QStringLiteral("control.request")},target));
    QVERIFY(canAssignExecutionPermissions(context,{QStringLiteral("control.request")},target));
    ResourceContext resource; resource.projectId = context.projectId;
    QVERIFY(!AuthorizationEvaluator{}.allows(context.actorUserId,context.actorBindings,u"control.request",resource,now));
    target.subjectId = context.actorUserId;
    QVERIFY(!canAssignExecutionPermissions(context,{QStringLiteral("control.request")},target));
    context.actorBindings[0].permissions.insert(QStringLiteral("control.request"));
    QVERIFY(canAssignExecutionPermissions(context,{QStringLiteral("control.request")},target));
    context.actorBindings[0].delegablePermissions.clear();
    QVERIFY(!canDelegatePermissions(context,{QStringLiteral("control.request")},target));
}
void TestIdentityAdministration::recoveryAndMembershipUseIndependentPermissions()
{
    Fixture f; auto reset = f.request(AdministrationOperation::ResetPassword); reset.targetUserId = QStringLiteral("operator"); reset.expectedRowVersion = 2; reset.password = QStringLiteral("Temporary-Recovery-123");
    f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("iam.user.reset_password"));
    QCOMPARE(f.service.execute(reset).outcome,AdministrationOutcome::Forbidden); QCOMPARE(f.passwords.submissions,0);
    f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("iam.user.reset_password"));
    f.repository.denyResetPreflight = true;
    QCOMPARE(f.service.execute(reset).outcome,AdministrationOutcome::Forbidden); QCOMPARE(f.passwords.submissions,0);
    f.repository.denyResetPreflight = false;
    const auto goodPassword = reset.password; reset.password = QStringLiteral("operator-username");
    QCOMPARE(f.service.execute(reset).outcome,AdministrationOutcome::InvalidRequest); QCOMPARE(f.passwords.submissions,0);
    reset.password = goodPassword;
    QVERIFY(f.service.execute(reset).succeeded()); QCOMPARE(f.repository.saved.targetUserId,QStringLiteral("operator")); QCOMPARE(f.passwords.submissions,1);
    auto member = f.request(AdministrationOperation::AddProjectMember); member.targetUserId = QStringLiteral("operator"); member.expectedRowVersion = 2;
    f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("iam.member.manage"));
    QCOMPARE(f.service.execute(member).outcome,AdministrationOutcome::Forbidden);
    f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("iam.member.manage")); QVERIFY(f.service.execute(member).succeeded());
    auto session = f.request(AdministrationOperation::RevokeSession); session.targetUserId = QStringLiteral("operator"); session.sessionId = QStringLiteral("session-other"); session.expectedRowVersion = 3;
    f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("iam.session.revoke"));
    QCOMPARE(f.service.execute(session).outcome,AdministrationOutcome::Forbidden);
    f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("iam.session.revoke")); QVERIFY(f.service.execute(session).succeeded());
}
void TestIdentityAdministration::capabilitiesPermitNoIamActions()
{
    Fixture f; f.authorizations.snapshot.bindings = {grant({QStringLiteral("workspace.diagnostics.enter")})};
    auto response = f.service.execute(f.request(AdministrationOperation::ListCapabilities)); QVERIFY(response.succeeded()); QVERIFY(response.availableActions.isEmpty());
    QCOMPARE(f.service.execute(f.request(AdministrationOperation::ListUsers)).outcome,AdministrationOutcome::Forbidden);
    f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("iam.role.read"));
    response = f.service.execute(f.request(AdministrationOperation::ListCapabilities)); QVERIFY(response.availableActions.contains(QStringLiteral("listRoles"))); QVERIFY(!response.availableActions.contains(QStringLiteral("createRole")));
    QVERIFY(f.service.execute(f.request(AdministrationOperation::ListRoles)).succeeded());
}
void TestIdentityAdministration::minimumAdministratorRequiresExecutionAndDelegation()
{
    RoleDefinition role; role.enabled = true; role.permissions = minimumIdentityAdministratorPermissions();
    QVERIFY(!isRecoverableIdentityAdministrator(role)); role.delegablePermissions = role.permissions;
    QVERIFY(isRecoverableIdentityAdministrator(role));
    role.delegablePermissions.remove(QStringLiteral("iam.role.manage")); QVERIFY(!isRecoverableIdentityAdministrator(role));
    role.delegablePermissions = minimumIdentityAdministratorPermissions(); role.permissions.remove(QStringLiteral("iam.user.read"));
    QVERIFY(!isRecoverableIdentityAdministrator(role));
    Fixture f; auto reset = f.request(AdministrationOperation::ResetPassword); reset.targetUserId = QStringLiteral("admin");
    reset.expectedRowVersion = 1; reset.password = QStringLiteral("Temporary-Recovery-123");
    QCOMPARE(f.service.execute(reset).outcome,AdministrationOutcome::Forbidden); QCOMPARE(f.passwords.submissions,0);
}
void TestIdentityAdministration::rejectedActionsAreAuditedBeforeHashing()
{
    Fixture f; f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("iam.user.manage"));
    QCOMPARE(f.service.execute(f.createUser()).outcome,AdministrationOutcome::Forbidden);
    QCOMPARE(f.passwords.submissions,0); QCOMPARE(f.repository.mutations,0); QCOMPARE(f.repository.rejections,1);
    f.repository.failAudit = true;
    QCOMPARE(f.service.execute(f.createUser()).outcome,AdministrationOutcome::ServiceUnavailable);
    auto disable = f.request(AdministrationOperation::UpdateUser); disable.user.userId = QStringLiteral("admin");
    disable.user.displayName = QStringLiteral("Admin"); disable.user.enabled = false; disable.expectedRowVersion = 1;
    f.repository.failAudit = false; f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("iam.user.manage"));
    QCOMPARE(f.service.execute(disable).outcome,AdministrationOutcome::Forbidden); QCOMPARE(f.repository.mutations,0);
}
void TestIdentityAdministration::rechecksSessionAfterHashing()
{
    Fixture f; f.passwords.afterHash = [&] { f.identities.identity.user.enabled = false; };
    QCOMPARE(f.service.execute(f.createUser()).outcome,AdministrationOutcome::InvalidSession);
    QCOMPARE(f.passwords.submissions,1); QCOMPARE(f.repository.mutations,0);
    Fixture g; g.passwords.afterHash = [&] {
        g.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("workspace.engineering.enter"));
    };
    QCOMPARE(g.service.execute(g.createUser()).outcome,AdministrationOutcome::Forbidden);
    QCOMPARE(g.passwords.submissions,1); QCOMPARE(g.repository.mutations,0); QCOMPARE(g.repository.rejections,1);
}
void TestIdentityAdministration::forwardsFreshContextAndMapsConflict()
{
    Fixture f; auto created = f.service.execute(f.createUser()); QVERIFY(created.succeeded());
    QCOMPARE(f.repository.saved.user.passwordChangeRequired,false); QCOMPARE(f.repository.saved.user.normalizedUsername,QStringLiteral("newuser"));
    QVERIFY(f.repository.saved.password.isEmpty()); QCOMPARE(f.repository.captured.actorUserId,QStringLiteral("admin"));
    QCOMPARE(f.repository.captured.actorAuthzVersion,quint64(1)); QCOMPARE(f.repository.captured.sessionId,f.issued.record.sessionId);
    f.repository.error = persistence::DbError{persistence::DbErrorCode::Conflict,{},QStringLiteral("IAM_ROW_VERSION_CONFLICT"),false};
    auto update = f.request(AdministrationOperation::UpdateUser); update.user.userId = QStringLiteral("other");
    update.user.displayName = QStringLiteral("Other"); update.expectedRowVersion = 2;
    auto conflict = f.service.execute(update); QCOMPARE(conflict.outcome,AdministrationOutcome::Conflict);
    QCOMPARE(conflict.diagnosticCode,QStringLiteral("IAM_ROW_VERSION_CONFLICT")); QCOMPARE(f.repository.saved.expectedRowVersion,quint64(2));
}
void TestIdentityAdministration::exportRequiresReadAndExportPermissions()
{
    Fixture f; auto request = f.request(AdministrationOperation::ListAudit); request.exportAudit = true;
    f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("audit.read"));
    QCOMPARE(f.service.execute(request).outcome,AdministrationOutcome::Forbidden); QCOMPARE(f.repository.reads,0);
    f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("audit.read"));
    f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("audit.export"));
    QCOMPARE(f.service.execute(request).outcome,AdministrationOutcome::Forbidden);
    f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("audit.export"));
    QVERIFY(f.service.execute(request).succeeded()); QCOMPARE(f.repository.reads,1);
}
void TestIdentityAdministration::instanceAuditRequiresSeparateScopedPermissions()
{
    Fixture f;auto request=f.request(AdministrationOperation::ListAudit);request.auditScope="instance";
    QCOMPARE(f.service.execute(request).outcome,AdministrationOutcome::Forbidden);QCOMPARE(f.repository.reads,0);
    auto &permissions=f.authorizations.snapshot.bindings[0].permissions;
    permissions.insert("audit.instance.read");
    auto result=f.service.execute(request);QVERIFY(result.succeeded());QVERIFY(result.availableActions.contains("listInstanceAudit"));
    QVERIFY(!result.availableActions.contains("exportInstanceAudit"));
    request.exportAudit=true;QCOMPARE(f.service.execute(request).outcome,AdministrationOutcome::Forbidden);
    permissions.insert("audit.instance.export");QVERIFY(f.service.execute(request).succeeded());
    permissions.remove("audit.instance.read");QCOMPARE(f.service.execute(request).outcome,AdministrationOutcome::Forbidden);
    auto other=grant({"audit.instance.read"});other.projectId=other.scopeId="other-project";
    f.authorizations.snapshot.bindings.push_back(other);QCOMPARE(f.service.execute(request).outcome,AdministrationOutcome::Forbidden);
    request=f.request(AdministrationOperation::ListUsers);request.auditScope="instance";
    QCOMPARE(f.service.execute(request).outcome,AdministrationOutcome::InvalidRequest);
}
void TestIdentityAdministration::workspaceEntryIsAnAdditionalScopedRequirement()
{
    Fixture f; auto &permissions = f.authorizations.snapshot.bindings[0].permissions;
    permissions.remove(QStringLiteral("workspace.engineering.enter"));
    QCOMPARE(f.service.execute(f.createUser()).outcome,AdministrationOutcome::Forbidden);
    QCOMPARE(f.repository.mutations,0); QCOMPARE(f.passwords.submissions,0); QCOMPARE(f.repository.rejections,1);
    auto audit = f.request(AdministrationOperation::ListAudit);
    QCOMPARE(f.service.execute(audit).outcome,AdministrationOutcome::Forbidden);
    permissions.insert(QStringLiteral("workspace.diagnostics.enter"));
    QVERIFY(f.service.execute(audit).succeeded()); QCOMPARE(f.repository.reads,1);
    audit.exportAudit = true; QVERIFY(f.service.execute(audit).succeeded());
    QCOMPARE(f.service.execute(f.createUser()).outcome,AdministrationOutcome::Forbidden);
    // An entry grant in another project cannot satisfy this request's workspace gate.
    permissions.remove(QStringLiteral("workspace.diagnostics.enter"));
    auto other = grant({QStringLiteral("workspace.engineering.enter"),QStringLiteral("workspace.diagnostics.enter")});
    other.projectId = other.scopeId = QStringLiteral("other-project");
    f.authorizations.snapshot.bindings.push_back(other);
    QCOMPARE(f.service.execute(audit).outcome,AdministrationOutcome::Forbidden);
    QCOMPARE(f.repository.reads,2);
}
void TestIdentityAdministration::legacyUserDirectoryRequiresEntryInTheSameProject()
{
    Fixture f; UserLookupService legacy{f.identities,f.authorizations,f.sessionService};
    UserLookupRequest lookup{f.issued.rawToken,QStringLiteral("project"),QStringLiteral("admin"),now};
    UserDirectoryRequest directory{f.issued.rawToken,QStringLiteral("project"),{},20,now};
    f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("workspace.engineering.enter"));
    QCOMPARE(legacy.lookup(lookup).outcome,UserLookupOutcome::Forbidden);
    QCOMPARE(legacy.list(directory).outcome,UserLookupOutcome::Forbidden);
    QCOMPARE(f.authorizations.directoryReads,0);
    auto other = grant({QStringLiteral("workspace.ops.enter")});
    other.projectId = other.scopeId = QStringLiteral("other-project");
    f.authorizations.snapshot.bindings.push_back(other);
    QCOMPARE(legacy.lookup(lookup).outcome,UserLookupOutcome::Forbidden);
    QCOMPARE(legacy.list(directory).outcome,UserLookupOutcome::Forbidden);
    QCOMPARE(f.authorizations.directoryReads,0);
    f.authorizations.snapshot.bindings[0].permissions.insert(QStringLiteral("workspace.ops.enter"));
    auto user = legacy.lookup(lookup); QCOMPARE(user.outcome,UserLookupOutcome::Success);
    QVERIFY(user.user); QCOMPARE(user.user->userId,QStringLiteral("admin"));
    auto page = legacy.list(directory); QCOMPARE(page.outcome,UserLookupOutcome::Success);
    QCOMPARE(page.users.size(),1); QCOMPARE(f.authorizations.directoryReads,1);
    f.authorizations.snapshot.bindings[0].permissions.remove(QStringLiteral("iam.user.read"));
    QCOMPARE(legacy.lookup(lookup).outcome,UserLookupOutcome::Forbidden);
    QCOMPARE(legacy.list(directory).outcome,UserLookupOutcome::Forbidden);
    QCOMPARE(f.authorizations.directoryReads,1);
}
void TestIdentityAdministration::rejectsUnsafeAuditAndInvalidSystems()
{
    SystemSubject system; system.systemId = QStringLiteral("upstream"); system.projectId = QStringLiteral("project");
    system.displayName = QStringLiteral("上级主体"); system.trustMode = QStringLiteral("unverified");
    QVERIFY(validateSystemSubject(system)); system.trustMode = QStringLiteral("certificate_fingerprint");
    QVERIFY(!validateSystemSubject(system)); system.peerIdentity = QString(64,QLatin1Char('a')); QVERIFY(validateSystemSubject(system));
    system.trustMode="internal_rules";system.peerIdentity="scada.rules";QVERIFY(validateSystemSubject(system));
    system.nodeId="node";QVERIFY(!validateSystemSubject(system));system.nodeId.clear();system.peerIdentity="external";QVERIFY(!validateSystemSubject(system));
    IdentityAuditRecord audit{QStringLiteral("1"),QStringLiteral("project"),QStringLiteral("admin"),QStringLiteral("iam.role.update"),QStringLiteral("role"),QStringLiteral("role-a"),QStringLiteral("success"),now,{}};
    audit.details.insert(QStringLiteral("permissions"),QJsonArray{QStringLiteral("point.read")}); QVERIFY(validateIdentityAuditRecord(audit));
    audit.details.insert(QStringLiteral("password"),QStringLiteral("secret")); QVERIFY(!validateIdentityAuditRecord(audit));
    audit.details.remove(QStringLiteral("password")); audit.details.insert(QStringLiteral("scopeId"),QStringLiteral("/private/raw-path")); QVERIFY(!validateIdentityAuditRecord(audit));
    audit.details.remove(QStringLiteral("scopeId")); audit.details.insert(QStringLiteral("permissions"),QJsonArray{QStringLiteral("arbitrary.action")}); QVERIFY(!validateIdentityAuditRecord(audit));
}
void TestIdentityAdministration::mutationFenceStartsAfterAuthorizationAndSpansRepositoryOutcome()
{
    Fixture f; int starts=0,ends=0; bool closed=false;
    f.service.setAuthorizationMutationFence([&] { ++starts; closed=true; return std::shared_ptr<void>(new int(1),[&](void *p){delete static_cast<int *>(p);closed=false;++ends;}); });
    f.repository.beforeMutate=[&]{QVERIFY(closed);};
    auto read=f.request(AdministrationOperation::ListRoles); QVERIFY(f.service.execute(read).succeeded()); QCOMPARE(starts,0);
    auto invalid=f.createUser();invalid.password="short";QCOMPARE(f.service.execute(invalid).outcome,AdministrationOutcome::InvalidRequest);QCOMPARE(starts,0);
    QVERIFY(f.service.execute(f.createUser()).succeeded());QCOMPARE(starts,1);QCOMPARE(ends,1);QVERIFY(!closed);
    f.repository.error=persistence::DbError{persistence::DbErrorCode::CommitResultUnknown,{},"COMMIT_UNKNOWN",false};
    QCOMPARE(f.service.execute(f.createUser()).outcome,AdministrationOutcome::ServiceUnavailable);QCOMPARE(starts,2);QCOMPARE(ends,2);QVERIFY(!closed);
    const auto writes=f.repository.mutations;f.service.setAuthorizationMutationFence([] { return std::shared_ptr<void>{}; });
    QCOMPARE(f.service.execute(f.createUser()).outcome,AdministrationOutcome::ServiceUnavailable);QCOMPARE(f.repository.mutations,writes);
}

void TestIdentityAdministration::lostLeaseAtPasswordCreationCannotMutate_data()
{
    QTest::addColumn<bool>("resetPassword");
    QTest::addColumn<bool>("throws");
    QTest::newRow("create-user-false") << false << false;
    QTest::newRow("create-user-exception") << false << true;
    QTest::newRow("reset-password-false") << true << false;
    QTest::newRow("reset-password-exception") << true << true;
}
void TestIdentityAdministration::lostLeaseAtPasswordCreationCannotMutate()
{
    QFETCH(bool, resetPassword);
    QFETCH(bool, throws);
    Fixture f; bool leaseHeld=true; int fenceStarts=0,observations=0;
    f.passwords.afterHash=[&]{leaseHeld=false;};
    f.service.setAuthorizationLeaseVerifier([&] {
        ++observations;
        if (throws) throw std::runtime_error("test lease observation failed");
        return leaseHeld;
    });
    f.service.setAuthorizationMutationFence([&]{++fenceStarts;return std::make_shared<int>(1);});
    auto request=f.createUser();
    if (resetPassword) {
        request=f.request(AdministrationOperation::ResetPassword);
        request.targetUserId="other-user"; request.expectedRowVersion=2;
        request.password="Secure-Reset-Password!2026";
    }
    const auto result=f.service.execute(request);
    QCOMPARE(result.outcome,AdministrationOutcome::ServiceUnavailable);
    QCOMPARE(f.passwords.submissions,1); QVERIFY(observations>0);
    QVERIFY(!leaseHeld); QCOMPARE(f.repository.mutations,0); QCOMPARE(fenceStarts,0);
    QVERIFY(!f.sessions.session.revokedAtUtc.isValid());
}

QTEST_APPLESS_MAIN(TestIdentityAdministration)
#include "test_identity_administration.moc"
