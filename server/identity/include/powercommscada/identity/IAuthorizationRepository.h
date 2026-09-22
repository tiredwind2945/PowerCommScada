#pragma once

#include "powercommscada/identity/AuthorizationModels.h"
#include "powercommscada/persistence/DbContracts.h"

namespace powercommscada::identity {

class IAuthorizationRepository
{
public:
    virtual ~IAuthorizationRepository() = default;

    virtual persistence::DbResult<RoleDefinition> createRole(
        const RoleDefinition &role) = 0;
    /// 首切片只允许 human_user；写入绑定与递增用户 authzVersion 必须同事务提交。
    virtual persistence::DbResult<SubjectRoleScopeBinding> createBinding(
        const SubjectRoleScopeBinding &binding) = 0;
    virtual persistence::DbResult<AuthorizationSnapshot> loadForHumanUser(
        QStringView userId) = 0;
};

}  // namespace powercommscada::identity
