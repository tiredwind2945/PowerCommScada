#include "powercommscada/identity/SessionService.h"

#include <QTest>

using namespace powercommscada;

namespace {

const QDateTime kNow = QDateTime::fromString(
    QStringLiteral("2026-09-22T12:00:00.000Z"), Qt::ISODateWithMs);

identity::LoginIdentityRecord identityRecord()
{
    identity::LoginIdentityRecord result;
    result.user.userId = QStringLiteral("user-001");
    result.user.username = QStringLiteral("epacs");
    result.user.normalizedUsername = QStringLiteral("epacs");
    result.user.displayName = QStringLiteral("系统管理员");
    result.user.enabled = true;
    result.user.authzVersion = 7;
    result.user.rowVersion = 2;
    result.user.createdAtUtc = kNow.addDays(-1);
    result.user.updatedAtUtc = kNow.addSecs(-10);
    return result;
}

identity::AuthorizationSnapshot authorization()
{
    identity::RoleBinding binding;
    binding.subjectId = QStringLiteral("user-001");
    binding.roleId = QStringLiteral("role-ops");
    binding.projectId = QStringLiteral("project-001");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions = {QStringLiteral("workspace.ops.enter")};
    return {7, {binding}};
}

QVector<identity::WorkspaceDefinition> workspaces()
{
    return {{QStringLiteral("ops"), QStringLiteral("运行监控"),
             QStringLiteral("workspace.ops.enter"), QStringLiteral("/ops"),
             QStringLiteral("monitor"), 10, true}};
}

class FakeIdentityRepository final : public identity::IIdentityRepository
{
public:
    std::optional<identity::LoginIdentityRecord> value = identityRecord();

    persistence::DbResult<identity::LoginIdentityRecord> create(
        const identity::LoginIdentityRecord &record) override
    {
        return persistence::DbResult<identity::LoginIdentityRecord>::success(record);
    }
    persistence::DbResult<std::optional<identity::LoginIdentityRecord>> findForLogin(
        QStringView) override
    {
        return persistence::DbResult<std::optional<identity::LoginIdentityRecord>>::success(
            value);
    }
    persistence::DbResult<std::optional<identity::LoginIdentityRecord>> findById(
        QStringView) override
    {
        return persistence::DbResult<std::optional<identity::LoginIdentityRecord>>::success(
            value);
    }
};

class FakeAuthorizationRepository final : public identity::IAuthorizationRepository
{
public:
    identity::AuthorizationSnapshot value = authorization();

    persistence::DbResult<identity::RoleDefinition> createRole(
        const identity::RoleDefinition &role) override
    {
        return persistence::DbResult<identity::RoleDefinition>::success(role);
    }
    persistence::DbResult<identity::SubjectRoleScopeBinding> createBinding(
        const identity::SubjectRoleScopeBinding &binding) override
    {
        return persistence::DbResult<identity::SubjectRoleScopeBinding>::success(binding);
    }
    persistence::DbResult<identity::AuthorizationSnapshot> loadForHumanUser(
        QStringView) override
    {
        return persistence::DbResult<identity::AuthorizationSnapshot>::success(value);
    }
};

class FakeSessionRepository final : public identity::ISessionRepository
{
public:
    std::optional<identity::SessionRecord> value;
    int findCount = 0;
    int activityCount = 0;
    int revokeCount = 0;
    bool conflictOnce = false;
    std::function<void()> beforeRevoke;

