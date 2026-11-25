#include "powercommscada/identity/LocalForwardIdentityBackend.h"
#include "powercommscada/identity/LoginAttemptLimiter.h"
#include "powercommscada/identity/PermissionCatalog.h"

#include <QCryptographicHash>
#include <QHash>
#include <utility>

namespace powercommscada::identity {
namespace {
bool constantTimeEqual(const QByteArray &a,const QByteArray &b) {
    if (a.size()!=b.size()) return false;
    unsigned char difference=0;
    for (qsizetype i=0;i<a.size();++i) difference |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    return difference == 0;
}
QVector<WorkspaceDefinition> workspaces() {
    return {{"ops",QStringLiteral("运行监控"),"workspace.ops.enter","/ops","monitor",10,true},
        {"engineering",QStringLiteral("工程配置"),"workspace.engineering.enter","/engineering","engineering",20,true},
        {"diagnostics",QStringLiteral("调试维护"),"workspace.diagnostics.enter","/diagnostics","diagnostics",30,true}};
}
class LocalForwardIdentityBackend final : public IIdentityBackend {
public:
    LocalForwardIdentityBackend() {
        const auto now=QDateTime::currentDateTimeUtc();
        m_user.userId="local-admin"; m_user.username="admin"; m_user.normalizedUsername="admin";
        m_user.displayName="admin"; m_user.createdAtUtc=now; m_user.updatedAtUtc=now;
        RoleBinding role; role.subjectId=m_user.userId; role.roleId="local-admin";
        role.projectId="local-project"; role.scopeType=ScopeType::Project; role.scopeId="local-project";
        role.permissions=PermissionCatalog::knownPermissions(); m_authorization.authzVersion=1;
        m_authorization.bindings.append(std::move(role));
    }
    AuthenticationResult authenticate(AuthenticationRequest request) override {
        const auto now = request.nowUtc;
        if (!now.isValid() || request.username.isEmpty() || request.username.size()>128 || request.password.size()>1024
            || request.sourceKey.isEmpty() || request.sourceKey.size()>256)
            return {AuthenticationOutcome::InvalidRequest,AuthenticationDiagnostic::RequestInvalid,{}};
        const auto account=normalizeUsername(request.username);
        const auto limited=m_limiter.check(account,request.sourceKey,now);
        if (limited!=LoginAttemptDecision::Allowed)
            return {AuthenticationOutcome::RateLimited,AuthenticationDiagnostic::AccountLimited,{}};
        auto password=request.password.toUtf8();
        const auto supplied=QCryptographicHash::hash(password,QCryptographicHash::Sha256);
        password.fill('\0'); request.password.fill(QChar('\0'));
        const auto expected=QCryptographicHash::hash(QByteArrayLiteral("admin123"),QCryptographicHash::Sha256);
        if (request.username != "admin" || !constantTimeEqual(supplied,expected)) {
            m_limiter.recordFailure(account,request.sourceKey,now);
            return {AuthenticationOutcome::InvalidCredentials,AuthenticationDiagnostic::CredentialsRejected,{}};
        }
        if (m_sessions.size()>=128) return {AuthenticationOutcome::ServiceBusy,AuthenticationDiagnostic::SessionWriteFailed,{}};
        const auto issued=m_tokens.issue(m_user,now);
        if (!issued) return {AuthenticationOutcome::ServiceUnavailable,AuthenticationDiagnostic::SessionIssueFailed,{}};
        m_sessions.insert(issued->record.tokenHash,issued->record); m_limiter.recordSuccess(account,now);
        AuthenticationSuccess success; success.user=m_user; success.authorization=m_authorization; success.issuedSession=*issued;
        success.workspaceAccess=WorkspaceAccess{}.evaluate(m_user.userId,m_authorization.bindings,workspaces(),now);
        return {AuthenticationOutcome::Success,AuthenticationDiagnostic::None,std::move(success)};
    }
    CurrentSessionResult currentSession(CurrentSessionRequest request) override {
        const auto hash=SessionTokenService::hashToken(request.rawToken); request.rawToken.fill(QChar('\0'));
        if (!hash || !request.nowUtc.isValid()) return {CurrentSessionOutcome::InvalidSession,CurrentSessionDiagnostic::RequestInvalid,{}};
        auto it=m_sessions.find(*hash);
        if (it==m_sessions.end() || m_tokens.evaluate(it.value(),m_user,request.nowUtc)!=SessionState::Active)
            return {CurrentSessionOutcome::InvalidSession,CurrentSessionDiagnostic::SessionNotFound,{}};
        if (request.recordActivity) it->lastActivityAtUtc=request.nowUtc;
        CurrentSessionSuccess success; success.session=it.value(); success.user=m_user; success.authorization=m_authorization;
        success.workspaceAccess=WorkspaceAccess{}.evaluate(m_user.userId,m_authorization.bindings,workspaces(),request.nowUtc);
        return {CurrentSessionOutcome::Success,CurrentSessionDiagnostic::None,std::move(success),request.nowUtc};
    }
    LogoutResult logout(LogoutRequest request) override {
        auto fence=m_mutationFence?m_mutationFence():std::shared_ptr<void>{};
        if(m_mutationFence&&!fence)return {LogoutOutcome::ServiceUnavailable,LogoutDiagnostic::SessionRevokeFailed};
        const auto hash=SessionTokenService::hashToken(request.rawToken); request.rawToken.fill(QChar('\0'));
        if (!hash) return {LogoutOutcome::InvalidRequest,LogoutDiagnostic::RequestInvalid};
        m_sessions.remove(*hash); return {LogoutOutcome::Success,LogoutDiagnostic::None};
    }
    void setAuthorizationMutationFence(AuthorizationMutationFence fence) override {m_mutationFence=std::move(fence);}
    ProjectDirectoryResult listProjects(ProjectDirectoryRequest request) override {
        const auto session=currentSession({std::move(request.rawToken),request.nowUtc,false});
        if (!session.succeeded()) return {ProjectDirectoryOutcome::InvalidSession,{},{}};
        if (request.limit<1 || request.limit>100) return {ProjectDirectoryOutcome::InvalidRequest,{},{}};
        if (!request.afterProjectId.isEmpty()) return {ProjectDirectoryOutcome::Success,{},{}};
        return {ProjectDirectoryOutcome::Success,{{"local-project",QStringLiteral("采集转发"),"active",{},1}}, {}};
    }
private:
    UserAccount m_user;
    AuthorizationSnapshot m_authorization;
    SessionTokenService m_tokens;
    LoginAttemptLimiter m_limiter;
    QHash<QByteArray,SessionRecord> m_sessions;
    AuthorizationMutationFence m_mutationFence;
};
}
std::unique_ptr<IIdentityBackend> createLocalForwardIdentityBackend() { return std::make_unique<LocalForwardIdentityBackend>(); }
}
