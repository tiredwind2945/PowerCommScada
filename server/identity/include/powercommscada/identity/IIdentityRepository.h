#pragma once

#include "powercommscada/identity/IdentityAccount.h"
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
};

}  // namespace powercommscada::identity