    persistence::DbResult<identity::SessionRecord> create(
        const identity::SessionRecord &session) override
    {
        value = session;
        return persistence::DbResult<identity::SessionRecord>::success(session);
    }
    persistence::DbResult<std::optional<identity::SessionRecord>> findByTokenHash(
        QByteArrayView) override
    {
        ++findCount;
        return persistence::DbResult<std::optional<identity::SessionRecord>>::success(
            value);
    }
    persistence::DbResult<identity::SessionRecord> recordActivity(
        QStringView, quint64 expectedRowVersion, const QDateTime &activityUtc,
        const QDateTime &idleExpiresAtUtc) override
    {
        ++activityCount;
        if (conflictOnce) {
            conflictOnce = false;
            ++value->rowVersion;
            return persistence::DbResult<identity::SessionRecord>::failure({
                persistence::DbErrorCode::Conflict, QStringLiteral("冲突"),
                QStringLiteral("test_conflict"), true});
        }
        if (!value || value->rowVersion != expectedRowVersion) {
            return persistence::DbResult<identity::SessionRecord>::failure({
                persistence::DbErrorCode::Conflict, QStringLiteral("冲突"),
                QStringLiteral("test_conflict"), true});
        }
        value->lastActivityAtUtc = activityUtc;
        value->idleExpiresAtUtc = idleExpiresAtUtc;
        value->absoluteExpiresAtUtc = std::max(value->absoluteExpiresAtUtc, idleExpiresAtUtc);
        ++value->rowVersion;
        return persistence::DbResult<identity::SessionRecord>::success(*value);
    }
    persistence::DbResult<identity::SessionRecord> revokeByTokenHash(
        QByteArrayView, const QDateTime &revokedAtUtc, QStringView reason) override
    {
        ++revokeCount; if (beforeRevoke) beforeRevoke();
        if (!value) {
            return persistence::DbResult<identity::SessionRecord>::failure({
                persistence::DbErrorCode::NotFound, QStringLiteral("不存在"),
                QStringLiteral("test_not_found"), false});
        }
        if (!value->revokedAtUtc.isValid()) {
            value->revokedAtUtc = revokedAtUtc;
            value->revokeReason = reason.toString();
            ++value->rowVersion;
        }
        return persistence::DbResult<identity::SessionRecord>::success(*value);
    }
    persistence::DbResult<quint64> revokeAllForUser(
        QStringView, const QDateTime &, QStringView) override
    {
        return persistence::DbResult<quint64>::success(0);
    }
};

struct Fixture
{
    FakeIdentityRepository identities;
    FakeAuthorizationRepository authorizations;
    FakeSessionRepository sessions;
    identity::SessionService service{identities, authorizations, sessions,
                                     workspaces()};
    identity::IssuedSession issued = [] {
        auto result = identity::SessionTokenService{}.issue(
            identityRecord().user, kNow.addSecs(-60));
        Q_ASSERT(result.has_value());
        return *result;
    }();

    Fixture() { sessions.value = issued.record; }
};

}  // namespace

class TestSessionService : public QObject
{
    Q_OBJECT

private slots:
    void returnsCurrentContextAndRenewsActivity();
    void invalidatesChangedOrInactiveSessions();
    void promotesOnlyStillValidOldSessions();
    void retriesOneOptimisticActivityConflict();
    void logoutIsIdempotentWithoutLeakingExistence();
    void rejectsMalformedTokensBeforeRepositoryAccess();
    void legacyPasswordFlagStillRequiresCurrentGrants();
    void logoutFenceRequiresExistingTokenAndSpansRevoke();
};

void TestSessionService::returnsCurrentContextAndRenewsActivity()
{
    Fixture fixture;
    auto result = fixture.service.currentSession(
        {fixture.issued.rawToken, kNow, true});
    QVERIFY(result.succeeded());
    QCOMPARE(result.evaluatedAtUtc, kNow);
    QCOMPARE(result.success->user.userId, QStringLiteral("user-001"));
    QCOMPARE(result.success->session.lastActivityAtUtc, kNow);
    QCOMPARE(result.success->session.rowVersion, quint64{2});
    QCOMPARE(result.success->workspaceAccess.decision,
             identity::WorkspaceEntryDecision::EnterSingle);
    QCOMPARE(fixture.sessions.activityCount, 1);
}

void TestSessionService::invalidatesChangedOrInactiveSessions()
{
    Fixture fixture;
    fixture.identities.value->user.authzVersion = 8;
    auto changed = fixture.service.currentSession(
        {fixture.issued.rawToken, kNow, false});
    QCOMPARE(changed.outcome, identity::CurrentSessionOutcome::InvalidSession);
    QCOMPARE(changed.diagnostic,
             identity::CurrentSessionDiagnostic::SessionInactive);
    QCOMPARE(fixture.sessions.activityCount, 0);

    fixture.identities.value = identityRecord();
    fixture.authorizations.value.authzVersion = 8;
    auto staleSnapshot = fixture.service.currentSession(
        {fixture.issued.rawToken, kNow, false});
    QCOMPARE(staleSnapshot.outcome,
             identity::CurrentSessionOutcome::InvalidSession);
    QCOMPARE(staleSnapshot.diagnostic,
             identity::CurrentSessionDiagnostic::AuthorizationChanged);
}

void TestSessionService::promotesOnlyStillValidOldSessions()
{
    Fixture fixture;
    fixture.sessions.value->idleExpiresAtUtc = kNow.addSecs(60);
    fixture.sessions.value->absoluteExpiresAtUtc = kNow.addSecs(120);
    auto promoted = fixture.service.currentSession({fixture.issued.rawToken, kNow, true});
    QVERIFY(promoted.succeeded());
    QCOMPARE(promoted.success->session.absoluteExpiresAtUtc,
             identity::SessionTokenService::noTimeoutMarker());
    QVERIFY(fixture.service.currentSession({fixture.issued.rawToken, kNow.addDays(365), true}).succeeded());
    QVERIFY(fixture.service.logout({fixture.issued.rawToken, kNow.addDays(365).addSecs(1)}).outcome
            == identity::LogoutOutcome::Success);
    QVERIFY(!fixture.service.currentSession({fixture.issued.rawToken, kNow.addDays(365).addSecs(2), true}).succeeded());

    Fixture expired;
    expired.sessions.value->idleExpiresAtUtc = kNow.addSecs(-1);
    expired.sessions.value->absoluteExpiresAtUtc = kNow.addSecs(120);
    QVERIFY(!expired.service.currentSession({expired.issued.rawToken, kNow, true}).succeeded());
    QCOMPARE(expired.sessions.activityCount, 0);
}

