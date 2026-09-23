#pragma once

#include "powercommscada/identity/SessionService.h"

#include <optional>

namespace powercommscada::identity {

struct UserLookupRequest
{
    QString rawToken;
    QString projectId;
    QString userId;
    QDateTime nowUtc;
};

enum class UserLookupOutcome
{
    Success,
    InvalidRequest,
    InvalidSession,
    Forbidden,
    NotFound,
    ServiceUnavailable,
};

struct UserLookupResult
{
    UserLookupOutcome outcome = UserLookupOutcome::ServiceUnavailable;
    std::optional<UserAccount> user;
};

/// 账号按工程范围查询。只返回在所请求工程仍有有效绑定的用户；
/// 未关联和不存在统一为 NotFound，不把其他工程的账号目录泄露给调用者。
class UserLookupService final
{
public:
    UserLookupService(IIdentityRepository &identities,
                      IAuthorizationRepository &authorizations,
                      SessionService &sessions);

    UserLookupResult lookup(UserLookupRequest request);

private:
    IIdentityRepository &m_identities;
    IAuthorizationRepository &m_authorizations;
    SessionService &m_sessions;
    AuthorizationEvaluator m_evaluator;
};

}  // namespace powercommscada::identity
