#pragma once
#include "powercommscada/identity/IdentityAdministration.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::persistence::mysql {
class MySqlIdentityAdministrationRepository final : public identity::IIdentityAdministrationRepository {
public:
    ~MySqlIdentityAdministrationRepository() override;
    static DbResult<std::unique_ptr<MySqlIdentityAdministrationRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<void> enableConnectionRecovery(std::function<std::optional<QString>()> resolvePassword);
    DbResult<identity::AdministrationResult> read(const identity::AdministrationContext &context,
        const identity::AdministrationRequest &request) override;
    DbResult<identity::AdministrationResult> mutate(const identity::AdministrationContext &context,
        const identity::AdministrationRequest &request,
        const std::optional<identity::StoredPasswordHash> &password) override;
    DbResult<identity::UserAccount> preparePasswordReset(const identity::AdministrationContext &context,
        QStringView userId) override;
    DbResult<void> appendAuthenticationAudit(QStringView action, QStringView userId,
        QStringView outcome, const QDateTime &nowUtc) override;
    DbResult<void> appendAuthenticationAuditWithContext(QStringView action, QStringView userId,
        QStringView outcome, const QDateTime &nowUtc, const identity::audit::AuditContext &context) override;
    DbResult<void> appendAdministrationAudit(const identity::AdministrationContext &context,
        const identity::AdministrationRequest &request, QStringView outcome) override;
private:
    class Impl;
    explicit MySqlIdentityAdministrationRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
