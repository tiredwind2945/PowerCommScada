#include "powercommscada/identity/AuthenticationService.h"
#include "powercommscada/identity/PasswordChangeService.h"
#include <QTest>
#include <functional>
#include <future>
#include <stdexcept>

using namespace powercommscada;
namespace {
const auto now = QDateTime::fromString(QStringLiteral("2026-10-13T06:00:00.000Z"),Qt::ISODateWithMs);
identity::StoredPasswordHash hash(char marker='t') {
    return {identity::PasswordHasher::algorithmId(),identity::PasswordHasher::formatVersion(),600000,
        QByteArray(16,'s'),QByteArray(32,marker),QStringLiteral("identity.password.pepper.v1")};
}
identity::LoginIdentityRecord account() {
    identity::LoginIdentityRecord r; auto &u=r.user;
    u.userId="new-user";u.username="new-operator";u.normalizedUsername="new-operator";u.displayName=QStringLiteral("新操作员");
    u.enabled=true;u.passwordChangeRequired=true;u.authzVersion=3;u.rowVersion=2;
    u.createdAtUtc=now.addDays(-1);u.updatedAtUtc=now; r.password=hash();return r;
}
class Sessions final : public identity::ISessionRepository {
public:
    QVector<identity::SessionRecord> records;
    persistence::DbResult<identity::SessionRecord> create(const identity::SessionRecord &r) override {
        records.push_back(r);return persistence::DbResult<identity::SessionRecord>::success(r);
    }
    persistence::DbResult<std::optional<identity::SessionRecord>> findByTokenHash(QByteArrayView hash) override {
        for(const auto &r:records) if(r.tokenHash==hash)return persistence::DbResult<std::optional<identity::SessionRecord>>::success(r);
        return persistence::DbResult<std::optional<identity::SessionRecord>>::success(std::nullopt);
    }
    persistence::DbResult<identity::SessionRecord> recordActivity(QStringView id,quint64 expected,const QDateTime &at,const QDateTime &expiry) override {
        for(auto &r:records) if(r.sessionId==id && r.rowVersion==expected){r.lastActivityAtUtc=at;r.idleExpiresAtUtc=expiry;++r.rowVersion;return persistence::DbResult<identity::SessionRecord>::success(r);}
        return persistence::DbResult<identity::SessionRecord>::failure({persistence::DbErrorCode::Conflict,{},"version_conflict",false});
    }
    persistence::DbResult<identity::SessionRecord> revokeByTokenHash(QByteArrayView hash,const QDateTime &at,QStringView reason) override {
        for(auto &r:records)if(r.tokenHash==hash){r.revokedAtUtc=at;r.revokeReason=reason.toString();return persistence::DbResult<identity::SessionRecord>::success(r);}
        return persistence::DbResult<identity::SessionRecord>::failure({persistence::DbErrorCode::NotFound,{},"missing",false});
    }
    persistence::DbResult<quint64> revokeAllForUser(QStringView id,const QDateTime &at,QStringView reason) override {
        quint64 count=0;for(auto &r:records)if(r.userId==id&&!r.revokedAtUtc.isValid()){r.revokedAtUtc=at;r.revokeReason=reason.toString();++r.rowVersion;++count;}
        return persistence::DbResult<quint64>::success(count);
    }
};
class Accounts final : public identity::IIdentityRepository {
public:
    identity::LoginIdentityRecord value=account(); Sessions *sessions=nullptr;int changes=0;std::function<void()> beforeChange;
    persistence::DbResult<identity::LoginIdentityRecord> create(const identity::LoginIdentityRecord &r) override {return persistence::DbResult<identity::LoginIdentityRecord>::success(r);}
    persistence::DbResult<std::optional<identity::LoginIdentityRecord>> findForLogin(QStringView) override {return persistence::DbResult<std::optional<identity::LoginIdentityRecord>>::success(value);}
    persistence::DbResult<std::optional<identity::LoginIdentityRecord>> findById(QStringView) override {return persistence::DbResult<std::optional<identity::LoginIdentityRecord>>::success(value);}
    persistence::DbResult<void> changePassword(QStringView id,quint64 expected,const identity::StoredPasswordHash &password,const QDateTime &at) override {
        ++changes;if(beforeChange)beforeChange();if(value.user.userId!=id||value.user.rowVersion!=expected||!value.user.enabled)return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,{},"version_conflict",false});
        value.password=password;value.user.passwordChangeRequired=false;++value.user.rowVersion;++value.user.authzVersion;value.user.updatedAtUtc=at;
        sessions->revokeAllForUser(id,at,u"password_changed");return persistence::DbResult<void>::success();
    }
};
class Roles final : public identity::IAuthorizationRepository {
public:
    Accounts *accounts=nullptr;bool enabled=true;QDateTime validUntil;
    persistence::DbResult<identity::RoleDefinition> createRole(const identity::RoleDefinition &r) override{return persistence::DbResult<identity::RoleDefinition>::success(r);}
    persistence::DbResult<identity::SubjectRoleScopeBinding> createBinding(const identity::SubjectRoleScopeBinding &r)override{return persistence::DbResult<identity::SubjectRoleScopeBinding>::success(r);}
    persistence::DbResult<identity::AuthorizationSnapshot> loadForHumanUser(QStringView)override {
        identity::RoleBinding r;r.subjectId=accounts->value.user.userId;r.roleId="role-engineering";r.projectId="project-a";r.scopeType=identity::ScopeType::Project;r.scopeId=r.projectId;
        r.permissions={"workspace.engineering.enter","iam.user.manage","iam.role.manage"};
        r.validUntil=validUntil;
        return persistence::DbResult<identity::AuthorizationSnapshot>::success({accounts->value.user.authzVersion,enabled?QVector<identity::RoleBinding>{r}:QVector<identity::RoleBinding>{}});
    }
};
class Passwords final : public identity::IPasswordVerificationExecutor {
public:
    int created=0,verified=0;std::function<void()> duringVerification,duringCreation;
    identity::PasswordVerificationSubmission submit(QString password,identity::StoredPasswordHash stored)override{
        ++verified;if(duringVerification)duringVerification();
        std::promise<identity::PasswordVerification> p;auto f=p.get_future();
        const auto valid=stored.derivedKey==QByteArray(32,'t')?QStringLiteral("temporary-password"):QStringLiteral("permanent-password");
        p.set_value(password==valid?identity::PasswordVerification::Match:identity::PasswordVerification::Mismatch);
        return {identity::PasswordVerificationSubmitStatus::Accepted,std::move(f)};
    }
    identity::PasswordHashSubmission submitCreate(QString)override{
        ++created;if(duringCreation)duringCreation();std::promise<identity::PasswordHashCreation> p;auto f=p.get_future();
        identity::PasswordHashCreation r;r.record=hash('p');r.error=identity::PasswordHashError::None;p.set_value(r);
        return {identity::PasswordVerificationSubmitStatus::Accepted,std::move(f)};
    }
};
const QVector<identity::WorkspaceDefinition> workspaces={{"engineering",QStringLiteral("工程配置"),"workspace.engineering.enter","/engineering","settings",20,true}};
struct Fixture {
    Accounts accounts;Roles roles;Sessions sessions;Passwords passwords;identity::LoginAttemptLimiter attempts;
    QDateTime clockTime = now;
    identity::AuthenticationService authentication{accounts,roles,sessions,passwords,attempts,hash('d'),workspaces};
    identity::SessionService sessionService{accounts,roles,sessions,workspaces};
    identity::PasswordChangeService passwordChange{accounts,sessionService,passwords,[this] { return clockTime; }};
    Fixture(){accounts.sessions=&sessions;roles.accounts=&accounts;}
    identity::AuthenticationResult login(QString password=QStringLiteral("temporary-password")) {
        return authentication.authenticate({"new-operator",password,"ip:127.0.0.1","/engineering",now});
    }
};
}
class TestFirstPasswordChange final:public QObject {
    Q_OBJECT
private slots:
    void restrictedSessionCanChangeOwnPasswordAndMustReauthenticate();
    void wrongPasswordAndConcurrentAccountChangeKeepRestriction();
    void disabledOrNormalUnauthorizedUsersCannotUseMandatoryException();
    void passwordCreationOutlastingSessionCannotCommit();
    void normalSelfChangeGrantExpiringDuringHashCannotCommit();
    void passwordMutationFenceStartsAfterVerification();
    void leaseLossStopsPasswordChangeAtEachStage_data();
    void leaseLossStopsPasswordChangeAtEachStage();
    void lostLeaseAtEitherPasswordResultCannotMutate_data();
    void lostLeaseAtEitherPasswordResultCannotMutate();
};
void TestFirstPasswordChange::restrictedSessionCanChangeOwnPasswordAndMustReauthenticate(){
    Fixture f;const auto first=f.login();const auto other=f.login();QVERIFY(first.succeeded());QVERIFY(other.succeeded());
    QVERIFY(first.success->authorization.bindings.isEmpty());QVERIFY(first.success->workspaceAccess.availableWorkspaces.isEmpty());
    QCOMPARE(first.success->validatedReturnPath,QStringLiteral("/password"));
    const auto token=first.success->issuedSession.rawToken;
    const auto changed=f.passwordChange.change({token,"temporary-password","permanent-password",now});QCOMPARE(changed.outcome,identity::PasswordChangeOutcome::Success);
    QVERIFY(!f.accounts.value.user.passwordChangeRequired);QCOMPARE(f.accounts.value.user.authzVersion,quint64(4));
    for(const auto &r:f.sessions.records)QVERIFY(r.revokedAtUtc.isValid());
    QCOMPARE(f.sessionService.currentSession({token,now,false}).outcome,identity::CurrentSessionOutcome::InvalidSession);
    QCOMPARE(f.login().outcome,identity::AuthenticationOutcome::InvalidCredentials);
    const auto final=f.login("permanent-password");QVERIFY(final.succeeded());QVERIFY(!final.success->user.passwordChangeRequired);
    QCOMPARE(final.success->workspaceAccess.decision,identity::WorkspaceEntryDecision::EnterSingle);
}
void TestFirstPasswordChange::wrongPasswordAndConcurrentAccountChangeKeepRestriction(){
    Fixture f;const auto first=f.login();QVERIFY(first.succeeded());const auto token=first.success->issuedSession.rawToken;
    QCOMPARE(f.passwordChange.change({token,"wrong-password","permanent-password",now}).outcome,identity::PasswordChangeOutcome::InvalidCurrentPassword);
    QCOMPARE(f.passwords.created,0);QCOMPARE(f.accounts.changes,0);QVERIFY(f.accounts.value.user.passwordChangeRequired);
    f.passwords.duringCreation=[&]{++f.accounts.value.user.rowVersion;};
    QCOMPARE(f.passwordChange.change({token,"temporary-password","permanent-password",now}).outcome,identity::PasswordChangeOutcome::Conflict);
    QVERIFY(f.accounts.value.user.passwordChangeRequired);QCOMPARE(f.accounts.value.password.derivedKey,QByteArray(32,'t'));
    QVERIFY(!f.sessions.records.front().revokedAtUtc.isValid());
}
void TestFirstPasswordChange::disabledOrNormalUnauthorizedUsersCannotUseMandatoryException(){
    Fixture f;const auto first=f.login();QVERIFY(first.succeeded());const auto token=first.success->issuedSession.rawToken;
    f.accounts.value.user.enabled=false;
    QCOMPARE(f.passwordChange.change({token,"temporary-password","permanent-password",now}).outcome,identity::PasswordChangeOutcome::InvalidSession);
    f.accounts.value.user.enabled=true;f.accounts.value.user.passwordChangeRequired=false;f.roles.enabled=false;
    QCOMPARE(f.passwordChange.change({token,"temporary-password","permanent-password",now}).outcome,identity::PasswordChangeOutcome::Forbidden);
    QCOMPARE(f.accounts.changes,0);QCOMPARE(f.passwords.created,0);
}
void TestFirstPasswordChange::passwordCreationOutlastingSessionCannotCommit(){
    for (const qint64 elapsed : {qint64(31 * 60), qint64(9 * 60 * 60)}) {
        Fixture f; const auto first=f.login(); QVERIFY(first.succeeded());
        const auto token=first.success->issuedSession.rawToken;
        f.passwords.duringCreation=[&] { f.clockTime=now.addSecs(elapsed); };
        QCOMPARE(f.passwordChange.change({token,"temporary-password","permanent-password",now}).outcome,
            identity::PasswordChangeOutcome::InvalidSession);
        QCOMPARE(f.accounts.changes,0); QVERIFY(f.accounts.value.user.passwordChangeRequired);
        QCOMPARE(f.accounts.value.password.derivedKey,QByteArray(32,'t'));
    }
}
void TestFirstPasswordChange::normalSelfChangeGrantExpiringDuringHashCannotCommit(){
    Fixture f; f.accounts.value.user.passwordChangeRequired=false;
    f.roles.validUntil=now.addSecs(10); const auto first=f.login(); QVERIFY(first.succeeded());
    f.passwords.duringCreation=[&] { f.clockTime=now.addSecs(20); };
    QCOMPARE(f.passwordChange.change({first.success->issuedSession.rawToken,"temporary-password","permanent-password",now}).outcome,
        identity::PasswordChangeOutcome::Forbidden);
    QCOMPARE(f.accounts.changes,0); QCOMPARE(f.accounts.value.password.derivedKey,QByteArray(32,'t'));
}
void TestFirstPasswordChange::passwordMutationFenceStartsAfterVerification()
{
    Fixture f;const auto login=f.login();QVERIFY(login.succeeded());int starts=0,ends=0;bool closed=false;
    f.passwordChange.setAuthorizationMutationFence([&]{++starts;closed=true;return std::shared_ptr<void>(new int(1),[&](void *p){delete static_cast<int *>(p);closed=false;++ends;});});
    f.accounts.beforeChange=[&]{QVERIFY(closed);};const auto token=login.success->issuedSession.rawToken;
    QCOMPARE(f.passwordChange.change({token,"wrong-password","permanent-password",now}).outcome,identity::PasswordChangeOutcome::InvalidCurrentPassword);QCOMPARE(starts,0);
    QCOMPARE(f.passwordChange.change({token,"temporary-password","permanent-password",now}).outcome,identity::PasswordChangeOutcome::Success);QCOMPARE(starts,1);QCOMPARE(ends,1);QVERIFY(!closed);
}

