#pragma once

#include "powercommscada/identity/AuthorizationModels.h"
#include "powercommscada/identity/IdentityAccount.h"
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
    virtual persistence::DbResult<AuthorizationSnapshot> loadForInternalSystem(QStringView, QStringView)
    { return persistence::DbResult<AuthorizationSnapshot>::failure({persistence::DbErrorCode::Unavailable, {}, "SYSTEM_AUTHORIZATION_UNAVAILABLE", false}); }
    /// 按稳定 userId 键集分页，只返回在工程内有当前有效角色绑定的公开账号元数据。
    virtual persistence::DbResult<QVector<UserAccount>> listUsersForProject(
        QStringView projectId, QStringView afterUserId, int maximumRows,
        const QDateTime &nowUtc)
    {
        Q_UNUSED(projectId);
        Q_UNUSED(afterUserId);
        Q_UNUSED(maximumRows);
        Q_UNUSED(nowUtc);
        return persistence::DbResult<QVector<UserAccount>>::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("授权仓储不支持用户目录查询"),
            QStringLiteral("AUTHORIZATION_USER_DIRECTORY_UNSUPPORTED"), false});
    }
    /// 同一条有效工程级绑定同时授予 project.read 时才列出工程。
    virtual persistence::DbResult<QVector<AuthorizedProjectSummary>>
    listProjectsForUser(QStringView userId, QStringView afterProjectId,
                        int maximumRows, const QDateTime &nowUtc)
    {
        Q_UNUSED(userId);
        Q_UNUSED(afterProjectId);
        Q_UNUSED(maximumRows);
        Q_UNUSED(nowUtc);
        return persistence::DbResult<QVector<AuthorizedProjectSummary>>::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("授权仓储不支持工程目录查询"),
            QStringLiteral("AUTHORIZATION_PROJECT_DIRECTORY_UNSUPPORTED"), false});
    }
};

}  // namespace powercommscada::identity
