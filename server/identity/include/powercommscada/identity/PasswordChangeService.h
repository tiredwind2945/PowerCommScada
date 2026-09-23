#pragma once

#include "powercommscada/identity/IIdentityRepository.h"
#include "powercommscada/identity/PasswordVerificationExecutor.h"
#include "powercommscada/identity/SessionService.h"

namespace powercommscada::identity {

struct PasswordChangeRequest
{
    QString rawToken;
    QString currentPassword;
    QString newPassword;
    QDateTime nowUtc;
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
                          IPasswordVerificationExecutor &passwords);
    PasswordChangeResult change(PasswordChangeRequest request);

private:
    IIdentityRepository &m_identities;
    SessionService &m_sessions;
    IPasswordVerificationExecutor &m_passwords;
};

}  // namespace powercommscada::identity
