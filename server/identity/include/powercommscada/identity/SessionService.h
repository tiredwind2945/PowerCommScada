#pragma once

#include "powercommscada/identity/IAuthorizationRepository.h"
#include "powercommscada/identity/IIdentityRepository.h"
#include "powercommscada/identity/ISessionRepository.h"
#include "powercommscada/identity/WorkspaceAccess.h"
#include "powercommscada/identity/AuthorizationMutationFence.h"

#include <optional>

namespace powercommscada::identity {

struct CurrentSessionRequest
{
    QString rawToken;
    /// 由服务端身份工作线程取得的 UTC 时间，不接受客户端时间字段。
    QDateTime nowUtc;
    /// 普通 API 请求为 true；心跳或只读探测可显式关闭续期。
    bool recordActivity = true;
};

enum class CurrentSessionOutcome
{
    Success,
    InvalidSession,
    ServiceUnavailable,
};

/// 仅供服务端诊断和审计分类；transport 不得把该枚举直接返回客户端。
enum class CurrentSessionDiagnostic
{
    None,
    RequestInvalid,
    SessionReadFailed,
    SessionNotFound,
    UserReadFailed,
    UserMissing,
    SessionInactive,
    AuthorizationReadFailed,
    AuthorizationChanged,
    ActivityWriteFailed,
    ActivityConflict,
    IdentityWorkerUnavailable,
    IdentityWorkerExecutionFailed,
};

struct CurrentSessionSuccess
{
    SessionRecord session;
    UserAccount user;
    AuthorizationSnapshot authorization;
    WorkspaceAccessResult workspaceAccess;
    int minimumPasswordCharacters = 15;
};

struct CurrentSessionResult
{
    CurrentSessionOutcome outcome = CurrentSessionOutcome::ServiceUnavailable;
    CurrentSessionDiagnostic diagnostic = CurrentSessionDiagnostic::None;
    std::optional<CurrentSessionSuccess> success;
    // Set only by SessionService on successful server-side evaluation.
    QDateTime evaluatedAtUtc;
    // Worker-local diagnostics only. A direct call has no queue/worker sample.
    qint64 queueMicros = -1;
    qint64 backendMicros = -1;

    bool succeeded() const
    {
        return outcome == CurrentSessionOutcome::Success && success.has_value();
    }
};

struct LogoutRequest
{
    QString rawToken;
    /// 由服务端身份工作线程取得的 UTC 时间，不接受客户端时间字段。
    QDateTime nowUtc;
    audit::AuditContext auditContext;
};

enum class LogoutOutcome
{
    Success,
    InvalidRequest,
    ServiceUnavailable,
};

enum class LogoutDiagnostic
{
    None,
    RequestInvalid,
    SessionAlreadyAbsent,
    SessionRevokeFailed,
    IdentityWorkerUnavailable,
    IdentityWorkerExecutionFailed,
};

struct LogoutResult
{
    LogoutOutcome outcome = LogoutOutcome::ServiceUnavailable;
    LogoutDiagnostic diagnostic = LogoutDiagnostic::None;

    bool succeeded() const { return outcome == LogoutOutcome::Success; }
};

/// 同步会话应用服务，必须与 Repository 一起运行在身份工作线程。
class SessionService final
{
public:
    SessionService(IIdentityRepository &identities,
                   IAuthorizationRepository &authorizations,
                   ISessionRepository &sessions,
                   QVector<WorkspaceDefinition> registeredWorkspaces,
                   SessionTokenService sessionTokens = SessionTokenService{});

    CurrentSessionResult currentSession(CurrentSessionRequest request);
    LogoutResult logout(LogoutRequest request);
    void setAuthorizationMutationFence(AuthorizationMutationFence fence) { m_mutationFence = std::move(fence); }

private:
    CurrentSessionResult invalid(CurrentSessionDiagnostic diagnostic) const;
    CurrentSessionResult unavailable(CurrentSessionDiagnostic diagnostic) const;
    CurrentSessionResult evaluateRecord(SessionRecord session,
                                        const QDateTime &nowUtc,
                                        bool recordActivity,
                                        QByteArrayView tokenHash);

    IIdentityRepository &m_identities;
    IAuthorizationRepository &m_authorizations;
    ISessionRepository &m_sessions;
    QVector<WorkspaceDefinition> m_registeredWorkspaces;
    SessionTokenService m_sessionTokens;
    WorkspaceAccess m_workspaceAccess;
    AuthorizationMutationFence m_mutationFence;
};

}  // namespace powercommscada::identity
