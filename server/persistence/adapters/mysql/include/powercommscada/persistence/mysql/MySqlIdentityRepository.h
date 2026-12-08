#pragma once

#include "powercommscada/identity/IIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::persistence::mysql {

class MySqlIdentityRepository final : public identity::IIdentityRepository
{
public:
    ~MySqlIdentityRepository() override;

    MySqlIdentityRepository(const MySqlIdentityRepository &) = delete;
    MySqlIdentityRepository &operator=(const MySqlIdentityRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlIdentityRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<void> enableConnectionRecovery(std::function<std::optional<QString>()> resolvePassword);

    DbResult<identity::LoginIdentityRecord> create(
        const identity::LoginIdentityRecord &record) override;
    DbResult<std::optional<identity::LoginIdentityRecord>> findForLogin(
        QStringView username) override;
    DbResult<std::optional<identity::LoginIdentityRecord>> findById(
        QStringView userId) override;
    DbResult<void> changePassword(QStringView userId, quint64 expectedRowVersion,
                                  const identity::StoredPasswordHash &password,
                                  const QDateTime &nowUtc) override;
    DbResult<void> changePasswordAudited(QStringView userId, quint64 expectedRowVersion,
        const identity::StoredPasswordHash &password, const QDateTime &nowUtc,
        const identity::audit::AuditContext &context) override;

private:
    class Impl;
    explicit MySqlIdentityRepository(std::unique_ptr<Impl> impl);

    DbResult<std::optional<identity::LoginIdentityRecord>> findOne(
        QStringView column, const QString &value);

    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