void TestFirstPasswordChange::leaseLossStopsPasswordChangeAtEachStage_data()
{
    QTest::addColumn<int>("failedObservation");
    QTest::newRow("before-old-password-kdf")<<1;
    QTest::newRow("between-password-kdfs")<<4;
    QTest::newRow("after-new-password-kdf")<<7;
    QTest::newRow("before-password-write")<<8;
}
void TestFirstPasswordChange::leaseLossStopsPasswordChangeAtEachStage()
{
    QFETCH(int,failedObservation);
    Fixture f;const auto login=f.login();QVERIFY(login.succeeded());
    const auto verifiedBefore=f.passwords.verified;int observations=0,mutations=0;
    f.passwordChange.setAuthorizationLeaseVerifier([&]{return ++observations!=failedObservation;});
    f.passwordChange.setAuthorizationMutationFence([&]{++mutations;return std::make_shared<int>(1);});
    const auto result=f.passwordChange.change({login.success->issuedSession.rawToken,"temporary-password","permanent-password",now});
    QCOMPARE(result.outcome,identity::PasswordChangeOutcome::ServiceUnavailable);
    QCOMPARE(observations,failedObservation);
    QCOMPARE(f.passwords.verified-verifiedBefore,failedObservation==1?0:1);
    QCOMPARE(f.passwords.created,failedObservation<=4?0:1);
    QCOMPARE(f.accounts.changes,0);QCOMPARE(mutations,0);
    QVERIFY(f.accounts.value.user.passwordChangeRequired);
    QCOMPARE(f.accounts.value.password.derivedKey,QByteArray(32,'t'));
    QVERIFY(!f.sessions.records.front().revokedAtUtc.isValid());
}