void TestSessionService::retriesOneOptimisticActivityConflict()
{
    Fixture fixture;
    fixture.sessions.conflictOnce = true;
    auto result = fixture.service.currentSession(
        {fixture.issued.rawToken, kNow, true});
    QVERIFY(result.succeeded());
    QCOMPARE(fixture.sessions.findCount, 2);
    QCOMPARE(fixture.sessions.activityCount, 2);
    QCOMPARE(result.success->session.rowVersion, quint64{3});
}

void TestSessionService::logoutIsIdempotentWithoutLeakingExistence()
{
    Fixture fixture;
    auto first = fixture.service.logout({fixture.issued.rawToken, kNow});
    QVERIFY(first.succeeded());
    QCOMPARE(fixture.sessions.value->revokeReason,
             QStringLiteral("user_logout"));

    fixture.sessions.value.reset();
    auto absent = fixture.service.logout({fixture.issued.rawToken,
                                          kNow.addSecs(1)});
    QVERIFY(absent.succeeded());
    QCOMPARE(absent.diagnostic,
             identity::LogoutDiagnostic::SessionAlreadyAbsent);
}

void TestSessionService::rejectsMalformedTokensBeforeRepositoryAccess()
{
    Fixture fixture;
    auto current = fixture.service.currentSession(
        {QStringLiteral("not-a-token"), kNow, true});
    QCOMPARE(current.outcome, identity::CurrentSessionOutcome::InvalidSession);
    QCOMPARE(current.diagnostic,
             identity::CurrentSessionDiagnostic::RequestInvalid);
    QCOMPARE(fixture.sessions.findCount, 0);

    auto logout = fixture.service.logout(
        {QStringLiteral("not-a-token"), kNow});
    QCOMPARE(logout.outcome, identity::LogoutOutcome::InvalidRequest);
    QCOMPARE(fixture.sessions.revokeCount, 0);
}

void TestSessionService::legacyPasswordFlagStillRequiresCurrentGrants()
{
    Fixture fixture;
    fixture.identities.value->user.passwordChangeRequired = true;
    fixture.authorizations.value.bindings.front().permissions = {
        QStringLiteral("workspace.ops.enter"), QStringLiteral("iam.user.manage"),
        QStringLiteral("iam.role.manage"), QStringLiteral("control.execute")};
    for (int index = 0; index < 2; ++index) {
        const auto result = fixture.service.currentSession({fixture.issued.rawToken, kNow, index != 0});
        QVERIFY(result.succeeded());
        QVERIFY(result.success->user.passwordChangeRequired);
        QCOMPARE(result.success->authorization.bindings.size(), 1);
        QCOMPARE(result.success->authorization.bindings.front().permissions,
                 fixture.authorizations.value.bindings.front().permissions);
        QCOMPARE(result.success->workspaceAccess.decision, identity::WorkspaceEntryDecision::EnterSingle);
        QCOMPARE(result.success->authorization.authzVersion, result.success->user.authzVersion);
    }
    fixture.authorizations.value.bindings.clear();
    const auto removed = fixture.service.currentSession({fixture.issued.rawToken, kNow, false});
    QVERIFY(removed.succeeded());
    QVERIFY(removed.success->authorization.bindings.isEmpty());
    QVERIFY(removed.success->workspaceAccess.availableWorkspaces.isEmpty());
}

void TestSessionService::logoutFenceRequiresExistingTokenAndSpansRevoke()
{
    Fixture f;int starts=0,ends=0;bool closed=false;
    f.service.setAuthorizationMutationFence([&] {++starts;closed=true;return std::shared_ptr<void>(new int(1),[&](void *p){delete static_cast<int *>(p);closed=false;++ends;});});
    f.sessions.beforeRevoke=[&]{QVERIFY(closed);};
    QVERIFY(f.service.logout({f.issued.rawToken,kNow}).succeeded());QCOMPARE(starts,1);QCOMPARE(ends,1);QVERIFY(!closed);
    f.sessions.value.reset();QVERIFY(f.service.logout({f.issued.rawToken,kNow}).succeeded());QCOMPARE(starts,1);
    f.sessions.value=f.issued.record;f.service.setAuthorizationMutationFence([] {return std::shared_ptr<void>{};});
    QCOMPARE(f.service.logout({f.issued.rawToken,kNow}).outcome,identity::LogoutOutcome::ServiceUnavailable);QCOMPARE(f.sessions.revokeCount,1);
}

QTEST_APPLESS_MAIN(TestSessionService)

#include "test_session_service.moc"
