#pragma once

#include "powercommscada/identity/IIdentityRepository.h"
#include "powercommscada/identity/PasswordVerificationExecutor.h"
#include "powercommscada/identity/PasswordPolicy.h"
#include "powercommscada/identity/SessionService.h"

#include <functional>

namespace powercommscada::identity {

struct PasswordChangeRequest
{
    QString rawToken;
    QString currentPassword;
    QString newPassword;
    QDateTime nowUtc;
    audit::AuditContext auditContext;
};

enum class PasswordChangeOutcome
{
    Success,
    InvalidRequest,
    InvalidSession,
    Forbidden,
    InvalidCurrentPassword,
    Conflict,
    ServiceBusy,
    ServiceUnavailable,
};

struct PasswordChangeResult
{
    PasswordChangeOutcome outcome = PasswordChangeOutcome::ServiceUnavailable;
};

/// 与身份 Repository 在同一工作线程运行；密码计算委托给有界任务池。
class PasswordChangeService final
{
public:
    PasswordChangeService(IIdentityRepository &identities,
                          SessionService &sessions,
                          IPasswordVerificationExecutor &passwords,
                          std::function<QDateTime()> now = QDateTime::currentDateTimeUtc,
                          PasswordPolicy policy = {});
    PasswordChangeResult change(PasswordChangeRequest request);
    void setAuthorizationMutationFence(AuthorizationMutationFence fence) { m_mutationFence = std::move(fence); }
    void setAuthorizationLeaseVerifier(std::function<bool()> verifier) { m_leaseVerifier = std::move(verifier); }

private:
    IIdentityRepository &m_identities;
    SessionService &m_sessions;
    IPasswordVerificationExecutor &m_passwords;
    std::function<QDateTime()> m_now;
    PasswordPolicy m_policy;
    AuthorizationMutationFence m_mutationFence;
    std::function<bool()> m_leaseVerifier;
};

}  // namespace powercommscada::identity
