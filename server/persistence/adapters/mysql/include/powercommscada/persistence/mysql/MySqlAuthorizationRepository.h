#pragma once

#include "powercommscada/identity/IAuthorizationRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::persistence::mysql {

class MySqlAuthorizationRepository final : public identity::IAuthorizationRepository
{
public:
    ~MySqlAuthorizationRepository() override;

    MySqlAuthorizationRepository(const MySqlAuthorizationRepository &) = delete;
    MySqlAuthorizationRepository &operator=(const MySqlAuthorizationRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlAuthorizationRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<void> enableConnectionRecovery(std::function<std::optional<QString>()> resolvePassword);

    DbResult<identity::RoleDefinition> createRole(
        const identity::RoleDefinition &role) override;
    DbResult<identity::SubjectRoleScopeBinding> createBinding(
        const identity::SubjectRoleScopeBinding &binding) override;
    DbResult<identity::AuthorizationSnapshot> loadForHumanUser(
        QStringView userId) override;
    DbResult<identity::AuthorizationSnapshot> loadForInternalSystem(QStringView systemId, QStringView projectId) override;
    DbResult<QVector<identity::UserAccount>> listUsersForProject(
        QStringView projectId, QStringView afterUserId, int maximumRows,
        const QDateTime &nowUtc) override;
    DbResult<QVector<identity::AuthorizedProjectSummary>> listProjectsForUser(
        QStringView userId, QStringView afterProjectId, int maximumRows,
        const QDateTime &nowUtc) override;

private:
    class Impl;
    explicit MySqlAuthorizationRepository(std::unique_ptr<Impl> impl);

    DbResult<identity::RoleDefinition> findRole(QStringView roleId);
    DbResult<identity::SubjectRoleScopeBinding> findBinding(QStringView bindingId);

    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
