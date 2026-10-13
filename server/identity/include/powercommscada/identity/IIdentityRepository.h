#pragma once

#include "powercommscada/identity/IdentityAccount.h"
#include "powercommscada/identity/audit/AuditContext.h"
#include "powercommscada/persistence/DbContracts.h"

#include <optional>

namespace powercommscada::identity {

class IIdentityRepository
{
public:
    virtual ~IIdentityRepository() = default;

    /// 用户和密码摘要必须在同一事务中创建，不能产生无凭据的可登录账号。
    virtual persistence::DbResult<LoginIdentityRecord> create(
        const LoginIdentityRecord &record) = 0;
    virtual persistence::DbResult<std::optional<LoginIdentityRecord>> findForLogin(
        QStringView username) = 0;
    virtual persistence::DbResult<std::optional<LoginIdentityRecord>> findById(
        QStringView userId) = 0;
    /// 原子更新摘要与授权版本，并撤销该用户全部会话；rowVersion 防止并发覆盖。
    virtual persistence::DbResult<void> changePassword(
        QStringView userId, quint64 expectedRowVersion,
        const StoredPasswordHash &password, const QDateTime &nowUtc)
    {
        Q_UNUSED(userId);
        Q_UNUSED(expectedRowVersion);
        Q_UNUSED(password);
        Q_UNUSED(nowUtc);
        return persistence::DbResult<void>::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("身份仓储不支持改密"),
            QStringLiteral("IDENTITY_PASSWORD_CHANGE_UNSUPPORTED"), false});
    }
    virtual persistence::DbResult<void> changePasswordAudited(
        QStringView userId, quint64 expectedRowVersion, const StoredPasswordHash &password,
        const QDateTime &nowUtc, const audit::AuditContext &context)
    {
        Q_UNUSED(context);
        return changePassword(userId,expectedRowVersion,password,nowUtc);
    }
};

}  // namespace powercommscada::identity
