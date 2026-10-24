#pragma once

#include "powercommscada/identity/IAuthorizationRepository.h"
#include "powercommscada/identity/IIdentityRepository.h"
#include "powercommscada/identity/ISessionRepository.h"
#include "powercommscada/identity/LoginAttemptLimiter.h"
#include "powercommscada/identity/PasswordVerificationExecutor.h"
#include "powercommscada/identity/WorkspaceAccess.h"

#include <functional>
#include <optional>
#include <utility>

namespace powercommscada::identity {

struct AuthenticationPolicy
{
    qint64 passwordVerificationTimeoutMilliseconds = 20 * 1000;
    qsizetype maximumUsernameCharacters = 128;
    qsizetype maximumPasswordCharacters = 1024;
    qsizetype maximumReturnPathCharacters = 2048;
};

struct AuthenticationRequest
{
    QString username;
    QString password;
    /// 由可信 transport/入口生成，不能直接信任客户端自报请求头。
    QString sourceKey;
    QString returnPath;
    /// 由服务端认证工作线程取得的 UTC 时间，不接受客户端时间字段。
    QDateTime nowUtc;
    audit::AuditContext auditContext;
};

enum class AuthenticationOutcome
{
    Success,
    InvalidRequest,
    InvalidCredentials,
    RateLimited,
    PasswordChangeRequired,
    ServiceBusy,
    ServiceUnavailable,
};

/// 仅供服务端诊断和审计分类；transport 不得把该枚举直接返回客户端。
enum class AuthenticationDiagnostic
{
    None,
    RequestInvalid,
    AccountLimited,
    SourceLimited,
    LimiterCapacityExceeded,
    IdentityReadFailed,
    PasswordQueueFull,
    PasswordVerificationTimedOut,
    CredentialsRejected,
    AccountDisabled,
    CredentialBackendUnavailable,
    IdentityChangedDuringLogin,
    AuthorizationReadFailed,
    AuthorizationChangedDuringLogin,
    SessionIssueFailed,
    SessionWriteFailed,
    AuthenticationWorkerUnavailable,
    AuthenticationWorkerExecutionFailed,
};

struct AuthenticationSuccess
{
    UserAccount user;
    AuthorizationSnapshot authorization;
    IssuedSession issuedSession;
    WorkspaceAccessResult workspaceAccess;
    QString validatedReturnPath;
    bool passwordRehashRequired = false;
    int minimumPasswordCharacters = 15;
};

struct AuthenticationResult
{
    AuthenticationOutcome outcome = AuthenticationOutcome::ServiceUnavailable;
    AuthenticationDiagnostic diagnostic = AuthenticationDiagnostic::None;
    std::optional<AuthenticationSuccess> success;

    bool succeeded() const
    {
        return outcome == AuthenticationOutcome::Success && success.has_value();
    }
};

/// 同步应用服务，必须运行在拥有 Repository 连接的受限认证工作线程，不能从
/// HTTP 事件线程直接调用。CPU 密集型密码校验另由 IPasswordVerificationExecutor 执行。
class AuthenticationService final
{
public:
    AuthenticationService(
        IIdentityRepository &identities,
        IAuthorizationRepository &authorizations,
        ISessionRepository &sessions,
        IPasswordVerificationExecutor &passwords,
        ILoginAttemptLimiter &attempts,
        StoredPasswordHash dummyPasswordRecord,
        QVector<WorkspaceDefinition> registeredWorkspaces,
        PasswordHasher policyHasher = PasswordHasher{},
        SessionTokenService sessionTokens = SessionTokenService{},
        AuthenticationPolicy policy = {});

    AuthenticationResult authenticate(AuthenticationRequest request);
    void setAuthorizationLeaseVerifier(std::function<bool()> verifier) { m_leaseVerifier = std::move(verifier); }

private:
    bool policyIsValid() const;
    bool requestIsValid(const AuthenticationRequest &request,
                        QString *normalizedUsername) const;
    static bool passwordRecordsEqual(const StoredPasswordHash &left,
                                     const StoredPasswordHash &right);

    IIdentityRepository &m_identities;
    IAuthorizationRepository &m_authorizations;
    ISessionRepository &m_sessions;
    IPasswordVerificationExecutor &m_passwords;
    ILoginAttemptLimiter &m_attempts;
    StoredPasswordHash m_dummyPasswordRecord;
    QVector<WorkspaceDefinition> m_registeredWorkspaces;
    PasswordHasher m_policyHasher;
    SessionTokenService m_sessionTokens;
    AuthenticationPolicy m_policy;
    WorkspaceAccess m_workspaceAccess;
    std::function<bool()> m_leaseVerifier;
};

}  // namespace powercommscada::identity