void TestFirstPasswordChange::lostLeaseAtEitherPasswordResultCannotMutate_data()
{
    QTest::addColumn<bool>("duringCreation");
    QTest::addColumn<bool>("throws");
    QTest::newRow("verify-result-false") << false << false;
    QTest::newRow("verify-result-exception") << false << true;
    QTest::newRow("create-result-false") << true << false;
    QTest::newRow("create-result-exception") << true << true;
}
void TestFirstPasswordChange::lostLeaseAtEitherPasswordResultCannotMutate()
{
    QFETCH(bool, duringCreation);
    QFETCH(bool, throws);
    Fixture f; const auto login=f.login(); QVERIFY(login.succeeded());
    bool leaseHeld=true; int fenceStarts=0;
    if (duringCreation) f.passwords.duringCreation=[&]{leaseHeld=false;};
    else f.passwords.duringVerification=[&]{leaseHeld=false;};
    f.passwordChange.setAuthorizationLeaseVerifier([&] {
        if (!leaseHeld && throws) throw std::runtime_error("test lease observation failed");
        return leaseHeld;
    });
    f.passwordChange.setAuthorizationMutationFence([&]{++fenceStarts;return std::make_shared<int>(1);});
    const auto rowVersion=f.accounts.value.user.rowVersion;
    const auto authzVersion=f.accounts.value.user.authzVersion;
    const auto result=f.passwordChange.change({login.success->issuedSession.rawToken,
        "temporary-password","permanent-password",now});
    QCOMPARE(result.outcome,identity::PasswordChangeOutcome::ServiceUnavailable);
    QVERIFY(!leaseHeld);
    QCOMPARE(f.accounts.changes,0); QCOMPARE(fenceStarts,0);
    QCOMPARE(f.passwords.created,duringCreation?1:0);
    QCOMPARE(f.accounts.value.user.rowVersion,rowVersion);
    QCOMPARE(f.accounts.value.user.authzVersion,authzVersion);
    QVERIFY(f.accounts.value.user.passwordChangeRequired);
    QCOMPARE(f.accounts.value.password.derivedKey,QByteArray(32,'t'));
    QVERIFY(!f.sessions.records.front().revokedAtUtc.isValid());
}

QTEST_APPLESS_MAIN(TestFirstPasswordChange)
#include "test_first_password_change.moc"
